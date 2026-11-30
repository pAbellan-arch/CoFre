#ifndef BTB_H
#define BTB_H

#include "defines.h"
#include "replacement.h"
#include "structures.h"
#include <memory>
#include <optional>

template <typename ENTRY_T> class BTB {
public:
  std::vector<std::vector<ENTRY_T>> btb;

protected:
  uint8_t lvl;

public:
#ifdef USE_ML_FREQ
  std::shared_ptr<Repl> repl;
#else
  std::unique_ptr<Repl> repl;
#endif

  virtual ~BTB() = default;
  virtual ENTRY_T *find_entry(uint64_t ip) = 0;
#ifdef USE_ML_FREQ
  virtual void initialize(std::shared_ptr<Repl> _repl, uint8_t _lvl, uint64_t sets, uint64_t ways) = 0;
#else
  virtual void initialize(std::unique_ptr<Repl> _repl, uint8_t _lvl, uint64_t sets, uint64_t ways) = 0;
#endif
  virtual std::pair<uint64_t, uint8_t> predict(uint64_t ip) = 0;
  virtual void update(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type, uint8_t temperature) = 0;
  virtual std::optional<ENTRY_T> insert(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type,
                                        std::list<trace_branch_info> &belady_trace, uint8_t temperature) = 0;
  virtual ENTRY_T invalidate_entry(uint64_t ip) = 0;

  BTB *get_class() { return this; }
};

#endif // BTB_H
