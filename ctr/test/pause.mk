# The name on the pause screens with the real game under node, see pause_test.js.
#   port/locked.sh make -C port/ppu -f ../../ctr/test/pause.mk
#   node ctr/test/pause_test.js
all: pause-node
include test/screens.mk
P := $(B)/pause
C := $(R)/ctr
PAUSEC := $(wildcard $(C)/source/ui/*.c $(C)/source/map/*.c) $(C)/source/nametag.c $(C)/test/pause_node.c
PAUSEO := $(patsubst $(C)/%.c,$(P)/%.o,$(PAUSEC)) $(P)/pause.o
PAUSE_EXPORTS := $(SCREEN_EXPORTS) PauseTestInit PauseTestAsk PauseTestDraw
pause-node: screens-node
	@$(MAKE) --no-print-directory -f ../../ctr/test/pause.mk W=$(S) $(P)/katam-wide.js
$(P)/pause.o: $(R)/port/ctr/pause.c $(C)/source/app.h
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -I$(C)/source -I$(R)/port/ctr -c $< -o $@
$(P)/%.o: $(C)/%.c $(wildcard $(C)/source/*.h $(C)/source/ui/*.h $(C)/source/map/*.h)
	@mkdir -p $(@D)
	@$(EMCC) -O2 -g0 -std=gnu11 -Wall -Wextra -DREAL_GAME -c $< -o $@
$(P)/katam-wide.js: $(SCREENO) $(WEBOBJ) $(PAUSEO)
	@$(EMCC) -O2 --profiling-funcs -Wl,--fatal-warnings -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 -sSTACK_SIZE=1048576 \
	    -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createCore --no-entry \
	    -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(PAUSE_EXPORTS))) \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32,HEAP32,UTF8ToString -sNODEJS_CATCH_EXIT=0 $^ -o $@
.PHONY: pause-node
