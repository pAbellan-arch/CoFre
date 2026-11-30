#ifndef GHRP2_H
#define GHRP2_H

#include <cstdint>
#include <iostream>
#include <vector>
struct ENTRY_GHRP {
  uint64_t signature = 0;
  uint64_t ip_block = 0;
  bool dead = false;
};
class ghrp_predTable_2bit {
public:
  int counter_max;
  int counter_min;
  int counter_width = 2;
  int pred_index_bits, pred_table_entries, pred_tables;
  bool table_update_flag = false;
  uint64_t last_set;
  uint64_t global_path_history = 0;
  uint64_t glob_shift_main = 4;
  int signature_bits = 16;

  std::vector<std::vector<int>> tables;

  ghrp_predTable_2bit(int _pred_index_bits, int _pred_tables) {
    pred_index_bits = _pred_index_bits;
    pred_tables = _pred_tables;

    pred_table_entries = 1 << pred_index_bits;
    counter_max = (1 << counter_width) - 1;
    counter_min = 0;

    tables = std::vector<std::vector<int>>(pred_tables, std::vector<int>(pred_table_entries, 0));
  }

  int get_table_index(uint64_t signature, int table) {
    uint64_t x1;
    x1 = fi(signature, table);
    uint64_t x2 = x1 & ((1 << pred_index_bits) - 1);
    uint64_t x3 = (x2 & ((1 << pred_index_bits) - 1));
    return x3;
  }
  void block_is_dead(uint64_t signature, bool dead) {

    for (int t = 0; t < pred_tables; t++) {
      if (dead) {
        if (tables[t][get_table_index(signature, t)] < counter_max) {
          tables[t][get_table_index(signature, t)]++;
        }
      } else {
        if (tables[t][get_table_index(signature, t)] > counter_min && table_update_flag == true) {
          tables[t][get_table_index(signature, t)]--;
        }
      }
    }
  }
  bool majorityVote(uint64_t signature, int threshold) {
    int vote = 0;
    for (int t = 0; t < pred_tables; t++) {
      if (tables[t][get_table_index(signature, t)] > threshold) {
        vote++;
      }
    }
    return vote >= ((float)pred_tables / 2.0);
  }
  uint64_t make_signature(uint64_t ip) {

    uint64_t mixed = ip ^ global_path_history;
    return mixed & ((1 << signature_bits) - 1);
  }
  void update_path_history(uint64_t ip) {
    global_path_history <<= glob_shift_main;
    global_path_history = global_path_history | ((ip >> 2) & 7);
  }
  void repeatCheck(uint64_t ip) {

    uint64_t ip_block = ip >> 6;

    if (last_set == ip_block) {
      table_update_flag = false;
    } else {
      table_update_flag = true;
    }

    last_set = ip_block;
  }

  uint64_t mix(uint64_t a, uint64_t b, uint64_t c, int t) {
    a -= b;
    a -= c;
    a ^= (c >> (13 + t));
    b -= c;
    b -= a;
    b ^= (a << (8 + t));
    c -= a;
    c -= b;
    c ^= (b >> (13 + t));
    a -= b;
    a -= c;
    a ^= (c >> (12 + t));
    b -= c;
    b -= a;
    b ^= (a << (16 + t));
    c -= a;
    c -= b;
    c ^= (b >> (5 + t));
    a -= b;
    a -= c;
    a ^= (c >> (3 + t));
    b -= c;
    b -= a;
    b ^= (a << (10 + t));
    c -= a;
    c -= b;
    c ^= (b >> (15 + t));
    return c;
  }
  uint64_t f1(uint64_t x, int t) {
    uint64_t fone = mix(0xfeedface, 0xdeadb10c, x, t);
    return fone;
  }
  uint64_t f2(uint64_t x, int t) {
    uint64_t ftwo = mix(0xc001d00d, 0xfade2b1c, x, t);
    return ftwo;
  }
  uint64_t fi(uint64_t x, int t) {
    uint64_t ind = (f1(x, t)) + (f2(x, t));
    return ind;
  }

  ~ghrp_predTable_2bit() {}
};

#endif
