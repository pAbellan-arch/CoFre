#ifndef NRU_H
#define NRU_H
#include "btb/common/btb.h"
#include "replacement.h"

class NRU : public Repl {
private:
  std::vector<std::vector<bool>> nru;

public:
  NRU(uint64_t sets, uint64_t ways) {
    nru.resize(sets, std::vector<bool>(ways, true));

    std::cout << "NRU Replacement Policy: sets=" << sets << " ways=" << ways << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) {
    for (uint64_t way = 0; way < nru[set].size(); way++) {
      if (nru[set][way]) { // nru=true means Not Recently Used, so it's a victim candidate
        return way;
      }
    }
    // If all are recently used (nru=false), reset all to not recently used (nru=true)
    reset();
    // After reset, return the first way
    return 0; // return first way after reset
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {

    // On hit, mark as recently used
    if (hit) {
      nru[set][way] = false;
    }

  }

  void reset() override {
    for (auto &set_nru : nru) {
      std::fill(set_nru.begin(), set_nru.end(), true);
    }
  }
};
#endif // NRU_H