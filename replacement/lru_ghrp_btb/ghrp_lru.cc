#include <algorithm>
#include <map>
#include <vector>

#include "cache.h"

namespace {
std::map<CACHE *, std::vector<uint64_t>> last_used_cycles;
int pred_table_index = 12; // 2^12 = 4K
int num_tables = 3;
} // namespace
void CACHE::initialize_replacement() {
  last_used_cycles[this] = std::vector<uint64_t>(NUM_SET * NUM_WAY);

  pcpu->cl1i_ghrp_pred = new ghrp_predTable_2bit(pred_table_index, num_tables);
  repl_ghrp[this] = std::vector<ENTRY_GHRP>(NUM_SET * NUM_WAY);
}

uint32_t CACHE::find_victim(uint32_t cpu, uint64_t instr_id, uint32_t set, const BLOCK *current_set, uint64_t ip,
                            uint64_t full_addr, uint32_t type) {
  auto begin = std::next(std::begin(::last_used_cycles[this]), set * NUM_WAY);
  auto end = std::next(begin, NUM_WAY);

  // Find the way whose last use cycle is most distant
  auto victim = std::min_element(begin, end);
  assert(begin <= victim);
  assert(victim < end);
  return static_cast<uint32_t>(std::distance(begin, victim)); // cast protected by prior asserts
}

void CACHE::update_replacement_state(uint32_t cpu, uint32_t set, uint32_t way, uint64_t full_addr, uint64_t ip,
                                     uint64_t victim_addr, uint32_t type, uint8_t hit) {
  assert(set <= NUM_SET);
  // Mark the way as being used on the current cycle
  if (!hit || type != WRITEBACK) // Skip this for writeback hits
    ::last_used_cycles[this].at(set * NUM_WAY + way) = current_cycle;

  // GHRP
  if (!pcpu->wrong_path) { // update GHRP only if we are on the right path
    uint64_t sign = pcpu->cl1i_ghrp_pred->make_signature(ip);
    pcpu->cl1i_ghrp_pred->repeatCheck(ip);
    uint64_t ip_block = ip >> 6;
    bool dead = true;
    if (hit)
      dead = false;
    pcpu->cl1i_ghrp_pred->block_is_dead(repl_ghrp[this][(set * NUM_WAY) + way].signature, dead);
    repl_ghrp[this][(set * NUM_WAY) + way].dead = pcpu->cl1i_ghrp_pred->majorityVote(sign, 1);
    repl_ghrp[this][(set * NUM_WAY) + way].signature = sign;
    repl_ghrp[this][(set * NUM_WAY) + way].ip_block = ip_block;
    pcpu->cl1i_ghrp_pred->update_path_history(ip);
  }
}

void CACHE::replacement_final_stats() {}
