#ifndef STRUCTURES_H
#define STRUCTURES_H
#include "../btb/common/branch_info.h"
#include "defines.h"
#include <cstdint>
struct IBTB_ENTRY {
  uint64_t ip_tag = 0;
  uint64_t target = 0;
  uint8_t branch_info = BRANCH_INFO_ALWAYS_TAKEN;
  uint8_t branch_type = 0;
  uint8_t temperature = 0;
};
struct branch_tracking_entry {
  uint64_t ip;
  uint64_t target;
  uint8_t taken;
  uint8_t type;
};
// BTB prediction outcomes of one BTB level
struct branches {
  uint64_t taken_hits{0};
  uint64_t not_taken_hits{0};
  uint64_t taken_miss{0};
  uint64_t not_taken_miss{0};
  uint64_t hit_but_miss_target{0}; // but hit on btb miss worg target
};

struct trace_branch_info {
  uint64_t ip = 0;
  uint64_t branch_target = 0;
  uint8_t taken = 0;
};

#endif
