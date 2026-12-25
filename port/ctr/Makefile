# Game + console layer for the New 3DS, as one static library.
#   make -C port/ctr            build/game3ds/libkatam.a
#   make -C port/ctr test       build/game3ds/test/test.3dsx, see test/main.c
#   make -C port/ctr test SAN=1   the same with alignment and NULL checks, in build/game3ds/san
#   make -C port/ctr diagtest   test/diag.3dsx: the same with port/diag linked in
#   make -C port/ctr layout     compare every struct with the original GBA build
# Shared sources are compiled in place; nothing is copied.

R     := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
PORT  := $(R)/third_party/katam-port
DEC   := $(R)/third_party/katam
WEB   := $(R)/build/web
HERE  := $(R)/port/ctr
# SAN=1: the test program with alignment and NULL checks, in a folder of its own.
O     := $(R)/build/game3ds$(if $(SAN),/san)
SCR   := $(R)/tmp/game3ds

# No temporary file may leave the project folder.
export TMPDIR := $(SCR)
export TMP := $(SCR)
export TEMP := $(SCR)
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(SCR) $(O))

T  := /opt/devkitpro/devkitARM/bin/arm-none-eabi-
CC := $(T)gcc
AS := $(T)as
AR := $(T)ar

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
# The GBA compiler pads every struct and union to 4 bytes. This makes gcc do
# the same, so layouts match by rule instead of by patching single structs.
# Bare-metal ARM gcc also shrinks enums to a byte; on the GBA they are 4 bytes.
LAYOUT := -mstructure-size-boundary=32 -fno-short-enums
# ARM11 does plain unaligned LDR/STR/LDRH in hardware when the kernel leaves
# SCTLR.U set, but the GBA gives other values for them, so generated code must
# never rely on it. See README.md, "Alignment".
ALIGN := -mno-unaligned-access
SEM := -std=gnu99 -fgnu89-inline -fno-strict-aliasing -fwrapv -funsigned-char -fno-math-errno
DEFINES := -DPORTABLE -DNONMATCHING -DUBFIX -DMODERN=1 -DPORT_GLOBAL_BASE=0x00100000u -D__3DS__
INC := -I$(HERE) -I$(WEB)/port-src/include -I$(WEB)/generated -I$(WEB)/port-src -I$(PORT) -I$(PORT)/platform -I$(R)/ctr/source -I$(R)/port
FORCE := -include port/prelude.h -include port/ram_symbols.h -include port/rom_data.h
WARN := -w -Werror=implicit-function-declaration
CFLAGS := -pipe -O2 -g $(ARCH) -mword-relocations $(LAYOUT) $(ALIGN) $(SEM) $(WARN) $(DEFINES) $(INC) $(FORCE) \
          -ffunction-sections -funwind-tables -MMD -MP -fno-eliminate-unused-debug-types

# src/main.c is included by port/core/katam_loop.c. port_asm.c is the web build's translation of the
# assembly functions that are linked here as they are.
GAME := $(filter-out %/src/main.c %/src/port_asm.c,$(shell find $(WEB)/port-src/src -name '*.c'))
ORIGC := $(WEB)/port-src/src/port_asm.c
GEN  := $(filter-out %/stubs.c,$(wildcard $(WEB)/generated/*.c))
# gba_layout_check.c asserts sizes measured without the padding rule above
# (struct BgCnt as 2 bytes; the GBA says 4). `make layout` checks more, and
# against the original build itself.
# main.c is included by port/core/katam_frame.c and m4a_mixer.c by sound.c; sound.c replaces audio*.c and
# port/ppu replaces ppu.c. bios.c and dma.c are included by guard.c.
PLAT := $(filter-out $(addprefix $(PORT)/platform/,gba_layout_check.c main.c m4a_mixer.c audio.c audio_out.c ppu.c bios.c dma.c),\
          $(wildcard $(PORT)/platform/*.c))
# katam_loop.c is included by gameloop.c. katam_core.c holds simulation state, so it counts as game.
CORE := $(addprefix $(R)/port/core/,katam_hash.c katam_frame.c)
SESSION := $(R)/port/core/katam_core.c
PPU  := $(addprefix $(R)/port/ppu/,ppu_fast.c ppu_capture.c ppu_port.c ppu_bench.c ppu_wide.c ppu_wide_game.c)
CTR  := $(filter-out %/gameloop.c,$(wildcard $(HERE)/*.c))
CTRS := $(wildcard $(HERE)/*.s)

# Functions with no C body: the original assembly runs as it is on the ARM11.
ORIG := $(addprefix $(DEC)/asm/,code_0802E57C.s prank.s shotzo.s sub_0800F044.s)
GLUE := ArcTan2 ObjectSetFunc ObjectSetBounds sub_0803E2B0 sub_08097E9C

obj = $(patsubst $(R)/%,$(O)/obj/%.o,$(1))
GAMEOBJS := $(call obj,$(GAME) $(GEN) $(SESSION) $(HERE)/gameloop.c)
ifneq ($(SAN),)
# The checks need C, so here the web build's translation stands in for the assembly.
CFLAGS += -fsanitize=alignment,null
ORIGOBJS := $(call obj,$(ORIGC))
$(ORIGOBJS): EXTRA := -U__3DS__
else
ORIGOBJS := $(call obj,$(ORIG))
endif
HOSTOBJS := $(call obj,$(PLAT) $(CORE) $(PPU) $(CTR) $(CTRS))
OBJS := $(GAMEOBJS) $(ORIGOBJS) $(HOSTOBJS)

# The shared sources in build/web can be regenerated at any time: read them under its lock.
# Calls itself once more with LOCKED=1 inside the lock.
ifndef LOCKED
# One at a time: each target is a make of its own, and two of them would write the same objects.
.NOTPARALLEL:
all test diagtest layout $(O)/libkatam.a: ; @$(R)/port/locked.sh $(MAKE) -C $(HERE) LOCKED=1 SAN=$(SAN) $@
else
all: $(O)/libkatam.a

$(O)/libkatam.a: $(OBJS)
	@rm -f $@
	@$(AR) rcs $@ $(OBJS)
	@echo "$@: $(words $(OBJS)) objects"

$(O)/obj/%.c.o: $(R)/%.c
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) $(EXTRA) -c $< -o $@ $(POST)

$(O)/obj/%.s.o: $(R)/%.s
	@mkdir -p $(@D)
	@$(CC) -pipe $(ARCH) -x assembler-with-cpp -c $< -o $@

# The game's own C variables that are not at a fixed GBA address are still part
# of the simulation. Gathering them in one section lets a snapshot take them all.
$(GAMEOBJS): POST = && $(T)objcopy --set-section-flags .bss=alloc,load,contents,data \
    --rename-section .bss=katam_state --rename-section .data=katam_state \
    --rename-section common_data=katam_state $@
$(GAMEOBJS): EXTRA += -fno-common

# The original assembly, made linkable; see veneers.awk.
$(O)/gen/symbols.inc: $(GAMEOBJS) $(HOSTOBJS) $(ORIG) $(HERE)/gen_symbols.py
	@mkdir -p $(@D)
	@python3 $(HERE)/gen_symbols.py $(DEC)/katam.elf $@ $(ORIG) -- $(GAMEOBJS) $(HOSTOBJS)
$(call obj,$(ORIG)): $(O)/obj/%.s.o: $(R)/%.s $(O)/gen/symbols.inc $(HERE)/veneers.awk
	@mkdir -p $(@D)
	@awk -v glue="$(GLUE)" -v symbols=$(O)/gen/symbols.inc -f $(HERE)/veneers.awk $< $< > $(O)/gen/$(notdir $<)
	@cd $(DEC) && $(AS) -g -mcpu=arm7tdmi -mthumb-interwork -I. $(O)/gen/$(notdir $<) -o $@

# The wide view puts functions of its own in front of these two; see port/ppu/ppu_wide_game.h.
$(call obj,$(WEB)/port-src/src/sprite.c): EXTRA += -DDisplaySprite=GameDisplaySprite -Dsub_081564D8=Game_sub_081564D8

# app.c times the drawing.
$(call obj,$(SESSION)): EXTRA += -DPortRenderFrame=CtrRenderFrame

# BGR555 is what app_framebuffer() promises.
$(call obj,$(PPU)): EXTRA := -DPPU_FORMAT=1 -DPPU_PORT_RGBA32=0

# The library with a small test program instead of the console shell: test/main.c.
# AUTOTEST: gbamap leaves address 0 unmapped, so the emulator reports every use of NULL.
CTRULIB := /opt/devkitpro/libctru
TESTOBJ := $(addprefix $(O)/test/,main.o gbamap.o gbamap_svc.o $(if $(SAN),ubsan.o))
TCFLAGS := -pipe -std=gnu11 -g -O2 $(ARCH) -mword-relocations -ffunction-sections -D__3DS__ -DAUTOTEST \
           -isystem $(CTRULIB)/include -I$(R)/ctr/source -I$(R)/probe -I$(R)/port/diag
$(O)/test/main.o: $(HERE)/test/main.c
$(O)/test/ubsan.o: $(HERE)/test/ubsan.c
$(O)/test/gbamap.o: $(R)/probe/gbamap.c
$(O)/test/gbamap_svc.o: $(R)/probe/gbamap_svc.s
$(TESTOBJ):
	@mkdir -p $(@D)
	@$(CC) $(TCFLAGS) -c $< -o $@
$(O)/test/test.elf: $(TESTOBJ) $(O)/libkatam.a
	@$(CC) -pipe -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections,--no-enum-size-warning,-Map,$(O)/test/test.map \
	    $^ -L$(CTRULIB)/lib -lctru -lm -o $@
	@$(T)size $@
test: $(O)/test/test.elf
	@/opt/devkitpro/tools/bin/3dsxtool $< $(O)/test/test.3dsx && echo "$(O)/test/test.3dsx"

# The same with the real diagnostics, to see what a report says about the game.
$(O)/test/main_diag.o: $(HERE)/test/main.c
	@mkdir -p $(@D)
	@$(CC) $(TCFLAGS) -DREAL_DIAG -c $< -o $@
diagtest: $(O)/test/main_diag.o $(filter-out %/main.o,$(TESTOBJ)) $(O)/libkatam.a
	@$(MAKE) -s -C $(R)/port/diag all
	@$(CC) -pipe -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections,--no-enum-size-warning \
	    $^ $(R)/build/diag/libdiag.a -L$(CTRULIB)/lib -lctru -lm -o $(O)/test/diag.elf
	@/opt/devkitpro/tools/bin/3dsxtool $(O)/test/diag.elf $(O)/test/diag.3dsx && echo "$(O)/test/diag.3dsx"

# The shared mixer with its render function renamed, so that sound.c can supply another.
$(O)/gen/m4a_mixer.c: $(PORT)/platform/m4a_mixer.c
	@mkdir -p $(@D)
	@sed 's/^void PortMixerRender(/static void SharedMixerRender(/' $< > $@
$(call obj,$(HERE)/sound.c): $(O)/gen/m4a_mixer.c
$(call obj,$(HERE)/sound.c): EXTRA := -I$(O)

# Every struct against the debug info of the original GBA build.
layout: $(call obj,$(GAME))
	@python3 $(HERE)/check_layout.py $(DEC)/katam.elf $^

endif

clean:
	rm -rf $(O)/obj $(O)/gen $(O)/test $(O)/libkatam.a

.PHONY: all test diagtest clean layout
ifdef LOCKED
-include $(OBJS:.o=.d)
endif
