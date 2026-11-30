#ifndef SRRIP_H
#define SRRIP_H

#include "btb.h"
#include "inc/structures.h"
#include "replacement.h"
#include <algorithm>
#include <tuple>
#include <vector>

class SRRIP : public Repl {

private:
  static constexpr uint64_t maxRRPV = 3;
  std::vector<std::vector<uint64_t>> srrip;

public:
  SRRIP(uint64_t sets, uint64_t ways) {
    srrip.resize(sets);
    for (auto &set : srrip) {
      set.resize(ways, maxRRPV);
    }
    std::cout << "SRRIP Replacement Policy Initialized: sets=" << sets << " ways=" << ways << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {
    auto &set_rrpv = srrip[set];
    const size_t num_ways = set_rrpv.size();

    while (true) {
      for (size_t way = 0; way < num_ways; ++way) {
        if (set_rrpv[way] == maxRRPV) {
          return way;
        }
      }
      // Increment all RRPVs that haven't reached maxRRPV
      for (auto &way_rrpv : set_rrpv) {
        way_rrpv += (way_rrpv < maxRRPV);
      }
    }
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {
    auto &set_rrpv = srrip[set];

    // RRPV 0 on hit, RRPV (maxRRPV-1) on miss
    set_rrpv[way] = hit ? 0 : (maxRRPV - 1);

  }

  void reset() override {
    for (auto &set_rrpv : srrip) {
      std::fill(set_rrpv.begin(), set_rrpv.end(), maxRRPV);
    }
  }
};

#endif // SRRIP_H