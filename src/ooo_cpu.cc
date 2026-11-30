#include "ooo_cpu.h"

#include <algorithm>
#include <map>
#include <vector>

#include "cache.h"
#include "champsim.h"
#include "defines.h"
#include "instruction.h"

constexpr uint64_t DEADLOCK_CYCLE = 1000000;
// constexpr uint64_t MAX_INSTRUCTIONS_PER_BLOCK = 6; // 16 // Assuming as in AMD or Exynos (4 byte instructions in a 64
// byte block -- BTB tracks up to 16 instructions if no branches found)
constexpr uint64_t MAX_NON_TAKEN_BRANCHES_PER_CYCLE =
    2; // Assuming as in AMD or Exynos max two targets per BTB entry and BTB starting on target addresses (or blocks
       // with more than 16 instructions)

constexpr uint64_t DIB_PORTS = 2;

extern bool warmup_complete[NUM_CPUS];

std::map<uint64_t, uint64_t> target;

void O3_CPU::operate() {
  instrs_to_read_this_cycle =
      std::min((std::size_t)MAX_INSTRUCTIONS_PER_BLOCK, IFETCH_BUFFER.size() - IFETCH_BUFFER.occupancy());
  num_branch_this_cycle = 0;

  retire_rob();                    // retire
  insert_latency_btb();            // ml_freq latency delay inserting l2
  complete_inflight_instruction(); // finalize execution
  execute_instruction();           // execute instructions
  schedule_instruction();          // schedule instructions
  handle_memory_return();          // finalize memory transactions
  operate_lsq();                   // execute memory transactions

  dispatch_instruction(); // dispatch
  decode_instruction();   // decode
  promote_to_decode();

  check_l2_prediction_squash(); // Comment it to disable L2 prediction
  check_squash();

  fetch_instruction(); // fetch
  check_dib();

  DECODE_BUFFER.operate();
}

void O3_CPU::initialize_core() {
  // BRANCH PREDICTOR & BTB
  impl_branch_predictor_initialize();
  impl_btb_initialize();
}

void O3_CPU::btb_branches_stats(ooo_model_instr &arch_instr, uint64_t predicted_branch_target, uint64_t lvl) {
  if (!arch_instr.is_branch)
    return;
  assert(arch_instr.ip != 0);

  auto &branch_entry = sim_stats.branches_stats[lvl];

  if (lvl == 0) {
    if (arch_instr.btb_hit_l1) {
      if (arch_instr.branch_taken) {
        branch_entry.taken_hits++;
      } else {
        branch_entry.not_taken_hits++;
      }
    } else {
      if (arch_instr.branch_taken) {
        branch_entry.taken_miss++;
      } else {
        branch_entry.not_taken_miss++;
      }
    }
  } else if (lvl == 1) {
    if (arch_instr.btb_hit_l2) {
      if (arch_instr.branch_taken) {
        branch_entry.taken_hits++;
      } else {
        branch_entry.not_taken_hits++;
      }
    } else {
      if (arch_instr.branch_taken) {
        branch_entry.taken_miss++;
      } else {
        branch_entry.not_taken_miss++;
      }
    }
  }
  if (arch_instr.branch_taken && predicted_branch_target != 0 && arch_instr.branch_target != predicted_branch_target) {
    branch_entry.hit_but_miss_target++;
  }
}

void O3_CPU::init_instruction(ooo_model_instr arch_instr) {
  wrong_path = false;
  instrs_to_read_this_cycle--;

  arch_instr.instr_id = instr_unique_id;
  arch_instr.instr_trace_id = instr_trace_unique_id;

  bool writes_sp = std::count(std::begin(arch_instr.destination_registers), std::end(arch_instr.destination_registers),
                              REG_STACK_POINTER);
  bool writes_ip = std::count(std::begin(arch_instr.destination_registers), std::end(arch_instr.destination_registers),
                              REG_INSTRUCTION_POINTER);
  bool reads_sp =
      std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_STACK_POINTER);
  bool reads_flags =
      std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_FLAGS);
  bool reads_ip = std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers),
                             REG_INSTRUCTION_POINTER);
  bool reads_other =
      std::count_if(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers),
                    [](uint8_t r) { return r != REG_STACK_POINTER && r != REG_FLAGS && r != REG_INSTRUCTION_POINTER; });

  arch_instr.num_mem_ops = std::size(arch_instr.destination_memory) + std::size(arch_instr.source_memory);

  // determine what kind of branch this is, if any
  if (!reads_sp && !reads_flags && writes_ip && !reads_other) {
    // direct jump
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = 1;
    arch_instr.branch_type = BRANCH_DIRECT_JUMP;
  } else if (!reads_sp && !reads_ip && !reads_flags && writes_ip && reads_other) {
    // indirect branch
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = 1;
    arch_instr.branch_type = BRANCH_INDIRECT;
  } else if (!reads_sp && reads_ip && !writes_sp && writes_ip && (reads_flags || reads_other)) {
    // conditional branch
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = arch_instr.branch_taken; // don't change this
    arch_instr.branch_type = BRANCH_CONDITIONAL;
  } else if (reads_sp && reads_ip && writes_sp && writes_ip && !reads_flags && !reads_other) {
    // direct call
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = 1;
    arch_instr.branch_type = BRANCH_DIRECT_CALL;
  } else if (reads_sp && reads_ip && writes_sp && writes_ip && !reads_flags && reads_other) {
    // indirect call
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = 1;
    arch_instr.branch_type = BRANCH_INDIRECT_CALL;
  } else if (reads_sp && !reads_ip && writes_sp && writes_ip) {
    // return
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = 1;
    arch_instr.branch_type = BRANCH_RETURN;
  } else if (writes_ip) {
    // some other branch type that doesn't fit the above categories
    arch_instr.is_branch = 1;
    arch_instr.branch_taken = arch_instr.branch_taken; // don't change this
    arch_instr.branch_type = BRANCH_OTHER;
  } else {
    assert(!arch_instr.is_branch);
    assert(arch_instr.branch_type == NOT_BRANCH);
    arch_instr.branch_taken = 0;
  }
  if (arch_instr.branch_taken != 1) {
    // clear the branch target for non-taken instructions
    arch_instr.branch_target = 0;
  }

  total_branch_types[arch_instr.branch_type]++;

  // Stack Pointer Folding
  // The exact, true value of the stack pointer for any given instruction can
  // usually be determined immediately after the instruction is decoded without
  // waiting for the stack pointer's dependency chain to be resolved.
  // We're doing it here because we already have writes_sp and reads_other
  // handy, and in ChampSim it doesn't matter where before execution you do it.
  if (writes_sp) {
    // Avoid creating register dependencies on the stack pointer for calls,
    // returns, pushes, and pops, but not for variable-sized changes in the
    // stack pointer position. reads_other indicates that the stack pointer is
    // being changed by a variable amount, which can't be determined before
    // execution.
    if ((arch_instr.is_branch != 0) ||
        !(std::empty(arch_instr.destination_memory) && std::empty(arch_instr.source_memory)) || (!reads_other)) {
      auto nonsp_end = std::remove(std::begin(arch_instr.destination_registers),
                                   std::end(arch_instr.destination_registers), REG_STACK_POINTER);
      arch_instr.destination_registers.erase(nonsp_end, std::end(arch_instr.destination_registers));
    }
  }

  // Since instruction blocks do not contain information, we need it to model the wrong path and confluence.
  if (instruction_map.find(arch_instr.ip) == instruction_map.end()) {
    instruction_map[arch_instr.ip].ip = arch_instr.ip;
    instruction_map[arch_instr.ip].destination_registers = arch_instr.destination_registers;
    instruction_map[arch_instr.ip].source_registers = arch_instr.source_registers;
    instruction_map[arch_instr.ip].destination_memory = arch_instr.destination_memory;
    instruction_map[arch_instr.ip].source_memory = arch_instr.source_memory;
  }

  // sync belady trace with real execution to know when we are executing the branches in the belady trace and update
  if (arch_instr.is_branch && arch_instr.branch_taken && !belady_trace.empty() &&
      belady_trace.front().ip == arch_instr.ip) {
    belady_trace.pop_front();
  }

  // Thermometer temperature
  if (arch_instr.is_branch) {
    if (auto it = branch_temperature.find(arch_instr.ip); it != branch_temperature.end()) {
      arch_instr.temperature = it->second;
    } else {
      arch_instr.temperature = 0;
    }
  }

  // Store branch in tracking table
  if (arch_instr.is_branch) {
    auto it = branch_tracking_table.find(arch_instr.ip);
    if (it == branch_tracking_table.end()) {
      branch_tracking_table.insert({arch_instr.ip, branch_tracking_entry{arch_instr.ip, arch_instr.branch_target,
                                                                         static_cast<uint8_t>(arch_instr.branch_taken),
                                                                         arch_instr.branch_type}});
    } else {
      if (arch_instr.branch_target && it->second.target != arch_instr.branch_target) {
        it->second.target = arch_instr.branch_target;
      }
    }
  }

  // store the instr size
  if (prev_ip != 0) {
    uint64_t diff = arch_instr.ip - prev_ip;
    if (diff > 0 && diff <= 15) {
      instr_size[prev_ip] = static_cast<uint8_t>(diff);
    }
  }
  prev_ip = arch_instr.ip;

  // handle branch prediction for all instructions as at this point we do not know if the instruction is a branch
  std::pair<uint64_t, uint8_t> l1_btb_result = impl_btb_prediction(arch_instr.ip, 1); // level 1
  arch_instr.branch_target_prediction = l1_btb_result.first;

  if (arch_instr.branch_target_prediction != 0) {
    // Hit L1
    arch_instr.btb_hit_l1 = 1;
    // TODO set_patterns stats
  }
  uint8_t always_taken = l1_btb_result.second;
  arch_instr.branch_prediction = impl_predict_branch(arch_instr.ip, 1); // level 1
  if (always_taken)
    arch_instr.branch_prediction = true;
  if (arch_instr.is_branch) {
    btb_branches_stats(arch_instr, arch_instr.branch_target_prediction, 0);
  }
  if (arch_instr.branch_prediction == 0) {
    arch_instr.branch_target_prediction = 0;
  }

  // if taken, then we can't fetch anymore instructions this cycle
  if (arch_instr.branch_target_prediction != 0) {
    instrs_to_read_this_cycle = 0;
  }

  // Access L2 branch predictors

  std::pair<uint64_t, uint8_t> l2_btb_result = impl_btb_prediction(arch_instr.ip, 2); // level 2
  arch_instr.l2_branch_target_prediction = l2_btb_result.first;

  if (arch_instr.l2_branch_target_prediction != 0) {
    arch_instr.btb_hit_l2 = 1;
    // TODO set_patterns stats
  }

  uint8_t l2_always_taken = l2_btb_result.second;
  arch_instr.l2_branch_prediction = impl_predict_branch(arch_instr.ip, 2); // level 2
  if (l2_always_taken)
    arch_instr.l2_branch_prediction = true;
  if (arch_instr.is_branch) {
    btb_branches_stats(arch_instr, arch_instr.l2_branch_target_prediction, 1);

    if (!arch_instr.btb_hit_l1 && arch_instr.branch_taken) {
      sim_stats.l2_accesses_when_l1_miss++;

      if (arch_instr.btb_hit_l2) {
        sim_stats.l2_hits_when_l1_miss++;
      } else {
        sim_stats.l2_misses_when_l1_miss++;
      }
    }
  }
  if (arch_instr.l2_branch_prediction == 0) {
    arch_instr.l2_branch_target_prediction = 0;
  }

  // if L1 hit and l2 miss, override l2 prediction with l1 for non-inclusive btbs
  if (arch_instr.btb_hit_l1 && !arch_instr.btb_hit_l2) {
    arch_instr.l2_branch_target_prediction = arch_instr.branch_target_prediction;
    arch_instr.l2_branch_prediction = arch_instr.branch_prediction;
  }

  if (arch_instr.is_branch &&
      (arch_instr.branch_target ||
       target[arch_instr.ip])) { // If we have never seen the branch taken we do not consider it a branch (and we will
                                 // never miss the predictor (we override its prediction)

    // Keep track of targets as the trace does not give them for non-taken ones.
    if (arch_instr.branch_target) {
      target[arch_instr.ip] = arch_instr.branch_target;
    }
    arch_instr.actual_branch_target = target[arch_instr.ip];

    num_branch++;
    num_branch_this_cycle++;
    assert(num_branch_this_cycle <= MAX_NON_TAKEN_BRANCHES_PER_CYCLE);
    if (num_branch_this_cycle == MAX_NON_TAKEN_BRANCHES_PER_CYCLE) {
      instrs_to_read_this_cycle = 0;
    }

    // call code prefetcher every time the branch predictor is used
    static_cast<CACHE *>(L1I_bus.lower_level)
        ->impl_prefetcher_branch_operate(arch_instr.ip, arch_instr.branch_type, arch_instr.branch_target_prediction);

    if (arch_instr.branch_target_prediction != arch_instr.branch_target ||
        arch_instr.l2_branch_target_prediction != arch_instr.branch_target ||
        (arch_instr.branch_type == BRANCH_CONDITIONAL &&
         (arch_instr.branch_taken != arch_instr.branch_prediction // conditional branches are re-evaluated at decode
                                                                  // when the target is computed
          || arch_instr.branch_taken != arch_instr.l2_branch_prediction))) { // and when the L2 prediction is retrieved
      branch_mispredictions++;
      if (arch_instr.branch_type == BRANCH_CONDITIONAL && (arch_instr.branch_taken != arch_instr.branch_prediction)) {
        branch_condition_mispredictions++;
      }

      if (arch_instr.branch_taken)
        branch_mispredictions_taken++;
      if (arch_instr.l2_branch_target_prediction != arch_instr.branch_target ||
          (arch_instr.branch_type == BRANCH_CONDITIONAL &&
           (arch_instr.branch_taken != arch_instr.l2_branch_prediction))) {
        l2_branch_mispredictions++;
        if (arch_instr.branch_type == BRANCH_CONDITIONAL &&
            (arch_instr.branch_taken != arch_instr.l2_branch_prediction)) {
          l2_branch_condition_mispredictions++;
        }
        arch_instr.branch_mispredicted_l2 = 1;
      }
      total_rob_occupancy_at_branch_mispredict += std::size(ROB);
      branch_type_misses[arch_instr.branch_type]++;
      fetch_stall = 1;
      arch_instr.branch_mispredicted = 1;
      mispred_instruction = arch_instr;

      auto found = instr_size.find(arch_instr.ip);
      uint64_t next_line = arch_instr.ip + (found != instr_size.end() ? found->second : 4);
      next_ip = (arch_instr.branch_target_prediction) ? arch_instr.branch_target_prediction : next_line;
    }

    // Update the BTB immediately on a hit; misses are inserted at retire.
    if (arch_instr.btb_hit_l1 || arch_instr.btb_hit_l2) {

      if (arch_instr.btb_hit_l1) {
        cpu_class_l1_btb->update(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken,
                                 arch_instr.branch_type, arch_instr.temperature);

      } else if (arch_instr.btb_hit_l2) {

#ifdef USE_ML_FREQ
        cpu_class_l2_btb->update(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken,
                                 arch_instr.branch_type, arch_instr.temperature);
        if (cpu_class_l2_btb->repl.get()->promote_to_l1()) {
#endif
          IBTB_ENTRY invalidated_entry = cpu_class_l2_btb->invalidate_entry(arch_instr.ip);

          std::optional<IBTB_ENTRY> evicted_entry_l1 =
              cpu_class_l1_btb->insert(invalidated_entry.ip_tag, invalidated_entry.target, 1,
                                       invalidated_entry.branch_type, belady_trace, invalidated_entry.temperature);
          if (evicted_entry_l1.has_value()) {
            if (evicted_entry_l1.value().ip_tag != 0) {
              cpu_class_l2_btb->insert(evicted_entry_l1->ip_tag, evicted_entry_l1->target, 1,
                                       evicted_entry_l1->branch_type, belady_trace, evicted_entry_l1->temperature);
            }
          } else {
            cpu_class_l2_btb->insert(invalidated_entry.ip_tag, invalidated_entry.target, 1,
                                     invalidated_entry.branch_type, belady_trace, invalidated_entry.temperature);
          }
#ifdef USE_ML_FREQ
        }
#endif
      }
    }
    // Update RAS and Indirect Predictor always immediately
    impl_update_btb(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken, arch_instr.branch_type);
    // Update BP always inmediately (ATM)
    impl_last_branch_result(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken, arch_instr.branch_type);
  }

  arch_instr.event_cycle = current_cycle;
  arch_instr.l2_branch_prediction_cycle = current_cycle + LATENCY_EXTRA_L2_PREDICTION;

  // fast warmup eliminates register dependencies between instructions
  // branch predictor, cache contents, and prefetchers are still warmed up
  if (!warmup_complete[cpu]) {
    arch_instr.source_registers.clear();
    arch_instr.destination_registers.clear();
  }

  // Add to IFETCH_BUFFER
  IFETCH_BUFFER.push_back(arch_instr);

  instr_unique_id++;
  instr_trace_unique_id++;
}

void O3_CPU::init_wrong_path_instruction() {
  wrong_path = true;
  instrs_to_read_this_cycle--;

  ooo_model_instr arch_instr;
  arch_instr.wrong_path = true;
  arch_instr.instr_id = instr_unique_id;
  arch_instr.instr_trace_id = instr_trace_unique_id;
  arch_instr.ip = next_ip;
  arch_instr.asid[0] = cpu;
  arch_instr.asid[1] = cpu;

  if (instruction_map.find(next_ip) != instruction_map.end()) {
    arch_instr.destination_registers = instruction_map[next_ip].destination_registers;
    arch_instr.source_registers = instruction_map[next_ip].source_registers;
    arch_instr.destination_memory = instruction_map[next_ip].destination_memory;
    arch_instr.source_memory = instruction_map[next_ip].source_memory;
    arch_instr.num_mem_ops = std::size(arch_instr.destination_memory) + std::size(arch_instr.source_memory);
  }

  if (branch_tracking_table.find(next_ip) != branch_tracking_table.end()) {
    arch_instr.is_branch = 1;
    arch_instr.branch_target = branch_tracking_table.at(next_ip).target;
    arch_instr.branch_type = branch_tracking_table.at(next_ip).type;
    // always taken but asumes cond branches depend on bp prediction
    if (arch_instr.branch_type != 3) {
      arch_instr.branch_taken = 1;
    } else {
      arch_instr.branch_taken = impl_predict_branch(arch_instr.ip, 2);
    }
  }

  // Thermometer temperature
  if (arch_instr.is_branch) {
    if (auto it = branch_temperature.find(arch_instr.ip); it != branch_temperature.end()) {
      arch_instr.temperature = it->second;
    } else {
      arch_instr.temperature = 0;
    }
  }

  // Get (wrong path) next IP
  std::pair<uint64_t, uint8_t> l1_btb_result = impl_btb_prediction(arch_instr.ip, 1); // level 1
  arch_instr.branch_target_prediction = l1_btb_result.first;
  uint8_t always_taken = l1_btb_result.second;

  arch_instr.branch_prediction = impl_predict_branch(arch_instr.ip, 1); // level 1
  if (always_taken)
    arch_instr.branch_prediction = true;
  if (l1_btb_result.first != 0) {
    arch_instr.btb_hit_l1 = 1;
  }
  if (arch_instr.branch_prediction == 0) {
    arch_instr.branch_target_prediction = 0;
  }

  // Access L2 branch predictors
  std::pair<uint64_t, uint8_t> l2_btb_result = impl_btb_prediction(arch_instr.ip, 2); // level 2
  arch_instr.l2_branch_target_prediction = l2_btb_result.first;
  uint8_t l2_always_taken = l1_btb_result.second;
  arch_instr.l2_branch_prediction = impl_predict_branch(arch_instr.ip, 2); // level 2
  if (l2_always_taken)
    arch_instr.l2_branch_prediction = true;
  if (arch_instr.l2_branch_prediction == 0) {
    arch_instr.l2_branch_target_prediction = 0;
  }

  if (arch_instr.is_branch) {
    num_branch_this_cycle++;
    assert(num_branch_this_cycle <= MAX_NON_TAKEN_BRANCHES_PER_CYCLE);
    if (num_branch_this_cycle == MAX_NON_TAKEN_BRANCHES_PER_CYCLE) {
      instrs_to_read_this_cycle = 0;
    }
    if (l1_btb_result.first) {
      arch_instr.btb_hit_l1 = 1;
    }
    if (l2_btb_result.first) {
      arch_instr.btb_hit_l2 = 1;
    }

    if (!l2_btb_result.first && l1_btb_result.first) {
      arch_instr.l2_branch_target_prediction = arch_instr.branch_target_prediction;
      arch_instr.l2_branch_prediction = arch_instr.branch_prediction;
    }
  }

  // Do not update the branch predictor as this instruction will never commit

  // if taken, then we can't fetch anymore instructions this cycle
  if (arch_instr.branch_taken && arch_instr.branch_target != 0) {
    instrs_to_read_this_cycle = 0;
  }

  arch_instr.event_cycle = current_cycle;
  arch_instr.l2_branch_prediction_cycle = current_cycle + LATENCY_EXTRA_L2_PREDICTION;

  // fast warmup eliminates register dependencies between instructions
  // branch predictor, cache contents, and prefetchers are still warmed up
  if (!warmup_complete[cpu]) {
    arch_instr.source_registers.clear();
    arch_instr.destination_registers.clear();
  }

  // Update the BTB level(s) that hit, regardless of taken/not-taken.

  if (arch_instr.btb_hit_l1 || arch_instr.btb_hit_l2) {

    if (arch_instr.btb_hit_l1) {
      cpu_class_l1_btb->update(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken, arch_instr.branch_type,
                               arch_instr.temperature);
    } else if (arch_instr.btb_hit_l2) {

#ifdef USE_ML_FREQ
      cpu_class_l2_btb->update(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken, arch_instr.branch_type,
                               arch_instr.temperature);
      if (cpu_class_l2_btb->repl.get()->promote_to_l1()) {
#endif
        IBTB_ENTRY invalidated_entry = cpu_class_l2_btb->invalidate_entry(arch_instr.ip);

        std::optional<IBTB_ENTRY> evicted_entry_l1 =
            cpu_class_l1_btb->insert(invalidated_entry.ip_tag, invalidated_entry.target, 1,
                                     invalidated_entry.branch_type, belady_trace, invalidated_entry.temperature);
        if (evicted_entry_l1.has_value()) {
          if (evicted_entry_l1.value().ip_tag != 0) {
            cpu_class_l2_btb->insert(evicted_entry_l1->ip_tag, evicted_entry_l1->target, 1,
                                     evicted_entry_l1->branch_type, belady_trace, evicted_entry_l1->temperature);
          }
        } else {
          cpu_class_l2_btb->insert(invalidated_entry.ip_tag, invalidated_entry.target, 1, invalidated_entry.branch_type,
                                   belady_trace, invalidated_entry.temperature);
        }
#ifdef USE_ML_FREQ
      }
#endif
    }
  }

  // Add to IFETCH_BUFFER
  IFETCH_BUFFER.push_back(arch_instr);

  instr_unique_id++;

  auto found = instr_size.find(arch_instr.ip);
  uint64_t next_line = arch_instr.ip + (found != instr_size.end() ? found->second : 4);
  next_ip = (arch_instr.branch_target_prediction) ? arch_instr.branch_target_prediction : next_line;
}

void O3_CPU::check_l2_prediction_squash() {

  if (!ROB.empty() && ROB.back().l2_branch_prediction_cycle >= current_cycle) {
    for (auto it = ROB.begin(); it != ROB.end(); it++) {
      if ((it->is_branch ||
           it->wrong_path) // this should not be necessary but champsim only marks as mispredicted branches
          && it->l2_branch_prediction_cycle == current_cycle) { // time to check L2 prediction
        if (it->branch_target_prediction != it->l2_branch_target_prediction) {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target) {
            it->branch_mispredicted = 0;
            // pay misprediction penalty
            fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
          } else {
            do_squash(it->instr_id, it->ip);
            next_ip = (it->l2_branch_target_prediction)
                          ? it->l2_branch_target_prediction
                          : it->ip + 4; // Fetch from actual target (re-steer fetch engine)
          }
          it->branch_target_prediction = it->l2_branch_target_prediction;
          it->branch_prediction = it->l2_branch_prediction;
          break; // we take the older
        } else {
          // Always update branch direction
          it->branch_prediction = it->l2_branch_prediction;
        }
      } else if (it->l2_branch_prediction_cycle > current_cycle) {
        break;
      }
    }
  }
  if (!DISPATCH_BUFFER.empty() && DISPATCH_BUFFER.back().l2_branch_prediction_cycle >= current_cycle) {
    for (auto it = DISPATCH_BUFFER.begin(); it != DISPATCH_BUFFER.end(); it++) {
      if ((it->is_branch ||
           it->wrong_path) // this should not be necessary but champsim only marks as mispredicted branches
          && it->l2_branch_prediction_cycle == current_cycle) { // time to check L2 prediction
        if (it->branch_target_prediction != it->l2_branch_target_prediction) {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target) {
            it->branch_mispredicted = 0;
            // pay misprediction penalty
            fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
          } else {
            do_squash(it->instr_id, it->ip);
            next_ip = (it->l2_branch_target_prediction)
                          ? it->l2_branch_target_prediction
                          : it->ip + 4; // Fetch from actual target (re-steer fetch engine)
          }
          it->branch_target_prediction = it->l2_branch_target_prediction;
          it->branch_prediction = it->l2_branch_prediction;
          break; // we take the older
        } else {
          // Always update branch direction
          it->branch_prediction = it->l2_branch_prediction;
        }
      } else if (it->l2_branch_prediction_cycle > current_cycle) {
        break;
      }
    }
  }
  if (!DECODE_BUFFER.empty() && DECODE_BUFFER.back().l2_branch_prediction_cycle >= current_cycle) {
    for (auto it = DECODE_BUFFER.begin(); it != DECODE_BUFFER.end(); it++) {
      if ((it->is_branch ||
           it->wrong_path) // this should not be necessary but champsim only marks as mispredicted branches
          && it->l2_branch_prediction_cycle == current_cycle) { // time to check L2 prediction
        if (it->branch_target_prediction != it->l2_branch_target_prediction) {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target &&
              (it->branch_type != BRANCH_CONDITIONAL || it->branch_taken == it->l2_branch_prediction)) {
            it->branch_mispredicted = 0;
            // pay misprediction penalty
            fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
          } else {
            do_squash(it->instr_id, it->ip);
            next_ip = (it->l2_branch_target_prediction)
                          ? it->l2_branch_target_prediction
                          : it->ip + 4; // Fetch from actual target (re-steer fetch engine)
          }
          it->branch_target_prediction = it->l2_branch_target_prediction;
          it->branch_prediction = it->l2_branch_prediction;
          break; // we take the older
        } else {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target &&
              (it->branch_type != BRANCH_CONDITIONAL || it->branch_taken == it->l2_branch_prediction)) {
            it->branch_mispredicted = 0;
            fetch_resume_cycle = current_cycle; // Do not pay penalty. Indeed it should have been not mispredicted
                                                // since L2 prediction happened before decode.
          }
          // Always update branch direction
          it->branch_prediction = it->l2_branch_prediction;
        }
      } else if (it->l2_branch_prediction_cycle > current_cycle) {
        break;
      }
    }
  }
  if (!IFETCH_BUFFER.empty() && IFETCH_BUFFER.back().l2_branch_prediction_cycle >= current_cycle) {
    for (auto it = IFETCH_BUFFER.begin(); it != IFETCH_BUFFER.end(); it++) {
      if ((it->is_branch ||
           it->wrong_path) // this should not be necessary but champsim only marks as mispredicted branches
          && it->l2_branch_prediction_cycle == current_cycle) { // time to check L2 prediction
        if (it->branch_target_prediction != it->l2_branch_target_prediction) {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target &&
              (it->branch_type != BRANCH_CONDITIONAL || it->branch_taken == it->l2_branch_prediction)) {
            it->branch_mispredicted = 0;
            // pay misprediction penalty
            fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
          } else {
            do_squash(it->instr_id, it->ip);
            next_ip = (it->l2_branch_target_prediction)
                          ? it->l2_branch_target_prediction
                          : it->ip + 4; // Fetch from actual target (re-steer fetch engine)
          }
          it->branch_target_prediction = it->l2_branch_target_prediction;
          it->branch_prediction = it->l2_branch_prediction;
          break; // we take the older
        } else {

          if (it->branch_mispredicted && it->l2_branch_target_prediction == it->branch_target &&
              (it->branch_type != BRANCH_CONDITIONAL || it->branch_taken == it->l2_branch_prediction)) {
            it->branch_mispredicted = 0;
            fetch_resume_cycle = current_cycle; // Do not pay penalty. Indeed it should have been not mispredicted
                                                // since L2 prediction happened before decode.
          }
          // Always update branch direction
          it->branch_prediction = it->l2_branch_prediction;
        }
      } else if (it->l2_branch_prediction_cycle > current_cycle) {
        break;
      }
    }
  }
}

void O3_CPU::check_squash() {
  // if we had a branch mispredict, turn fetching back on after the branch mispredict penalty
  if ((fetch_stall == 1) && (current_cycle >= fetch_resume_cycle) && (fetch_resume_cycle != 0)) {
    fetch_stall = 0;
    fetch_resume_cycle = 0;
    do_squash(mispred_instruction.instr_id, mispred_instruction.ip);
  }
}

void O3_CPU::do_squash(uint64_t instr_id, uint64_t ip) {
  // Squash all instructions with higher id than the one causing the squash
  while (!IFETCH_BUFFER.empty() && IFETCH_BUFFER.back().instr_id > instr_id) {
    assert(IFETCH_BUFFER.back().wrong_path);
    IFETCH_BUFFER.pop_back();
  }
  while (!DECODE_BUFFER.empty() && DECODE_BUFFER.back().instr_id > instr_id) {
    assert(DECODE_BUFFER.back().wrong_path);
    DECODE_BUFFER.pop_back();
  }
  while (!DISPATCH_BUFFER.empty() && DISPATCH_BUFFER.back().instr_id > instr_id) {
    assert(DISPATCH_BUFFER.back().wrong_path);
    DISPATCH_BUFFER.pop_back();
  }
  while (!ROB.empty() && ROB.back().instr_id > instr_id) {
    assert(ROB.back().wrong_path);

    // Remove register producers
    for (auto dreg : ROB.back().destination_registers) {
      auto begin = std::begin(reg_producers[dreg]);
      auto end = std::end(reg_producers[dreg]);
      auto elem = std::find_if(begin, end, [id = ROB.back().instr_id](ooo_model_instr &x) { return x.instr_id == id; });
      if (elem != end) {
        reg_producers[dreg].erase(elem);
      }
    }

    // Remove register dependencies
    for (auto rob_entry = ROB.begin(); rob_entry != ROB.end(); rob_entry++) {
      if (rob_entry->executed != COMPLETED) {
        auto elem_dep = std::find_if(rob_entry->registers_instrs_depend_on_me.begin(),
                                     rob_entry->registers_instrs_depend_on_me.end(),
                                     [id = ROB.back().instr_id](const auto &x) { return x.get().instr_id == id; });
        while (elem_dep != rob_entry->registers_instrs_depend_on_me.end()) {
          elem_dep->get().num_reg_dependent--;
          if (elem_dep->get().num_reg_dependent < 0)
            std::cout << elem_dep->get().instr_id << std::endl;
          assert(elem_dep->get().num_reg_dependent >= 0);
          rob_entry->registers_instrs_depend_on_me.erase(elem_dep);
          elem_dep = std::find_if(rob_entry->registers_instrs_depend_on_me.begin(),
                                  rob_entry->registers_instrs_depend_on_me.end(),
                                  [id = ROB.back().instr_id](const auto &x) { return x.get().instr_id == id; });
        }
      }
    }

    // Remove memory dependencies
    for (auto sq_entry = SQ.begin(); sq_entry != SQ.end(); sq_entry++) {
      auto elem_dep = std::find_if(
          sq_entry->lq_depend_on_me.begin(), sq_entry->lq_depend_on_me.end(),
          [id = ROB.back().instr_id](std::optional<LSQ_ENTRY> &x) { return x.has_value() && x->instr_id == id; });
      while (elem_dep != sq_entry->lq_depend_on_me.end()) {
        sq_entry->lq_depend_on_me.erase(elem_dep);
        elem_dep = std::find_if(
            sq_entry->lq_depend_on_me.begin(), sq_entry->lq_depend_on_me.end(),
            [id = ROB.back().instr_id](std::optional<LSQ_ENTRY> &x) { return x.has_value() && x->instr_id == id; });
      }
    }

    // Free also SQ and LQ
    while (!SQ.empty() && SQ.back().instr_id == ROB.back().instr_id) {
      SQ.pop_back();
    }
    auto elem_lq = std::find_if(
        LQ.begin(), LQ.end(), [id = ROB.back().instr_id](const auto &x) { return x.has_value() && x->instr_id == id; });
    while (elem_lq != LQ.end()) {
      elem_lq->reset();
      elem_lq = std::find_if(LQ.begin(), LQ.end(),
                             [id = ROB.back().instr_id](const auto &x) { return x.has_value() && x->instr_id == id; });
    }
    ROB.pop_back();
  }

  // call code of l1i prefetcher every time a squash happens
  if (!L1I_PIPELINE.empty() && L1I_PIPELINE.back().is_squash) {
    L1I_PIPELINE.back().instr_id = std::min(L1I_PIPELINE.back().instr_id, instr_id);
    return;
  }
  ooo_model_instr squash_instr;
  squash_instr.instr_id = instr_id;
  squash_instr.ip = ip;
  squash_instr.is_squash = true;
  squash_instr.translated = COMPLETED;
  assert(!L1I_PIPELINE.full());
  L1I_PIPELINE.push_back(squash_instr);
}

void O3_CPU::check_dib() {
  // scan through IFETCH_BUFFER to find instructions that hit in the decoded
  // instruction buffer
  if (IFETCH_BUFFER.empty())
    return;

  // scan through IFETCH_BUFFER to find instructions that need to be translated
  std::size_t to_read = DIB_PORTS;
  auto dib_req_begin =
      std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(), [](const ooo_model_instr &x) { return !x.dib_checked; });
  while (to_read > 0 && dib_req_begin != IFETCH_BUFFER.end()) {
    uint64_t find_addr = dib_req_begin->ip;
    uint64_t log_dib_window = lg2(dib_window);
    auto dib_req_end =
        std::find_if(dib_req_begin, IFETCH_BUFFER.end(), [find_addr, log_dib_window](const ooo_model_instr &x) {
          return (find_addr >> log_dib_window) != (x.ip >> log_dib_window);
        });
    if (dib_req_begin != dib_req_end) {
      do_check_dib(dib_req_begin, dib_req_end);
    }
    --to_read;
    dib_req_begin = std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(),
                                 [](const ooo_model_instr &x) { return !x.dib_checked; });
  }
}

void O3_CPU::do_check_dib(champsim::circular_buffer<ooo_model_instr>::iterator begin,
                          champsim::circular_buffer<ooo_model_instr>::iterator end) {
  // Check DIB to see if we recently fetched this line
  auto dib_set_begin = std::next(DIB.begin(), ((begin->ip >> lg2(dib_window)) % dib_set) * dib_way);
  auto dib_set_end = std::next(dib_set_begin, dib_way);
  auto way = std::find_if(dib_set_begin, dib_set_end, eq_addr<dib_t::value_type>(begin->ip, lg2(dib_window)));

  if (way != dib_set_end) {
    // The cache line is in the L0, so we can mark this as complete

    for (auto it = begin; it != end; it++) {
      it->translated = COMPLETED;
      it->fetched = COMPLETED;

      // Also mark it as decoded
      it->decoded = COMPLETED;

      // It can be acted on immediately
      it->event_cycle = current_cycle;
    }

    // Update LRU
    std::for_each(dib_set_begin, dib_set_end, lru_updater<dib_entry_t>(way));
  }

  for (auto it = begin; it != end; it++) {
    it->dib_checked = COMPLETED;
  }
}

void O3_CPU::fetch_instruction() {
  if (IFETCH_BUFFER.empty())
    return;

  // scan through IFETCH_BUFFER to find instructions that need to be translated
  std::size_t to_read = static_cast<CACHE *>(ITLB_bus.lower_level)->MAX_READ;
  auto itlb_req_begin = std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(),
                                     [](const ooo_model_instr &x) { return !x.translated && x.dib_checked; });
  while (to_read > 0 && itlb_req_begin != IFETCH_BUFFER.end()) {
    uint64_t find_addr = itlb_req_begin->ip;
    auto itlb_req_end = std::find_if(itlb_req_begin, IFETCH_BUFFER.end(), [find_addr](const ooo_model_instr &x) {
      return (find_addr >> LOG2_BLOCK_SIZE) != (x.ip >> LOG2_BLOCK_SIZE);
    }); // We set block because the iTLB and the L1I are coupled. We keep the last cache block only
    if (itlb_req_begin != itlb_req_end) {
      do_translate_fetch(itlb_req_begin, itlb_req_end);
    }
    --to_read;
    itlb_req_begin = std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(),
                                  [](const ooo_model_instr &x) { return !x.translated && x.dib_checked; });
  }
}

void O3_CPU::do_translate_fetch(champsim::circular_buffer<ooo_model_instr>::iterator begin,
                                champsim::circular_buffer<ooo_model_instr>::iterator end) {

  // begin process of fetching this instruction by sending it to the ITLB
  // add it to the ITLB's read queue
  PACKET trace_packet;
  trace_packet.address = begin->ip;
  trace_packet.v_address = begin->ip;
  trace_packet.instr_id = begin->instr_id;
  trace_packet.ip = begin->ip;
  trace_packet.type = LOAD;
  trace_packet.pf_metadata = begin->wrong_path; // aros: Hint for ideal wrong-path prefetchers.
  trace_packet.instr_depend_on_me = {begin, end};

  // Avoid access if same as last one and not completed
  bool success;
  if ((last_l1i_addr >> LOG2_BLOCK_SIZE) == (begin->ip >> LOG2_BLOCK_SIZE)) { // ITLB and L1I coupled.
    success = true;
  } else {
    success = ITLB_bus.issue_read(trace_packet);
  }
  if (success) {
    // successfully sent to the ITLB, so mark all instructions in the IFETCH_BUFFER that match this ip as translated
    // INFLIGHT
    for (ooo_model_instr &dep : trace_packet.instr_depend_on_me) {
      if ((last_l1i_addr >> LOG2_BLOCK_SIZE) == (begin->ip >> LOG2_BLOCK_SIZE)) {
        dep.translated = COMPLETED;
        dep.fetched = COMPLETED;
      } else {
        dep.translated = INFLIGHT;
        L1I_PIPELINE.push_back(dep);
        dep.fetched = INFLIGHT; // Keep it after the push_back such that the copy in L1I_PIPELINE is not fetched
      }
    }
    if ((last_l1i_addr >> LOG2_BLOCK_SIZE) != (begin->ip >> LOG2_BLOCK_SIZE)) {
      last_l1i_addr = begin->ip;
    }
  }
}

bool O3_CPU::do_fetch_instruction(champsim::circular_buffer<ooo_model_instr>::iterator begin,
                                  champsim::circular_buffer<ooo_model_instr>::iterator end) {
  assert(begin->instruction_pa);

  // add it to the L1-I's read queue
  PACKET fetch_packet;
  fetch_packet.address = begin->instruction_pa;
  fetch_packet.data = begin->instruction_pa;
  fetch_packet.v_address = begin->ip;
  fetch_packet.instr_id = begin->instr_id;
  fetch_packet.ip = begin->ip;
  fetch_packet.type = LOAD;
  fetch_packet.pf_metadata = begin->wrong_path; // aros: Hint for ideal wrong-path prefetchers.
  fetch_packet.instr_depend_on_me = {begin, end};

  bool success = L1I_bus.issue_read(fetch_packet);
  if (success) {
    for (ooo_model_instr &dep : fetch_packet.instr_depend_on_me) {
      dep.fetched = INFLIGHT;
    }
  }
  return success;
}

void O3_CPU::promote_to_decode() {
  unsigned available_fetch_bandwidth = FETCH_WIDTH;
  while (available_fetch_bandwidth > 0 && !IFETCH_BUFFER.empty() && !DECODE_BUFFER.full() &&
         IFETCH_BUFFER.front().translated == COMPLETED && IFETCH_BUFFER.front().fetched == COMPLETED) {
    if (!warmup_complete[cpu] || IFETCH_BUFFER.front().decoded)
      DECODE_BUFFER.push_back_ready(IFETCH_BUFFER.front());
    else
      DECODE_BUFFER.push_back(IFETCH_BUFFER.front());
    IFETCH_BUFFER.pop_front();

    available_fetch_bandwidth--;
  }

  // check for deadlock
  if (!std::empty(IFETCH_BUFFER) && (IFETCH_BUFFER.front().event_cycle + DEADLOCK_CYCLE) <= current_cycle)
    throw champsim::deadlock{cpu};
}

void O3_CPU::decode_instruction() {
  std::size_t available_decode_bandwidth = DECODE_WIDTH;

  // Send decoded instructions to dispatch
  while (available_decode_bandwidth > 0 && DECODE_BUFFER.has_ready() &&
         std::size(DISPATCH_BUFFER) < DISPATCH_BUFFER_SIZE) {
    ooo_model_instr &db_entry = DECODE_BUFFER.front();
    do_dib_update(db_entry);

    if (db_entry.branch_mispredicted) {
      branch_mispredictions_decode++;
    }

    // Braches whose target is resolved at decode
    if ((db_entry.branch_type == BRANCH_DIRECT_JUMP) || (db_entry.branch_type == BRANCH_DIRECT_CALL) ||
        (db_entry.branch_type == BRANCH_CONDITIONAL)) { // Target known at decode
      if (db_entry.branch_prediction && db_entry.actual_branch_target &&
          db_entry.branch_target_prediction != db_entry.actual_branch_target) { // Re-steer fetch

        bool l2_pred_obtained = db_entry.l2_branch_prediction_cycle < current_cycle;

        if (l2_pred_obtained ||
            db_entry.l2_branch_prediction == db_entry.branch_taken) { // Correct, clear misprediction
          if (db_entry.branch_mispredicted) {
            db_entry.branch_mispredicted = 0;
            // pay misprediction penalty
            fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
          } else {
            assert(db_entry.wrong_path);
            do_squash(db_entry.instr_id, db_entry.ip);
            next_ip = db_entry.actual_branch_target; // Fetch from actual target (re-steer fetch engine)
          }
          db_entry.l2_branch_target_prediction = db_entry.actual_branch_target;
          db_entry.branch_target_prediction = db_entry.actual_branch_target; // Fix predicted target now
        } else { // l2 pred not obtained but l2 direction incorrect
          if (db_entry.l2_branch_prediction)
            db_entry.l2_branch_target_prediction = db_entry.actual_branch_target; // Fix predicted target now
          do_squash(db_entry.instr_id, db_entry.ip);
          next_ip = db_entry.actual_branch_target; // Fetch from actual target (re-steer fetch engine)
          db_entry.branch_target_prediction = db_entry.actual_branch_target; // Fix predicted target now
        }
      }
    }

    // Add to dispatch
    db_entry.event_cycle = current_cycle + (warmup_complete[cpu] ? DISPATCH_LATENCY : 0);
    DISPATCH_BUFFER.push_back(std::move(db_entry));
    DECODE_BUFFER.pop_front();

    available_decode_bandwidth--;
  }

  // check for deadlock
  if (!std::empty(DECODE_BUFFER) && (DECODE_BUFFER.front().event_cycle + DEADLOCK_CYCLE) <= current_cycle)
    throw champsim::deadlock{cpu};
}

void O3_CPU::do_dib_update(const ooo_model_instr &instr) {
  // Search DIB to see if we need to add this instruction
  auto dib_set_begin = std::next(DIB.begin(), ((instr.ip >> lg2(dib_window)) % dib_set) * dib_way);
  auto dib_set_end = std::next(dib_set_begin, dib_way);
  auto way = std::find_if(dib_set_begin, dib_set_end, eq_addr<dib_t::value_type>(instr.ip, lg2(dib_window)));

  // If we did not find the entry in the DIB, find a victim
  if (way == dib_set_end) {
    way = std::max_element(dib_set_begin, dib_set_end, lru_comparator<dib_entry_t>());
    assert(way != dib_set_end);

    // update way
    way->valid = true;
    way->address = instr.ip;
  }

  std::for_each(dib_set_begin, dib_set_end, lru_updater<dib_entry_t>(way));
}

void O3_CPU::dispatch_instruction() {
  std::size_t available_dispatch_bandwidth = DISPATCH_WIDTH;

  // dispatch DISPATCH_WIDTH instructions into the ROB
  while (available_dispatch_bandwidth > 0 && !std::empty(DISPATCH_BUFFER) &&
         DISPATCH_BUFFER.front().event_cycle < current_cycle && std::size(ROB) != ROB_SIZE &&
         ((std::size_t)std::count_if(std::begin(LQ), std::end(LQ), std::not_fn(is_valid<decltype(LQ)::value_type>{})) >=
          std::size(DISPATCH_BUFFER.front().source_memory)) &&
         ((std::size(DISPATCH_BUFFER.front().destination_memory) + std::size(SQ)) <= SQ_SIZE)) {

    ROB.push_back(std::move(DISPATCH_BUFFER.front()));
    DISPATCH_BUFFER.pop_front();
    do_memory_scheduling(ROB.back());

    available_dispatch_bandwidth--;
  }

  // check for deadlock
  if (!std::empty(DISPATCH_BUFFER) && (DISPATCH_BUFFER.front().event_cycle + DEADLOCK_CYCLE) <= current_cycle)
    throw champsim::deadlock{cpu};
}

void O3_CPU::schedule_instruction() {
  std::size_t search_bw = SCHEDULER_SIZE;
  for (auto rob_it = std::begin(ROB); rob_it != std::end(ROB) && search_bw > 0; ++rob_it) {
    if (rob_it->scheduled == 0)
      do_scheduling(*rob_it);

    if (rob_it->executed == 0)
      --search_bw;
  }
}

void O3_CPU::do_scheduling(ooo_model_instr &instr) {
  // Mark register dependencies
  for (auto src_reg : instr.source_registers) {
    if (!std::empty(reg_producers[src_reg])) {
      ooo_model_instr &prior = reg_producers[src_reg].back();
      if (prior.registers_instrs_depend_on_me.empty() ||
          prior.registers_instrs_depend_on_me.back().get().instr_id != instr.instr_id) {
        prior.registers_instrs_depend_on_me.push_back(instr);
        instr.num_reg_dependent++;
      }
    }
  }

  for (auto dreg : instr.destination_registers) {
    auto begin = std::begin(reg_producers[dreg]);
    auto end = std::end(reg_producers[dreg]);
    auto ins = std::lower_bound(begin, end, instr, [](const ooo_model_instr &lhs, const ooo_model_instr &rhs) {
      return lhs.instr_id < rhs.instr_id;
    });
    reg_producers[dreg].insert(ins, std::ref(instr));
  }

  instr.scheduled = COMPLETED;
  instr.event_cycle = current_cycle + (warmup_complete[cpu] ? SCHEDULING_LATENCY : 0);
}

void O3_CPU::execute_instruction() {
  auto exec_bw = EXEC_WIDTH;
  for (auto rob_it = std::begin(ROB); rob_it != std::end(ROB) && exec_bw > 0; ++rob_it) {
    if (rob_it->scheduled == COMPLETED && rob_it->executed == 0 && rob_it->num_reg_dependent == 0 &&
        rob_it->event_cycle <= current_cycle) {
      do_execution(*rob_it);
      --exec_bw;
    }
  }
}

void O3_CPU::do_execution(ooo_model_instr &rob_entry) {
  rob_entry.executed = INFLIGHT;
  rob_entry.event_cycle = current_cycle + (warmup_complete[cpu] ? EXEC_LATENCY : 0);

  // Mark LQ entries as ready to translate
  for (auto &lq_entry : LQ)
    if (lq_entry.has_value() && lq_entry->instr_id == rob_entry.instr_id)
      lq_entry->event_cycle = current_cycle + (warmup_complete[cpu] ? EXEC_LATENCY : 0);

  // Mark SQ entries as ready to translate
  for (auto &sq_entry : SQ)
    if (sq_entry.instr_id == rob_entry.instr_id)
      sq_entry.event_cycle = current_cycle + (warmup_complete[cpu] ? EXEC_LATENCY : 0);

}

void O3_CPU::do_memory_scheduling(ooo_model_instr &instr) {
  // load
  for (auto &smem : instr.source_memory) {
    auto q_entry = std::find_if_not(std::begin(LQ), std::end(LQ), is_valid<decltype(LQ)::value_type>{});
    assert(q_entry != std::end(LQ));
    q_entry->emplace(LSQ_ENTRY{instr.instr_id,
                               smem,
                               instr.ip,
                               current_cycle + SCHEDULING_LATENCY,
                               std::ref(instr),
                               {instr.asid[0], instr.asid[1]}}); // add it to the load queue

    // Check for forwarding
    auto sq_it = std::max_element(std::begin(SQ), std::end(SQ), [smem](const auto &lhs, const auto &rhs) {
      return lhs.virtual_address != smem || (rhs.virtual_address == smem && lhs.instr_id < rhs.instr_id);
    });
    if (sq_it != std::end(SQ) && sq_it->virtual_address == smem) {
      if (sq_it->fetch_issued) { // Store already executed
        q_entry->reset();
        instr.num_mem_ops--;

      } else {
        assert(sq_it->instr_id < instr.instr_id);   // The found SQ entry is a prior store
        sq_it->lq_depend_on_me.push_back(*q_entry); // Forward the load when the store finishes
        (*q_entry)->producer_id = sq_it->instr_id;  // The load waits on the store to finish

      }
    }
  }

  // store
  for (auto &dmem : instr.destination_memory)
    SQ.push_back({instr.instr_id,
                  dmem,
                  instr.ip,
                  current_cycle + SCHEDULING_LATENCY,
                  std::ref(instr),
                  {instr.asid[0], instr.asid[1]}}); // add it to the store queue

}

void O3_CPU::operate_lsq() {
  auto store_bw = SQ_WIDTH;

  for (auto &sq_entry : SQ) {
    if (store_bw > 0 && sq_entry.physical_address == 0 && !sq_entry.translate_issued &&
        sq_entry.event_cycle < current_cycle) {
      auto success = do_translate_store(sq_entry);
      if (success) {
        --store_bw;
        sq_entry.translate_issued = true;
      }
    }
  }

  for (auto &sq_entry : SQ) {
    if (store_bw > 0 && sq_entry.physical_address != 0 && !sq_entry.fetch_issued &&
        sq_entry.event_cycle < current_cycle) {
      do_finish_store(sq_entry);
      --store_bw;
      sq_entry.fetch_issued = true;
      sq_entry.event_cycle = current_cycle;
    }
  }

  for (; store_bw > 0 && !std::empty(SQ) && (std::empty(ROB) || SQ.front().instr_id < ROB.front().instr_id) &&
         SQ.front().event_cycle < current_cycle;
       --store_bw) {
    auto success = do_complete_store(SQ.front());
    if (success)
      SQ.pop_front(); // std::deque::erase() requires MoveAssignable :(
    else
      break;
  }

  auto load_bw = LQ_WIDTH;

  for (auto &lq_entry : LQ) {
    if (load_bw > 0 && lq_entry.has_value() && lq_entry->producer_id == std::numeric_limits<uint64_t>::max() &&
        lq_entry->physical_address == 0 && !lq_entry->translate_issued && lq_entry->event_cycle < current_cycle) {
      auto success = do_translate_load(*lq_entry);
      if (success) {
        --load_bw;
        lq_entry->translate_issued = true;
      }
    }
  }

  for (auto &lq_entry : LQ) {
    if (load_bw > 0 && lq_entry.has_value() && lq_entry->physical_address != 0 && !lq_entry->fetch_issued &&
        lq_entry->event_cycle < current_cycle) {
      auto success = execute_load(*lq_entry);
      if (success) {
        --load_bw;
        lq_entry->fetch_issued = true;
      }
    }
  }
}

bool O3_CPU::do_translate_store(const LSQ_ENTRY &sq_entry) {
  PACKET data_packet;
  data_packet.address = sq_entry.virtual_address;
  data_packet.v_address = sq_entry.virtual_address;
  data_packet.instr_id = sq_entry.instr_id;
  data_packet.ip = sq_entry.ip;
  data_packet.type = RFO;

  return DTLB_bus.issue_read(data_packet);
}

void O3_CPU::do_finish_store(LSQ_ENTRY &sq_entry) {
  sq_entry.rob_entry.num_mem_ops--;
  sq_entry.rob_entry.event_cycle = current_cycle;
  assert(sq_entry.rob_entry.num_mem_ops >= 0);

  // Release dependent loads
  for (std::optional<LSQ_ENTRY> &dependent : sq_entry.lq_depend_on_me) {
    assert(dependent.has_value()); // LQ entry is still allocated

    dependent->rob_entry.num_mem_ops--;
    assert(dependent->rob_entry.num_mem_ops >= 0);
    dependent->rob_entry.event_cycle = current_cycle;

    assert(dependent->producer_id == sq_entry.instr_id);
    assert(dependent->rob_entry.num_mem_ops >= 0);

    dependent.reset();
  }
}

bool O3_CPU::do_complete_store(const LSQ_ENTRY &sq_entry) {
  PACKET data_packet;
  data_packet.address = sq_entry.physical_address;
  data_packet.v_address = sq_entry.virtual_address;
  data_packet.instr_id = sq_entry.instr_id;
  data_packet.ip = sq_entry.ip;
  data_packet.type = RFO;

  return L1D_bus.issue_write(data_packet);
}

bool O3_CPU::do_translate_load(const LSQ_ENTRY &lq_entry) {
  PACKET data_packet;
  data_packet.address = lq_entry.virtual_address;
  data_packet.v_address = lq_entry.virtual_address;
  data_packet.instr_id = lq_entry.instr_id;
  data_packet.ip = lq_entry.ip;
  data_packet.type = LOAD;

  return DTLB_bus.issue_read(data_packet);
}

bool O3_CPU::execute_load(const LSQ_ENTRY &lq_entry) {
  PACKET data_packet;
  data_packet.address = lq_entry.physical_address;
  data_packet.v_address = lq_entry.virtual_address;
  data_packet.instr_id = lq_entry.instr_id;
  data_packet.ip = lq_entry.ip;
  data_packet.type = LOAD;

  return L1D_bus.issue_read(data_packet);
}

void O3_CPU::do_complete_execution(ooo_model_instr &instr) {
  for (auto dreg : instr.destination_registers) {
    auto begin = std::begin(reg_producers[dreg]);
    auto end = std::end(reg_producers[dreg]);
    auto elem = std::find_if(begin, end, [id = instr.instr_id](ooo_model_instr &x) { return x.instr_id == id; });
    assert(elem != end);
    reg_producers[dreg].erase(elem);
  }

  instr.executed = COMPLETED;

  for (ooo_model_instr &dependent : instr.registers_instrs_depend_on_me) {
    dependent.num_reg_dependent--;
    assert(dependent.num_reg_dependent >= 0);

    if (dependent.num_reg_dependent == 0)
      dependent.scheduled = COMPLETED;
  }

  if (instr.branch_mispredicted) {
    fetch_resume_cycle = current_cycle + BRANCH_MISPREDICT_PENALTY;
    branch_mispredictions_execute++;
    if (!instr.branch_mispredicted_l2) {
      std::cout << instr.instr_id << std::endl;
      assert(false);
    }
  }
}

void O3_CPU::complete_inflight_instruction() {
  // update ROB entries with completed executions
  std::size_t complete_bw = EXEC_WIDTH;
  for (auto rob_it = std::begin(ROB); rob_it != std::end(ROB) && complete_bw > 0; ++rob_it) {
    if ((rob_it->executed == INFLIGHT) && (rob_it->event_cycle <= current_cycle) && rob_it->num_mem_ops == 0) {
      do_complete_execution(*rob_it);
      --complete_bw;
    }
  }
}

void O3_CPU::handle_memory_return() {
  // Process squash packet if in L1I_PIPELINE and older not fetched
  auto older_not_fetched =
      std::find_if(L1I_PIPELINE.begin(), L1I_PIPELINE.end(), [](const ooo_model_instr &x) { return !x.fetched; });
  if (older_not_fetched != L1I_PIPELINE.end() && older_not_fetched->is_squash) {
    PACKET squash_packet;
    squash_packet.instr_id = older_not_fetched->instr_id;
    squash_packet.ip = older_not_fetched->ip;
    squash_packet.type = SQUASH;
    auto success = L1I_bus.issue_read(squash_packet);
    if (success)
      older_not_fetched->fetched = COMPLETED;
  }

  for (int to_read = static_cast<CACHE *>(ITLB_bus.lower_level)->MAX_READ; to_read > 0 && !ITLB_bus.PROCESSED.empty();
       --to_read) {
    PACKET &itlb_entry = ITLB_bus.PROCESSED.front();
    uint64_t resolved_page = (itlb_entry.ip >> LOG2_PAGE_SIZE);

    // mark instructions in the IFETCH_BUFFER as translated
    auto itlb_req_begin =
        std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(), [resolved_page](const ooo_model_instr &x) {
          return (resolved_page == (x.ip >> LOG2_PAGE_SIZE)) && x.translated == INFLIGHT;
        });
    for (auto it = itlb_req_begin; it != IFETCH_BUFFER.end(); it++) {
      if ((resolved_page == (it->ip >> LOG2_PAGE_SIZE)) && it->translated == INFLIGHT) {
        it->translated = COMPLETED;
        it->instruction_pa = splice_bits(itlb_entry.data, it->ip, LOG2_PAGE_SIZE);
      }
    }

    // mark instructions in the L1I_PIPELINE as translated
    itlb_req_begin = std::find_if(L1I_PIPELINE.begin(), L1I_PIPELINE.end(), [resolved_page](const ooo_model_instr &x) {
      return (resolved_page == (x.ip >> LOG2_PAGE_SIZE)) && x.translated == INFLIGHT;
    });
    for (auto it = itlb_req_begin; it != L1I_PIPELINE.end(); it++) {
      if ((resolved_page == (it->ip >> LOG2_PAGE_SIZE)) && it->translated == INFLIGHT) {
        it->translated = COMPLETED;
        it->instruction_pa = splice_bits(itlb_entry.data, it->ip, LOG2_PAGE_SIZE);
      }
    }

    itlb_entry.instr_depend_on_me.clear();

    // remove this entry since it has serviced all of its instructions
    ITLB_bus.PROCESSED.pop_front();
  }

  // Do L1I lookup after TLB translation
  auto to_fetch_begin = std::find_if(L1I_PIPELINE.begin(), L1I_PIPELINE.end(), [](const ooo_model_instr &x) {
    return x.translated == COMPLETED && !x.fetched && !x.is_squash;
  });
  while (to_fetch_begin != L1I_PIPELINE.end()) {
    uint64_t block_addr = to_fetch_begin->ip >> LOG2_BLOCK_SIZE;
    auto to_fetch_end = std::find_if(to_fetch_begin, L1I_PIPELINE.end(), [block_addr](const ooo_model_instr &x) {
      return (block_addr != (x.ip >> LOG2_BLOCK_SIZE)) || x.translated != COMPLETED || x.fetched || x.is_squash;
    });
    bool success = do_fetch_instruction(to_fetch_begin, to_fetch_end);
    if (!success)
      break;
    to_fetch_begin = std::find_if(L1I_PIPELINE.begin(), L1I_PIPELINE.end(), [](const ooo_model_instr &x) {
      return x.translated == COMPLETED && !x.fetched && !x.is_squash;
    });
  }

  for (int to_read = static_cast<CACHE *>(L1I_bus.lower_level)->MAX_READ; to_read > 0 && !L1I_bus.PROCESSED.empty();
       --to_read) {
    PACKET &l1i_entry = L1I_bus.PROCESSED.front();
    uint64_t resolved_block = (l1i_entry.ip >> LOG2_BLOCK_SIZE);

    // instructions are now fully fetched, so mark them as such
    auto l1i_req_begin =
        std::find_if(IFETCH_BUFFER.begin(), IFETCH_BUFFER.end(), [resolved_block](const ooo_model_instr &x) {
          return (resolved_block == (x.ip >> LOG2_BLOCK_SIZE)) && x.translated == COMPLETED && x.fetched == INFLIGHT;
        });
    for (auto it = l1i_req_begin; it != IFETCH_BUFFER.end(); it++) {
      if (resolved_block == (it->ip >> LOG2_BLOCK_SIZE) && it->translated == COMPLETED && it->fetched == INFLIGHT) {
        it->fetched = COMPLETED;
      }
    }

    // instructions are now fully fetched, so retire them from L1I_PIPELINE
    l1i_req_begin = std::find_if(L1I_PIPELINE.begin(), L1I_PIPELINE.end(), [resolved_block](const ooo_model_instr &x) {
      return (resolved_block == (x.ip >> LOG2_BLOCK_SIZE)) && x.translated == COMPLETED && x.fetched == INFLIGHT;
    });
    for (auto it = l1i_req_begin; it != L1I_PIPELINE.end(); it++) {
      if (resolved_block == (it->ip >> LOG2_BLOCK_SIZE) && it->translated == COMPLETED && it->fetched == INFLIGHT) {
        it->fetched = COMPLETED;
      }
    }

    l1i_entry.instr_depend_on_me.clear();

    // remove this entry since it has serviced all of its instructions
    L1I_bus.PROCESSED.pop_front();
  }

  while (!L1I_PIPELINE.empty() && L1I_PIPELINE.front().fetched == COMPLETED) {
    L1I_PIPELINE.pop_front();
  }

  auto dtlb_it = std::begin(DTLB_bus.PROCESSED);
  for (auto dtlb_bw = static_cast<CACHE *>(DTLB_bus.lower_level)->MAX_READ;
       dtlb_bw > 0 && dtlb_it != std::end(DTLB_bus.PROCESSED); --dtlb_bw, ++dtlb_it) {
    for (auto &sq_entry : SQ) {
      if (sq_entry.translate_issued && sq_entry.physical_address == 0 &&
          sq_entry.virtual_address >> LOG2_PAGE_SIZE == dtlb_it->address >> LOG2_PAGE_SIZE) {
        sq_entry.physical_address =
            splice_bits(dtlb_it->data, sq_entry.virtual_address, LOG2_PAGE_SIZE); // translated address
        sq_entry.event_cycle = current_cycle;

      }
    }

    for (auto &lq_entry : LQ) {
      if (lq_entry.has_value() && lq_entry->translate_issued && lq_entry->physical_address == 0 &&
          lq_entry->virtual_address >> LOG2_PAGE_SIZE == dtlb_it->address >> LOG2_PAGE_SIZE) {
        lq_entry->physical_address =
            splice_bits(dtlb_it->data, lq_entry->virtual_address, LOG2_PAGE_SIZE); // translated address
        lq_entry->event_cycle = current_cycle;

      }
    }
  }
  DTLB_bus.PROCESSED.erase(std::begin(DTLB_bus.PROCESSED), dtlb_it);

  auto l1d_it = std::begin(L1D_bus.PROCESSED);
  for (auto l1d_bw = static_cast<CACHE *>(L1D_bus.lower_level)->MAX_READ;
       l1d_bw > 0 && l1d_it != std::end(L1D_bus.PROCESSED); --l1d_bw, ++l1d_it) {
    for (auto &lq_entry : LQ) {
      if (lq_entry.has_value() && lq_entry->fetch_issued &&
          lq_entry->physical_address >> LOG2_BLOCK_SIZE == l1d_it->address >> LOG2_BLOCK_SIZE) {
        lq_entry->rob_entry.num_mem_ops--;
        lq_entry->rob_entry.event_cycle = current_cycle;
        lq_entry.reset();

      }
    }
  }
  L1D_bus.PROCESSED.erase(std::begin(L1D_bus.PROCESSED), l1d_it);
}

void O3_CPU::retire_rob() {
  unsigned retire_bandwidth = RETIRE_WIDTH;

  while (retire_bandwidth > 0 && !ROB.empty() && !ROB.front().wrong_path && (ROB.front().executed == COMPLETED)) {

    // BTB hits were updated at prediction time; misses are inserted at retire.
    if (ROB.front().is_branch && !ROB.front().btb_hit_l1) {
      if (cpu_class_l1_btb->find_entry(ROB.front().ip)) {
        cpu_class_l1_btb->update(ROB.front().ip, ROB.front().branch_target, ROB.front().branch_taken,
                                 ROB.front().branch_type, ROB.front().temperature);
      } else if (!cpu_class_l2_btb->find_entry(ROB.front().ip)) {
        bool bypass = false;
#ifdef GHRP_BYPASS
        bypass = cl1i_ghrp_pred->majorityVote(cl1i_ghrp_pred->make_signature(ROB.front().ip), 2);
#endif
        if (!bypass) {
#ifdef INSERT_L2

          if (ROB.front().branch_taken) {

            IBTB_ENTRY new_entry{.ip_tag = ROB.front().ip,
                                 .target = ROB.front().branch_target,
                                 .branch_type = ROB.front().branch_type,
                                 .temperature = ROB.front().temperature};
            cycle_delay_insert_btb[current_cycle + BTB_INSERT_LATENCY_L2].push_back(new_entry);
          }

#else
          auto evicted_entry =
              cpu_class_l1_btb->insert(ROB.front().ip, ROB.front().branch_target, ROB.front().branch_taken,
                                       ROB.front().branch_type, belady_trace, ROB.front().temperature);
          if (evicted_entry.has_value() && evicted_entry->ip_tag != 0) {
            cpu_class_l2_btb->insert(evicted_entry->ip_tag, evicted_entry->target, 1, evicted_entry->branch_type,
                                     belady_trace, evicted_entry->temperature);
          } else if (!evicted_entry.has_value()) {
            cpu_class_l2_btb->insert(ROB.front().ip, ROB.front().branch_target, ROB.front().branch_taken,
                                     ROB.front().branch_type, belady_trace, ROB.front().temperature);
          }
#endif
        }
      }
    }

    ROB.pop_front();
    num_retired++;
    retire_bandwidth--;
  }

  // Check for deadlock
  if (!std::empty(ROB) && (ROB.front().event_cycle + DEADLOCK_CYCLE) <= current_cycle)
    throw champsim::deadlock{cpu};
}

void O3_CPU::insert_latency_btb() {
  // Delayed inserts into the L2 BTB (INSERT_L2).
  if (cycle_delay_insert_btb.count(current_cycle) > 0) {
    for (const IBTB_ENTRY &entry : cycle_delay_insert_btb[current_cycle]) {

      if (!cpu_class_l1_btb->find_entry(entry.ip_tag) && !cpu_class_l2_btb->find_entry(entry.ip_tag)) {

        cpu_class_l2_btb->insert(entry.ip_tag, entry.target, 1, entry.branch_type, belady_trace, entry.temperature);
      }
    }
    cycle_delay_insert_btb.erase(current_cycle);
  }
}

void CacheBus::return_data(const PACKET &packet) { PROCESSED.push_back(packet); }

void O3_CPU::print_deadlock() {
  std::cout << "DEADLOCK! CPU " << cpu << " cycle " << current_cycle << std::endl;

  if (!std::empty(IFETCH_BUFFER)) {
    std::cout << "IFETCH_BUFFER head";
    std::cout << " instr_id: " << IFETCH_BUFFER.front().instr_id;
    std::cout << " dib: " << +IFETCH_BUFFER.front().dib_checked;
    std::cout << " translated: " << +IFETCH_BUFFER.front().translated;
    std::cout << " fetched: " << +IFETCH_BUFFER.front().fetched;
    std::cout << " scheduled: " << +IFETCH_BUFFER.front().scheduled;
    std::cout << " executed: " << +IFETCH_BUFFER.front().executed;
    std::cout << " num_reg_dependent: " << +IFETCH_BUFFER.front().num_reg_dependent;
    std::cout << " num_mem_ops: " << +IFETCH_BUFFER.front().num_mem_ops;
    std::cout << " event: " << IFETCH_BUFFER.front().event_cycle;
    std::cout << std::endl;
  } else {
    std::cout << "IFETCH_BUFFER empty" << std::endl;
  }

  if (!std::empty(ROB)) {
    std::cout << "ROB head";
    std::cout << " instr_id: " << ROB.front().instr_id;
    std::cout << " translated: " << +ROB.front().translated;
    std::cout << " fetched: " << +ROB.front().fetched;
    std::cout << " scheduled: " << +ROB.front().scheduled;
    std::cout << " executed: " << +ROB.front().executed;
    std::cout << " num_reg_dependent: " << +ROB.front().num_reg_dependent;
    std::cout << " num_mem_ops: " << +ROB.front().num_mem_ops;
    std::cout << " event: " << ROB.front().event_cycle;
    std::cout << std::endl;
  } else {
    std::cout << "ROB empty" << std::endl;
  }

  // print LQ entry
  std::cout << "Load Queue Entry" << std::endl;
  for (auto lq_it = std::begin(LQ); lq_it != std::end(LQ); ++lq_it) {
    if (lq_it->has_value()) {
      std::cout << "[LQ] entry: " << std::distance(std::begin(LQ), lq_it) << " instr_id: " << (*lq_it)->instr_id
                << " address: " << std::hex << (*lq_it)->physical_address << std::dec
                << " translate_issued: " << std::boolalpha << (*lq_it)->translate_issued
                << " translated: " << ((*lq_it)->physical_address != 0) << " fetched: " << (*lq_it)->fetch_issued
                << std::noboolalpha << " event_cycle: " << (*lq_it)->event_cycle;
      if ((*lq_it)->producer_id != std::numeric_limits<uint64_t>::max())
        std::cout << " waits on " << (*lq_it)->producer_id;
      std::cout << std::endl;
    }
  }

  // print SQ entry
  std::cout << std::endl << "Store Queue Entry" << std::endl;
  for (auto sq_it = std::begin(SQ); sq_it != std::end(SQ); ++sq_it) {
    std::cout << "[SQ] entry: " << std::distance(std::begin(SQ), sq_it) << " instr_id: " << sq_it->instr_id
              << " address: " << std::hex << sq_it->physical_address << std::dec
              << " translate_issued: " << std::boolalpha << sq_it->translate_issued << " translated: " << std::boolalpha
              << (sq_it->physical_address != 0) << " fetched: " << sq_it->fetch_issued << std::noboolalpha
              << " event_cycle: " << sq_it->event_cycle << " LQ waiting: ";
    for (std::optional<LSQ_ENTRY> &lq_entry : sq_it->lq_depend_on_me)
      std::cout << lq_entry->instr_id << " ";
    std::cout << std::endl;
  }
}

bool CacheBus::issue_read(PACKET data_packet) {
  data_packet.fill_level = lower_level->fill_level;
  data_packet.cpu = cpu;
  data_packet.to_return = {this};

  return lower_level->add_rq(data_packet);
}

bool CacheBus::issue_write(PACKET data_packet) {
  data_packet.fill_level = lower_level->fill_level;
  data_packet.cpu = cpu;

  return lower_level->add_wq(data_packet);
}
