# Tests of the node core.
#   make -C port/core/tests [O=<folder of the build>] [JOBS=2]    all tests, JOBS programs at once
#   make -C port/core/tests soak      107,000 frames, 30 minutes of play, with rollback up to 12 deep
#   make -C port/core/tests slots     one test
# It tests the build that is there and compiles nothing.
R := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
O ?= $(R)/build/core
JOBS ?= 2
export KATAM_CORE := $(abspath $(O))
export TMPDIR := $(R)/tmp/core
TESTS := rom reach slots cpu rollback solo draw save memory null past leave over bounds four

all:
	@printf '%s\n' $(TESTS) | xargs -P$(JOBS) -I{} sh -c 'MAKEFLAGS= $(MAKE) -s --no-print-directory O=$(KATAM_CORE) {} || { echo "FAILED: {}"; exit 1; }' && echo "all $(words $(TESTS)) tests passed"
rom:      ; @node rom.js | grep -E '^(ok|FAIL)' | grep '^ok' # the full list: node rom.js
reach:    ; @node lag.js 1 8000
slots:    ; @node slots.js 1 12000
cpu:      ; @node slots.js 2 12000 15 cpu
rollback: ; @node rollback.js 2 8000 15 12
solo:     ; @node rollback.js 1 8000 0 12
draw:     ; @node draw.js 1 4000
save:     ; @node save.js 1
memory:   ; @node memory.js 1 8000 15
null:     ; @node null.js
past:     ; @node past.js 2 8000 15
leave:    ; @node leave.js
over:     ; @node over.js
bounds:   ; @node bounds.js
four:     ; @node four.js 1 12000 15 cpu pause
soak:     ; @node rollback.js 9 107000 15 12
.PHONY: all soak $(TESTS)
