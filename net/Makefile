# make -C net test          build with sanitizers and run every test
# make -C net mutants       prove the tests catch injected bugs
# make -C net test-server   sanitized bots against server/katam_server.py on loopback
# make -C net test-core     2-4 real game cores (build/core) online over bad links, in node: tests/core_net.js
# make -C net bot           optimised headless client: build/net/bot
# make -C net arm           compile everything for the New 3DS (objects only)
# FRAMES=3000 makes the simulation short; GAME sets the frames per bot game. Nothing is written outside the project.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
NET  := $(ROOT)/net
B    := $(ROOT)/build/net
export TMPDIR := $(ROOT)/tmp/net

CC   := clang
WARN := -std=c11 -Wall -Wextra -Werror -Wshadow
PED  := -Wpedantic
SAN  := -O2 -g -fsanitize=address,undefined -fno-sanitize-recover=all
DEVKITPRO ?= /opt/devkitpro
DKA  := $(DEVKITPRO)/devkitARM/bin/arm-none-eabi-
CTRU := $(DEVKITPRO)/libctru/include
ARM  := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -O2

CORE := proto rollback client session
SRC  := $(CORE:%=$(NET)/%.c)
HDR  := $(wildcard $(NET)/*.h $(NET)/tests/*.h $(ROOT)/ctr/source/pacing.*) $(NET)/Makefile
TESTS := test_proto test_rollback test_border test_client test_sim
FRAMES ?= 36000
PORT   ?= 27985
GAME   ?= 1200

.PHONY: all test mutants test-server test-core bot arm dirs
all: bot arm
dirs:
	@mkdir -p $(B)/arm $(B)/san $(TMPDIR)

$(B)/san/test_%: $(NET)/tests/test_%.c $(NET)/tests/relay.c $(SRC) $(HDR) | dirs
	$(CC) $(WARN) $(SAN) -o $@ $< $(NET)/tests/relay.c $(SRC)
$(B)/san/bot: $(NET)/tests/bot.c $(NET)/udp.c $(SRC) $(HDR) | dirs
	$(CC) $(WARN) $(SAN) -o $@ $(NET)/tests/bot.c $(NET)/udp.c $(SRC)
$(B)/bot: $(NET)/tests/bot.c $(NET)/udp.c $(SRC) $(HDR) | dirs
	$(CC) $(WARN) $(PED) -O2 -o $@ $(NET)/tests/bot.c $(NET)/udp.c $(SRC)
bot: $(B)/bot

# The core gets no libctru headers, which proves it does not need them.
$(B)/arm/udp.o: ARM += -D__3DS__ -I$(CTRU)
$(B)/arm/%.o: $(NET)/%.c $(HDR) | dirs
	$(DKA)gcc $(ARM) $(WARN) $(PED) -c -o $@ $<
arm: $(CORE:%=$(B)/arm/%.o) $(B)/arm/udp.o
	$(DKA)size $^

test: arm bot $(TESTS:%=$(B)/san/%)
	$(B)/san/test_proto
	$(B)/san/test_rollback
	$(B)/san/test_border
	$(B)/san/test_client
	$(B)/san/test_sim $(FRAMES)
	$(B)/san/test_sim 3000 queued
	@echo "net: all tests passed"

mutants: | dirs
	$(NET)/tests/mutants.sh $(NET) $(B)

test-server: $(B)/san/bot
	$(NET)/tests/server_test.sh $(ROOT) $(B)/san/bot $(PORT) $(GAME)

# Needs build/core (port/core) and the same emcc; the compiler's libraries are taken from build/emcache.
CORE_NET := net_io net_slots net_join net_recv net_update net_frame net_begin net_leave net_get relay_begin relay_in relay_tick relay_get
comma := ,
empty :=
space := $(empty) $(empty)
$(B)/core_net.js: $(NET)/tests/core_net.c $(NET)/tests/relay.c $(SRC) $(HDR) | dirs
	EM_CACHE=$(ROOT)/build/emcache emcc -O2 -std=gnu11 -Wall -Wextra -Werror -sENVIRONMENT=node -sMODULARIZE=1 --no-entry \
	    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32 -sEXPORTED_FUNCTIONS=$(subst $(space),$(comma),$(addprefix _,$(CORE_NET))) \
	    $(NET)/tests/core_net.c $(NET)/tests/relay.c $(SRC) -o $@
test-core: $(B)/core_net.js
	NODE_DISABLE_COMPILE_CACHE=1 node $(NET)/tests/core_net.js
