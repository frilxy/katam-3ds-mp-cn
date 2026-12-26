# Reference machine for comparing the port with the cartridge: build/reference/gba.js
#   make -C port/core/tests/reference
R := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../../..)
O := $(R)/build/reference
export TMPDIR := $(R)/tmp/core
export TMP := $(TMPDIR)
export TEMP := $(TMPDIR)
export EM_CACHE := $(R)/build/emcache
$(shell mkdir -p $(TMPDIR) $(O))

$(O)/gba.js: gba.c Makefile
	@emcc -O3 -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers $< -o $@ --no-entry -sENVIRONMENT=node \
	    -sMODULARIZE=1 -sEXPORT_NAME=createGba -sINITIAL_MEMORY=33554432 -sNODEJS_CATCH_EXIT=0 \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAPU32

# Both machines side by side through many scenes, with every load and store of ours checked. Fails on any
# difference and on any access to memory that the console does not have. About ten minutes.
#   KATAM_CORE=<absolute path> make scan      another build than build/core
scan: $(O)/gba.js
	@node scan_all.js
.PHONY: scan
