# make -C ctr            build/ctr/katam.3dsx
# make -C ctr hosttest   run the tests on the host
# make -C ctr cia        build/ctr/katam.cia, to install with FBI
# make -C ctr autotest   build/ctr/auto/katam.3dsx: the same program driven by a script
#                        (test/autotest.c), for an emulator
# make -C ctr clean
#
# source/          no 3DS headers: also compiled and tested on the host
# source/console/  the 3DS side
DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
CTRULIB   ?= $(DEVKITPRO)/libctru
TOOLS     := $(DEVKITPRO)/tools/bin
MAKEROM    ?= ../third_party/makerom/makerom
BANNERTOOL ?= ../third_party/bannertool/bannertool
PYTHON     ?= python3
HOSTCC     ?= clang

TITLE   := Amazing Mirror 3DS
ABOUT   := Online co-op port. Bring your own ROM.
AUTHOR  := katam-3ds-mp
NAME    := katam

AUTO    ?=
OUT     := ../build/ctr$(if $(AUTO),/auto)
TMP     := ../tmp/ctr
META    := $(OUT)/meta

# Compilers put temporary files in $TMPDIR. Keep them inside the project.
export TMPDIR := $(abspath $(TMP))
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(TMP))

CC3DS   := $(DEVKITARM)/bin/arm-none-eabi-gcc

# Stand-ins, to be swapped for the real thing: make GAME_SRC=... EXTRA_OBJ=...
GAME_SRC ?= source/app_stub.c
NET_SRC  ?= source/net_fake.c
DIAG_SRC ?= source/diag_none.c
LINK_SRC ?= source/link_none.c
EXTRA_OBJ ?=
ID_SRC   ?= # sources behind EXTRA_OBJ, so that they count towards the build id

STANDINS := source/app_stub.c source/net_fake.c source/diag_none.c source/link_none.c
PURE    := $(filter-out $(STANDINS),$(wildcard source/*.c)) $(GAME_SRC) $(NET_SRC) $(DIAG_SRC) $(LINK_SRC)
CONSOLE := $(wildcard source/console/*.c)
HEADERS := $(wildcard source/*.h source/console/*.h) ../port/diag/diag.h
OBJ     := $(patsubst source/%.c,$(OUT)/obj/%.o,$(PURE) $(CONSOLE))

WARN    := -Wall -Wextra -Wshadow
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -std=gnu11 -g -O2 $(WARN) $(ARCH) -mword-relocations -ffunction-sections -ffile-prefix-map=$(abspath ..)=. -D__3DS__ \
           -isystem $(CTRULIB)/include -I$(OUT) -I../port/diag
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(OUT)/$(NAME).map
LIBS    := -L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm

ifneq ($(AUTO),)
CFLAGS  += -DAUTOTEST
OBJ     += $(OUT)/obj/autotest.o
$(OUT)/obj/autotest.o: test/autotest.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@
endif

.PHONY: all hosttest autotest cia clean FORCE
.DEFAULT_GOAL := all
all: $(OUT)/$(NAME).3dsx

autotest:
	@$(MAKE) --no-print-directory AUTO=1 all

# Players must run identical builds, so this is a hash of what goes into one.
# The file is only touched when the hash changes.
$(OUT)/build_id.h: FORCE
	@mkdir -p $(OUT)
	@$(PYTHON) tools/build_id.py $@ $(sort $(PURE) $(CONSOLE) $(HEADERS) $(ID_SRC)) Makefile
FORCE:

$(OUT)/obj/%.o: source/%.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/$(NAME).elf: $(OBJ) $(EXTRA_OBJ)
	$(CC3DS) $(LDFLAGS) $(OBJ) $(EXTRA_OBJ) $(LIBS) -o $@

$(META)/icon.png $(META)/banner.png $(META)/banner.wav: meta/make_art.py
	$(PYTHON) meta/make_art.py $(META)

$(OUT)/$(NAME).smdh: $(META)/icon.png Makefile
	$(TOOLS)/smdhtool --create "$(TITLE)" "$(ABOUT)" "$(AUTHOR)" $< $@

$(OUT)/$(NAME).3dsx: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(wildcard romfs/*)
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/$(NAME).smdh --romfs=romfs

cia: $(OUT)/$(NAME).cia

$(META)/banner.bnr: $(META)/banner.png $(META)/banner.wav
	$(BANNERTOOL) makebanner -i $(META)/banner.png -a $(META)/banner.wav -o $@

$(OUT)/$(NAME).cia: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(META)/banner.bnr meta/app.rsf $(wildcard romfs/*)
	$(MAKEROM) -f cia -o $@ -target t -exefslogo -elf $< -rsf meta/app.rsf \
		-icon $(OUT)/$(NAME).smdh -banner $(META)/banner.bnr -DAPP_ROMFS=romfs

HOSTFLAGS := -std=gnu11 -g -O1 $(WARN) -DFILES_FAULT -I../port/diag
hosttest:
	@mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all $(filter-out $(GAME_SRC) $(NET_SRC) $(DIAG_SRC) $(LINK_SRC),$(PURE)) $(STANDINS) test/test_main.c -o $(OUT)/host/test_main
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=thread source/audio_ring.c test/ring_threads.c -o $(OUT)/host/ring_threads
	$(OUT)/host/test_main $(TMP)
	$(OUT)/host/ring_threads
	$(PYTHON) test/check_tiles.py $(OUT)/host/test_main $(TOOLS)/tex3ds $(TMP)
	@rm -rf $(TMP)/*

clean:
	rm -rf $(OUT) $(TMP)

-include $(OBJ:.o=.d)
