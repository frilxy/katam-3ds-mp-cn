# The heaviest moments of the game, timed in a model of the console's processor.
#   make -C port/ctr/test/stress            every stored recording against its budget, less than a minute with JOBS=3
#   make -C port/ctr/test/stress LIB=file   the same with another game library than build/game3ds/libkatam.a
#   make -C port/ctr/test/stress tools      only builds model and game.elf
#   make -C port/ctr/test/stress restores   all memory after rollbacks, against the straight run: 28 parts, 50 minutes with JOBS=4
#                                           CONSOLES="0 1" only these; restores-control: what has to fail there, a minute
R    := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../../..)
B    ?= $(R)/build/stress
LIB  ?= $(R)/build/game3ds/libkatam.a
JOBS ?= 3
HERE := $(R)/port/ctr/test/stress
include $(R)/port/core/lean.mk
export TMPDIR := $(B)/tmp
export NODE_COMPILE_CACHE :=
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(B)/tmp)
T := /opt/devkitpro/devkitARM/bin/arm-none-eabi-
ARCH := -O2 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations -std=gnu11

all: tools
	@JOBS=$(JOBS) MODEL=$(B)/model ELF=$(B)/game.elf node $(HERE)/check.js
tools: $(B)/model $(B)/game.elf
$(B)/model: $(HERE)/model.c $(HERE)/cpu.h $(HERE)/thumb.h
	@clang -O3 -Wall -o $@ $< -lz
$(B)/game.elf: $(HERE)/guest.c $(R)/ctr/source/video_conv.c $(LIB) $(HERE)/Makefile
	@$(T)gcc $(ARCH) -mno-unaligned-access -I$(R)/ctr/source -c $(HERE)/guest.c -o $(B)/guest.o
	@$(T)gcc $(ARCH) -c $(R)/ctr/source/video_conv.c -o $(B)/conv.o
	@$(T)gcc $(ARCH) -nostartfiles -Wl,-Ttext=0x00100000,-e,guest_entry,--gc-sections,--no-enum-size-warning,--no-warnings $(KATAM_LEAN_LINK) \
	    $(B)/guest.o $(B)/conv.o $(LIB) -lm -o $@
restores restores-control: $(B)/restores $(B)/restores.elf
	@JOBS=$(JOBS) RESTORES=$(B)/restores ELF=$(B)/restores.elf node $(HERE)/restores.js $(if $(filter %-control,$@),control,$(CONSOLES))
$(B)/restores: $(HERE)/restores.c $(HERE)/model.c $(HERE)/cpu.h $(HERE)/thumb.h
	@clang -O3 -Wall -Wno-unused-function -o $@ $< -lz
$(B)/restores.elf: $(HERE)/restores_guest.c $(HERE)/guest.c $(B)/game.elf
	@$(T)gcc $(ARCH) -mno-unaligned-access -I$(R)/ctr/source -c $(HERE)/restores_guest.c -o $(B)/restores_guest.o
	@$(T)gcc $(ARCH) -nostartfiles -Wl,-Ttext=0x00100000,-e,guest_entry,--gc-sections,--no-enum-size-warning,--no-warnings $(KATAM_LEAN_LINK) \
	    $(B)/restores_guest.o $(B)/conv.o $(LIB) -lm -o $@
.PHONY: all tools restores restores-control
