# The game core with the wide view under node. Reads build/web, writes to build/ppu/wide.
# Run through port/locked.sh.
WEB  := $(R)/build/web
CORE := $(R)/port/core
W    := $(B)/wide
EMCC := emcc
export EM_CACHE := $(R)/build/emcache
export NODE_DISABLE_COMPILE_CACHE := 1
WEBOBJ := $(shell find $(WEB)/obj -name '*.o' ! -path '*/platform/ppu.o' ! -path '*/port-src/src/main.o' \
    ! -path '*/platform/main.o' ! -name 'host_web.o' ! -name 'audio_out_web.o' ! -name 'sram_web.o' ! -path '*/src/sprite.o' ! -path '*/src/hud.o' ! -path '*/src/level.o')
# bios_math.c is included by platform/bios.c.
COREC  := $(filter-out bios_math.c,$(notdir $(wildcard $(CORE)/*.c)))
WIDEO  := $(addprefix $(W)/core/,$(COREC:.c=.o)) $(addprefix $(W)/,sprite.o hud.o level.o wide_list.o ppu_port.o ppu_wide_game.o ppu_fast.o ppu_capture.o ppu_wide.o ppu_wide_screens.o ppu_screen.o ppu_wide_around.o ppu_paints.o wide_node.o)
GFLAGS := -O2 -g0 -std=gnu99 -fgnu89-inline -fno-strict-aliasing -fwrapv -funsigned-char -Wno-everything \
    -Werror=implicit-function-declaration -DPORTABLE -DNONMATCHING -DMODERN=1 -DPORT_GLOBAL_BASE=167772160u \
    -I$(WEB)/port-src/include -I$(WEB)/generated -I$(WEB)/port-src -I$(KP) -I$(KP)/.. -I$(R)/port \
    -include port/prelude.h -include port/ram_symbols.h -include port/rom_data.h
PFLAGS := -O2 -g0 -std=gnu11 -Wall -Wextra -DPPU_FORMAT=1 -I.
RENAME := -DDisplaySprite=GameDisplaySprite -Dsub_081564D8=Game_sub_081564D8 -DDrawToOamBuffer=GameDrawToOamBuffer
# The test build has one more function in front, which can leave out all sprites.
TESTFRONT := -DDisplaySprite=WideDisplaySprite -Dsub_081564D8=Wide_sub_081564D8
WIDE_EXPORTS := KatamSessionOver KatamHashRegionCount NodeHash NodeHashRegionName NodeBoot NodeWarp NodeFramebuffer KatamStartSession KatamStartRoom KatamRoomColour WideTestSheens WideTestPalette \
    KatamFrame KatamStateSize KatamStateSave KatamStateLoad malloc free WideTestInit WideTestSet WideTestRule WideTestWorld WideTestNoPieces WideTestNoCover WideTestGround WideTestFront \
    WideTestPicture WideTestStats WideTestClassic WideTestCompare WideTestWorldPicture WideTestRedraw WideTestRoom WideTestHud WideTestNoSprites WideTestSprites WideTestFar WideTestFarSize WideTestFarMap WideTestScene WideTestSceneSize WideTestNoteList WideTestForget WideTestAlwaysList WideTestList WideTestDrawn WideTestBottom WideTestIsRoom WideTestPieces WideTestRoomCells PpuPortCapture WideTestGlide WideTestGlideOffset
empty :=
space := $(empty) $(empty)
comma := ,

wide-node: $(W)/katam-wide.js
$(W)/core/%.o: $(CORE)/%.c
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -c $< -o $@
$(W)/sprite.o: $(WEB)/port-src/src/sprite.c
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) $(RENAME) -c $< -o $@
# A session always goes by the wide picture. The tests can switch that off.
$(W)/level.o: $(WEB)/port-src/src/level.c $(CORE)/wide_rule.h $(CORE)/wide_rect.h
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -DgPortSession=gWideTestSession -c $< -o $@
$(W)/wide_list.o: test/wide_list.c
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -c $< -o $@
$(W)/hud.o: test/wide_hud.c $(WEB)/port-src/src/hud.c
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -c $< -o $@
$(W)/ppu_port.o $(W)/ppu_wide_game.o $(W)/ppu_wide_screens.o $(W)/ppu_wide_around.o $(W)/ppu_paints.o: $(W)/%.o: %.c $(HDRS)
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) $(EXTRA) -DPPU_FORMAT=1 -DPPU_WIDE_TEST $(TESTFRONT) -I. -c $< -o $@
$(W)/ppu_fast.o $(W)/ppu_capture.o $(W)/ppu_wide.o $(W)/ppu_screen.o: $(W)/%.o: %.c ppu_fast.c $(HDRS)
	@mkdir -p $(@D)
	@$(EMCC) $(PFLAGS) -c $< -o $@
$(W)/ppu_wide_game.o $(W)/arm/ppu_wide_game.o: $(CORE)/wide_rect.h
$(W)/wide_node.o: test/wide_node.c $(HDRS)
	@$(EMCC) $(PFLAGS) -c $< -o $@
$(W)/ppu_wide_around.o $(W)/arm/ppu_wide_around.o: EXTRA := -I$(R)/build/ahead
$(W)/ppu_wide_around.o $(W)/arm/ppu_wide_around.o: $(wildcard $(R)/build/ahead/around_table.h)
$(W)/katam-wide.js: $(WIDEO) $(WEBOBJ)
	@$(EMCC) -O2 --profiling-funcs -Wl,--fatal-warnings -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 -sSTACK_SIZE=1048576 \
	    -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createCore --no-entry \
	    -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(WIDE_EXPORTS))) \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32,HEAP32,UTF8ToString -sNODEJS_CATCH_EXIT=0 $(WIDEO) $(WEBOBJ) -o $@
# The same with a hook on every memory access, for SCAN=1.
BINARYEN ?= $(dir $(realpath $(shell command -v $(EMCC))))../libexec/binaryen/bin
$(W)/katam-wide-scan.wasm: $(W)/katam-wide.js
	@$(BINARYEN)/wasm-opt --instrument-memory --enable-bulk-memory --enable-nontrapping-float-to-int \
	    --enable-sign-ext --enable-mutable-globals -g $(W)/katam-wide.wasm -o $@
wide-scan: $(W)/katam-wide-scan.wasm
# The cycle model: node test/wide_record.js FILE, then make wide-sim SCENES=FILE.
SCENES ?= $(wildcard $(T)/*.scenes)
wide-sim: $(B)/armsim $(B)/sim_wide$(OPT).elf
	$(B)/armsim -wide $(B)/sim_wide$(OPT).elf $(R)/third_party/katam/baserom.gba $(SCENES)
$(B)/sim_wide$(OPT).elf: test/sim_wide.c ppu_wide.c ppu_fast.c $(HDRS)
	$(ARMCC) $(ARMF) $(OPT) -DPPU_FORMAT=1 -fno-tree-loop-distribute-patterns -nostdlib -nostartfiles -Wl,-Ttext=0x100000,-e,sim_entry test/sim_wide.c ppu_wide.c -lgcc -o $@
# The same for all that a frame costs outside the game: capture, self-check, noting the sprites.
CTRF := -O2 -g0 $(ARMF) -mword-relocations -mstructure-size-boundary=32 -fno-short-enums -mno-unaligned-access \
    -std=gnu99 -fgnu89-inline -fno-strict-aliasing -fwrapv -funsigned-char -w -DPORTABLE -DNONMATCHING -DMODERN=1 \
    -DPORT_GLOBAL_BASE=0x00100000u -D__3DS__ -DPPU_FORMAT=1 -DPPU_PORT_RGBA32=0 -DPPU_WIDE_SIM -I$(R)/port/ctr \
    -I$(WEB)/port-src/include -I$(WEB)/generated -I$(WEB)/port-src -I$(KP)/.. -I$(KP) -I$(R)/ctr/source -I$(R)/port -I. \
    -include port/prelude.h -include port/ram_symbols.h -include port/rom_data.h
SIMO := $(addprefix $(W)/arm/,ppu_fast.o ppu_wide.o ppu_capture.o ppu_port.o ppu_wide_game.o ppu_wide_screens.o ppu_screen.o ppu_wide_around.o ppu_paints.o sim_frame.o video_conv.o)
wide-frame-sim: $(B)/armsim $(W)/arm/frame.elf
	$(B)/armsim -frame $(W)/arm/frame.elf $(R)/third_party/katam/baserom.gba $(SCENES)
$(W)/arm/frame.elf: $(SIMO)
	@$(ARMCC) $(ARMF) -nostartfiles -Wl,-Ttext=0x100000,-e,sim_entry $^ -o $@
# The model knows no floating point registers.
$(W)/arm/ppu_screen.o: EXTRA := -mgeneral-regs-only
$(W)/arm/ppu_fast.o $(W)/arm/ppu_wide.o $(W)/arm/ppu_capture.o $(W)/arm/ppu_screen.o: $(W)/arm/%.o: %.c ppu_fast.c $(HDRS)
	@mkdir -p $(@D)
	@$(ARMCC) $(ARMF) -O2 -DPPU_FORMAT=1 $(EXTRA) -c $< -o $@
$(W)/arm/ppu_port.o $(W)/arm/ppu_wide_game.o $(W)/arm/ppu_wide_screens.o $(W)/arm/ppu_wide_around.o $(W)/arm/ppu_paints.o: $(W)/arm/%.o: %.c $(HDRS)
	@mkdir -p $(@D)
	@$(ARMCC) $(CTRF) $(EXTRA) -c $< -o $@
$(W)/arm/video_conv.o: $(R)/ctr/source/video_conv.c
	@mkdir -p $(@D)
	@$(ARMCC) $(ARMF) -O2 -mword-relocations -I$(R)/ctr/source -c $< -o $@
$(W)/arm/sim_frame.o: test/sim_frame.c $(HDRS)
	@mkdir -p $(@D)
	@$(ARMCC) $(CTRF) $(EXTRA) -c $< -o $@
.PHONY: wide-node wide-scan wide-sim wide-frame-sim
