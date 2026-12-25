//
// Node locking, see NodeLock.h
//

#include "tools/NodeLock.h"
#include <cmath>
#include <iostream>
#include "tools/utils.h"

static const string RANKS = "23456789TJQKA";
static const string SUITS = "cdhs";

// Higher card first, so that KdQd and QdKd, or KQs and QKs, are the same rule.
static string normalizeHand(const string& hand) {
    if(hand == "*") return hand;
    auto rank = [&](size_t i) { return RANKS.find(hand[i]); };
    auto suit = [&](size_t i) { return SUITS.find(hand[i]); };
    const size_t none = string::npos;
    if(hand.size() == 4 && rank(0) != none && rank(2) != none && suit(1) != none && suit(3) != none) {
        string a = hand.substr(0,2),b = hand.substr(2,2);
        if(a == b) throw runtime_error(fmt::format("lock: {} is the same card twice",hand));
        bool swap = rank(0) < rank(2) || (rank(0) == rank(2) && suit(1) < suit(3));
        return swap ? b + a : a + b;
    }
    if((hand.size() == 2 || hand.size() == 3) && rank(0) != none && rank(1) != none) {
        string kind = hand.substr(2);
        bool pair = hand[0] == hand[1];
        if(kind.empty() || (!pair && (kind == "s" || kind == "o")))
            return (rank(0) < rank(1) ? string{hand[1],hand[0]} : hand.substr(0,2)) + kind;
    }
    throw runtime_error(fmt::format("lock: hand '{}' not recognized",hand));
}

static float toNumber(const string& text) {
    size_t used = 0;
    float value = 0;
    try { value = stof(text,&used); } catch(const exception&) { used = 0; }
    if(used == 0 || used != text.size() || !std::isfinite(value)) throw runtime_error(fmt::format("lock: '{}' is not a number",text));
    return value;
}

NodeLock::NodeLock(string path,string hands) {
    this->path = path;
    for(const string& rule:string_split(hands,';')) {
        if(rule.empty()) continue;
        vector<string> sides = string_split(rule,'=');
        if(sides.size() != 2) throw runtime_error(fmt::format("lock: rule {} should look like AA,KQs=CALL:0.7|FOLD:0.3",rule));
        map<string,float> strategy;
        float sum = 0;
        int bans = 0;
        for(const string& part:string_split(sides[1],'|')) {
            if(part[0] == '!') {
                if(!strategy.emplace(part.substr(1),BAN).second) throw runtime_error(fmt::format("lock: {} appears twice in {}",part,rule));
                bans ++;
                continue;
            }
            vector<string> action = string_split(part,':');
            if(action.size() != 2) throw runtime_error(fmt::format("lock: '{}' should look like CALL:0.7",part));
            float frequency = toNumber(action[1]);
            if(frequency < 0) throw runtime_error(fmt::format("lock: negative frequency in {}",rule));
            if(!strategy.emplace(action[0],frequency).second) throw runtime_error(fmt::format("lock: {} appears twice in {}",action[0],rule));
            sum += frequency;
        }
        if(bans > 0 && bans != (int)strategy.size()) throw runtime_error(fmt::format("lock: {} mixes banned actions and frequencies",rule));
        if(bans == 0 && fabs(sum - 1) > 0.005) throw runtime_error(fmt::format("lock: frequencies in {} add up to {}, not 1",rule,sum));
        if(bans == 0) for(auto& one:strategy) one.second /= sum;
        for(const string& hand:string_split(sides[0],','))
            if(!this->rules.emplace(normalizeHand(hand),strategy).second) throw runtime_error(fmt::format("lock: {} has two rules",hand));
    }
    if(this->rules.empty()) throw runtime_error(fmt::format("lock: no hands given for {}",path));
}

int NodeLock::findAction(ActionNode& node,const string& name) {
    size_t split = name.find_first_of("0123456789.");
    string type = name.substr(0,split);
    vector<int> matches;
    string options;
    vector<GameActions>& actions = node.getActions();
    for(int i = 0;i < (int)actions.size();i ++) {
        string text = actions[i].toString(); // "CALL" or "BET 18.000000"
        size_t space = text.find(' ');
        bool has_amount = space != string::npos;
        options += (i ? ", " : "") + (has_amount ? fmt::format("{}{:g}",text.substr(0,space),actions[i].getAmount()) : text);
        if(text.substr(0,space) != type) continue;
        if(split != string::npos && (!has_amount || fabs(actions[i].getAmount() - toNumber(name.substr(split))) > 0.01)) continue;
        matches.push_back(i);
    }
    if(matches.size() != 1)
        throw runtime_error(fmt::format("lock: action '{}' {}, options: {}",name,matches.empty() ? "not found" : "is ambiguous",options));
    return matches[0];
}

shared_ptr<ActionNode> NodeLock::findNode(shared_ptr<GameTreeNode> root) const {
    shared_ptr<ActionNode> node = dynamic_pointer_cast<ActionNode>(root);
    if(this->path != "ROOT") {
        for(const string& name:string_split(this->path,'/')) {
            if(node == nullptr) break;
            node = dynamic_pointer_cast<ActionNode>(node->getChildrens()[findAction(*node,name)]);
        }
    }
    if(node == nullptr) throw runtime_error(fmt::format("lock: {} doesn't lead to a decision on the first street",this->path));
    return node;
}

void NodeLock::resolve(shared_ptr<ActionNode> node,vector<PrivateCards>& hands,vector<char>& locked,vector<float>& strategy) const {
    size_t n = hands.size();
    locked.assign(n,0);
    strategy.assign(n * node->getActions().size(),0);
    // action indexes per rule. Also reports a bad action in a rule that matches no hand.
    map<string,vector<pair<int,float>>> moves;
    for(auto& rule:this->rules) {
        vector<int> seen;
        for(auto& one:rule.second) {
            int action = findAction(*node,one.first);
            for(int other:seen) if(other == action) throw runtime_error(fmt::format("lock: two names for the same action in the rule for {}",rule.first));
            seen.push_back(action);
            moves[rule.first].push_back({action,one.second});
        }
        if(rule.second.begin()->second == BAN && seen.size() == node->getActions().size())
            throw runtime_error(fmt::format("lock: every action is banned for {}",rule.first));
    }
    map<string,int> used;
    for(size_t i = 0;i < n;i ++) {
        string combo = normalizeHand(hands[i].toString());
        string ranks = {combo[0],combo[2]};
        string kind = combo[0] == combo[2] ? "" : combo[1] == combo[3] ? "s" : "o";
        for(const string& key:vector<string>{combo,ranks + kind,ranks,"*"}) {
            if(!moves.count(key)) continue;
            used[key] ++;
            bool banned = moves[key][0].second == BAN;
            locked[i] = banned ? Trainable::BANNED : Trainable::FIXED;
            if(banned) for(size_t j = i;j < strategy.size();j += n) strategy[j] = 1;
            for(auto& one:moves[key]) strategy[one.first * n + i] = banned ? 0 : one.second;
            break;
        }
    }
    for(auto& rule:this->rules)
        if(!used.count(rule.first)) cerr << "Warning: the lock for " << rule.first << " at " << this->path << " applies to no hand" << endl;
}
