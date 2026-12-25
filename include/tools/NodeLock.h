//
// Node locking: fix how some or all hands play at one node, and solve the rest of the game around it.
//

#ifndef TEXASSOLVER_NODELOCK_H
#define TEXASSOLVER_NODELOCK_H

#include <map>
#include <string>
#include <vector>
#include "nodes/ActionNode.h"
#include "ranges/PrivateCards.h"

using namespace std;

// path:  the actions from the root to the node, joined with '/', such as "CHECK/BET18", or "ROOT".
//        Only nodes on the first street can be locked.
// hands: rules joined with ';'. Each rule is "hands=action:frequency|action:frequency", such as
//        "AA,99=RAISE86:1;KQs=CALL:0.7|FOLD:0.3;*=FOLD:1".
//        Hands are classes (AA, AKs, AKo, AK), exact combos (KdQd), or '*' for every other hand.
//        The most specific rule wins, whatever the order: KdQd over KQs over KQ over '*'.
//        "hands=!RAISE" bans an action instead: the hands never raise, and the solver picks among the rest.
//        Several actions can be banned with "!CALL|!RAISE". So "99,33=RAISE:1;*=!RAISE" only raises sets.
//        Hands that no rule covers are not locked, and the solver plays them as usual.
// Actions are named as in the output, without the space or decimals. The amount can be left out when the node
// has only one bet or raise size. The frequencies of a rule must add up to 1.
class NodeLock {
public:
    NodeLock(string path,string hands);
    shared_ptr<ActionNode> findNode(shared_ptr<GameTreeNode> root) const;
    // Fills Trainable::locked and Trainable::lock_strategy.
    void resolve(shared_ptr<ActionNode> node,vector<PrivateCards>& hands,vector<char>& locked,vector<float>& strategy) const;
    string path;
private:
    // hand class, exact combo or '*' -> action name -> frequency, or BAN
    static constexpr float BAN = -1;
    map<string,map<string,float>> rules;
    static int findAction(ActionNode& node,const string& name);
};

#endif //TEXASSOLVER_NODELOCK_H
