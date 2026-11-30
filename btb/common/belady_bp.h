#ifndef BELADYBP_H
#define BELADYBP_H

#include "btb/common/btb.h"
#include "replacement.h"
#include <cassert>

class BELADYBP : public Repl {
private:
  uint64_t victims;
  uint64_t sets;
  uint64_t ways;

public:
  BELADYBP(uint64_t _sets, uint64_t _ways) : sets(_sets), ways(_ways) { victims = ways + 1; }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {

    std::vector<uint64_t> victim_list(victims, 0);

    for (uint64_t i = 0; i < victims; i++) {
      if (i < ways) {
        victim_list[i] = btb[set][i].ip_tag;
        if (victim_list[i] == 0) {
          return i; // empty entry, return immediately
        }
      } else {
        victim_list[i] = ip; // victim_list[ways] is the new entry that we want to insert
      }
    }

    for (uint64_t i = 0; i < victims; i++) {
      assert(victim_list[i] != 0 && "Belady get_victim error: victim_list should not contain empty entries");
    }

    uint64_t count_victims = 0;
    // search in belady_trace for the farthest access to any of the entries in victim_list
    for (auto &it : belady_trace) {
      for (uint64_t i = 0; i < victims; i++) {
        if (victim_list[i] == it.ip) {
          count_victims++;
          victim_list[i] = 0;
        }
      }
      if (count_victims == ways) {
        break; // we found all (less one) victims in the trace, we can stop searching
      }
    }

    for (uint64_t i = 0; i < victims; i++) {
      if (victim_list[i] != 0) {
        return i;
      }
    }

    assert(0 && "Belady get_victim error: wrong behavior");
    return 42;
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {
    // no update needed for belady
  }

  void reset() override {
    // no state to reset for belady
  }
};
#endif // BELADYBP_H