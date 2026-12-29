# Tests of the node core.
#   make -C port/core/tests [O=<folder of the build>] [JOBS=2]    all tests, JOBS programs at once
#   make -C port/core/tests soak      107,000 frames, 30 minutes of play, with rollback up to 12 deep
#   make -C port/core/tests slots     one test
#   make -C port/core/tests viewpair  4 consoles, New and Old, wide and classic: 12 games of 12,000 frames; needs build/ppu/wide
#   make -C port/core/tests saves     katam_save.c, after "make -C port/core save"
#   make -C port/core/tests lean O=<folder of a build with LEAN=1>
# It tests the build that is there and compiles nothing.
R := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
O ?= $(R)/build/core
JOBS ?= 2
export KATAM_CORE := $(abspath $(O))
export TMPDIR := $(R)/tmp/core
TESTS := rom reach slots cpu rollback solo draw save memory null past leave over bounds four held one_file room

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
held:     ; @node wide_held.js # what waits outside of the original view
one_file: ; @node one_file.js 1 # from KatamStartMenu() on
room:     ; @node room.js # from KatamStartRoom() on
soak:     ; @node rollback.js 9 107000 15 12
viewpair:
	@{ printf '%s 12000\n' 1 2 3 4 5 6; printf '%s 12000 pause\n' 11 12 13 14 15 16; } | xargs -P$(JOBS) -L1 node viewpair.js
	@node viewpair.js 1 6000 narrow | grep '^FAIL seed.*differ' || { echo 'FAIL: the control did not fail'; exit 1; } # must fail
saves:
	@node save_copy.js | tail -1 | grep '^ok' && node save_tutorial.js | tail -1 | grep '^ok'
	@node save_session.js | tail -1 | grep '^ok' && node save_session.js 5000 raw | tail -1 | grep '^ok'
lean:
	@node lean.js stores 1 20000 && node lean.js stores 1 20000 15 full && node lean.js stores 2 8000 0
	@node lean.js ring 1 20000 && node lean.js ring 2 20000 15 full && node lean.js ring 3 8000 0 && node lean.js rooms 150
	@for k in heap level end vram solid shape map1 map2 map3 demo; do node lean.js ring 1 4000 15 $$k | grep '^FAIL' || exit 1; done # must fail
	@node rollback.js 2 8000 15 12 | grep '^ok'
	@SNAP=lean node over.js | grep '^ok' && SNAP=lean node four.js 1 12000 15 cpu pause
.PHONY: all saves viewpair lean soak $(TESTS)
