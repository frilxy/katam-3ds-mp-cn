# The first pictures of the game's objects (see ppu_wide_ahead.h), and the node build of wide.mk with the
# functions of ahead_node.c for them. Through ../locked.sh:
#   make -f Makefile -f test/ahead.mk ahead-node    build/ppu/ahead
#   make -f Makefile -f test/ahead.mk ahead-table   build/ahead/ahead_table.h; needs ahead-node
A := $(B)/ahead
TABLE := $(R)/build/ahead/ahead_table.h
GFLAGS += -I$(dir $(TABLE))
.PHONY: ahead-node ahead-table
ahead-node:
	@$(MAKE) -f Makefile -f test/ahead.mk W=$(A) WIDEO="$(patsubst $(W)/%,$(A)/%,$(WIDEO)) $(A)/ahead_node.o" wide-node
$(A)/ahead_node.o: test/ahead_node.c ppu_wide_ahead.h
	@mkdir -p $(@D)
	@$(EMCC) $(GFLAGS) -I. -c $< -o $@
$(A)/ppu_wide_ahead.o: $(wildcard $(TABLE))
ahead-table:
	@mkdir -p $(dir $(TABLE))
	@WIDE_BUILD=build/ppu/ahead node test/ahead_table.js $(TABLE)
