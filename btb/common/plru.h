#ifndef PLRU_H
#define PLRU_H

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <list>
#include <vector>

#include "btb/common/btb.h"
#include "replacement.h"
#include "structures.h"

// Tree-based pseudo-LRU (PLRU) replacement policy for the BTB.
//
// Adapted from the classic ChampSim cache PLRU: each set keeps a binary tree
// of "point-away" bits (one bit per internal node). On an access, the path
// from the root down to the accessed way is flipped so that every node on the
// path points AWAY from that way; the victim is the way reached by following
// the bits from the root.
//
// The reference implementation assumes NUM_WAY is a power of two. Here the
// tree is built for arbitrary associativity by splitting each node's range in
// half ([lo, hi) -> [lo, mid) and [mid, hi), with mid = lo + (hi - lo) / 2),
// which reduces exactly to the reference recursion for power-of-two ways.
// Nodes use heap indexing (left child = 2n + 1, right child = 2n + 2). With
// ways <= 32 the whole per-set tree fits in a single uint64_t (max node index
// is 2 * next_pow2(ways) - 2 <= 62), matching the reference constraint.
class PLRU : public Repl {
private:
  uint64_t sets;
  uint64_t ways;
  std::vector<uint64_t> trees; // one bit-tree per set

  // Walks the tree following the "point-away" bits from the root down to a
  // leaf and returns the selected way.
  uint64_t walk_to_victim(uint64_t tree) const {
    uint64_t lo = 0;
    uint64_t hi = ways;
    uint64_t node = 0;
    while (hi - lo > 1) {
      const uint64_t mid = lo + (hi - lo) / 2;
      if (((tree >> node) & 1ULL) == 0) {
        // Bit 0: node points to the left half.
        hi = mid;
        node = 2 * node + 1;
      } else {
        // Bit 1: node points to the right half.
        lo = mid;
        node = 2 * node + 2;
      }
    }
    return lo;
  }

public:
  PLRU(uint64_t _sets, uint64_t _ways) : sets(_sets), ways(_ways) {
    assert(ways >= 1 && "PLRU requires at least one way");
    assert(ways <= 32 && "PLRU tree must fit in a uint64_t (ways <= 32)");
    trees.assign(sets, 0);
    reset();
    std::cout << "PLRU Replacement Policy Initialized: sets=" << sets << " ways=" << ways << std::endl;
  }

  uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                      std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) override {
    (void)ip;
    (void)belady_trace;
    (void)btb;
    (void)temperature;

    const uint64_t victim_way = walk_to_victim(trees[set]);

    return victim_way;
  }

  void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) override {
    (void)btb_lvl;
    (void)temperature;

    uint64_t tree = trees[set];
    uint64_t lo = 0;
    uint64_t hi = ways;
    uint64_t node = 0;

    // Update the path from the root to the accessed way, flipping the bits so
    // they point AWAY from the accessed way.
    while (hi - lo > 1) {
      const uint64_t mid = lo + (hi - lo) / 2;
      if (way < mid) {
        // Accessed way is in the left half: make the node point right (1).
        tree |= (1ULL << node);
        hi = mid;
        node = 2 * node + 1;
      } else {
        // Accessed way is in the right half: make the node point left (0).
        tree &= ~(1ULL << node);
        lo = mid;
        node = 2 * node + 2;
      }
    }

    trees[set] = tree;

  }

  void reset() override { std::fill(trees.begin(), trees.end(), 0); }
};

#endif // PLRU_H
