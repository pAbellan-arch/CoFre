#ifndef LRU_H
#define LRU_H

#include "btb/common/btb.h"
#include "replacement.h"
#include "structures.h"
#include <iostream>
#include <vector>

class LRU : public Repl {
private:
  std::vector<std::vector<uint64_t>> lru;

public:
  LRU(uint64_t sets, uint64_t ways) {
    lru.resize(sets, std::vector<uint64_t>(ways, 0));
    reset();
  }
  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {
    assert(ip != 0 && "IP should not be zero");
    uint64_t lru_way = 0;
    for (uint64_t way = 1; way < lru[set].size(); way++) {
      if (lru[set][way] == (lru[set].size() - 1)) {
        lru_way = way;
        break;
      }
    }
    return lru_way;
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {

    uint64_t current_lru = lru[set][way];
    for (uint64_t w = 0; w < lru[set].size(); w++) {
      if (lru[set][w] < current_lru) {
        lru[set][w]++;
      }
    }
    lru[set][way] = 0;

  }

  void reset() override { std::fill(lru.begin(), lru.end(), std::vector<uint64_t>(lru[0].size(), lru[0].size() - 1)); }
};

#endif // LRU_H