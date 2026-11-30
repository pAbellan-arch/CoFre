#include <cstdio>
#include <string>

#include "instruction.h"

class tracereader {
protected:
  FILE *trace_file = NULL;
  uint8_t cpu;
  std::string cmd_fmtstr;
  std::string decomp_program;
  std::string trace_string;

public:
  tracereader(const tracereader &other) = delete;
  tracereader(uint8_t cpu, std::string _ts);
  virtual ~tracereader();
  void open(std::string trace_string);
  void close();

  template <typename T> ooo_model_instr read_single_instr(bool &end_trace);

  virtual ooo_model_instr get(bool &end_trace) = 0;
  virtual void rewind_trace(); // pabellan: para poder resetar la traza sin tener que leerla entera (profiling & belady)
};

tracereader *get_tracereader(std::string fname, uint8_t cpu, bool is_cloudsuite);
