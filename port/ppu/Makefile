# Software PPU: tests, speed and ARM checks. Nothing is written outside build/ppu and tmp/ppu.
#   make test      fuzz (SEEDS states in 4 parts), recorded frames if there are any, unit tests
#   make bench     speed against the reference on this machine
#   make arm       compile for the New 3DS CPU
#   make sim       run the ARM build in a small interpreter: same picture? how many instructions?
#   make record    play the game under node (needs build/web and the ROM): compare picture and
#                  memory of every frame with the original build, and keep some frames in tmp/ppu
#   make coverage  which lines of ppu_fast.c and ppu_port.c the random states reach
#   make mutants   put bugs into ppu_fast.c one at a time; the tests must notice each
R      := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
B      := $(R)/build/ppu
T      := $(R)/tmp/ppu
export TMPDIR := $(T)
export TMP := $(T)
export TEMP := $(T)
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(B) $(T))
MAKEFLAGS += -j4

SEEDS  ?= 20000
FIRST  ?= 1
FRAMES ?= $(wildcard $(T)/*.rec)
KP     := $(R)/third_party/katam-port/platform
# Called directly, not through /usr/bin, whose wrapper may update a cache outside this folder.
CLT    := /Library/Developer/CommandLineTools
CC     := $(CLT)/usr/bin/clang -isysroot $(CLT)/SDKs/MacOSX.sdk
# A failing sanitizer must exit, not abort: macOS would write a crash report to the home folder.
export ASAN_OPTIONS := abort_on_error=0
export UBSAN_OPTIONS := abort_on_error=0
export TSAN_OPTIONS := abort_on_error=0
INC    := -I. -Itest -Itest/shim -I$(KP) -I$(R)/third_party/katam/include
# The platform files use anonymous GBA types and block comments with /* inside.
CF     := -std=gnu11 -g -Wall -Wextra -Wno-comment -Wno-sign-compare $(INC) -include test/shim/map.h
SAN    := -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
REFDEF := -DPortRenderFrame=RefRenderFrame -DgPortFramebuffer=RefFramebuffer \
          -DPortSetLayerMask=RefSetLayerMask -DgPortLayerMask=RefLayerMask -DgPortLayerForce=RefLayerForce \
          -DPortPpuStateSize=RefStateSize -DPortPpuStateSave=RefStateSave -DPortPpuStateLoad=RefStateLoad
OURS   := ppu_fast.c ppu_capture.c ppu_port.c ppu_bench.c test/test_ppu.c
HDRS   := $(wildcard *.h test/*.h test/shim/*.h test/shim/gba/*.h) Makefile

.PHONY: test bench arm sim coverage mutants clean fuzz1 fuzz2 fuzz3 fuzz4 unit unit-bgr race frames wide
test: fuzz1 fuzz2 fuzz3 fuzz4 unit unit-bgr race frames wide

PART = $(shell expr $(SEEDS) / 4)
fuzz1 fuzz2 fuzz3 fuzz4: fuzz%: $(B)/test_san
	$< fuzz $$(( $(FIRST) + ($* - 1) * $(PART) )) $(PART)
unit: $(B)/test_san
	$< unit
unit-bgr: $(B)/test_bgr
	$< unit
	$< fuzz 900000 5000
	@if [ -n "$(FRAMES)" ]; then $< frames $(FRAMES); fi
wide: $(B)/test_wide
	$< $(FIRST) 1500
race: $(B)/test_tsan
	$< unit
frames: $(B)/test_san
	@if [ -n "$(FRAMES)" ]; then $< frames $(FRAMES); else echo "no recorded frames in $(T)"; fi

bench: $(B)/test_fast
	$< bench $(FRAMES)

# The reference is compiled without sanitizers: it is only the yardstick.
$(B)/ref.o: $(KP)/ppu.c $(HDRS)
	$(CC) $(CF) -Wno-unused -O2 $(REFDEF) -c $< -o $@
$(B)/test_san: $(OURS) $(B)/ref.o $(HDRS)
	$(CC) $(CF) $(SAN) $(OURS) $(B)/ref.o -o $@
$(B)/test_bgr: $(OURS) $(B)/ref.o $(HDRS)
	$(CC) $(CF) $(SAN) -DPPU_FORMAT=1 $(OURS) $(B)/ref.o -o $@
$(B)/test_wide: ppu_wide.c ppu_fast.c test/test_wide.c $(HDRS)
	$(CC) -std=gnu11 -g -Wall -Wextra -I. -DPPU_FORMAT=1 $(SAN) ppu_wide.c test/test_wide.c -o $@
$(B)/test_tsan: $(OURS) $(B)/ref.o $(HDRS)
	$(CC) $(CF) -O1 -fsanitize=thread $(OURS) $(B)/ref.o -o $@
$(B)/test_fast: $(OURS) $(B)/ref.o $(HDRS)
	$(CC) $(CF) -O2 $(OURS) $(B)/ref.o -o $@

coverage: $(OURS) $(B)/ref.o $(HDRS)
	$(CC) $(CF) -O1 -fprofile-instr-generate -fcoverage-mapping $(OURS) $(B)/ref.o -o $(B)/test_cov
	LLVM_PROFILE_FILE=$(T)/fuzz.profraw $(B)/test_cov fuzz 1 2000
	$(CLT)/usr/bin/llvm-profdata merge $(T)/fuzz.profraw -o $(T)/fuzz.profdata
	$(CLT)/usr/bin/llvm-cov report $(B)/test_cov -instr-profile=$(T)/fuzz.profdata ppu_fast.c ppu_port.c ppu_capture.c
	$(CLT)/usr/bin/llvm-cov show $(B)/test_cov -instr-profile=$(T)/fuzz.profdata ppu_fast.c | grep -E '^ +[0-9]+\| +0\|' || true
	rm -rf $(T)/fuzz.prof* $(B)/test_cov*

mutants: $(B)/ref.o
	python3 test/mutants.py '$(CC) $(CF) -O1 -fsanitize=address -Wno-everything' $(B)/ref.o $(T)

DEVKITPRO ?= /opt/devkitpro
ARMCC  := $(DEVKITPRO)/devkitARM/bin/arm-none-eabi-gcc
ARMF   := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -std=gnu11 -Wall -Wextra
arm: $(B)/arm_O2.o $(B)/arm_O3.o $(B)/arm_capture.o $(B)/arm_bench.o $(B)/arm_port.o
	$(ARMCC:gcc=size) $^
$(B)/arm_O%.o: ppu_fast.c $(HDRS)
	$(ARMCC) $(ARMF) -O$* -c $< -o $@
$(B)/arm_port.o: ppu_port.c $(HDRS)
	$(ARMCC) $(ARMF) -O2 -Wno-comment -DPPU_PORT_RGBA32=0 $(INC) -c $< -o $@
$(B)/arm_%.o: ppu_%.c $(HDRS)
	$(ARMCC) $(ARMF) -O2 -c $< -o $@

OPT    ?= -O2
include test/node.mk
include test/wide.mk

sim: $(B)/armsim $(B)/sim$(OPT).elf
	$^ $(FRAMES)
$(B)/armsim: test/armsim.c ppu_fast.c ppu_capture.c ppu_bench.c $(HDRS)
	$(CC) -std=gnu11 -O2 -g0 -Wall -Wextra -Itest/shim -Itest -I. test/armsim.c ppu_fast.c ppu_capture.c ppu_bench.c -o $@
$(B)/sim$(OPT).elf: test/sim_guest.c ppu_fast.c $(HDRS)
	$(ARMCC) $(ARMF) $(OPT) -fno-tree-loop-distribute-patterns -nostdlib -nostartfiles -Wl,-Ttext=0x100000,-e,sim_entry test/sim_guest.c ppu_fast.c -lgcc -o $@

clean:
	rm -rf $(B)
