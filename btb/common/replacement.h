#ifndef REPL_H
#define REPL_H

#include "structures.h"
#include <cstdint>
#include <list>
#include <vector>

class Repl {
public:
  virtual ~Repl() = default;
  virtual uint64_t get_victim(uint64_t set, uint64_t ip, uint8_t btb_lvl, std::list<trace_branch_info> &belady_trace,
                              std::vector<std::vector<BTB_ENTRY>> &btb, uint8_t temperature) = 0;
  virtual void update(bool hit, uint64_t set, uint64_t way, uint8_t btb_lvl, uint8_t temperature) = 0;
  virtual void reset() = 0;
  virtual bool promote_to_l1() { return true; } // Default: always promote
};

#endif // REPL_H
