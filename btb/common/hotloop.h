#ifndef HOTLOOP_H
#define HOTLOOP_H

#include "btb/common/btb.h"
#include "replacement.h"
#include <algorithm>
#include <vector>

class HOTLOOP : public Repl {
private:
  std::vector<std::vector<uint64_t>> hotloop;

public:
  HOTLOOP(uint64_t sets, uint64_t ways) {
    hotloop.resize(sets);
    for (auto &set : hotloop) {
      set.resize(ways, 0);
    }
    std::cout << "HotLoop Replacement Policy Initialized: sets=" << sets << " ways=" << ways << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {
    auto &set_hotloop = hotloop[set];
    const size_t num_ways = set_hotloop.size();

    uint64_t min_count = set_hotloop[0];
    size_t victim_way = 0;

    for (size_t way = 1; way < num_ways; ++way) {
      if (set_hotloop[way] < min_count) {
        min_count = set_hotloop[way];
        victim_way = way;
      }
    }

    return victim_way;
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {
    auto &set_hotloop = hotloop[set];

    if (hit) {
      if (set_hotloop[way] < HOTLOOP_THRESHOLD) {
        ++set_hotloop[way];
      } else {
        // Aging: divide all counters by 2 using right shift
        for (auto &counter : set_hotloop) {
          counter >>= 1;
        }
      }
    } else {
      // New entry: initialize to half threshold
      set_hotloop[way] = HOTLOOP_THRESHOLD >> 1;
    }

  }

  void reset() override {
    for (auto &set_hotloop : hotloop) {
      std::fill(set_hotloop.begin(), set_hotloop.end(), 0);
    }
  }
};
#endif // HOTLOOP_H