#ifndef IBTB_H
#define IBTB_H

#include "btb/common/btb.h"
#include "btb/common/thermometer.h"
#include "instruction.h"
#include <cassert>
#include <iostream>

class IBTB : public BTB<IBTB_ENTRY> {
private:
  uint64_t set_index(uint64_t ip) {
    if (btb.size() == 0) {
      std::cerr << "[IBTB ERROR] set_index called but btb.size()=0! BTB not initialized? ip=0x" << std::hex << ip
                << std::dec << " lvl=" << unsigned(lvl) << std::endl;
      std::abort();
    }
    return ((ip >> 2) & (btb.size() - 1));
  }
  IBTB_ENTRY *find_entry(uint64_t ip) {
    uint64_t set = set_index(ip);

    for (auto &entry : btb[set]) {
      if (entry.ip_tag == ip) {
        return &entry;
      }
    }

    return nullptr;
  }
  void update_entry_branch_type(IBTB_ENTRY *entry, uint8_t branch_type) {
    entry->branch_type = branch_type;
    if ((branch_type == BRANCH_INDIRECT) || (branch_type == BRANCH_INDIRECT_CALL)) {
      entry->branch_info = BRANCH_INFO_INDIRECT;
    } else if (branch_type == BRANCH_RETURN) {
      entry->branch_info = BRANCH_INFO_RETURN;
    } else if (branch_type == BRANCH_CONDITIONAL) {
      entry->branch_info = BRANCH_INFO_CONDITIONAL;
    } else {
      entry->branch_info = BRANCH_INFO_ALWAYS_TAKEN;
    }
  }
  IBTB_ENTRY *get_entry(uint64_t set, uint64_t ip, std::list<trace_branch_info> &belady_trace, uint8_t temperature) {

    for (size_t w = 0; w < btb[set].size(); w++) {
      if (btb[set][w].ip_tag == 0) {
        return &btb[set][w];
      }
    }

    // Verificar que repl no sea nulo antes de usarlo
    if (!repl) {
      std::cerr << "[BTB ERROR] repl is nullptr in get_entry! set=" << set << " ip=0x" << std::hex << ip << std::dec
                << " lvl=" << unsigned(lvl) << std::endl;
      std::abort();
    }

    uint64_t victim_way = repl->get_victim(set, ip, lvl, belady_trace, btb, temperature);

    if (victim_way >= btb[set].size()) {
      return nullptr; // bypass
    }
    return &btb[set][victim_way];
  }

public:
#ifdef USE_ML_FREQ
  void initialize(std::shared_ptr<Repl> _repl, uint8_t _lvl, uint64_t sets, uint64_t ways) override {
#else
  void initialize(std::unique_ptr<Repl> _repl, uint8_t _lvl, uint64_t sets, uint64_t ways) override {
#endif
    // Verificar que el puntero de reemplazo no sea nulo
    if (!_repl) {
      std::cerr << "[BTB ERROR] _repl passed to initialize() is nullptr! lvl=" << unsigned(_lvl) << " sets=" << sets
                << " ways=" << ways << std::endl;
      std::abort();
    }

#ifdef USE_ML_FREQ
    repl = _repl;
#else
    repl = std::move(_repl);
#endif
    lvl = _lvl;
    btb.resize(sets, std::vector<IBTB_ENTRY>(ways));
  }

  std::pair<uint64_t, uint8_t> predict(uint64_t ip) override {
    IBTB_ENTRY *entry = find_entry(ip);
    if (entry != nullptr) {
      return std::make_pair(entry->target, entry->branch_info);
    }

    return std::make_pair(0, BRANCH_INFO_ALWAYS_TAKEN); // no prediction for this IP
  }
  IBTB_ENTRY invalidate_entry(uint64_t ip) override {
    IBTB_ENTRY *entry = find_entry(ip);
    if (entry != nullptr) {
      IBTB_ENTRY invalidated_entry = *entry;
      *entry = IBTB_ENTRY{};
      return invalidated_entry;
    }
    assert(0 && "Invalidate entry wrong behavior: entry not found");
  }
  void update(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type, uint8_t temperature) override {
    uint64_t set = set_index(ip);
    if (IBTB_ENTRY *entry = find_entry(ip)) {
      update_entry_branch_type(entry, branch_type);

      // Verificar que repl no sea nulo antes de usarlo
      if (!repl) {
        std::cerr << "[BTB ERROR] repl is nullptr in update! set=" << set << " ip=0x" << std::hex << ip << std::dec
                  << " lvl=" << unsigned(lvl) << std::endl;
        std::abort();
      }

      repl.get()->update(true, set, std::distance(btb[set].data(), entry), lvl, temperature);
      return;
    }
    assert(0 && "Update BTB wrong behavior: entry not found");
  }
  std::optional<IBTB_ENTRY> insert(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type,
                                   std::list<trace_branch_info> &belady_trace, uint8_t temperature) override {
    uint64_t set = set_index(ip);
    if (IBTB_ENTRY *existing = find_entry(ip)) {
      std::cout << "[DEBUG insert] Entry already exists! ip=0x" << std::hex << ip << " target=0x" << branch_target
                << std::dec << " taken=" << unsigned(taken) << " type=" << unsigned(branch_type) << " set=" << set
                << " lvl=" << unsigned(lvl) << std::endl;
      std::cout << "[DEBUG insert] Existing entry: ip_tag=0x" << std::hex << existing->ip_tag << " target=0x"
                << existing->target << std::dec << " branch_info=" << unsigned(existing->branch_info) << std::endl
                << std::flush;
      assert(0 && "ERROR insert: entry already exists");
    }
    if (!taken) {
      return std::nullopt;
    }
    assert(branch_target != 0 && "ERROR insert: branch_target cannot be 0 on taken branches");
    IBTB_ENTRY *entry = get_entry(set, ip, belady_trace, temperature);
    if (entry == nullptr) {
      return std::nullopt; // bypass
    }
    IBTB_ENTRY evicted_entry = *entry;
    entry->ip_tag = ip;
    entry->target = branch_target;
    entry->temperature = temperature;

    update_entry_branch_type(entry, branch_type);

    // Verificar que repl no sea nulo antes de usarlo
    if (!repl) {
      std::cerr << "[BTB ERROR] repl is nullptr in insert! set=" << set << " ip=0x" << std::hex << ip << std::dec
                << " lvl=" << unsigned(lvl) << std::endl;
      std::abort();
    }

    repl.get()->update(false, set, std::distance(btb[set].data(), entry), lvl, temperature);
    return evicted_entry;
  }
};

#endif // IBTB_H
