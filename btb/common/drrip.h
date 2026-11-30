#ifndef DRRIP_H
#define DRRIP_H

#include "btb/common/btb.h"
#include "replacement.h"
#include "structures.h"
#include "util.h"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <map>
#include <tuple>
#include <vector>

class DRRIP : public Repl {
private:
  static constexpr uint64_t maxRRPV = 3;
  static constexpr uint64_t NUM_POLICY = 2;
  static constexpr uint64_t SDM_SIZE = 32;
  static constexpr uint64_t TOTAL_SDM_SETS = NUM_POLICY * SDM_SIZE;
  static constexpr uint64_t BIP_MAX = 32;
  static constexpr uint64_t PSEL_WIDTH = 10;

  std::map<uint64_t, uint64_t> bip_counter;
  std::map<uint64_t, std::vector<uint64_t>> rand_sets;
  std::map<std::pair<uint64_t, uint64_t>, SaturatingCounter<PSEL_WIDTH>> PSEL;
  std::map<uint64_t, std::vector<uint64_t>> rrpv;

  uint64_t sets;
  uint64_t ways;

public:
  DRRIP(uint64_t _sets, uint64_t _ways) : sets(_sets), ways(_ways) {
    // randomly selected sampler sets
    uint64_t rand_seed = 1103515245 + 12345;
    for (uint64_t i = 0; i < TOTAL_SDM_SETS; i++) {
      uint64_t val = (rand_seed / 65536) % sets;
      auto loc = std::lower_bound(std::begin(rand_sets[0]), std::end(rand_sets[0]), val);

      while (loc != std::end(rand_sets[0]) && *loc == val) {
        rand_seed = rand_seed * 1103515245 + 12345;
        val = (rand_seed / 65536) % sets;
        loc = std::lower_bound(std::begin(rand_sets[0]), std::end(rand_sets[0]), val);
      }

      rand_sets[0].insert(loc, val);
    }
    rrpv.insert({0, std::vector<uint64_t>(sets * ways)});
    std::cout << "[DRRIP INIT] sets=" << sets << " ways=" << ways << " rrpv[0].size()=" << rrpv[0].size() << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) {
    // Verificación de límites
    if (set >= sets) {
      std::cerr << "[DRRIP ERROR] get_victim: set=" << set << " >= sets=" << sets << " ip=0x" << std::hex << ip
                << std::dec << std::endl;
      std::abort();
    }

    // Verificar que rrpv[0] existe y tiene el tamaño correcto
    if (rrpv.find(0) == rrpv.end() || rrpv[0].size() != sets * ways) {
      std::cerr << "[DRRIP ERROR] rrpv[0] invalid! exists=" << (rrpv.find(0) != rrpv.end())
                << " size=" << (rrpv.find(0) != rrpv.end() ? rrpv[0].size() : 0) << " expected=" << (sets * ways)
                << " sets=" << sets << " ways=" << ways << std::endl;
      std::abort();
    }

    // look for the maxRRPV line
    auto begin = std::next(std::begin(rrpv[0]), set * ways);
    auto end = std::next(begin, ways);

    auto victim = std::max_element(begin, end);
    if (auto rrpv_update = maxRRPV - *victim; rrpv_update != 0)
      for (auto it = begin; it != end; ++it)
        *it += rrpv_update;

    assert(begin <= victim);
    assert(victim < end);
    return static_cast<uint64_t>(std::distance(begin, victim)); // cast protected by assertions
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) {
    // Verificación de límites
    if (set >= sets) {
      std::cerr << "[DRRIP ERROR] update: set=" << set << " >= sets=" << sets << std::endl;
      std::abort();
    }
    if (way >= ways) {
      std::cerr << "[DRRIP ERROR] update: way=" << way << " >= ways=" << ways << std::endl;
      std::abort();
    }

    // cache hit
    if (hit) {
      rrpv[0][set * ways + way] = 0;
      return;
    }

    // cache miss
    auto begin = std::next(std::begin(rand_sets[0]), 0 * NUM_POLICY * SDM_SIZE);
    auto end = std::next(begin, NUM_POLICY * SDM_SIZE);
    auto leader = std::find(begin, end, set);

    if (leader == end) { // follower sets
      auto &selector = PSEL[std::make_pair(0, 0)];
      if (!selector.msb()) { // MSB=0 -> follow BIP, MSB=1 -> follow SRRIP
        rrpv[0][set * ways + way] = maxRRPV;
        bip_counter[0]++;
        if (bip_counter[0] == BIP_MAX) {
          bip_counter[0] = 0;
          rrpv[0][set * ways + way] = maxRRPV - 1;
        }
      } else { // follow SRRIP
        rrpv[0][set * ways + way] = maxRRPV - 1;
      }
    } else if (leader == begin) { // leader 0: BIP
      // BIP works better, decrement counter towards BIP (MSB=0)
      PSEL[std::make_pair(0, 0)]--;
      rrpv[0][set * ways + way] = maxRRPV;
      bip_counter[0]++;

      if (bip_counter[0] == BIP_MAX) {
        bip_counter[0] = 0;
        rrpv[0][set * ways + way] = maxRRPV - 1;
      }
    } else if (leader == std::next(begin)) { // leader 1: SRRIP
      // SRRIP works better, increment counter towards SRRIP (MSB=1)
      PSEL[std::make_pair(0, 0)]++;
      rrpv[0][set * ways + way] = maxRRPV - 1;
    }
  }
  void reset() { assert(0 && "DRRIP do not support reset()"); }
};

#endif // DRRIP_H