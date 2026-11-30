#include "champsim.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <fstream>
#include <functional>
#include <iomanip>
#include <string.h>
#include <vector>

#include "../btb/common/belady_bp.h"
#include "../btb/common/ibtb.h"
#include "cache.h"
#include "champsim_constants.h"
#include "dram_controller.h"
#include "ooo_cpu.h"
#include "operable.h"
#include "tracereader.h"
#include "vmem.h"
bool warmup_complete[NUM_CPUS] = {};

auto start_time = time(NULL);

// For backwards compatibility with older module source.
champsim::deprecated_clock_cycle current_core_cycle;

extern MEMORY_CONTROLLER DRAM;
extern VirtualMemory vmem;
extern std::array<O3_CPU *, NUM_CPUS> ooo_cpu;
extern std::array<CACHE *, NUM_CACHES> caches;
extern std::array<champsim::operable *, NUM_OPERABLES> operables;

uint64_t champsim::deprecated_clock_cycle::operator[](std::size_t cpu_idx) {
  static bool deprecate_printed = false;
  if (!deprecate_printed) {
    std::cout << "WARNING: The use of 'current_core_cycle[cpu]' is deprecated." << std::endl;
    std::cout << "WARNING: Use 'this->current_cycle' instead." << std::endl;
    deprecate_printed = true;
  }
  return ooo_cpu[cpu_idx]->current_cycle;
}

void record_roi_stats(uint32_t cpu, CACHE *cache) {
  for (uint32_t i = 0; i < NUM_TYPES; i++) {
    cache->roi_access[cpu][i] = cache->sim_access[cpu][i];
    cache->roi_hit[cpu][i] = cache->sim_hit[cpu][i];
    cache->roi_miss[cpu][i] = cache->sim_miss[cpu][i];
  }
}

void print_roi_stats(uint32_t cpu, CACHE *cache) {
  uint64_t TOTAL_ACCESS = 0, TOTAL_HIT = 0, TOTAL_MISS = 0;

  for (uint32_t i = 0; i < NUM_TYPES; i++) {
    TOTAL_ACCESS += cache->roi_access[cpu][i];
    TOTAL_HIT += cache->roi_hit[cpu][i];
    TOTAL_MISS += cache->roi_miss[cpu][i];
  }

  if (TOTAL_ACCESS > 0) {
    std::cout << cache->NAME;
    std::cout << " TOTAL     ACCESS: " << std::setw(10) << TOTAL_ACCESS << "  HIT: " << std::setw(10) << TOTAL_HIT
              << "  MISS: " << std::setw(10) << TOTAL_MISS << std::endl;

    std::cout << cache->NAME;
    std::cout << " LOAD      ACCESS: " << std::setw(10) << cache->roi_access[cpu][0] << "  HIT: " << std::setw(10)
              << cache->roi_hit[cpu][0] << "  MISS: " << std::setw(10) << cache->roi_miss[cpu][0] << std::endl;

    std::cout << cache->NAME;
    std::cout << " RFO       ACCESS: " << std::setw(10) << cache->roi_access[cpu][1] << "  HIT: " << std::setw(10)
              << cache->roi_hit[cpu][1] << "  MISS: " << std::setw(10) << cache->roi_miss[cpu][1] << std::endl;

    std::cout << cache->NAME;
    std::cout << " PREFETCH  ACCESS: " << std::setw(10) << cache->roi_access[cpu][2] << "  HIT: " << std::setw(10)
              << cache->roi_hit[cpu][2] << "  MISS: " << std::setw(10) << cache->roi_miss[cpu][2] << std::endl;

    std::cout << cache->NAME;
    std::cout << " WRITEBACK ACCESS: " << std::setw(10) << cache->roi_access[cpu][3] << "  HIT: " << std::setw(10)
              << cache->roi_hit[cpu][3] << "  MISS: " << std::setw(10) << cache->roi_miss[cpu][3] << std::endl;

    std::cout << cache->NAME;
    std::cout << " TRANSLATION ACCESS: " << std::setw(10) << cache->roi_access[cpu][4] << "  HIT: " << std::setw(10)
              << cache->roi_hit[cpu][4] << "  MISS: " << std::setw(10) << cache->roi_miss[cpu][4] << std::endl;

    std::cout << cache->NAME;
    std::cout << " PREFETCH  REQUESTED: " << std::setw(10) << cache->pf_requested << "  ISSUED: " << std::setw(10)
              << cache->pf_issued;
    std::cout << "  USEFUL: " << std::setw(10) << cache->pf_useful << "  USELESS: " << std::setw(10)
              << cache->pf_useless << std::endl;

    std::cout << cache->NAME;
    std::cout << " AVERAGE MISS LATENCY: " << (1.0 * (cache->total_miss_latency)) / TOTAL_MISS << " cycles"
              << std::endl;
  }
}

void print_sim_stats(uint32_t cpu, CACHE *cache) {
  uint64_t TOTAL_ACCESS = 0, TOTAL_HIT = 0, TOTAL_MISS = 0;

  for (uint32_t i = 0; i < NUM_TYPES; i++) {
    TOTAL_ACCESS += cache->sim_access[cpu][i];
    TOTAL_HIT += cache->sim_hit[cpu][i];
    TOTAL_MISS += cache->sim_miss[cpu][i];
  }

  if (TOTAL_ACCESS > 0) {
    std::cout << cache->NAME;
    std::cout << " TOTAL     ACCESS: " << std::setw(10) << TOTAL_ACCESS << "  HIT: " << std::setw(10) << TOTAL_HIT
              << "  MISS: " << std::setw(10) << TOTAL_MISS << std::endl;

    std::cout << cache->NAME;
    std::cout << " LOAD      ACCESS: " << std::setw(10) << cache->sim_access[cpu][0] << "  HIT: " << std::setw(10)
              << cache->sim_hit[cpu][0] << "  MISS: " << std::setw(10) << cache->sim_miss[cpu][0] << std::endl;

    std::cout << cache->NAME;
    std::cout << " RFO       ACCESS: " << std::setw(10) << cache->sim_access[cpu][1] << "  HIT: " << std::setw(10)
              << cache->sim_hit[cpu][1] << "  MISS: " << std::setw(10) << cache->sim_miss[cpu][1] << std::endl;

    std::cout << cache->NAME;
    std::cout << " PREFETCH  ACCESS: " << std::setw(10) << cache->sim_access[cpu][2] << "  HIT: " << std::setw(10)
              << cache->sim_hit[cpu][2] << "  MISS: " << std::setw(10) << cache->sim_miss[cpu][2] << std::endl;

    std::cout << cache->NAME;
    std::cout << " WRITEBACK ACCESS: " << std::setw(10) << cache->sim_access[cpu][3] << "  HIT: " << std::setw(10)
              << cache->sim_hit[cpu][3] << "  MISS: " << std::setw(10) << cache->sim_miss[cpu][3] << std::endl;
  }
}

void print_branch_stats() {
  for (uint32_t i = 0; i < NUM_CPUS; i++) {
    std::cout << std::endl << "CPU " << i << " Branch Prediction Accuracy: ";
    std::cout << (100.0 * (ooo_cpu[i]->num_branch - ooo_cpu[i]->branch_mispredictions)) / ooo_cpu[i]->num_branch;
    std::cout << "% MPKI: "
              << (1000.0 * ooo_cpu[i]->branch_mispredictions) / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr);
    std::cout << " Average ROB Occupancy at Mispredict: "
              << (1.0 * ooo_cpu[i]->total_rob_occupancy_at_branch_mispredict) / ooo_cpu[i]->branch_mispredictions;
    std::cout << " MPKI decode: "
              << (1000.0 * ooo_cpu[i]->branch_mispredictions_decode) /
                     (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr);
    std::cout << " MPKI execute: "
              << (1000.0 * ooo_cpu[i]->branch_mispredictions_execute) /
                     (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr);
    std::cout << " Percent mispredict taken "
              << (100.0 * ooo_cpu[i]->branch_mispredictions_taken) / ooo_cpu[i]->branch_mispredictions << "%";
    std::cout << std::endl << "CPU " << i << " Branch Condition Prediction Accuracy: ";
    std::cout << (100.0 *
                  (ooo_cpu[i]->total_branch_types[BRANCH_CONDITIONAL] - ooo_cpu[i]->branch_condition_mispredictions)) /
                     ooo_cpu[i]->total_branch_types[BRANCH_CONDITIONAL];
    std::cout << "% MPKI: "
              << (1000.0 * ooo_cpu[i]->branch_condition_mispredictions) /
                     (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr)
              << std::endl;
    std::cout << std::endl << "CPU " << i << " L2 branch prediction accuracy: ";
    std::cout << (100.0 * (ooo_cpu[i]->num_branch - ooo_cpu[i]->l2_branch_mispredictions)) / ooo_cpu[i]->num_branch;
    std::cout << "% MPKI: "
              << (1000.0 * ooo_cpu[i]->l2_branch_mispredictions) /
                     (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr);
    std::cout << std::endl << "CPU " << i << " L2 branch condition prediction accuracy: ";
    std::cout << (100.0 * (ooo_cpu[i]->total_branch_types[BRANCH_CONDITIONAL] -
                           ooo_cpu[i]->l2_branch_condition_mispredictions)) /
                     ooo_cpu[i]->total_branch_types[BRANCH_CONDITIONAL];
    std::cout << "% MPKI: "
              << (1000.0 * ooo_cpu[i]->l2_branch_condition_mispredictions) /
                     (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr)
              << std::endl;

    std::cout << std::endl << "Branch type MPKI" << std::endl;
    std::cout << "BRANCH_DIRECT_JUMP: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[1] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl;
    std::cout << "BRANCH_INDIRECT: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[2] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl;
    std::cout << "BRANCH_CONDITIONAL: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[3] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl;
    std::cout << "BRANCH_DIRECT_CALL: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[4] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl;
    std::cout << "BRANCH_INDIRECT_CALL: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[5] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl;
    std::cout << "BRANCH_RETURN: "
              << (1000.0 * ooo_cpu[i]->branch_type_misses[6] / (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr))
              << std::endl
              << std::endl;
  }
}

void print_dram_stats() {
  uint64_t total_congested_cycle = 0;
  uint64_t total_congested_count = 0;

  std::cout << std::endl;
  std::cout << "DRAM Statistics" << std::endl;
  for (uint32_t i = 0; i < DRAM_CHANNELS; i++) {
    std::cout << " CHANNEL " << i << std::endl;

    auto &channel = DRAM.channels[i];
    std::cout << " RQ ROW_BUFFER_HIT: " << std::setw(10) << channel.RQ_ROW_BUFFER_HIT << " ";
    std::cout << " ROW_BUFFER_MISS: " << std::setw(10) << channel.RQ_ROW_BUFFER_MISS;
    std::cout << std::endl;

    std::cout << " DBUS AVG_CONGESTED_CYCLE: ";
    if (channel.dbus_count_congested)
      std::cout << std::setw(10) << ((double)channel.dbus_cycle_congested / channel.dbus_count_congested);
    else
      std::cout << "-";
    std::cout << std::endl;

    std::cout << " WQ ROW_BUFFER_HIT: " << std::setw(10) << channel.WQ_ROW_BUFFER_HIT << " ";
    std::cout << " ROW_BUFFER_MISS: " << std::setw(10) << channel.WQ_ROW_BUFFER_MISS << " ";
    std::cout << " FULL: " << std::setw(10) << channel.WQ_FULL;
    std::cout << std::endl;

    std::cout << std::endl;

    total_congested_cycle += channel.dbus_cycle_congested;
    total_congested_count += channel.dbus_count_congested;
  }

  if (DRAM_CHANNELS > 1) {
    std::cout << " DBUS AVG_CONGESTED_CYCLE: ";
    if (total_congested_count)
      std::cout << std::setw(10) << ((double)total_congested_cycle / total_congested_count);
    else
      std::cout << "-";

    std::cout << std::endl;
  }
}

void reset_cache_stats(uint32_t cpu, CACHE *cache) {
  for (uint32_t i = 0; i < NUM_TYPES; i++) {
    cache->sim_access[cpu][i] = 0;
    cache->sim_hit[cpu][i] = 0;
    cache->sim_miss[cpu][i] = 0;
  }

  cache->pf_requested = 0;
  cache->pf_issued = 0;
  cache->pf_useful = 0;
  cache->pf_useless = 0;
  cache->pf_fill = 0;

  cache->total_miss_latency = 0;

  cache->RQ_ACCESS = 0;
  cache->RQ_MERGED = 0;
  cache->RQ_TO_CACHE = 0;

  cache->WQ_ACCESS = 0;
  cache->WQ_MERGED = 0;
  cache->WQ_TO_CACHE = 0;
  cache->WQ_FORWARD = 0;
  cache->WQ_FULL = 0;
}

void print_btb_level_stats(uint64_t cpu, const branches &b, const std::string &title, uint64_t num_retired,
                           uint64_t begin_sim_instr) {
  uint64_t total = b.taken_hits + b.taken_miss + b.not_taken_hits + b.not_taken_miss;
  uint64_t errors = b.taken_miss + b.hit_but_miss_target;
  double accuracy = total == 0 ? 0.0 : 100.0 * double(total - errors) / double(total);

  // MPKI BTB (solo taken_miss)
  double mpki = (1000.0 * b.taken_miss) / (num_retired - begin_sim_instr);

  std::cout << "\nCPU " << cpu << " " << title << " Accuracy: " << accuracy << "%" << " MPKI: " << mpki << "\n";
}

void print_l2_btb_when_l1_miss_stats(uint64_t cpu, uint64_t num_retired, uint64_t begin_sim_instr) {
  uint64_t total_accesses = ooo_cpu[cpu]->sim_stats.l2_accesses_when_l1_miss;
  uint64_t total_hits = ooo_cpu[cpu]->sim_stats.l2_hits_when_l1_miss;
  uint64_t total_misses = ooo_cpu[cpu]->sim_stats.l2_misses_when_l1_miss;

  if (total_accesses > 0) {
    double accuracy = 100.0 * total_hits / total_accesses;
    double mpki = (1000.0 * total_misses) / (num_retired - begin_sim_instr);

    std::cout << "\nCPU " << cpu << " L2BTB (when L1 miss)\n";
    std::cout << "Total L2 accesses when L1 missed: " << total_accesses << "\n";
    std::cout << "Total L2 hits when L1 missed: " << total_hits << "\n";
    std::cout << "Total L2 misses when L1 missed: " << total_misses << "\n";
    std::cout << "L2 BTB Accuracy when L1 missed: " << accuracy << "%\n";
    std::cout << "L2 BTB MPKI when L1 missed: " << mpki << "\n";
  } else {
    std::cout << "\nCPU " << cpu << " L2BTB (when L1 miss)\n";
    std::cout << "Total L2 accesses when L1 missed: " << total_accesses << "\n";
  }
}

void finish_warmup() {
  uint64_t elapsed_second = (uint64_t)(time(NULL) - start_time), elapsed_minute = elapsed_second / 60,
           elapsed_hour = elapsed_minute / 60;
  elapsed_minute -= elapsed_hour * 60;
  elapsed_second -= (elapsed_hour * 3600 + elapsed_minute * 60);

  // reset core latency
  // note: since re-ordering he function calls in the main simulation loop, it's
  // no longer necessary to add
  //       extra latency for scheduling and execution, unless you want these
  //       steps to take longer than 1 cycle.
  // PAGE_TABLE_LATENCY = 100;
  // SWAP_LATENCY = 100000;

  std::cout << std::endl;
  for (uint32_t i = 0; i < NUM_CPUS; i++) {
    std::cout << "Warmup complete CPU " << i << " instructions: " << ooo_cpu[i]->num_retired
              << " cycles: " << ooo_cpu[i]->current_cycle;
    std::cout << " (Simulation time: " << elapsed_hour << " hr " << elapsed_minute << " min " << elapsed_second
              << " sec) " << std::endl;

    ooo_cpu[i]->begin_sim_cycle = ooo_cpu[i]->current_cycle;
    ooo_cpu[i]->begin_sim_instr = ooo_cpu[i]->num_retired;

    // reset branch stats
    ooo_cpu[i]->num_branch = 0;
    ooo_cpu[i]->branch_mispredictions = 0;
    ooo_cpu[i]->branch_condition_mispredictions = 0;
    ooo_cpu[i]->branch_mispredictions_taken = 0;
    ooo_cpu[i]->branch_mispredictions_decode = 0;
    ooo_cpu[i]->branch_mispredictions_execute = 0;
    ooo_cpu[i]->l2_branch_mispredictions = 0;
    ooo_cpu[i]->l2_branch_condition_mispredictions = 0;
    ooo_cpu[i]->total_rob_occupancy_at_branch_mispredict = 0;

    for (uint32_t j = 0; j < 8; j++) {
      ooo_cpu[i]->total_branch_types[j] = 0;
      ooo_cpu[i]->branch_type_misses[j] = 0;
    }

    for (auto it = caches.rbegin(); it != caches.rend(); ++it)
      reset_cache_stats(i, *it);

    // Reset BTB stats
    ooo_cpu[i]->sim_stats = cpu_stats{};
  }
  std::cout << std::endl;

  // reset DRAM stats
  for (uint32_t i = 0; i < DRAM_CHANNELS; i++) {
    DRAM.channels[i].WQ_ROW_BUFFER_HIT = 0;
    DRAM.channels[i].WQ_ROW_BUFFER_MISS = 0;
    DRAM.channels[i].RQ_ROW_BUFFER_HIT = 0;
    DRAM.channels[i].RQ_ROW_BUFFER_MISS = 0;
  }
}

int champsim_main(uint64_t warmup_instructions, uint64_t simulation_instructions, bool show_heartbeat,
                  bool knob_cloudsuite, std::vector<std::string> trace_names) {
  std::cout << std::endl << "*** ChampSim Multicore Out-of-Order Simulator ***" << std::endl << std::endl;

  // consequences of knobs
  std::cout << "Warmup Instructions: " << warmup_instructions << std::endl;
  if (simulation_instructions == 0) {
    std::cout << "Simulation Instructions: Run entire trace" << std::endl;
  } else {
    std::cout << "Simulation Instructions: " << simulation_instructions << std::endl;
  }
  std::cout << "Number of CPUs: " << NUM_CPUS << std::endl;

  long long int dram_size =
      DRAM_CHANNELS * DRAM_RANKS * DRAM_BANKS * DRAM_ROWS * DRAM_COLUMNS * BLOCK_SIZE / 1024 / 1024; // in MiB
  std::cout << "Off-chip DRAM Size: ";
  if (dram_size > 1024)
    std::cout << dram_size / 1024 << " GiB";
  else
    std::cout << dram_size << " MiB";
  std::cout << " Channels: " << DRAM_CHANNELS << " Width: " << 8 * DRAM_CHANNEL_WIDTH
            << "-bit Data Rate: " << DRAM_IO_FREQ << " MT/s" << std::endl;

  std::cout << std::endl;
  std::cout << "VirtualMemory physical capacity: " << std::size(vmem.ppage_free_list) * vmem.page_size;
  std::cout << " num_ppages: " << std::size(vmem.ppage_free_list) << std::endl;
  std::cout << "VirtualMemory page size: " << PAGE_SIZE << " log2_page_size: " << LOG2_PAGE_SIZE << std::endl;

  std::cout << "Wrong path modeled" << std::endl;

  std::cout << "Max instruction addresses generated without branches: " << MAX_INSTRUCTIONS_PER_BLOCK << std::endl;
  std::cout << "Total latency of L2 branch predictor: " << LATENCY_EXTRA_L2_PREDICTION << std::endl;

  std::cout << std::endl;
  std::vector<tracereader *> traces;
  for (auto name : trace_names) {
    std::cout << "CPU " << traces.size() << " runs " << name << std::endl;

    traces.push_back(get_tracereader(name, traces.size(), knob_cloudsuite));

    if (traces.size() > NUM_CPUS) {
      printf("\n*** Too many traces for the configured number of cores ***\n\n");
      return 1;
    }
  }

  if (traces.size() != NUM_CPUS) {
    printf("\n*** Not enough traces for the configured number of cores ***\n\n");
    return 1;
  }
  // end trace file setup

  // SHARED CACHE
  for (O3_CPU *cpu : ooo_cpu) {
    cpu->initialize_core();

    for (auto it = caches.rbegin(); it != caches.rend(); ++it) {
      (*it)->pcpu = cpu;
    }
  }

  for (auto it = caches.rbegin(); it != caches.rend(); ++it) {
    (*it)->impl_prefetcher_initialize();
    (*it)->impl_replacement_initialize();
  }
#ifdef USE_THERMOMETER
  IBTB l1_btb[ooo_cpu.size()];
  IBTB l2_btb[ooo_cpu.size()];
  for (std::size_t i = 0; i < ooo_cpu.size(); i++) {
    // run it only warmup instructions to get the thermometer trace, which is used for the replacement policy
    uint64_t num_instructions = 0;
    uint64_t max_instructions = 200000000;
    while (ooo_cpu[i]->end_trace == false && num_instructions < max_instructions) {
      num_instructions++;
      ooo_model_instr arch_instr = traces[i]->get(ooo_cpu[i]->end_trace);

      bool writes_sp = std::count(std::begin(arch_instr.destination_registers),
                                  std::end(arch_instr.destination_registers), REG_STACK_POINTER);
      bool writes_ip = std::count(std::begin(arch_instr.destination_registers),
                                  std::end(arch_instr.destination_registers), REG_INSTRUCTION_POINTER);
      bool reads_sp =
          std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_STACK_POINTER);
      bool reads_flags =
          std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_FLAGS);
      bool reads_ip = std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers),
                                 REG_INSTRUCTION_POINTER);
      bool reads_other =
          std::count_if(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), [](uint8_t r) {
            return r != REG_STACK_POINTER && r != REG_FLAGS && r != REG_INSTRUCTION_POINTER;
          });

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
        arch_instr.branch_taken = 1; // std::cout << "Belady trace for CPU " << i << " (only showing branches):" <<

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

      if (arch_instr.is_branch && arch_instr.branch_taken) {
        ooo_cpu[i]->belady_trace.push_back({arch_instr.ip, arch_instr.branch_target});
      }
    }
    ooo_cpu[i]->end_trace = false;
    traces[i]->rewind_trace();

    //  Thermometer temp = btb hit using belady / branch taken count * 100

    // we need a map to track all taken branches with its hits and taken count
    // ip -> (hit count, taken_count)
    std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> thermometer_stats = {};
    std::unique_ptr<Repl> repl1 = std::make_unique<BELADYBP>(L1BTB_SETS, L1BTB_WAYS);
    std::unique_ptr<Repl> repl2 = std::make_unique<BELADYBP>(L2BTB_SETS, L2BTB_WAYS);
    l1_btb[i].initialize(std::move(repl1), 1, L1BTB_SETS, L1BTB_WAYS);
    l2_btb[i].initialize(std::move(repl2), 2, L2BTB_SETS, L2BTB_WAYS);

    // num_instructions has the instrunctions in the trace
    std::cout << "Num instructions: " << num_instructions << std::endl;
    uint64_t thermometer_profiling = 0;
    // simulation_instruction 0 -> read full trace
    switch (THERMOMETER_PROFILING) {
    case 0:
      // only warmup
      thermometer_profiling = warmup_instructions;
      break;
    case 1:
      // half simulation
      thermometer_profiling = num_instructions / 2;
      break;
    case 2:
      // full simulation
      thermometer_profiling = num_instructions;
      break;
    }
    while (ooo_cpu[i]->end_trace == false && (thermometer_profiling > 0)) {
      thermometer_profiling--;
      ooo_model_instr arch_instr = traces[i]->get(ooo_cpu[i]->end_trace);

      bool writes_sp = std::count(std::begin(arch_instr.destination_registers),
                                  std::end(arch_instr.destination_registers), REG_STACK_POINTER);
      bool writes_ip = std::count(std::begin(arch_instr.destination_registers),
                                  std::end(arch_instr.destination_registers), REG_INSTRUCTION_POINTER);
      bool reads_sp =
          std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_STACK_POINTER);
      bool reads_flags =
          std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), REG_FLAGS);
      bool reads_ip = std::count(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers),
                                 REG_INSTRUCTION_POINTER);
      bool reads_other =
          std::count_if(std::begin(arch_instr.source_registers), std::end(arch_instr.source_registers), [](uint8_t r) {
            return r != REG_STACK_POINTER && r != REG_FLAGS && r != REG_INSTRUCTION_POINTER;
          });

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
        arch_instr.branch_taken = 1; // std::cout << "Belady trace for CPU " << i << " (only showing branches):" <<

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

      // Simulate Belady replacement to take the hit-ratio
      if (arch_instr.is_branch && arch_instr.branch_taken && !ooo_cpu[i]->belady_trace.empty() &&
          ooo_cpu[i]->belady_trace.front().ip == arch_instr.ip) {
        ooo_cpu[i]->belady_trace.pop_front();
      }
      if (arch_instr.is_branch) {
        std::pair<uint64_t, uint8_t> l1_predict = l1_btb[i].predict(arch_instr.ip);
        std::pair<uint64_t, uint8_t> l2_predict = l2_btb[i].predict(arch_instr.ip);
        bool l1_hit = l1_predict.first != 0;
        bool l2_hit = l2_predict.first != 0;

        if (arch_instr.branch_taken) {
          thermometer_stats[arch_instr.ip].second++; // taken count
          if (l1_hit || l2_hit) {
            thermometer_stats[arch_instr.ip].first++; // hit count
          }

          if (l2_hit && !l1_hit) {
            IBTB_ENTRY invalidate_entry = l2_btb[i].invalidate_entry(arch_instr.ip);
            std::optional<IBTB_ENTRY> evicted_entry =
                l1_btb[i].insert(invalidate_entry.ip_tag, invalidate_entry.target, 1, invalidate_entry.branch_type,
                                 ooo_cpu[i]->belady_trace, invalidate_entry.temperature);

            if (evicted_entry.has_value()) {
              if (evicted_entry.value().ip_tag != 0) {
                l2_btb[i].insert(evicted_entry->ip_tag, evicted_entry->target, 1, evicted_entry->branch_type,
                                 ooo_cpu[i]->belady_trace, evicted_entry->temperature);
              }
            } else {
              l2_btb[i].insert(invalidate_entry.ip_tag, invalidate_entry.target, 1, invalidate_entry.branch_type,
                               ooo_cpu[i]->belady_trace, invalidate_entry.temperature);
            }
          } else if (!l1_hit && !l2_hit) {
            std::optional<IBTB_ENTRY> evicted_entry =
                l1_btb[i].insert(arch_instr.ip, arch_instr.branch_target, arch_instr.branch_taken,
                                 arch_instr.branch_type, ooo_cpu[i]->belady_trace, 0);
            if (evicted_entry.has_value()) {
              if (evicted_entry.value().ip_tag != 0) {
                l2_btb[i].insert(evicted_entry->ip_tag, evicted_entry->target, 1, evicted_entry->branch_type,
                                 ooo_cpu[i]->belady_trace, evicted_entry->temperature);
              }
            } else {
              l2_btb[i].insert(arch_instr.ip, arch_instr.branch_target, 1, arch_instr.branch_type,
                               ooo_cpu[i]->belady_trace, arch_instr.temperature);
            }
          }
        }
      }
    }
    ooo_cpu[i]->end_trace = false;
    traces[i]->rewind_trace();

    // extract temperature for each taken branch to fill branch_temperature
    for (const auto &entry : thermometer_stats) {
      uint64_t ip = entry.first;
      uint64_t hit_count = entry.second.first;
      uint64_t taken_count = entry.second.second;
      float temperature = taken_count > 0 ? (100.0 * hit_count / taken_count) : 0;

      if (temperature >= 80.0) {
        ooo_cpu[i]->branch_temperature[ip] = 2;
      } else if (temperature >= 50.0) {
        ooo_cpu[i]->branch_temperature[ip] = 1;
      } else {
        ooo_cpu[i]->branch_temperature[ip] = 0;
      }
    }
  }

#endif
  // simulation entry point
  bool warmup_finished = false;
  std::bitset<NUM_CPUS> simulation_complete;
  while (!simulation_complete.all()) {
    uint64_t elapsed_second = (uint64_t)(time(NULL) - start_time), elapsed_minute = elapsed_second / 60,
             elapsed_hour = elapsed_minute / 60;
    elapsed_minute -= elapsed_hour * 60;
    elapsed_second -= (elapsed_hour * 3600 + elapsed_minute * 60);

    for (auto op : operables) {
      try {
        op->_operate();
      } catch (champsim::deadlock &dl) {
        for (auto c : operables) {
          c->print_deadlock();
          std::cout << std::endl;
        }

        abort();
      }
    }
    std::sort(std::begin(operables), std::end(operables), champsim::by_next_operate());

    for (std::size_t i = 0; i < ooo_cpu.size(); ++i) {
      // read from trace or wrong path
      while (ooo_cpu[i]->instrs_to_read_this_cycle > 0) {
        if (ooo_cpu[i]->fetch_stall == 0) {
          ooo_cpu[i]->init_instruction(traces[i]->get(ooo_cpu[i]->end_trace));
        } else {
          ooo_cpu[i]->init_wrong_path_instruction();
        }
      }

      // heartbeat information
      if (show_heartbeat && (ooo_cpu[i]->num_retired >= ooo_cpu[i]->next_print_instruction)) {
        float cumulative_ipc = (1.0 * (ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr)) /
                               (ooo_cpu[i]->current_cycle - ooo_cpu[i]->begin_sim_cycle);
        float heartbeat_ipc = (1.0 * ooo_cpu[i]->num_retired - ooo_cpu[i]->last_sim_instr) /
                              (ooo_cpu[i]->current_cycle - ooo_cpu[i]->last_sim_cycle);

        std::cout << "Heartbeat CPU " << i << " instructions: " << ooo_cpu[i]->num_retired
                  << " cycles: " << ooo_cpu[i]->current_cycle;
        std::cout << " heartbeat IPC: " << heartbeat_ipc << " cumulative IPC: " << cumulative_ipc;
        std::cout << " (Simulation time: " << elapsed_hour << " hr " << elapsed_minute << " min " << elapsed_second
                  << " sec) " << std::endl;
        ooo_cpu[i]->next_print_instruction += STAT_PRINTING_PERIOD;

        ooo_cpu[i]->last_sim_instr = ooo_cpu[i]->num_retired;
        ooo_cpu[i]->last_sim_cycle = ooo_cpu[i]->current_cycle;
      }

      // check for warmup
      // warmup complete
      warmup_complete[i] = (ooo_cpu[i]->num_retired > warmup_instructions);
      if (std::all_of(std::begin(warmup_complete), std::end(warmup_complete), [](auto x) { return x; }) &&
          !warmup_finished) {
        finish_warmup();
        warmup_finished = true;
      }

      // simulation complete
      // If simulation_instructions is 0, run until end of trace
      bool instr_limit_reached = (simulation_instructions > 0) &&
                                 (ooo_cpu[i]->num_retired >= (ooo_cpu[i]->begin_sim_instr + simulation_instructions));
      if (warmup_finished && !simulation_complete[i] && (instr_limit_reached || ooo_cpu[i]->end_trace)) {
        simulation_complete.set(i);
        ooo_cpu[i]->finish_sim_instr = ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr;
        ooo_cpu[i]->finish_sim_cycle = ooo_cpu[i]->current_cycle - ooo_cpu[i]->begin_sim_cycle;

        std::cout << "Finished CPU " << i << " instructions: " << ooo_cpu[i]->finish_sim_instr
                  << " cycles: " << ooo_cpu[i]->finish_sim_cycle;
        std::cout << " cumulative IPC: " << ((float)ooo_cpu[i]->finish_sim_instr / ooo_cpu[i]->finish_sim_cycle);
        std::cout << " (Simulation time: " << elapsed_hour << " hr " << elapsed_minute << " min " << elapsed_second
                  << " sec) " << std::endl;

        print_btb_level_stats(i, ooo_cpu[i]->sim_stats.branches_stats[0], "L1BTB", ooo_cpu[i]->num_retired,
                              ooo_cpu[i]->begin_sim_instr);
        print_btb_level_stats(i, ooo_cpu[i]->sim_stats.branches_stats[1], "L2BTB", ooo_cpu[i]->num_retired,
                              ooo_cpu[i]->begin_sim_instr);
        print_l2_btb_when_l1_miss_stats(i, ooo_cpu[i]->num_retired, ooo_cpu[i]->begin_sim_instr);

        for (auto it = caches.rbegin(); it != caches.rend(); ++it)
          record_roi_stats(i, *it);
      }
    }
  }

  uint64_t elapsed_second = (uint64_t)(time(NULL) - start_time), elapsed_minute = elapsed_second / 60,
           elapsed_hour = elapsed_minute / 60;
  elapsed_minute -= elapsed_hour * 60;
  elapsed_second -= (elapsed_hour * 3600 + elapsed_minute * 60);

  std::cout << std::endl << "ChampSim completed all CPUs" << std::endl;
  if (NUM_CPUS > 1) {
    std::cout << std::endl << "Total Simulation Statistics (not including warmup)" << std::endl;
    for (uint32_t i = 0; i < NUM_CPUS; i++) {
      std::cout << std::endl
                << "CPU " << i << " cumulative IPC: "
                << (float)(ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr) /
                       (ooo_cpu[i]->current_cycle - ooo_cpu[i]->begin_sim_cycle);
      std::cout << " instructions: " << ooo_cpu[i]->num_retired - ooo_cpu[i]->begin_sim_instr
                << " cycles: " << ooo_cpu[i]->current_cycle - ooo_cpu[i]->begin_sim_cycle << std::endl;
      for (auto it = caches.rbegin(); it != caches.rend(); ++it)
        print_sim_stats(i, *it);
    }
  }

  std::cout << std::endl << "Region of Interest Statistics" << std::endl;
  for (uint32_t i = 0; i < NUM_CPUS; i++) {
    std::cout << std::endl
              << "CPU " << i
              << " cumulative IPC: " << ((float)ooo_cpu[i]->finish_sim_instr / ooo_cpu[i]->finish_sim_cycle);
    std::cout << " instructions: " << ooo_cpu[i]->finish_sim_instr << " cycles: " << ooo_cpu[i]->finish_sim_cycle
              << std::endl;
    for (auto it = caches.rbegin(); it != caches.rend(); ++it)
      print_roi_stats(i, *it);
  }

  for (auto it = caches.rbegin(); it != caches.rend(); ++it)
    (*it)->impl_prefetcher_final_stats();

  for (auto it = caches.rbegin(); it != caches.rend(); ++it)
    (*it)->impl_replacement_final_stats();

  print_dram_stats();
  print_branch_stats();

  // Clean up tracereaders
  for (auto trace : traces) {
    delete trace;
  }

  return 0;
}
