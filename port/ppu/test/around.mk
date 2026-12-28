# What lies around the small rooms (see ppu_wide_around.h).
#   make -f Makefile -f test/around.mk around-table   build/ahead/around_table.h, about 15 minutes in two processes.
#       Reads only the ROM: without ../locked.sh, others would have to wait for it.
#   ../locked.sh make -f Makefile -f test/around.mk around-check   the table in the real code, all rooms
AROUND := $(R)/build/ahead/around_table.h
AN     := $(B)/around
.PHONY: around-table around-check
around-table:
	@mkdir -p $(dir $(AROUND)) $(AN)
	@node test/around_table.js $(AN)/part0.json 0 2 & other=$$!; node test/around_table.js $(AN)/part1.json 1 2 && wait $$other
	@node test/around_table.js $(AROUND) join $(AN)/part0.json $(AN)/part1.json
$(AN)/around.js: ppu_wide_around.c ppu_wide_around.h test/around_node.c $(AROUND)
	@mkdir -p $(AN)
	@$(EMCC) $(GFLAGS) -DPPU_WIDE_TEST -Wall -I. -I$(dir $(AROUND)) ppu_wide_around.c test/around_node.c -o $@ --no-entry \
	    -sGLOBAL_BASE=167772160 -sINITIAL_MEMORY=201326592 -sENVIRONMENT=node -sMODULARIZE=1 -sEXPORT_NAME=createAround \
	    -sEXPORTED_FUNCTIONS=_AroundRoom,_AroundCell,_AroundOwn,_AroundSolid,_malloc -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16
around-check: $(AN)/around.js
	@node test/around_check.js $(AN)
