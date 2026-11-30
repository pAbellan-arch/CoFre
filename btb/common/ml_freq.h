#ifndef ML_FREQ_H
#define ML_FREQ_H

#include "btb/common/btb.h"
#include "replacement.h"
#include "structures.h"
#include <algorithm>
#include <cassert>
#include <map>
#include <vector>

class ML_FREQ : public Repl {

private:
  std::vector<std::map<uint64_t, uint64_t>> hotloop_l1;
  std::vector<std::map<uint64_t, uint64_t>> hotloop_l2;
  // vector de conf de l1 por set, tiene tantos elementos el vector como conjuntos de l2 apunten a ese conjunto de l1
  // ejemplo si l1 512 sets y l2 1024 sets, cada conjunto de l1 sera apuntado por 2 conjuntos de l2, por lo que el
  // vector de conf de l1 tendra 2 elementos por cada conjunto de l1
  std::vector<std::vector<uint64_t>> v_conf;
  std::vector<uint64_t> bloom_filter_l1;
  std::vector<uint64_t> bloom_filter_l2;

  uint64_t l1_ways;
  uint64_t l2_ways;

  uint64_t promote_l2_set;
  uint64_t promote_l2_way;
  uint64_t l1_swap_value;
  uint64_t l2_swap_value;
  bool try_promote = false;
  bool swap_l1 = false;
  bool swap_l2 = false;
  bool bloom_hit = false;

  // ---- Bloom filter helpers ----

  /// Compute the bloom hash for a given IP and BTB level
  uint64_t bloom_hash(uint64_t ip, uint8_t btb_lvl) {
    const uint64_t num_sets = (btb_lvl == 1) ? L1BTB_SETS : L2BTB_SETS;
    const uint64_t log2_sets = std::__lg(num_sets) + 2; // +2 align to 4 bytes
    constexpr uint64_t MASK_BLOOM = (1ULL << BLOOM_SIZE) - 1;
    static_assert((MASK_BLOOM & (MASK_BLOOM + 1)) == 0, "BLOOM_SIZE must be a power of 2");
    static_assert(BLOOM_SIZE < 64, "BLOOM_SIZE must be less than 64");

    uint64_t hash = 0;
    if (MASK_BLOOM > 0) {
      uint64_t ip_hash = ip >> log2_sets;
      while (ip_hash) {
        hash ^= ip_hash & MASK_BLOOM;
        ip_hash >>= BLOOM_SIZE;
      }
    }
    return hash;
  }

  /// Get reference to the bloom filter vector for a given level
  std::vector<uint64_t> &bloom_ref(uint8_t btb_lvl) { return (btb_lvl == 1) ? bloom_filter_l1 : bloom_filter_l2; }

  /// Check bloom filter for a set/ip at the given BTB level.
  /// If bloom hit  -> clears the bit, sets bloom_hit=true,  returns victim way (min hotloop).
  /// If bloom miss -> inserts the hash,  sets bloom_hit=false, returns num_ways+1 (bypass).
  uint64_t check_bloom(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::map<uint64_t, uint64_t> &set_hotloop,
                       uint64_t num_ways) {
    uint64_t hash = bloom_hash(ip, btb_lvl);
    auto &bloom = bloom_ref(btb_lvl);

    if (hash == 0 || (bloom[set] & hash)) {
      // bloom hit
      bloom[set] &= ~hash; // clear bit on hit to give a second chance

      // find victim: way with lowest hotloop counter
      uint64_t min_count = UINT64_MAX;
      uint64_t victim_way = 0;
      for (uint64_t way = 0; way < num_ways; ++way) {
        uint64_t count = set_hotloop[way];
        if (count < min_count) {
          min_count = count;
          victim_way = way;
        }
      }
      bloom_hit = true;
      return victim_way;
    } else {
      // bloom miss: bypass and add entry to bloom
      bloom[set] |= hash;
      bloom_hit = false;
      return num_ways + 1; // bypass
    }
  }

  /// Clear the bloom filter for a given set if min hotloop counter > CLEAR_THRESHOLD
  void maybe_clear_bloom(uint64_t set, uint8_t btb_lvl, std::map<uint64_t, uint64_t> &set_hotloop, uint64_t num_ways) {
    uint64_t min_hot = UINT64_MAX;
    for (uint64_t w = 0; w < num_ways; ++w) {
      if (set_hotloop[w] < min_hot) {
        min_hot = set_hotloop[w];
      }
    }
    if (min_hot > CLEAR_THRESHOLD) {
      bloom_ref(btb_lvl)[set] = 0;
    }
  }

  /// Handle bloom_hit insertion value in update miss path
  void bloom_hit_update(uint64_t way, std::map<uint64_t, uint64_t> &set_hotloop, uint64_t num_ways) {
    // miss and got hit in bloom filter: insert with min+1 of hotloop counters in that set
    uint64_t min_hot = UINT64_MAX;
    for (size_t w = 0; w < num_ways; ++w) {
      if (w != way && set_hotloop[w] < min_hot) {
        min_hot = set_hotloop[w];
      }
    }
    if (min_hot < HOTLOOP_THRESHOLD)
      set_hotloop[way] = min_hot + 1;
    else
      set_hotloop[way] = min_hot;
  }

public:
  ML_FREQ(uint64_t sets, uint64_t ways) {
    // Para ML_FREQ, el número de ways es fijo para L1 y L2
    l1_ways = L1BTB_WAYS;
    l2_ways = L2BTB_WAYS;

    // Inicializar vectores de maps con todas las entradas en 0
    hotloop_l1.resize(L1BTB_SETS);
    hotloop_l2.resize(L2BTB_SETS);
    for (uint64_t set = 0; set < L1BTB_SETS; ++set) {
      for (uint64_t way = 0; way < l1_ways; ++way)
        hotloop_l1[set][way] = 0;
    }
    for (uint64_t set = 0; set < L2BTB_SETS; ++set) {
      for (uint64_t way = 0; way < l2_ways; ++way)
        hotloop_l2[set][way] = 0;
    }

    // si L2BTB_SETS / L1BTB_SETS no es exacto hay que redondear hacia arriba
    v_conf.resize(L1BTB_SETS, std::vector<uint64_t>((L2BTB_SETS + L1BTB_SETS - 1) / L1BTB_SETS, 0));
    bloom_filter_l1.resize(L1BTB_SETS, 0);
    bloom_filter_l2.resize(L2BTB_SETS, 0);
    std::cout << "ML_FREQ Replacement Policy " << std::endl;
    std::cout << "HOTLOOP_THRESHOLD: " << unsigned(HOTLOOP_THRESHOLD) << std::endl;
    std::cout << "CONF_THRESHOLD: " << unsigned(CONF_THRESHOLD) << std::endl;
    std::cout << "CLEAR THRESHOLD: " << unsigned(CLEAR_THRESHOLD) << std::endl;
#ifdef INSERT_L2
    std::cout << "INSERT_L2: enabled (bloom filter on L2)" << std::endl;
#else
    std::cout << "INSERT_L2: disabled (bloom filter on L1)" << std::endl;
#endif
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {
    if (btb_lvl == 1) {
      auto &set_hotloop = hotloop_l1.at(set);
      const uint64_t num_ways = l1_ways;

#ifndef INSERT_L2
      // Bloom filter on L1: check bloom before inserting
      return check_bloom(set, ip, btb_lvl, set_hotloop, num_ways);
#else
      // INSERT_L2 defined: L1 inserts normally (no bloom check)
      uint64_t min_count = UINT64_MAX;
      uint64_t victim_way = 0;
      for (uint64_t way = 0; way < num_ways; way++) {
        uint64_t count = set_hotloop.at(way);
        if (count < min_count) {
          min_count = count;
          victim_way = way;
        }
      }
      return victim_way;
#endif

    } else if (btb_lvl == 2) {
      auto &set_hotloop = hotloop_l2[set];
      const uint64_t num_ways = set_hotloop.size();

#ifdef INSERT_L2
      // INSERT_L2 defined: bloom filter on L2
      return check_bloom(set, ip, btb_lvl, set_hotloop, num_ways);
#else
      // INSERT_L2 NOT defined: L2 inserts normally (no bloom check)
      uint64_t min_count = UINT64_MAX;
      uint64_t victim_way = 0;
      for (uint64_t way = 0; way < num_ways; ++way) {
        uint64_t count = set_hotloop[way];
        if (count < min_count) {
          min_count = count;
          victim_way = way;
        }
      }
      return victim_way;
#endif

    } else {
      assert(0 && "Invalid BTB level");
    }
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {
    if (btb_lvl == 1) {
      // update repl, if saturated, halve it and increase v_conf
      auto &set_hotloop = hotloop_l1[set];
      const size_t num_ways = set_hotloop.size();

      if (hit) {

        if (set_hotloop[way] < HOTLOOP_THRESHOLD) {
          hotloop_l1[set][way]++;
        } else {
          // if it saturates, increase v_conf
          for (auto &set_v_conf : v_conf[set]) {
            if (set_v_conf < CONF_THRESHOLD)
              set_v_conf++;
          }
          // halve all hotloop counters
          for (uint64_t w = 0; w < num_ways; ++w) {
            if (set_hotloop[w] > 0)
              set_hotloop[w] >>= 1;
          }
        }

#ifndef INSERT_L2
        // Bloom filter on L1: check if l1 set surpasses threshold to clear bloom filter
        maybe_clear_bloom(set, btb_lvl, set_hotloop, num_ways);
#endif

      } else { // miss
        // only when entry was promoted to l1
        // use l2 hitten entry value
        if (swap_l1) {

          assert(promote_l2_set < L2BTB_SETS && "promote_l2_set out of range in L1 miss update");
          l1_swap_value = set_hotloop[way];
          set_hotloop[way] = l2_swap_value;
          hotloop_l2[promote_l2_set][promote_l2_way] = 0;
          // Now invalidate promote_l2_set/promote_l2_way after they have been used
          promote_l2_set = L2BTB_SETS;
          promote_l2_way = L2BTB_WAYS;

          swap_l1 = false;
        }
#ifndef INSERT_L2
        else if (bloom_hit) {
          bloom_hit_update(way, set_hotloop, num_ways);
          bloom_hit = false;
        } else {
          // warmup / bypass
        }
#endif
      }

    } else if (btb_lvl == 2) {
      auto &set_hotloop = hotloop_l2[set];
      const size_t num_ways = set_hotloop.size();

      // its L1 miss, so take v_conf into account to age the counter
      // update then the repl and check if it saturates and if its bigger thane the
      // lowest in L1, if so promote to L1

      uint64_t conf_l1 = v_conf[set % L1BTB_SETS][set / L1BTB_SETS];
      v_conf[set % L1BTB_SETS][set / L1BTB_SETS] = 0;

      // shift right conf_l1 times to age the counter
      for (uint64_t i = 0; i < conf_l1; i++) {
        for (size_t w = 0; w < num_ways; ++w) {
          if (set_hotloop[w] > 0)
            set_hotloop[w] >>= 1;
        }
      }
      if (hit) {

        if (set_hotloop[way] < HOTLOOP_THRESHOLD) {
          set_hotloop[way]++;
        }

        promote_l2_set = set;
        promote_l2_way = way;
        try_promote = true;

#ifdef INSERT_L2
        // Bloom filter on L2: check if l2 set surpasses threshold to clear bloom filter
        maybe_clear_bloom(set, btb_lvl, set_hotloop, num_ways);
#endif

      } else {
        if (swap_l2) {
          // take l1 value
          set_hotloop[way] = l1_swap_value;
          swap_l2 = false;
        }
#ifdef INSERT_L2
        else if (bloom_hit) {
          bloom_hit_update(way, set_hotloop, num_ways);
          bloom_hit = false;
        } else {
          //  insert without checking bloom (casue btb had an invalid entry)
        }
#endif
      }

    } else {
      assert(0 && "Invalid BTB level");
    }
  }
  void reset() override {
    for (auto &set_hotloop : hotloop_l1) {
      set_hotloop.clear();
    }
    for (auto &set_hotloop : hotloop_l2) {
      set_hotloop.clear();
    }
    for (auto &set_v_conf : v_conf) {
      std::fill(set_v_conf.begin(), set_v_conf.end(), 0);
    }
    for (auto &set_bloom : bloom_filter_l1) {
      set_bloom = 0;
    }
    for (auto &set_bloom : bloom_filter_l2) {
      set_bloom = 0;
    }
  }

  bool promote_to_l1() override {

    if (try_promote) {
      try_promote = false;
      l2_swap_value = hotloop_l2[promote_l2_set][promote_l2_way];
      swap_l1 = true;
      swap_l2 = true;
      return true;
    }
    promote_l2_set = L2BTB_SETS;
    promote_l2_way = L2BTB_WAYS;
    swap_l1 = false;
    swap_l2 = false;
    return false;
  }
};

#endif // ML_FREQ_H
