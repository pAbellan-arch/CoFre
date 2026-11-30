/*
 * This file implements a two-level Branch Target Buffer (BTB), a Return Address
 * Stack (RAS), and a one-level indirect target branch prediction.
 */

#include "../common/belady_bp.h"
#include "../common/drrip.h"
#include "../common/ibtb.h"
#include "../common/ittage_64KB.h"
#include "../common/lru.h"
#include "../common/nru.h"
#include "../common/plru.h"
#include "../common/ras.h"
#include "../common/srrip.h"
#include "../common/thermometer.h"
#include "ooo_cpu.h"
#ifdef USE_HOTLOOP
#include "../common/hotloop.h"
#endif

#ifdef USE_ML_FREQ
#include "../common/ml_freq.h"
#endif

IBTB l1_btb[NUM_CPUS];
IBTB l2_btb[NUM_CPUS];

my_predictor *l2_ind[NUM_CPUS];       // ITTAGE 64KB
RAS<32, 4096> ras[NUM_CPUS];          // RAS with 32 entries

void O3_CPU::initialize_btb() {
  std::cout << std::dec;
  std::cout << "L1BTB sets: " << L1BTB_SETS << " ways: " << L1BTB_WAYS << std::endl;
  std::cout << "L2BTB sets: " << L2BTB_SETS << " ways: " << L2BTB_WAYS << std::endl;
  std::cout << "L1BTB: " << L1BTB_SETS * L1BTB_WAYS << "-entry\n";
  std::cout << "L2BTB: " << L2BTB_SETS * L2BTB_WAYS << "-entry\n";
#ifdef USE_ML_FREQ
  std::shared_ptr<Repl> repl1 = std::make_shared<ML_FREQ>(L1BTB_SETS, L1BTB_WAYS);
  std::shared_ptr<Repl> repl2 = repl1; // ML_FREQ comparte la misma instancia para L1 y L2
  l1_btb[cpu].initialize(repl1, 1, L1BTB_SETS, L1BTB_WAYS);
  l2_btb[cpu].initialize(repl2, 2, L2BTB_SETS, L2BTB_WAYS);
#else

  std::unique_ptr<Repl> repl1 = std::make_unique<L1BTB_REPL>(L1BTB_SETS, L1BTB_WAYS);
  std::unique_ptr<Repl> repl2 = std::make_unique<L2BTB_REPL>(L2BTB_SETS, L2BTB_WAYS);
  l1_btb[cpu].initialize(std::move(repl1), 1, L1BTB_SETS, L1BTB_WAYS);
  l2_btb[cpu].initialize(std::move(repl2), 2, L2BTB_SETS, L2BTB_WAYS);
#endif

  this->cpu_class_l1_btb = l1_btb[cpu].get_class();
  this->cpu_class_l2_btb = l2_btb[cpu].get_class();

  std::cout << "ITTAGE 64KiB\n";
  l2_ind[cpu] = new my_predictor();
  std::cout << "RAS 32-entry\n";
  ras[cpu].initialize();
}

std::pair<uint64_t, uint8_t> O3_CPU::btb_prediction(uint64_t ip, uint8_t lvl) {

  if (lvl == 1) {
    auto btb_pred = l1_btb[cpu].predict(ip);
    if (btb_pred.first == 0 && btb_pred.second == BRANCH_INFO_ALWAYS_TAKEN) {
      return std::make_pair(0, false); // no prediction for this IP
    }
    if (btb_pred.second == BRANCH_INFO_INDIRECT) {
      uint64_t ittage_target = l2_ind[cpu]->predict_brindirect(ip);
      if (ittage_target == 0) {
        assert(0 && "CONFIRMED: BTB has entry but ITTAGE returns 0 -> btb_hit_l1 will be 0");
      }
      return std::make_pair(ittage_target, true);
    } else if (btb_pred.second == BRANCH_INFO_RETURN) {
      uint64_t ras_target = ras[cpu].predict();
      if (ras_target == 0) {
        // RAS returned 0 (capacity issue), but BTB has entry
        // Return BTB target to maintain btb_hit=1, even if prediction is wrong
        return std::make_pair(btb_pred.first, true);
      }
      return std::make_pair(ras_target, true);
    } else {
      return std::make_pair(btb_pred.first, btb_pred.second != BRANCH_INFO_CONDITIONAL);
    }
  } else {
    auto btb_pred = l2_btb[cpu].predict(ip);
    if (btb_pred.first == 0 && btb_pred.second == BRANCH_INFO_ALWAYS_TAKEN) {
      return std::make_pair(0, false); // no prediction for this IP
    }
    if (btb_pred.second == BRANCH_INFO_INDIRECT) {
      uint64_t ittage_target = l2_ind[cpu]->predict_brindirect(ip);
      if (ittage_target == 0) {
        assert(0 && "L2 BTB has entry but ITTAGE returns 0");
      }
      return std::make_pair(ittage_target, true);
    } else if (btb_pred.second == BRANCH_INFO_RETURN) {
      uint64_t ras_target = ras[cpu].predict();
      if (ras_target == 0) {
        // RAS returned 0 (capacity issue), but BTB has entry
        // Return BTB target
        return std::make_pair(btb_pred.first, true);
      }
      return std::make_pair(ras_target, true);
    } else {
      return std::make_pair(btb_pred.first, btb_pred.second != BRANCH_INFO_CONDITIONAL);
    }
  }
}

void O3_CPU::update_btb(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type) {

  if (!this->wrong_path) {
    l2_ind[cpu]->update_brindirect(ip, branch_type, taken, branch_target);
    l2_ind[cpu]->fetch_history_update(ip, branch_type, taken, branch_target);
    ras[cpu].update(ip, branch_target, taken, branch_type);
  }
  // Only update btb predictors, the btb is handle by de ooo_cpu.cc
}

void O3_CPU::prefetch_btb(uint64_t ip, uint64_t branch_target, uint8_t taken, uint8_t branch_type) {
  l1_btb[cpu].update(ip, branch_target, taken, branch_type, this->branch_temperature[ip]);
}