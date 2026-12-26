# The game core with ppu_wide_screens.c under node. Reads build/web, writes to build/ppu/screens.
# port/locked.sh make -C port/ppu -f test/screens.mk
all: screens-node
include Makefile
S := $(B)/screens
SCREENO := $(sort $(patsubst $(B)/wide/%,$(S)/%,$(WIDEO)) $(addprefix $(S)/,ppu_screen.o ppu_wide_screens.o screens_node.o))
SCREEN_EXPORTS := $(sort $(WIDE_EXPORTS) ScreensDraw ScreensUnknown ScreensFilled ScreensScene ScreensArt ScreensArtOf ScreensStart ScreensTrace ScreensLayout PpuPortCapture)
screens-node:
	@mkdir -p $(S)
	@$(MAKE) --no-print-directory -f test/screens.mk W=$(S) $(S)/katam-screens.js
	@echo "module.exports = require('./katam-screens.js');" > $(S)/katam-wide.js # for test/wide.js
$(S)/ppu_screen.o: ppu_screen.c ppu_fast.c $(HDRS)
	@$(EMCC) $(PFLAGS) -c $< -o $@
# Its two calls out go through screens_node.c, which notes what is drawn where.
$(S)/ppu_wide_screens.o: ppu_wide_screens.c $(HDRS) test/screens.mk
	@$(EMCC) $(GFLAGS) -DPPU_FORMAT=1 -DPpuWideAddSprites=ScreensAddSprites -DPpuWideAddSprite=ScreensAddSprite -Dppu_screen_draw=ScreensPaint -I. -c $< -o $@
$(S)/screens_node.o: test/screens_node.c $(HDRS)
	@$(EMCC) $(PFLAGS) -c $< -o $@
$(S)/katam-screens.js: $(SCREENO) $(WEBOBJ)
	@$(EMCC) -O2 --profiling-funcs -Wl,--fatal-warnings -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 -sSTACK_SIZE=1048576 \
	    -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createCore --no-entry \
	    -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(SCREEN_EXPORTS))) \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32,HEAP32,UTF8ToString -sNODEJS_CATCH_EXIT=0 $(SCREENO) $(WEBOBJ) -o $@
.PHONY: all screens-node
