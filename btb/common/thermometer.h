#ifndef THERMOMETER_H
#define THERMOMETER_H

#include "btb/common/btb.h"
#include "btb/common/replacement.h"
#include <cassert>
#include <iostream>
#include <vector>

class THERMOMETER : public Repl {
private:
  std::vector<std::vector<uint64_t>> thermometer;
  std::vector<std::vector<uint64_t>> lru; // LRU counters for tie-breaking
  uint64_t sets;
  uint64_t ways;

public:
  THERMOMETER(uint64_t _sets, uint64_t _ways) : sets(_sets), ways(_ways) {
    thermometer.resize(sets);
    lru.resize(sets);
    for (auto &set : thermometer) {
      set.resize(ways, 0);
    }
    for (auto &set : lru) {
      set.resize(ways, 0);
    }
    reset(); // initialize LRU counters
    std::cout << "Thermometer Replacement Policy Initialized: sets=" << sets << " ways=" << ways << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {

    // a list with all the temperatures
    std::vector<uint8_t> temp_list(ways + 1); // including the incoming
    for (uint64_t way = 0; way < ways; way++) {
      temp_list[way] = thermometer[set][way];
    }
    temp_list[ways] = temperature; // incoming entry's temperature

    // find the minimum temperature
    uint8_t min_temp = *std::min_element(temp_list.begin(), temp_list.end());
    // find all ways with the minimum temperature
    std::vector<uint64_t> candidate_ways;
    for (uint64_t way = 0; way < ways; way++) {
      if (thermometer[set][way] == min_temp) {
        candidate_ways.push_back(way);
      }
    }
    if (temp_list[ways] == min_temp) {
      candidate_ways.push_back(ways); // incoming entry is also a candidate
    }

    if (candidate_ways.size() == 1) {
      return candidate_ways[0]; // only one candidate, return it
    }

    // si el salto que entra no es el unico lo sacamos de la "ecuación" para no tenerlo en cuenta para el evict con lru
    if (candidate_ways.size() > 1) {
      candidate_ways.erase(std::remove(candidate_ways.begin(), candidate_ways.end(), ways), candidate_ways.end());
    }

    if (candidate_ways.size() == 1) {
      return candidate_ways[0];
    }

    uint64_t lru_way = candidate_ways[0];

    for (size_t i = 1; i < candidate_ways.size(); ++i) {
      if (lru[set][candidate_ways[i]] > lru[set][lru_way]) {
        lru_way = candidate_ways[i];
      }
    }

    return lru_way;
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {

    if (thermometer[set].size() < way) {
      std::cerr << "[THERMOMETER ERROR] Update called with way " << way << " which is out of bounds for set " << set
                << std::endl;
      assert(0 && "THERMOMETER update called with invalid way");
    }

    thermometer[set][way] = temperature;
    // update lru counters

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

#endif // THERMOMETER_H