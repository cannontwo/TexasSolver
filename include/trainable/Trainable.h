//
// Created by Xuefeng Huang on 2020/1/31.
//

#ifndef TEXASSOLVER_TRAINABLE_H
#define TEXASSOLVER_TRAINABLE_H
#include <vector>
#include "json.hpp"
using namespace std;
using json = nlohmann::json;

class Trainable {
public:
    enum TrainableType {
        CFR_PLUS_TRAINABLE,
        DISCOUNTED_CFR_TRAINABLE
    };
    virtual const vector<float> getAverageStrategy() = 0;
    virtual const vector<float> getcurrentStrategy() = 0;
    virtual void updateRegrets(const vector<float>& regrets,int iteration_number,const vector<float>& reach_probs) = 0;
    virtual void copyStrategy(shared_ptr<Trainable> other_trainable) = 0;
    virtual json dump_strategy(bool with_state) = 0;
    virtual TrainableType get_type() = 0;
    vector<float> evs; // per action * hand, chips relative to the start of the solve

    // Node locking, see tools/NodeLock.h. locked has one entry per hand. For FIXED hands lock_strategy (per action *
    // hand) is what they play. For BANNED hands it is 1 for the actions they may take and 0 for the others.
    // Both vectors are empty at a node with no lock.
    enum Lock : char { FREE = 0, FIXED = 1, BANNED = 2 };
    vector<char> locked;
    vector<float> lock_strategy;
    void applyLock(vector<float>& strategy) const {
        size_t n = this->locked.size();
        for(size_t hand = 0;hand < n;hand ++) {
            if(this->locked[hand] == FIXED) {
                for(size_t i = hand;i < strategy.size();i += n) strategy[i] = this->lock_strategy[i];
            }else if(this->locked[hand] == BANNED) {
                float sum = 0,allowed = 0;
                for(size_t i = hand;i < strategy.size();i += n) {
                    strategy[i] *= this->lock_strategy[i];
                    sum += strategy[i];
                    allowed += this->lock_strategy[i];
                }
                for(size_t i = hand;i < strategy.size();i += n)
                    strategy[i] = sum > 0 ? strategy[i] / sum : this->lock_strategy[i] / allowed;
            }
        }
    }
};


#endif //TEXASSOLVER_TRAINABLE_H
