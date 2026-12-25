# The node build of the game with both renderers in it. Flags as in katam-port's Makefile.
# Needs build/web, made by port/setup.sh. Reads objects from there and writes only to build/ppu.
WEB     := $(R)/build/web
EMCC    := $(R)/build/emsdk/upstream/emscripten/emcc
export EM_CACHE := $(R)/build/emcache
export NODE_DISABLE_COMPILE_CACHE := 1
ROM     ?= $(R)/third_party/katam/baserom.gba
NFRAMES ?= 12000
export SEED ?= 1
EMINC   := -I$(WEB)/port-src/include -I$(WEB)/generated -I$(KP) -I.
EMFLAGS := -O2 -std=gnu99 -fgnu89-inline -fno-strict-aliasing -fwrapv -funsigned-char -Wno-everything \
           -DPORTABLE -DNONMATCHING -DMODERN=1 -DPORT_GLOBAL_BASE=167772160u $(EMINC) \
           -include port/prelude.h -include port/ram_symbols.h -include port/rom_data.h

$(B)/node/katam.js: ppu_fast.c ppu_capture.c ppu_port.c test/record_web.c $(HDRS) test/node.mk $(WEB)/katam-node.wasm
	mkdir -p $(B)/node
	$(EMCC) $(EMFLAGS) -DPortRenderFrame=FastRenderFrame -c ppu_port.c -o $(B)/node/ppu_port.o
	$(EMCC) $(EMFLAGS) $(REFDEF) -c $(KP)/ppu.c -o $(B)/node/ref.o
	$(EMCC) -O2 -std=gnu11 -Wall -I. -c ppu_fast.c -o $(B)/node/ppu_fast.o
	$(EMCC) -O2 -std=gnu11 -Wall -I. -c ppu_capture.c -o $(B)/node/ppu_capture.o
	$(EMCC) -O2 -std=gnu11 -Wall -I. -c test/record_web.c -o $(B)/node/record_web.o
	$(EMCC) -O2 -Wl,--fatal-warnings -sASYNCIFY -sASYNCIFY_STACK_SIZE=32768 -sGLOBAL_BASE=167772160 \
	  -sINITIAL_MEMORY=201326592 -sALLOW_MEMORY_GROWTH=0 -sSTACK_SIZE=1048576 \
	  -sEXPORTED_FUNCTIONS=_main,_PortSetKeys,_PortRomLoaded,_PortSetStateTrace,_PpuPortCounts,_malloc \
	  -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32 -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createKatam \
	  $(shell find $(WEB)/obj -name '*.o' ! -path '*platform/ppu.o') \
	  $(B)/node/ppu_port.o $(B)/node/ref.o $(B)/node/ppu_fast.o $(B)/node/ppu_capture.o $(B)/node/record_web.o -o $@

.PHONY: record theirs ours
theirs: $(B)/node/katam.js
	node test/play.js $< "$(ROM)" $(NFRAMES) $(B)/theirs$(SEED).log reference
ours: $(B)/node/katam.js
	node test/play.js $< "$(ROM)" $(NFRAMES) $(B)/ours$(SEED).log $(T)/game$(SEED).rec
record: theirs ours
	cmp $(B)/theirs$(SEED).log $(B)/ours$(SEED).log
	@echo "picture and memory equal in every one of $$(grep -c '^f ' $(B)/ours$(SEED).log) frames"
