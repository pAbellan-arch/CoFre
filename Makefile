# =============================================================================
# Compilation Flags
# =============================================================================
# For debug with sanitizers: comment Release lines and uncomment Debug lines
# NOTE: sanitizers are NOT compatible with -static

# Release
CXXFLAGS += --std=c++17 -Wall -O3
LDFLAGS  += -static

# Debug with sanitizers (uncomment these and comment Release lines above)
# CXXFLAGS += --std=c++17 -Wall -g -O0 #-fno-omit-frame-pointer -Wall -Wextra  #-fsanitize=address,undefined
# LDFLAGS  += #-fsanitize=address,undefined

CPPFLAGS += -Iinc -I. -Ibtb/common

# =============================================================================
# Targets
# =============================================================================
.PHONY: all clean configclean

cppsrc := $(wildcard src/*.cc)

# Generated configuration makefile contains:
#  - $(module_dirs)
#  - Each module's compilation flags
#  - Each module's source files, appended to $(cppsrc)
#  - $(executable_name), if specified
-include _configuration.mk

executable_name ?= bin/champsim

all: $(executable_name)

clean:
	find src $(module_dirs) -name '*.o' -delete
	find src $(module_dirs) -name '*.d' -delete

configclean: clean
	$(RM) inc/champsim_constants.h src/core_inst.cc inc/cache_modules.inc inc/ooo_cpu_modules.inc _configuration.mk

exec_obj := $(cppsrc:.cc=.o)
$(exec_obj): CPPFLAGS += -MMD -MP

$(executable_name): $(exec_obj)
	@mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

-include $(wildcard src/*.d) $(foreach dir,$(module_dirs),$(wildcard $(dir)/*.d))

