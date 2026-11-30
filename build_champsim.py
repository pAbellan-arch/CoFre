#!/usr/bin/env python3
"""
Build the ChampSim binaries used in the CoFre paper (HPCA'27 artifact).

Usage:
    ./build_champsim.py --preset {basic,extended,full}

    basic    -> Fig. 6                      (8 binaries)
    extended -> Figs. 6, 9 and 13           (13 binaries)
    full     -> Figs. 6, 9, 10, 12 and 13   (67 binaries)

For each configuration the script writes inc/defines.h and a ChampSim JSON
config (from the Zen4.json template), compiles, and copies the binary to
bin/<configuration name>. The list of built binaries is written to
bin/built_binaries.txt and the compiler output to compilation.log.
"""

import argparse
import subprocess
import sys
from pathlib import Path

# Settings shared by every configuration (Table I of the paper).
L1I_REPL = "lru_ghrp_btb"
L1I_PREFETCH = "no_instr"
L1D_PREFETCH = "ip_stride"
L2C_PREFETCH = "next_line"
LATENCY_EXTRA_L2_PREDICTION = 3  # L2 BTB hit takes 4 cycles
BTB_INSERT_LATENCY_L1 = 0
BTB_INSERT_LATENCY_L2 = 3        # only applied when inserting into the L2 BTB

# BTB geometries as (l1_sets, l1_ways, l2_sets, l2_ways).
BASE_GEOMETRY = (512, 3, 512, 15)
FIG12_GEOMETRIES = [
    (256, 4, 256, 12),   # C1
    (1024, 2, 1024, 7),  # C2
    (256, 3, 512, 7),    # C3
    (512, 3, 1024, 7),   # C4
    (512, 6, 1024, 13),  # C5
]
FIG10_EXTRA_WAY_GEOMETRY = (512, 3, 512, 16)  # LRU/PLRU with one more L2 way

# Policy -> replacement module and its parameters.
#   hotloop_th: frequency counter saturation value (LFU-Shift, CoFre)
#   bloom_size: CoFre bypass filter bits per set (0 disables the filter)
#   insert_l2:  insert new branches into the L2 BTB instead of the L1 BTB
#   thermometer_profiling: 0 = Init, 1 = Mid, 2 = Full profile
POLICIES = {
    'LRU': dict(repl='lru'),
    'LRU GHRP Bypass': dict(repl='lru', ghrp_bypass=True),
    'PLRU': dict(repl='plru'),
    'SRRIP': dict(repl='srrip'),
    'NRU': dict(repl='nru'),
    'DRRIP': dict(repl='drrip'),
    'LFU-Shift': dict(repl='hotloop', hotloop_th=15),
    'CoFre': dict(repl='ml_freq', hotloop_th=63, bloom_size=4, insert_l2=True),
    'CoFre_Coor': dict(repl='ml_freq', hotloop_th=63, bloom_size=0),
    'CoFre_AB': dict(repl='ml_freq', hotloop_th=63, bloom_size=0, insert_l2=True),
    'Thermometer (Init Profile)': dict(repl='thermometer', thermometer_profiling=0),
    'Thermometer (Mid Profile)': dict(repl='thermometer', thermometer_profiling=1),
    'Thermometer (Full Profile)': dict(repl='thermometer', thermometer_profiling=2),
}
# Fig. 10: frequency counter widths from 2 to 8 bits (HT = 2^bits - 1).
FIG10_LFU_SHIFT_HT = [3, 7, 31, 63, 127, 255]  # HT15 is the default LFU-Shift
FIG10_COFRE_HT = [3, 7, 15, 31, 127, 255]      # HT63 is the default CoFre
POLICIES.update({f'LFU-Shift HT{ht}': dict(repl='hotloop', hotloop_th=ht)
                 for ht in FIG10_LFU_SHIFT_HT})
POLICIES.update({f'CoFre HT{ht}': dict(repl='ml_freq', hotloop_th=ht, bloom_size=4, insert_l2=True)
                 for ht in FIG10_COFRE_HT})

FIG6_POLICIES = ['LRU', 'LRU GHRP Bypass', 'PLRU', 'SRRIP', 'NRU', 'DRRIP',
                 'LFU-Shift', 'CoFre']
FIG9_POLICIES = ['CoFre_Coor', 'CoFre_AB']  # plus LRU, LFU-Shift and CoFre
FIG13_POLICIES = ['Thermometer (Init Profile)', 'Thermometer (Mid Profile)',
                  'Thermometer (Full Profile)']  # plus LRU and CoFre
# Fig. 10 uses the Fig. 6 policies (in legend order) plus counter-width variants.
FIG10_POLICIES = ['LRU', 'PLRU', 'SRRIP', 'NRU', 'DRRIP', 'LFU-Shift',
                  'LRU GHRP Bypass', 'CoFre']
FIG10_VARIANTS = ([f'LFU-Shift HT{ht}' for ht in FIG10_LFU_SHIFT_HT] +
                  [f'CoFre HT{ht}' for ht in FIG10_COFRE_HT])
FIG10_EXTRA_WAY_POLICIES = ['LRU', 'PLRU']


def fig10_configs():
    return ([(p, BASE_GEOMETRY) for p in FIG10_POLICIES] +
            [(p, FIG10_EXTRA_WAY_GEOMETRY) for p in FIG10_EXTRA_WAY_POLICIES] +
            [(p, BASE_GEOMETRY) for p in FIG10_VARIANTS])


def preset_configs(preset):
    """Return the (policy, geometry) pairs of a preset."""
    policies = list(FIG6_POLICIES)
    if preset in ('extended', 'full'):
        policies += FIG9_POLICIES + FIG13_POLICIES
    configs = [(p, BASE_GEOMETRY) for p in policies]
    if preset == 'full':
        configs += [(p, g) for g in FIG12_GEOMETRIES for p in FIG6_POLICIES]
        configs += [c for c in fig10_configs() if c not in configs]
    return configs


def binary_name(policy, geometry):
    """Configuration name; it matches the config names in the paper results."""
    p = POLICIES[policy]
    repl = p['repl']
    l1s, l1w, l2s, l2w = geometry
    insert_l2 = p.get('insert_l2', False)

    name = (f"TWOLEVEL_L1BTB_{l1s}_{l1w}_{repl}_L2BTB_{l2s}_{l2w}_{repl}"
            f"_BP_tage_sc_l_wrong_path_exclusive_IBTB_ENTRY_UBT_1"
            f"_L1I_PF_{L1I_PREFETCH}_L1D_PF_{L1D_PREFETCH}_L2C_PF_{L2C_PREFETCH}_UP_P")
    if repl == 'ml_freq':
        name += "_P_ALWAYS_L2"
    if insert_l2:
        name += "_INS_L2"
    name += f"_INSL1-{BTB_INSERT_LATENCY_L1}_INSL2-{BTB_INSERT_LATENCY_L2}"
    name += f"_INS_DLY=L2:{BTB_INSERT_LATENCY_L2}" if insert_l2 else "_INS_IMM"
    if p.get('ghrp_bypass', False):
        name += "_GHRP_BYP"
    if repl in ('ml_freq', 'hotloop'):
        name += f"_HT{p['hotloop_th']}"
    if repl == 'ml_freq':
        name += f"_BS{p['bloom_size']}_CT0"
    if repl == 'thermometer':
        name += f"_TP_{p['thermometer_profiling']}"
    return name + "_DBG_None"


def defines_h(policy, geometry):
    """Content of inc/defines.h (compile-time configuration of the BTB)."""
    p = POLICIES[policy]
    repl = p['repl'].upper()
    l1s, l1w, l2s, l2w = geometry
    defines = [
        "MAX_INSTRUCTIONS_PER_BLOCK 8",
        f"LATENCY_EXTRA_L2_PREDICTION {LATENCY_EXTRA_L2_PREDICTION}",
        f"BTB_INSERT_LATENCY_L2 {BTB_INSERT_LATENCY_L2}",
        f"L1BTB_SETS {l1s}", f"L1BTB_WAYS {l1w}", f"L1BTB_REPL {repl}",
        f"L2BTB_SETS {l2s}", f"L2BTB_WAYS {l2w}", f"L2BTB_REPL {repl}",
        "BTB_ENTRY IBTB_ENTRY",
    ]
    if repl == 'ML_FREQ':  # CoFre
        defines += ["USE_ML_FREQ",
                    f"HOTLOOP_THRESHOLD {p['hotloop_th']}",
                    "CONF_THRESHOLD 3",
                    f"BLOOM_SIZE {p['bloom_size']}",
                    "CLEAR_THRESHOLD 0"]
    elif repl == 'HOTLOOP':  # LFU-Shift
        defines += ["USE_HOTLOOP", f"HOTLOOP_THRESHOLD {p['hotloop_th']}"]
    elif repl == 'THERMOMETER':
        defines += ["USE_THERMOMETER",
                    f"THERMOMETER_PROFILING {p['thermometer_profiling']}"]
    if p.get('insert_l2', False):
        defines.append("INSERT_L2")
    if p.get('ghrp_bypass', False):
        defines.append("GHRP_BYPASS")
    return "".join(f"#define {d}\n" for d in defines)


def config_json(geometry):
    """Write the ChampSim JSON configuration and return its path."""
    l1s, l1w, l2s, l2w = geometry
    path = Path("generated_configs") / f"L1BTB_{l1s}_{l1w}_L2BTB_{l2s}_{l2w}_tage_sc_l_wrong_path_1.json"
    path.parent.mkdir(exist_ok=True)
    content = (Path("Zen4.json").read_text()
               .replace("BTB_IMPLEMENTATION", "twolevel_ibtb_ittage")
               .replace("BRANCH_PREDICTOR", "tage_sc_l")
               .replace("L1I_REPL", L1I_REPL)
               .replace("L1I_PREFETCH", L1I_PREFETCH)
               .replace("L1D_PREFETCH", L1D_PREFETCH)
               .replace("L2C_PREFETCH", L2C_PREFETCH))
    path.write_text(content)
    return path


def build(policy, geometry, log):
    """Compile one configuration into bin/<name>. Returns True on success."""
    name = binary_name(policy, geometry)
    print(f"Building {policy} {geometry}: {name}", flush=True)
    log.write(f"\n===== {name}\n")
    log.flush()

    Path("inc/defines.h").write_text(defines_h(policy, geometry))
    json_path = config_json(geometry)
    for cmd in ("make clean", f"./config.sh {json_path}", "make -j",
                f"cp bin/champsim bin/{name}"):
        if subprocess.run(cmd, shell=True, stdout=log, stderr=log).returncode != 0:
            print(f"ERROR: '{cmd}' failed, see compilation.log")
            return False
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--preset', required=True, choices=['basic', 'extended', 'full'])
    args = parser.parse_args()

    configs = preset_configs(args.preset)
    print(f"Preset '{args.preset}': {len(configs)} configurations")

    built = []
    with open("compilation.log", "w") as log:
        for policy, geometry in configs:
            if not build(policy, geometry, log):
                sys.exit(1)
            built.append(binary_name(policy, geometry))

    Path("bin/built_binaries.txt").write_text("\n".join(built) + "\n")
    print(f"Built {len(built)} binaries, listed in bin/built_binaries.txt")


if __name__ == "__main__":
    main()
