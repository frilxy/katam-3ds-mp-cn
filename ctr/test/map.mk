# Tests and pictures of the live map. From ctr/:
#   make -f test/map.mk ROM=path/to/rom.gba          run the tests
#   make -f test/map.mk ROM=... pictures             contact sheets in build/shots/map_*.png
#   make -f test/map.mk console      build/ctr/map_test.3dsx: compares every pixel on the bottom
#                                    screen, in an emulator or on a console, and measures the time
#   make -f test/map.mk run          builds that and runs it in the emulator
# Needs the headless build of the game: port/core/tests/core.js and build/core.
ROM    ?= $(firstword $(wildcard ../decomp/baserom.gba))
HOSTCC ?= clang
TMP    ?= ../tmp/ctr-map
STATES := $(TMP)/states
SRC    := $(wildcard source/map/*.c) source/ui/zh.c
ALL    := test/map_test.c $(filter-out source/map/map.c,$(SRC)) source/nametag.c
FLAGS  := -std=gnu11 -g -DMAP_TEST -Wall -Wextra -Wshadow
export TMPDIR := $(abspath $(TMP))
export ASAN_OPTIONS := abort_on_error=0

DEVKITPRO ?= /opt/devkitpro
CTRULIB   ?= $(DEVKITPRO)/libctru
ARCH      := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
SHOW      := test/map_ctr.c source/console/video.c source/picture.c source/video_conv.c source/nametag.c

.PHONY: test pictures console run clean
test: $(TMP)/map_test $(TMP)/map_cost $(STATES)/done
	$(TMP)/map_test "$(ROM)" $(STATES)
	$(TMP)/map_cost "$(ROM)" $(STATES)

pictures: $(TMP)/map_test $(STATES)/done
	@mkdir -p $(TMP)/pic ../build/shots
	$(TMP)/map_test "$(ROM)" $(STATES) $(TMP)/pic
	for k in near far world; do python3 ../port/core/tools/ppm2png.py ../build/shots/map_$$k.png $(TMP)/pic/$${k}_*.ppm || exit 1; done
	python3 ../port/core/tools/ppm2png.py ../build/shots/map_original.png $(TMP)/pic/original_*.ppm
	python3 ../port/core/tools/ppm2png.py ../build/shots/map_other.png $(TMP)/pic/note_*.ppm $(TMP)/pic/opening.ppm $(TMP)/pic/title.ppm

$(TMP)/map_test: $(ALL) $(SRC) $(wildcard source/map/*.h) test/map_view.h
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all $(ALL) -o $@

$(TMP)/map_cost: $(TMP)/map_test
	$(HOSTCC) $(FLAGS) -O2 -DCOST_ONLY -Wno-unused-function -fno-vectorize -fno-slp-vectorize $(ALL) -o $@

$(STATES)/done: test/map_states.js
	@mkdir -p $(STATES)
	KATAM_ROM="$(abspath $(ROM))" ../port/locked.sh node test/map_states.js $(STATES)
	@touch $@

console: ../build/ctr/map_test.3dsx
../build/ctr/map_test.3dsx: $(SHOW) source/console/map_draw.c $(SRC) $(wildcard source/map/*.h) test/map_view.h
	@mkdir -p $(TMP) ../build/ctr
	$(DEVKITPRO)/devkitARM/bin/arm-none-eabi-gcc -std=gnu11 -O2 -Wall -Wextra -Wshadow $(ARCH) -mword-relocations -D__3DS__ \
		-I../port/diag -isystem $(CTRULIB)/include -specs=3dsx.specs -Wl,--no-enum-size-warning $(SHOW) $(SRC) \
		-L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm -o $(TMP)/map_test.elf
	$(DEVKITPRO)/tools/bin/3dsxtool $(TMP)/map_test.elf $@

run: console $(STATES)/done
	../tools/azahar.sh -t 120 -p $(STATES)/s01.bin:3ds/katam/map_state.bin -r 3ds/katam/map_test.txt -u END ../build/ctr/map_test.3dsx

clean:
	rm -rf $(TMP)
