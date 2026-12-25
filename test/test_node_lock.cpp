//
// Tests for node locking (tools/NodeLock.h). They go through PokerSolver, as the console solver does.
// Run from the build directory (paths are relative to ../resources).
//
#include <cmath>
#include <fstream>
#include <cstdio>
#include "gtest/gtest.h"
#include "runtime/PokerSolver.h"

using namespace std;

namespace {

const string kRiver = "2c,2d,7h,8s,3s";

// Loading the hand table takes seconds, so the tests share one solver.
PokerSolver& ps() {
    static PokerSolver solver("2,3,4,5,6,7,8,9,T,J,Q,K,A", "c,d,h,s", "../resources/compairer/card5_dic_sorted.txt", 2598961);
    return solver;
}

// round: 1 = flop, 3 = river. Bets are a percentage of the pot, empty for none.
void build(int round, vector<float> ip, vector<float> oop, vector<float> raise, float pot = 100, float stack = 100) {
    StreetSetting i(ip, raise, vector<float>{}, false), o(oop, raise, vector<float>{}, false);
    ps().build_game_tree(pot / 2, pot / 2, round, 4, 0.5, 1, stack + pot / 2, GameTreeBuildingSettings(i, i, i, o, o, o), 0.67);
}

struct Result {
    json root;
    float exploitability;
};

Result train(const string& ip, const string& oop, const string& board, int iterations, bool iso = false, float accuracy = 0.02) {
    testing::internal::CaptureStdout();
    ps().train(ip, oop, board, "", iterations, 20, "discounted_cfr", -1, accuracy, iso, 2);
    string out = testing::internal::GetCapturedStdout();
    const string tag = "Total exploitability ";
    string file = testing::TempDir() + "node_lock_test.json";
    ps().dump_strategy(file, 2);
    Result r;
    ifstream(file) >> r.root;
    remove(file.c_str());
    r.exploitability = stof(out.substr(out.rfind(tag) + tag.size()));
    return r;
}

const json& at(const json& root, const vector<string>& path) {
    const json* n = &root;
    for (const string& a : path) n = &n->at(n->contains("childrens") ? "childrens" : "dealcards").at(a);
    return *n;
}
const json& strat(const json& n, const string& hand) { return n.at("strategy").at("strategy").at(hand); }
const json& ev(const json& n, const string& hand) { return n.at("evs").at("strategy").at(hand); }

// The node's own strategy as a lock for every combo.
string asLock(const json& n) {
    string out;
    const json& hands = n.at("strategy").at("strategy");
    for (auto it = hands.begin(); it != hands.end(); ++it) {
        out += (out.empty() ? "" : ";") + it.key() + "=";
        for (size_t a = 0; a < n.at("actions").size(); a++) {
            string action = n.at("actions")[a];
            size_t space = action.find(' ');
            if (space != string::npos) action = fmt::format("{}{:g}", action.substr(0, space), stof(action.substr(space)));
            out += fmt::format("{}{}:{}", a ? "|" : "", action, it.value()[a].get<float>());
        }
    }
    return out;
}

void expectError(const string& path, const string& hands, const string& message) {
    try {
        ps().lock_node(path, hands);
        ps().train("AA,QJo", "KK", kRiver, "", 1, 10, "discounted_cfr", -1, 0, false, 1);
        ADD_FAILURE() << path << " " << hands << " was accepted";
    } catch (const exception& e) {
        EXPECT_NE(string(e.what()).find(message), string::npos) << e.what();
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// River, pot 100, one bet of 100. IP has AA (6 combos) or QJo (12), OOP has KK.
// Without locks IP bluffs a quarter of QJo and KK calls half the time.
// With locks the best answers can be worked out by hand.
// ---------------------------------------------------------------------------
TEST(NodeLock, opponent_always_calls_so_never_bluff) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK/BET100", "KK=CALL:1");
    Result r = train("AA,QJo", "KK", kRiver, 400);
    const json& ip = at(r.root, {"CHECK"});
    EXPECT_LT(strat(ip, "QdJc")[1].get<float>(), 0.01);
    EXPECT_GT(strat(ip, "AdAc")[1].get<float>(), 0.99);
    EXPECT_NEAR(ev(ip, "AdAc")[1].get<float>(), 150, 0.1);
    EXPECT_NEAR(ev(ip, "QdJc")[1].get<float>(), -150, 0.1);
    const json& kk = at(r.root, {"CHECK", "BET 100.000000"});
    EXPECT_FLOAT_EQ(strat(kk, "KdKc")[0].get<float>(), 1);
    EXPECT_EQ(kk.at("locked").size(), 6u);
    EXPECT_FALSE(ip.contains("locked"));
    EXPECT_LT(r.exploitability, 0.05);
}

TEST(NodeLock, opponent_bluffs_too_much_so_always_call) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK", "QJo=BET:1");  // AA is still solved
    Result r = train("AA,QJo", "KK", kRiver, 400);
    const json& ip = at(r.root, {"CHECK"});
    EXPECT_EQ(ip.at("locked").size(), 12u);
    EXPECT_GT(strat(ip, "AdAc")[1].get<float>(), 0.99);
    const json& kk = at(r.root, {"CHECK", "BET 100.000000"});
    EXPECT_GT(strat(kk, "KdKc")[0].get<float>(), 0.99);
    EXPECT_NEAR(ev(kk, "KdKc")[0].get<float>(), 50, 0.5);  // (12 * 150 - 6 * 150) / 18
    EXPECT_LT(r.exploitability, 0.05);
}

TEST(NodeLock, opponent_bluffs_too_little_so_always_fold) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK", "AA=BET:1;*=BET100:0.1|CHECK:0.9");
    Result r = train("AA,QJo", "KK", kRiver, 400);
    EXPECT_NEAR(strat(at(r.root, {"CHECK"}), "QdJc")[1].get<float>(), 0.1, 1e-5);
    const json& kk = at(r.root, {"CHECK", "BET 100.000000"});
    EXPECT_GT(strat(kk, "KdKc")[1].get<float>(), 0.99);
    EXPECT_NEAR(ev(kk, "KdKc")[0].get<float>(), -100, 0.1);  // (1.2 * 150 - 6 * 150) / 7.2
    EXPECT_LT(r.exploitability, 0.05);
}

TEST(NodeLock, most_specific_rule_wins) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK", "*=CHECK:1;QJ=BET:0.5|CHECK:0.5;JcQd=BET:1;QJo=BET:0.25|CHECK:0.75");
    Result r = train("AA,QJ", "KK", kRiver, 5);
    const json& ip = at(r.root, {"CHECK"});
    EXPECT_FLOAT_EQ(strat(ip, "AdAc")[1].get<float>(), 0);
    EXPECT_FLOAT_EQ(strat(ip, "QdJd")[1].get<float>(), 0.5);
    EXPECT_FLOAT_EQ(strat(ip, "QdJh")[1].get<float>(), 0.25);
    EXPECT_FLOAT_EQ(strat(ip, "QdJc")[1].get<float>(), 1);
}

// Banning the bluff leaves KK nothing to catch, so it folds. Banning the fold makes KK call, so IP stops bluffing.
TEST(NodeLock, banned_actions) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK", "QJo=!BET");
    Result r = train("AA,QJo", "KK", kRiver, 400);
    EXPECT_FLOAT_EQ(strat(at(r.root, {"CHECK"}), "QdJc")[1].get<float>(), 0);
    EXPECT_GT(strat(at(r.root, {"CHECK"}), "AdAc")[1].get<float>(), 0.99);
    EXPECT_GT(strat(at(r.root, {"CHECK", "BET 100.000000"}), "KdKc")[1].get<float>(), 0.99);
    EXPECT_LT(r.exploitability, 0.05);

    // KK may still raise or call. Raising is worse, because only AA calls it.
    build(3, {50}, {}, {100}, 100, 400);
    ps().lock_node("CHECK/BET50", "*=!FOLD");
    r = train("AA,QJo", "KK", kRiver, 2000);
    const json& kk = at(r.root, {"CHECK", "BET 50.000000"});
    ASSERT_EQ(kk.at("actions")[2].get<string>(), "FOLD");
    EXPECT_FLOAT_EQ(strat(kk, "KdKc")[2].get<float>(), 0);
    EXPECT_GT(strat(kk, "KdKc")[0].get<float>(), 0.9);
    EXPECT_LT(r.exploitability, 0.1);
}

TEST(NodeLock, bad_locks_are_reported) {
    build(3, {100}, {}, {});
    expectError("CHECK", "AA=!CHECK|!BET", "every action is banned");
    build(3, {100}, {}, {});
    expectError("CHECK", "AA=!CHECK|BET:1", "mixes banned");
    auto fresh = [] { build(3, {50, 100}, {}, {}, 100, 400); };
    fresh(); expectError("CHECK", "AA=BET:1", "ambiguous");
    fresh(); expectError("CHECK", "AA=BET75:1", "options: CHECK, BET50, BET100");
    fresh(); expectError("BET50", "AA=CHECK:1", "not found");
    fresh(); expectError("CHECK/CHECK", "AA=CHECK:1", "first street");
    fresh(); expectError("CHECK", "AA=CHECK:0.5", "add up to");
    fresh(); expectError("CHECK", "AA=CHECK:x", "not a number");
    fresh(); expectError("CHECK", "AAs=CHECK:1", "not recognized");
    fresh(); expectError("CHECK", "AA=CHECK:1;AA=BET50:1", "two rules");
    fresh(); expectError("CHECK", "QJo=CHECK:1;JQo=BET50:1", "two rules");
    fresh(); expectError("CHECK", "", "no hands");
    fresh(); ps().lock_node("CHECK", "AA=CHECK:1"); expectError("CHECK", "QJo=CHECK:1", "locked twice");
}

TEST(NodeLock, building_a_tree_clears_the_locks) {
    build(3, {100}, {}, {});
    ps().lock_node("CHECK", "*=CHECK:1");
    build(3, {100}, {}, {});
    Result r = train("AA,QJo", "KK", kRiver, 400);
    const json& ip = at(r.root, {"CHECK"});
    EXPECT_FALSE(ip.contains("locked"));
    EXPECT_NEAR(strat(ip, "QdJc")[1].get<float>(), 0.25, 0.02);
}

// ---------------------------------------------------------------------------
// Flop. Hearts and spades are interchangeable on this board.
// ---------------------------------------------------------------------------
const string kFlop = "9d,3d,Ac";
const string kIp = "AK,KQs,QJs,JTs,99,76s";
const string kOop = "AJs,KJs,QTs,98s,88,65s";
void buildFlop() { build(1, {50}, {50}, {60}, 100, 150); }

// Each player's game value, from the root EVs of OOP and the EVs of IP after OOP checks, isn't directly comparable
// across solves, so compare OOP's value: every OOP hand's EV at the root, played with its strategy.
double oopValue(const json& root) {
    double sum = 0;
    int n = 0;
    const json& hands = root.at("strategy").at("strategy");
    for (auto it = hands.begin(); it != hands.end(); ++it, n++)
        for (size_t a = 0; a < it.value().size(); a++) sum += it.value()[a].get<double>() * ev(root, it.key())[a].get<double>();
    return sum / n;
}

TEST(NodeLock, locking_the_solved_strategy_changes_nothing) {
    buildFlop();
    Result free = train(kIp, kOop, kFlop, 600, false, 0.05);
    buildFlop();
    ps().lock_node("CHECK", asLock(at(free.root, {"CHECK"})));
    Result locked = train(kIp, kOop, kFlop, 600, false, 0.05);
    EXPECT_LT(locked.exploitability, 0.06);
    EXPECT_NEAR(oopValue(locked.root), oopValue(free.root), 0.1);
}

TEST(NodeLock, bad_flop_strategy_gains_for_the_opponent_and_still_converges) {
    buildFlop();
    Result free = train(kIp, kOop, kFlop, 600, false, 0.05);
    buildFlop();
    ps().lock_node("CHECK/BET50", "88,98s=FOLD:1;65s=RAISE:1;AJs=!CALL");
    Result locked = train(kIp, kOop, kFlop, 600, false, 0.05);
    // OOP is the locked player here and can only do worse.
    EXPECT_LT(oopValue(locked.root), oopValue(free.root) - 0.2);
    // The best response has to respect the lock, or this stays high however long the solve runs.
    EXPECT_LT(locked.exploitability, 0.06);
}

TEST(NodeLock, isomorphism_gives_the_same_result_with_a_symmetric_lock) {
    json roots[2];
    for (int iso = 0; iso < 2; iso++) {
        buildFlop();
        // Diamonds have a flush draw. Hearts and spades get the same treatment.
        ps().lock_node("CHECK", "QdJd,KdQd,JdTd=BET:1;QJs,KQs,JTs=CHECK:1;AK=BET:0.5|CHECK:0.5");
        roots[iso] = train(kIp, kOop, kFlop, 800, iso, 0.03).root;
        EXPECT_EQ(ps().usedIsomorphism(), iso == 1);
    }
    EXPECT_NEAR(oopValue(roots[0]), oopValue(roots[1]), 0.05);
    const json& hands = roots[0].at("strategy").at("strategy");
    for (auto it = hands.begin(); it != hands.end(); ++it)
        EXPECT_NEAR(ev(roots[0], it.key())[0].get<float>(), ev(roots[1], it.key())[0].get<float>(), 0.4) << it.key();
}

TEST(NodeLock, asymmetric_lock_turns_isomorphism_off) {
    buildFlop();
    ps().lock_node("CHECK", "QhJh=BET:1");
    testing::internal::CaptureStderr();
    Result r = train(kIp, kOop, kFlop, 2, true);
    EXPECT_NE(testing::internal::GetCapturedStderr().find("disabling suit isomorphism"), string::npos);
    EXPECT_FALSE(ps().usedIsomorphism());
    EXPECT_EQ(at(r.root, {"CHECK"}).at("locked").size(), 1u);
}

// Clubs and hearts each hold one ace once the Ah falls on the turn, but club and heart combos were played differently on
// the flop, so isomorphism can't swap them on the river. The lock makes the difference large.
TEST(NodeLock, turn_that_matches_a_flop_rank_is_not_isomorphic) {
    json turns[2];
    for (int iso = 0; iso < 2; iso++) {
        buildFlop();
        ps().lock_node("CHECK", "KcQc,QcJc,JcTc=CHECK:1;KQs,QJs,JTs,99=BET:1;AK,76s=BET:0.5|CHECK:0.5");
        Result r = train(kIp, kOop, kFlop, 800, iso, 0.03);
        EXPECT_EQ(ps().usedIsomorphism(), iso == 1);
        turns[iso] = at(r.root, {"CHECK", "BET 50.000000", "CALL", "Ah"});
    }
    const json& hands = turns[0].at("strategy").at("strategy");
    double diff = 0;
    int n = 0;
    for (auto it = hands.begin(); it != hands.end(); ++it) {
        double v[2] = {0, 0};
        if (ev(turns[0], it.key())[0].get<float>() < -9e4 || ev(turns[1], it.key())[0].get<float>() < -9e4) continue;
        for (int i = 0; i < 2; i++)
            for (size_t a = 0; a < it.value().size(); a++)
                v[i] += strat(turns[i], it.key())[a].get<double>() * ev(turns[i], it.key())[a].get<double>();
        diff += fabs(v[0] - v[1]);
        n++;
    }
    EXPECT_GT(n, 10);
    EXPECT_LT(diff / n, 0.5);
    RecordProperty("mean_diff", to_string(diff / n));
    cout << "mean turn EV difference " << diff / n << endl;
}
