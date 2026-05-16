# Build the in-proc-plugin example end-to-end.
#
#   make            -- build everything
#   make run        -- build + run the demo
#   make clean      -- remove build artefacts

CC      ?= cc
CFLAGS   = -Wall -Wextra -O0 -g -std=c11 \
           -I../../fss-runtime-c/include \
           -I.

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  SO_EXT := dylib
  SO_FLAGS := -dynamiclib -undefined dynamic_lookup
else
  SO_EXT := so
  SO_FLAGS := -shared -fPIC
endif

RUNTIME_SRCS := ../../fss-runtime-c/src/bag.c \
                ../../fss-runtime-c/src/basics.c \
                ../../fss-runtime-c/src/tlm-fields.c \
                ../../fss-runtime-c/src/orchestration.c \
                ../../fss-runtime-c/src/discovery.c

BUILD := build

all: $(BUILD)/orchestrator \
     $(BUILD)/cpu_plugin.$(SO_EXT) \
     $(BUILD)/mem_plugin.$(SO_EXT)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/orchestrator: orchestrator.c $(RUNTIME_SRCS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -ldl

$(BUILD)/cpu_plugin.$(SO_EXT): cpu_plugin.c $(RUNTIME_SRCS) | $(BUILD)
	$(CC) $(CFLAGS) $(SO_FLAGS) -fPIC -o $@ $^

$(BUILD)/mem_plugin.$(SO_EXT): mem_plugin.c $(RUNTIME_SRCS) | $(BUILD)
	$(CC) $(CFLAGS) $(SO_FLAGS) -fPIC -o $@ $^

run: all
	./$(BUILD)/orchestrator ./$(BUILD)/cpu_plugin.$(SO_EXT) \
	                        ./$(BUILD)/mem_plugin.$(SO_EXT)

clean:
	rm -rf $(BUILD)

.PHONY: all run clean
