# The parts of the ROM that the menu reads first: source/rom_ranges.c. From ctr/:
#   make -f test/ranges.mk          makes the table anew and tests it. After every change to what the menu
#                                   draws or plays
#   make -f test/ranges.mk run      loads the ROM with the program's own threads, in the emulator
#   make -f test/ranges.mk check    only tests it: fails if the menu reads anything outside it
# Needs `make -C ../port/ctr soundhost` and node.
ROM       ?= $(firstword $(wildcard ../third_party/katam/baserom.gba))
HOSTCC    ?= clang
PYTHON    ?= python3
BINARYEN  ?= $(dir $(realpath $(shell command -v emcc)))../libexec/binaryen/bin
WORK      := ../tmp/ctr-ranges
HOST      := ../build/game3ds/host/katam-core.wasm
STANDINS  := source/app_stub.c source/stub/app_wide_stub.c source/net_fake.c source/diag_none.c source/link_none.c
MENU      := test/ranges_ui.c ../port/core/katam_save.c $(filter-out $(STANDINS) source/net_real.c source/net_none.c source/rom_ranges.c,$(wildcard source/*.c)) \
             $(wildcard source/map/*.c source/ui/*.c) $(STANDINS)
HEADERS   := $(wildcard source/*.h source/*/*.h) test/ui_test.c test/ranges_seen.h
FLAGS     := -std=gnu11 -g -O1 -w -DFILES_FAULT -I../port/diag
export TMPDIR := $(abspath $(WORK))
export PYTHONDONTWRITEBYTECODE := 1
export ASAN_OPTIONS := abort_on_error=0
$(shell mkdir -p $(WORK)/obj $(WORK)/ui)

.PHONY: all table check run
all: table
	@$(MAKE) --no-print-directory -f test/ranges.mk check

table: $(WORK)/art.txt $(WORK)/sound.txt
	@$(PYTHON) test/ranges.py $(ROM) $^ source/rom_ranges.c

$(WORK)/art.txt: $(WORK)/seen $(ROM)
	$(WORK)/seen $(ROM) $(WORK)/ui $@ > $(WORK)/seen.log || { tail -3 $(WORK)/seen.log; exit 1; }

DRAWING := test/ranges_ui.c $(wildcard source/map/*.c source/ui/*.c)
SEEN := $(patsubst %.c,$(WORK)/obj/%.o,$(notdir $(DRAWING)))
vpath %.c $(sort $(dir $(DRAWING)))
$(WORK)/obj/%.o: %.c $(HEADERS) test/ranges.mk
	@$(HOSTCC) $(FLAGS) -fsanitize=thread -c $< -o $@
$(WORK)/seen: $(SEEN) $(filter-out $(DRAWING),$(MENU)) test/ranges_seen.c # not linked with the library of -fsanitize=thread
	$(HOSTCC) $(FLAGS) $^ source/rom_ranges.c -o $@

$(WORK)/sound.wasm: $(HOST)
	$(BINARYEN)/wasm-opt --llvm-memory-copy-fill-lowering --instrument-memory --enable-bulk-memory --enable-nontrapping-float-to-int \
		--enable-sign-ext --enable-mutable-globals -g $< -o $@
$(WORK)/sound.txt: $(WORK)/sound.wasm test/ranges_sound.js $(ROM)
	node test/ranges_sound.js $(ROM) $< $@

$(WORK)/check: $(MENU) source/rom_ranges.c $(HEADERS) test/ranges_seen.c
	$(HOSTCC) $(FLAGS) -DRANGES_CHECK -fsanitize=address $(MENU) source/rom_ranges.c test/ranges_seen.c -o $@

check: $(WORK)/check
	@$(PYTHON) test/ranges.py $(ROM)
	@$(WORK)/check $(ROM) $(WORK)/ui > $(WORK)/check.log 2>&1 || { grep -m12 "ERROR\|#[0-9]\|did not" $(WORK)/check.log; echo "FAIL the menu reads outside source/rom_ranges.c: make -f test/ranges.mk"; exit 1; }
	@tail -2 $(WORK)/check.log
	@node test/ranges_sound.js $(ROM)

# The loader alone. On a console it also needs 3ds/katam/other.gba, see test/romload_ctr.c.
DEVKITPRO ?= /opt/devkitpro
CTRULIB   ?= $(DEVKITPRO)/libctru
../build/ctr/romload_test.3dsx: test/romload_ctr.c source/console/romload.c source/romread.c source/roms.c source/sha1.c source/rom_ranges.c $(HEADERS)
	@mkdir -p $(@D)
	$(DEVKITPRO)/devkitARM/bin/arm-none-eabi-gcc -std=gnu11 -O2 -Wall -Wextra -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations -D__3DS__ \
		-isystem $(CTRULIB)/include -specs=3dsx.specs test/romload_ctr.c source/romread.c source/roms.c source/sha1.c source/rom_ranges.c -L$(CTRULIB)/lib -lctru -lm -o $(WORK)/romload.elf
	$(DEVKITPRO)/tools/bin/3dsxtool $(WORK)/romload.elf $@

run: ../build/ctr/romload_test.3dsx
	@$(PYTHON) -c "import sys; d = bytearray(open(sys.argv[1], 'rb').read()); d[0x180010] ^= 1; open(sys.argv[2], 'wb').write(d)" $(ROM) $(WORK)/other.gba
	../tools/azahar.sh -t 200 -d 3ds/katam/romload.txt -p $(ROM):3ds/katam/katam.gba -p $(WORK)/other.gba:3ds/katam/other.gba \
		-r 3ds/katam/romload.txt -u END ../build/ctr/romload_test.3dsx
