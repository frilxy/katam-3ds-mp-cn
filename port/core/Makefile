# The game core under node.
#   make -C port/core           build/core/katam-core.js
#   make -C port/core test      see tests/
#   make -C port/core LEAN=1 O=<folder>    with the smaller snapshots of katam_lean.c as well, for tests/lean.js
#   make -C port/core layout    compare every struct with the original GBA build
R := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
WEB := $(R)/build/web
OBJ := $(WEB)/obj
PORT := $(R)/third_party/katam-port
O := $(R)/build/core
MAKEFLAGS += -j4
export TMPDIR := $(R)/tmp/core
export TMP := $(TMPDIR)
export TEMP := $(TMPDIR)
export EM_CACHE := $(R)/build/emcache
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(TMPDIR) $(O))

CC := emcc
MEM := -DPORT_GLOBAL_BASE=167772160u
CFLAGS := -O2 -g0 -std=gnu99 -fgnu89-inline -fno-strict-aliasing -fwrapv -funsigned-char \
    -Wno-everything -Werror=implicit-function-declaration -DPORTABLE -DNONMATCHING -DMODERN=1 $(MEM) \
    -I$(WEB)/port-src/include -I$(WEB)/generated -I$(WEB)/port-src -I$(PORT)/platform -I$(PORT) -I$(R)/port \
    -include port/prelude.h -include port/ram_symbols.h -include port/rom_data.h -MMD -MP

# port-src/src/main.c and platform/main.c are included by katam_loop.c and katam_frame.c.
SHARED := $(filter-out %/port-src/src/main.o %/platform/main.o %/platform/web/host_web.o \
    %/platform/web/audio_out_web.o %/platform/web/sram_web.o, \
    $(shell find $(OBJ) -name '*.o'))
# bios_math.c is included by platform/bios.c. katam_save.c is for programs around the game.
OWN := $(patsubst %.c,$(O)/%.o,$(filter-out bios_math.c katam_save.c,$(wildcard *.c)))
LEAN := 0
KATAM_LEAN_WRAP := EwramMalloc VramMalloc LZ77UnCompWram RLUnCompWram CpuSet CpuFastSet PortDmaSet sub_08001408 sub_0800A8C8 sub_0800A8F8
LEANLINK :=
EXPORTS := KatamSessionOver KatamHashRegionCount NodeHash NodeHashRegionName NodeBoot NodeWarp NodeLink NodeFramebuffer NodeVBlankBudget NodeOriginalSearch NodeSearchesStopped KatamStartSession KatamFrame KatamStateSize KatamStateSave \
    KatamStateLoad malloc free
comma := ,
space := $(subst ,, )
ifeq ($(LEAN),1)
CFLAGS += -DKATAM_LEAN=1
EXPORTS += NodeLeanSave NodeLeanLoad NodeLean NodeLeanMoved calloc
LEANLINK := $(addprefix -Wl$(comma)--wrap=,$(KATAM_LEAN_WRAP))
endif

all: $(O)/katam-core.js
$(O)/%.o: %.c
	@$(CC) $(CFLAGS) -c $< -o $@
$(O)/katam-core.js: $(OWN) $(SHARED) Makefile
	@$(CC) -O2 --profiling-funcs -Wl,--fatal-warnings $(LEANLINK) -Wl,-Map=$(O)/katam-core.map -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 \
	    -sSTACK_SIZE=1048576 -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createCore --no-entry \
	    -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(EXPORTS))) \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32,UTF8ToString -sNODEJS_CATCH_EXIT=0 $(OWN) $(SHARED) -o $@
	@python3 $(PORT)/tools/resolve_fnptr.py $(O)/katam-core.wasm $$(seq 1 4000) > $(O)/table.txt
# katam_save.c on its own, for tests/save_copy.js and save_images.js.
save: $(O)/save/katam-save.js
$(O)/save/katam-save.js: katam_save.c katam_save.h Makefile
	@mkdir -p $(@D)
	@$(CC) -O2 -std=c11 -Wall -Wextra -Werror --no-entry -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createSave \
	    -sEXPORTED_FUNCTIONS=_katam_save_files,_katam_save_copy_file,_katam_save_changed,_katam_save_repair,_katam_save_finish_tutorial,_malloc -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32 katam_save.c -o $@
# The same program with a hook on every memory access, copies included, for tests/memory.js and leaks.js.
BINARYEN ?= $(dir $(realpath $(shell command -v $(CC))))../libexec/binaryen/bin
$(O)/katam-scan.wasm: $(O)/katam-core.js
	@$(BINARYEN)/wasm-opt --llvm-memory-copy-fill-lowering --instrument-memory --enable-bulk-memory --enable-nontrapping-float-to-int \
	    --enable-sign-ext --enable-mutable-globals -g $(O)/katam-core.wasm -o $@
# The same program with a counter on every branch of the game's code, for tools/cover.py: EDGES=<folder> with any test.
GAME := $(filter-out %/main.c,$(wildcard $(WEB)/port-src/src/*.c))
COVERED := $(patsubst $(WEB)/port-src/src/%.c,$(O)/cover/%.o,$(GAME))
$(O)/cover/%.o: $(WEB)/port-src/src/%.c
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -O1 -fno-inline -gline-tables-only -fsanitize-coverage=trace-pc-guard,edge -c $< -o $@
$(O)/cover/cover.o: tools/cover.c
	@mkdir -p $(@D)
	@$(CC) -O2 -c $< -o $@
$(O)/cover/katam-core.js: $(COVERED) $(O)/cover/cover.o $(OWN) $(SHARED)
	@$(CC) -O1 -gline-tables-only -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 \
	    -sSTACK_SIZE=1048576 -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createCore --no-entry \
	    -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(EXPORTS))) \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32,UTF8ToString -sNODEJS_CATCH_EXIT=0 $(OWN) \
	    $(filter-out $(addprefix %/port-src/src/,$(notdir $(GAME:.c=.o))),$(SHARED)) \
	    $(COVERED) $(O)/cover/cover.o -o $@
	@python3 $(PORT)/tools/resolve_fnptr.py $(O)/cover/katam-core.wasm $$(seq 1 4000) > $(O)/cover/table.txt
cover: $(O)/cover/katam-core.js
-include $(OWN:.o=.d)
test: layout $(O)/katam-core.js $(O)/katam-scan.wasm
	@$(MAKE) -s -C tests O=$(O)
# Not linked: only the debug information counts.
LAYOUT := $(patsubst $(WEB)/port-src/src/%.c,$(O)/layout/%.o,$(shell find $(WEB)/port-src/src -name '*.c' ! -name port_asm.c))
$(O)/layout/%.o: $(WEB)/port-src/src/%.c
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -O0 -gdwarf-2 -fno-eliminate-unused-debug-types -c $< -o $@
layout: $(LAYOUT)
	@python3 $(R)/port/ctr/check_layout.py $(KATAM_DECOMP)/katam.elf $^
	@rm -rf $(O)/layout
.PHONY: all test layout cover save
