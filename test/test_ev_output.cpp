//
// Tests for the per-action EV output (PCfrSolver ev_mode / "evs" dump block)
// and the chance-node deal-count fix (both players' hole cards are dead).
//
// Most tests use check-only trees, where every strategy is the same, so the
// expected EVs can be computed by brute-force enumeration of opponent hands
// and runouts, independent of the solver.
//
// Run from the build directory (paths are relative to ../resources).
//
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include "gtest/gtest.h"
#include "GameTree.h"
#include "Card.h"
#include "Deck.h"
#include "compairer/Dic5Compairer.h"
#include "tools/PrivateRangeConverter.h"
#include "tools/StreetSetting.h"
#include "tools/GameTreeBuildingSettings.h"
#include "solver/PCfrSolver.h"
#include "solver/BestResponse.h"
#include "ranges/PrivateCardsManager.h"
#include "ranges/RiverRangeManager.h"
#include "tools/utils.h"

using namespace std;

namespace {

const float kCommit = 5;       // both players have 5 in the pot at the root
const float kStack = 100;
const float kUnreachable = -99999;
const double kTol = 2e-3;      // chips

shared_ptr<Dic5Compairer> evCompairer() {
    static shared_ptr<Dic5Compairer> c =
            make_shared<Dic5Compairer>("../resources/compairer/card5_dic_sorted.txt", 2598961);
    return c;
}

// The console solver lists suits as c,d,h,s; the Python binding and the
// older tests use h,s,d,c. Results must not depend on the order.
const string kCDHS = "c,d,h,s";
const string kHSDC = "h,s,d,c";

Deck& fullDeck(const string& suits = kCDHS) {
    static map<string, Deck> decks;
    auto it = decks.find(suits);
    if (it == decks.end())
        it = decks.emplace(suits, Deck(vector<string>{"A","K","Q","J","T","9","8","7","6","5","4","3","2"},
                                       string_split(suits, ','))).first;
    return it->second;
}

vector<int> parseBoard(const string& s) {
    vector<int> out;
    for (const string& c : string_split(s, ',')) out.push_back(Card::strCard2int(c));
    return out;
}

uint64_t handLong(const PrivateCards& h) { return Card::boardInts2long(h.get_hands()); }

// round: 1 = flop, 2 = turn, 3 = river
shared_ptr<GameTree> buildTree(int round, bool with_bets, const string& suits = kCDHS) {
    StreetSetting none(vector<float>{}, vector<float>{}, vector<float>{}, false);
    StreetSetting bets(vector<float>{50, 100}, vector<float>{60}, vector<float>{}, true);
    const StreetSetting& s = with_bets ? bets : none;
    GameTreeBuildingSettings gtbs(s, s, s, s, s, s);
    return make_shared<GameTree>(fullDeck(suits), kCommit, kCommit, round, 4, 0.5, 1,
                                 kStack + kCommit, gtbs, 0.67);
}

struct Solved {
    vector<int> board;
    vector<vector<PrivateCards>> ranges;  // indexed by solver player id
    shared_ptr<PCfrSolver> solver;
    json dump;
};

Solved solve(shared_ptr<GameTree> tree, const string& range0, const string& range1,
             const string& board, int iterations, bool iso, int threads,
             const string& suits = kCDHS) {
    Solved s;
    s.board = parseBoard(board);
    // Same filtering as PCfrSolver::noDuplicateRange, so indices line up
    // with the solver's internal ranges (needed for BestResponse).
    uint64_t board_long = Card::boardInts2long(s.board);
    for (const string& r : {range0, range1}) {
        vector<PrivateCards> kept;
        for (PrivateCards& h : PrivateRangeConverter::rangeStr2Cards(r, s.board))
            if (!Card::boardsHasIntercept(handLong(h), board_long)) kept.push_back(h);
        s.ranges.push_back(kept);
    }
    s.solver = make_shared<PCfrSolver>(
            tree, s.ranges[0], s.ranges[1], s.board, evCompairer(), fullDeck(suits),
            iterations, false, /*print_interval*/ 100000, /*logfile*/ "", "discounted_cfr",
            Solver::MonteCarolAlg::NONE, /*warmup*/ -1, /*accuracy*/ 0, iso, threads);
    s.solver->train();
    s.dump = s.solver->dumps(false, 10);
    return s;
}

PrivateCards* findHand(vector<PrivateCards>& range, const string& key) {
    for (PrivateCards& h : range) if (h.toString() == key) return &h;
    return nullptr;
}

// Showdown payoff for `h` against `o` with equal commitments.
double showdown(const PrivateCards& h, const PrivateCards& o, const vector<int>& board5) {
    switch (evCompairer()->compair(h.get_hands(), o.get_hands(), board5)) {
        case Compairer::LARGER:  return kCommit;
        case Compairer::SMALLER: return -kCommit;
        default:                 return 0;
    }
}

// EV of `h` in a check-only game from `board` (4 or 5 cards) to showdown,
// conditioned on h and averaged over the opponent's weighted range and all
// runouts. Returns false if every opponent hand is blocked.
bool checkdownEv(const PrivateCards& h, const vector<PrivateCards>& opp,
                 const vector<int>& board, double* ev, double* opp_weight = nullptr) {
    uint64_t board_long = Card::boardInts2long(board);
    uint64_t h_long = handLong(h);
    double num = 0, den = 0;
    for (const PrivateCards& o : opp) {
        uint64_t o_long = handLong(o);
        if (Card::boardsHasIntercept(o_long, h_long | board_long)) continue;
        if (board.size() == 5) {
            num += o.weight * showdown(h, o, board);
        } else {
            uint64_t dead = board_long | h_long | o_long;
            double sum = 0; int n = 0;
            for (Card& c : fullDeck().getCards()) {
                if (Card::boardsHasIntercept(dead, Card::boardInts2long(vector<int>{c.getCardInt()}))) continue;
                vector<int> b5(board); b5.push_back(c.getCardInt());
                sum += showdown(h, o, b5); n++;
            }
            num += o.weight * sum / n;
        }
        den += o.weight;
    }
    if (opp_weight) *opp_weight = den;
    if (den == 0) return false;
    *ev = num / den;
    return true;
}

const json& child(const json& node, const string& action) { return node.at("childrens").at(action); }

// The dump has an entry for every card in the deck at a chance node.
// Cards already on the board are impossible deals and their subtrees have
// no strategy or evs. Returns the possible deals as (board + card, node).
vector<pair<vector<int>, const json*>> possibleDeals(const json& chance, const vector<int>& board,
                                                     const string& where) {
    vector<pair<vector<int>, const json*>> out;
    const json& deals = chance.at("dealcards");
    EXPECT_EQ(deals.size(), 52u) << where;
    uint64_t board_long = Card::boardInts2long(board);
    for (auto it = deals.begin(); it != deals.end(); ++it) {
        int card = Card::strCard2int(it.key());
        if (Card::boardsHasIntercept(board_long, Card::boardInts2long(vector<int>{card}))) {
            EXPECT_FALSE(it.value().contains("strategy")) << where << " impossible deal " << it.key();
            EXPECT_FALSE(it.value().contains("evs")) << where << " impossible deal " << it.key();
            continue;
        }
        vector<int> b(board); b.push_back(card);
        out.push_back({b, &it.value()});
    }
    return out;
}

// Check every hand's EV at an action node of a check-only tree against
// brute force. Returns the number of hands checked.
int expectCheckdownEvs(const json& node, Solved& s, const vector<int>& board, const string& where) {
    int player = node.at("player");
    const vector<PrivateCards>& opp = s.ranges[1 - player];
    const json& evs = node.at("evs").at("strategy");
    uint64_t board_long = Card::boardInts2long(board);
    int checked = 0;
    for (PrivateCards& h : s.ranges[player]) {
        string key = h.toString();
        if (Card::boardsHasIntercept(handLong(h), board_long)) {
            EXPECT_FALSE(evs.contains(key)) << where << ": " << key << " collides with the board";
            continue;
        }
        if (!evs.contains(key)) { ADD_FAILURE() << where << ": missing EV for " << key; continue; }
        const json& v = evs.at(key);
        EXPECT_EQ(v.size(), node.at("actions").size()) << where << " " << key;
        double expected;
        if (!checkdownEv(h, opp, board, &expected)) {
            EXPECT_EQ(v[0].get<float>(), kUnreachable) << where << " " << key;
            continue;
        }
        EXPECT_NEAR(v[0].get<float>(), expected, kTol) << where << " player " << player << " " << key;
        checked++;
    }
    return checked;
}

}  // namespace

// ---------------------------------------------------------------------------
// River, check-only: EVs are showdown equity against the opponent range,
// with blockers removed and weights applied.
// ---------------------------------------------------------------------------
TEST(EvOutput, river_checkdown_matches_brute_force) {
    Solved s = solve(buildTree(3, false),
                     "QQ:0.75,JJ,AK,KQs,98s,22,AhQh:0.4",
                     "AA,KK:0.5,AQs,QJo:0.25,T9s,32,KdJd:0.6",
                     "Qs,Jh,2h,3d,9c", 1, false, 1);
    const json& root = s.dump;
    ASSERT_TRUE(root.contains("evs"));
    EXPECT_GT(expectCheckdownEvs(root, s, s.board, "root"), 20);
    EXPECT_GT(expectCheckdownEvs(child(root, "CHECK"), s, s.board, "after CHECK"), 20);
}

// ---------------------------------------------------------------------------
// A hand whose every opponent combo is blocked can't reach the node and
// gets the -99999 sentinel. Other hands still get real values.
// ---------------------------------------------------------------------------
TEST(EvOutput, fully_blocked_hand_gets_sentinel) {
    Solved s = solve(buildTree(3, false),
                     "AsKs:1.0",              // player 0 (IP)
                     "AsQd:1.0,KhKd:1.0",     // player 1 (OOP)
                     "2c,5d,8h,Jc,3s", 1, false, 1);
    const json& evs = s.dump.at("evs").at("strategy");
    ASSERT_EQ(s.dump.at("player").get<int>(), 1);
    string blocked = findHand(s.ranges[1], "AsQd") ? "AsQd" : "QdAs";
    string kk = findHand(s.ranges[1], "KhKd") ? "KhKd" : "KdKh";
    EXPECT_EQ(evs.at(blocked)[0].get<float>(), kUnreachable);
    EXPECT_NEAR(evs.at(kk)[0].get<float>(), kCommit, kTol);  // KK beats AK high
}

// ---------------------------------------------------------------------------
// Turn, check-only. Each matchup has 44 possible rivers, so turn EVs are
// only right if the chance node divides by 44 (fixed) and not 46 (old).
// Also checks every river subtree, i.e. one chance card below the root,
// with and without suit isomorphism (clubs and diamonds are interchangeable
// on this board), and with both deck suit orders.
// ---------------------------------------------------------------------------
using IsoAndSuits = std::tuple<bool, string>;

string isoAndSuitsName(const ::testing::TestParamInfo<IsoAndSuits>& i) {
    string suits = std::get<1>(i.param);
    suits.erase(std::remove(suits.begin(), suits.end(), ','), suits.end());
    return string(std::get<0>(i.param) ? "iso_" : "no_iso_") + suits;
}

const auto kIsoAndSuits = ::testing::Values(IsoAndSuits{false, kCDHS}, IsoAndSuits{true, kCDHS},
                                            IsoAndSuits{false, kHSDC}, IsoAndSuits{true, kHSDC});

class EvOutputTurn : public ::testing::TestWithParam<IsoAndSuits> {};

TEST_P(EvOutputTurn, turn_and_river_checkdown_match_brute_force) {
    bool iso = std::get<0>(GetParam());
    const string& suits = std::get<1>(GetParam());
    Solved s = solve(buildTree(2, false, suits),
                     "QQ:0.75,JJ,AK,KQs,98s,33",
                     "AA,KK:0.5,AQs,QJo:0.25,T9s,54s",
                     "Qs,Jh,2h,3s", 1, iso, 4, suits);
    const json& root = s.dump;
    EXPECT_GT(expectCheckdownEvs(root, s, s.board, "turn root"), 20);
    EXPECT_GT(expectCheckdownEvs(child(root, "CHECK"), s, s.board, "turn after CHECK"), 20);

    auto deals = possibleDeals(child(child(root, "CHECK"), "CHECK"), s.board, "turn");
    EXPECT_EQ(deals.size(), 48u);
    for (auto& d : deals) {
        string where = "river " + Card::intCard2Str(d.first.back());
        expectCheckdownEvs(*d.second, s, d.first, where);
        expectCheckdownEvs(child(*d.second, "CHECK"), s, d.first, where + " after CHECK");
    }
}

INSTANTIATE_TEST_SUITE_P(Variants, EvOutputTurn, kIsoAndSuits, isoAndSuitsName);

// ---------------------------------------------------------------------------
// BestResponse has the same deal-count divisor. In a check-only game the
// best-response value is just the game value, which can be computed
// directly. The old divisor scaled it by 44/46.
// ---------------------------------------------------------------------------
TEST(EvOutput, best_response_value_on_turn_matches_brute_force) {
    shared_ptr<GameTree> tree = buildTree(2, false);
    Solved s = solve(tree, "QQ:0.75,JJ,AK,KQs,98s,33", "AA,KK:0.5,AQs,QJo:0.25,T9s,54s",
                     "Qs,Jh,2h,3s", 1, false, 1);
    uint64_t board_long = Card::boardInts2long(s.board);

    RiverRangeManager rrm(evCompairer());
    PrivateCardsManager pcm(s.ranges, 2, board_long);
    vector<vector<PrivateCards>> privates = {pcm.getPreflopCards(0), pcm.getPreflopCards(1)};
    static int no_iso[52 * 52 * 2][4] = {{0}};
    BestResponse br(privates, 2, pcm, rrm, fullDeck(), false, no_iso, GameTreeNode::GameRound::RIVER, 1);

    for (int p = 0; p < 2; p++) {
        double num = 0, den = 0;
        for (PrivateCards& h : s.ranges[p]) {
            double ev, w;
            if (!checkdownEv(h, s.ranges[1 - p], s.board, &ev, &w)) continue;
            num += h.weight * w * ev;
            den += h.weight * w;
        }
        double expected = num / den;
        vector<vector<float>> reach(2);
        for (int q = 0; q < 2; q++) for (PrivateCards& h : privates[q]) reach[q].push_back(h.weight);
        float got = br.getBestReponseEv(s.solver->getTree()->getRoot(), p, reach, board_long, 0);
        EXPECT_GT(fabs(expected), 0.2) << "test ranges should give a non-trivial game value";
        EXPECT_NEAR(got, expected, kTol) << "player " << p;
    }
}

// ---------------------------------------------------------------------------
// Same check through the solver's own BestResponse, which it runs before
// training and prints as "player N exploitability X". This one uses the
// solver's isomorphism table, so it covers isomorphism and suit order.
// ---------------------------------------------------------------------------
class EvOutputBestResponse : public ::testing::TestWithParam<IsoAndSuits> {};

TEST_P(EvOutputBestResponse, solver_best_response_on_turn_matches_brute_force) {
    bool iso = std::get<0>(GetParam());
    const string& suits = std::get<1>(GetParam());
    testing::internal::CaptureStdout();
    Solved s = solve(buildTree(2, false, suits), "QQ:0.75,JJ,AK,KQs,98s,33",
                     "AA,KK:0.5,AQs,QJo:0.25,T9s,54s", "Qs,Jh,2h,3s", 1, iso, 4, suits);
    string out = testing::internal::GetCapturedStdout();

    for (int p = 0; p < 2; p++) {
        string tag = "player " + to_string(p) + " exploitability ";
        size_t pos = out.find(tag);
        ASSERT_NE(pos, string::npos) << out;
        float got = stof(out.substr(pos + tag.size()));
        double num = 0, den = 0;
        for (PrivateCards& h : s.ranges[p]) {
            double ev, w;
            if (!checkdownEv(h, s.ranges[1 - p], s.board, &ev, &w)) continue;
            num += h.weight * w * ev;
            den += h.weight * w;
        }
        EXPECT_NEAR(got, num / den, kTol) << "player " << p;
    }
}

INSTANTIATE_TEST_SUITE_P(Variants, EvOutputBestResponse, kIsoAndSuits, isoAndSuitsName);

// ---------------------------------------------------------------------------
// River with bets and raises. These EVs depend on the strategy, so instead
// check that the EVs from both sides add up: the game value from OOP's root
// EVs plus the game value from IP's EVs at each node after OOP's first
// action must be zero, because the game is zero-sum. This tests the
// per-hand normalization (blockers, reach) and the use of the average
// strategy, which is what gets dumped. Also checks the dump layout.
// ---------------------------------------------------------------------------
TEST(EvOutput, river_with_bets_is_zero_sum_and_well_formed) {
    Solved s = solve(buildTree(3, true),
                     "QQ:0.75,JJ,AK,KQs,98s,22,T9s:0.5",
                     "AA,KK:0.5,AQs,QJo:0.25,T9s,32,J9s",
                     "Qs,Jh,2h,3d,9c", 40, false, 1);
    const json& root = s.dump;
    int oop = root.at("player");
    int ip = 1 - oop;

    auto blocked = [&](const PrivateCards& a, const PrivateCards& b) {
        return Card::boardsHasIntercept(handLong(a), handLong(b));
    };
    auto lookup = [](const json& block, PrivateCards& h) -> const json& { return block.at(h.toString()); };

    // Layout: every action node has an evs block matching its strategy block.
    std::function<void(const json&, const string&)> checkLayout = [&](const json& n, const string& path) {
        if (n.at("node_type") != "action_node") return;
        ASSERT_TRUE(n.contains("evs")) << path;
        const json& st = n.at("strategy").at("strategy");
        const json& ev = n.at("evs").at("strategy");
        EXPECT_EQ(st.size(), ev.size()) << path;
        for (auto it = st.begin(); it != st.end(); ++it) {
            ASSERT_TRUE(ev.contains(it.key())) << path << " " << it.key();
            EXPECT_EQ(ev.at(it.key()).size(), n.at("actions").size()) << path;
            for (const json& x : ev.at(it.key())) {
                float f = x;
                EXPECT_TRUE(f == kUnreachable || fabs(f) <= kStack + kCommit + 1e-3) << path << " " << f;
            }
        }
        if (n.contains("childrens"))
            for (auto it = n.at("childrens").begin(); it != n.at("childrens").end(); ++it)
                checkLayout(it.value(), path + "/" + it.key());
    };
    checkLayout(root, "root");

    double z = 0;
    for (PrivateCards& h : s.ranges[oop])
        for (PrivateCards& o : s.ranges[ip])
            if (!blocked(h, o)) z += h.weight * o.weight;

    // OOP: sum_h w_h W(h) sum_a sigma(a|h) ev(a,h)
    const json& root_st = root.at("strategy").at("strategy");
    const json& root_ev = root.at("evs").at("strategy");
    vector<string> actions = root.at("actions");
    ASSERT_GE(actions.size(), 3u);
    double v_oop = 0;
    for (PrivateCards& h : s.ranges[oop]) {
        double w = 0;
        for (PrivateCards& o : s.ranges[ip]) if (!blocked(h, o)) w += o.weight;
        const json& sig = lookup(root_st, h);
        const json& ev = lookup(root_ev, h);
        for (size_t a = 0; a < actions.size(); a++) {
            ASSERT_NE(ev[a].get<float>(), kUnreachable) << h.toString();
            v_oop += h.weight * w * sig[a].get<double>() * ev[a].get<double>();
        }
    }

    // IP: sum_a sum_o w_o R_a(o) sum_b sigma_a(b|o) ev_a(b,o),
    // where R_a(o) = sum_h w_h sigma(a|h) [h, o don't collide].
    double v_ip = 0;
    for (size_t a = 0; a < actions.size(); a++) {
        const json& n = child(root, actions[a]);
        ASSERT_EQ(n.at("node_type"), "action_node") << actions[a];
        ASSERT_EQ(n.at("player").get<int>(), ip) << actions[a];
        const json& st = n.at("strategy").at("strategy");
        const json& ev = n.at("evs").at("strategy");
        size_t nb = n.at("actions").size();
        for (PrivateCards& o : s.ranges[ip]) {
            double r = 0;
            for (PrivateCards& h : s.ranges[oop])
                if (!blocked(h, o)) r += h.weight * lookup(root_st, h)[a].get<double>();
            const json& sig = lookup(st, o);
            const json& e = lookup(ev, o);
            for (size_t b = 0; b < nb; b++) {
                if (e[b].get<float>() == kUnreachable) {
                    EXPECT_LT(r, 1e-4 * z) << "reachable hand marked unreachable: " << o.toString();
                    continue;
                }
                v_ip += o.weight * r * sig[b].get<double>() * e[b].get<double>();
            }
        }
    }

    v_oop /= z; v_ip /= z;
    EXPECT_GT(fabs(v_oop), 0.05) << "test ranges should give a non-trivial game value";
    EXPECT_NEAR(v_oop + v_ip, 0, kTol) << "v_oop " << v_oop << " v_ip " << v_ip;
}

// ---------------------------------------------------------------------------
// Flop root, check-only: EVs are kept at the flop and on every turn (one
// chance card deep) and match brute force there, and are not computed for
// river nodes (two chance cards deep).
// ---------------------------------------------------------------------------
static void checkFlopRoot(bool iso, const string& suits) {
    Solved s = solve(buildTree(1, false, suits), "AA,AKs,76s", "KK,QJs,98s", "Qs,Jh,2h", 1, iso, 4, suits);
    auto turns = possibleDeals(child(child(s.dump, "CHECK"), "CHECK"), s.board, "flop");
    EXPECT_EQ(turns.size(), 49u);
    int river_nodes = 0;
    for (auto& t : turns) {
        string where = "turn " + Card::intCard2Str(t.first.back());
        expectCheckdownEvs(*t.second, s, t.first, where);
        expectCheckdownEvs(child(*t.second, "CHECK"), s, t.first, where + " after CHECK");
        for (auto& r : possibleDeals(child(child(*t.second, "CHECK"), "CHECK"), t.first, where)) {
            string rwhere = where + " river " + Card::intCard2Str(r.first.back());
            EXPECT_TRUE(r.second->contains("strategy")) << rwhere;
            EXPECT_FALSE(r.second->contains("evs")) << rwhere;
            EXPECT_FALSE(child(*r.second, "CHECK").contains("evs")) << rwhere;
            river_nodes++;
        }
    }
    EXPECT_EQ(river_nodes, 49 * 48);
}

TEST(EvOutput, flop_root_keeps_evs_one_chance_card_deep) {
    checkFlopRoot(false, kCDHS);
}

// Known bug, not caused by the EV change: with isomorphism on, the turn EVs
// for KdKc on Qc/Qd are wrong. On those turns the river-level isomorphism
// swaps clubs and spades, but QcJc's sibling QsJs was dropped from the range
// (it collides with the Qs on the flop). exchange_color() (tools/utils.h)
// zero-initializes its index table, so QcJc gets swapped with whatever hand
// is at index 0 (KdKc). PCfrSolver::chanceUtility does the same swap during
// training, so turn strategies are affected too. Enable once fixed.
TEST(EvOutput, DISABLED_flop_root_with_isomorphism) {
    checkFlopRoot(true, kCDHS);
}

// With isomorphism and an h,s,d,c deck, this used to crash with bad_alloc
// in BestResponse before training started.
TEST(EvOutput, DISABLED_flop_root_with_isomorphism_hsdc) {
    checkFlopRoot(true, kHSDC);
}
