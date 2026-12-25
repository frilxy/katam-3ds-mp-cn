# make -C ctr game       the whole thing: build/ctr/katam-full.3dsx and katam-full.cia
# make -C ctr            build/ctr/katam.3dsx: the shell with a test pattern as the game
# make -C ctr cia        build/ctr/katam.cia, to install with FBI
# make -C ctr hosttest   run the tests on the host
# make -C ctr nettest    several copies of the multiplayer code against the real server, on the host
# make -C ctr autotest   build/ctr/auto/katam.3dsx: the same program driven by a script
#                        (test/autotest.c), for an emulator. GAME=1 for the real game,
#                        NET_SRC=source/net_fake.c for made-up players
# make -C ctr clean
#
# source/          no 3DS headers: also compiled and tested on the host
# source/console/  the 3DS side
DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
CTRULIB   ?= $(DEVKITPRO)/libctru
TOOLS     := $(DEVKITPRO)/tools/bin
MAKEROM    ?= ../third_party/makerom/makerom
BANNERTOOL ?= ../third_party/bannertool/bannertool
PYTHON     ?= python3
HOSTCC     ?= clang

TITLE   := Kirby & the Amazing Mirror
ABOUT   := $(TITLE)\nMultiplayer Port
AUTHOR  := nyannurs
GAME    ?= # 1 = the real game
AUTO    ?= # 1 = driven by a script
NAME    := katam$(if $(GAME),-full)

# Only a release has the title ID and name of the app, and a version that rises
# with every build, so that it installs over the one before. The other builds
# are a separate app. tools/check_cia.py checks this.
KIND    := $(if $(GAME),$(if $(AUTO),test,release),test)
ifeq ($(KIND),release)
UNIQUE_ID := 0xFB5E3
CODE      := CTR-H-AMMP
VERSION    = $(shell $(PYTHON) tools/next_version.py meta/version.txt $(OUT)/build_id.h)
else
UNIQUE_ID := 0xFB5E4
CODE      := CTR-H-AMMT
TITLE     := Mirror test build
VERSION   := 0
endif

OUT     := ../build/ctr$(if $(AUTO),/auto)
TMP     := ../tmp/ctr
ART     := ../build/ctr/banner
BANNER  ?= 3d# or flat

# Compilers put temporary files in $TMPDIR. Keep them inside the project.
export TMPDIR := $(abspath $(TMP))
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(TMP))

CC3DS   := $(DEVKITARM)/bin/arm-none-eabi-gcc

# The real game is a library made by port/ctr. It needs the GBA memory map of probe/.
GAMELIB := ../build/game3ds/libkatam.a
ifneq ($(GAME),)
GAME_SRC  :=
NET_SRC   ?= source/net_none.c
EXTRA_OBJ := $(OUT)/obj/map/gbamap.o $(OUT)/obj/map/gbamap_svc.o $(GAMELIB)
ID_SRC    := ../probe/gbamap.c ../probe/gbamap.h ../probe/gbamap_svc.s $(OUT)/game.a
endif

# Parts with a stand-in: make GAME_SRC=... EXTRA_OBJ=...
GAME_SRC ?= source/app_stub.c
NET_SRC  ?= source/net_real.c
DIAG_SRC ?= source/diag_none.c
LINK_SRC ?= source/link_none.c
EXTRA_OBJ ?=
ID_SRC   ?= # sources behind EXTRA_OBJ, so that they count towards the build id

NETDIR  := ../net
NETLIB  := $(addprefix $(NETDIR)/,proto.c rollback.c client.c session.c udp.c)
NETUSED := $(if $(filter source/net_real.c,$(NET_SRC)),$(NETLIB))

STANDINS := source/app_stub.c source/net_fake.c source/diag_none.c source/link_none.c
SHARED  := $(filter-out $(STANDINS) source/net_real.c source/net_none.c,$(wildcard source/*.c))
PURE    := $(SHARED) $(GAME_SRC) $(NET_SRC) $(DIAG_SRC) $(LINK_SRC)
CONSOLE := $(filter-out source/console/gamemem$(if $(GAME),_none).c,$(wildcard source/console/*.c))
HEADERS := $(wildcard source/*.h source/console/*.h $(NETDIR)/*.h ../port/diag/*.h)
OBJ     := $(patsubst source/%.c,$(OUT)/obj/%.o,$(PURE) $(CONSOLE)) $(patsubst $(NETDIR)/%.c,$(OUT)/obj/net/%.o,$(NETUSED))

WARN    := -Wall -Wextra -Wshadow
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -std=gnu11 -g -O2 $(WARN) $(ARCH) -mword-relocations -ffunction-sections -ffile-prefix-map=$(abspath ..)=. -D__3DS__ \
           -isystem $(CTRULIB)/include -I$(OUT) -I../port/diag
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections,--no-enum-size-warning -Wl,-Map,$(OUT)/$(NAME).map
LIBS    := -L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm

ifneq ($(AUTO),)
CFLAGS  += -DAUTOTEST
OBJ     += $(OUT)/obj/autotest.o
$(OUT)/obj/autotest.o: test/autotest.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@
endif

.PHONY: all hosttest nettest autotest cia game clean FORCE
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
all: $(OUT)/$(NAME).3dsx

autotest:
	@$(MAKE) --no-print-directory AUTO=1 all

game:
	@$(MAKE) --no-print-directory -C ../port/ctr
	@$(MAKE) --no-print-directory GAME=1 all cia

# Players must run identical builds, so this is a hash of what goes into one.
# The file is only touched when the hash changes.
$(OUT)/build_id.h: FORCE
	@mkdir -p $(OUT)
	@$(PYTHON) tools/build_id.py $@ $(sort $(PURE) $(NETUSED) $(CONSOLE) $(HEADERS) $(ID_SRC)) Makefile
FORCE:

# The game without debug information, which holds paths of the computer it was built on.
$(OUT)/game.a: $(GAMELIB)
	@mkdir -p $(OUT)
	@$(DEVKITARM)/bin/arm-none-eabi-objcopy -D --strip-debug $< $@
$(OUT)/build_id.h: $(filter %.a,$(ID_SRC))

$(OUT)/obj/net/%.o: $(NETDIR)/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/obj/map/%.o: ../probe/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/obj/map/%.o: ../probe/%.s Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(ARCH) -c $< -o $@

$(OUT)/obj/%.o: source/%.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/$(NAME).elf: $(OBJ) $(EXTRA_OBJ)
	$(CC3DS) $(LDFLAGS) $(OBJ) $(EXTRA_OBJ) $(LIBS) -o $@

$(ART)/banner.bnr $(ART)/icon48.png $(ART)/icon24.png: banner ;
.PHONY: banner
banner:
	@$(MAKE) --no-print-directory -f banner/Makefile BANNER=$(BANNER) BANNER_OUT=$(abspath $(ART)) \
		BANNERTOOL=$(abspath $(BANNERTOOL)) PYTHON=$(PYTHON)

$(OUT)/$(NAME).smdh: $(ART)/icon48.png $(ART)/icon24.png tools/smdh_flags.py Makefile
	$(TOOLS)/smdhtool --create "$(TITLE)" "$$(printf '%b' '$(ABOUT)')" "$(AUTHOR)" $(ART)/icon48.png $@ $(ART)/icon24.png
	@$(PYTHON) tools/smdh_flags.py $@

$(OUT)/$(NAME).3dsx: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(wildcard romfs/*)
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/$(NAME).smdh --romfs=romfs
	$(if $(GAME),@$(PYTHON) ../port/ctr/test/check_3dsx.py $@)

cia: $(OUT)/$(NAME).cia

$(OUT)/$(NAME).cia: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(ART)/banner.bnr meta/app.rsf tools/check_cia.py $(wildcard romfs/*)
	$(MAKEROM) -f cia -o $@ -ver $(VERSION) -target t -exefslogo -elf $< -rsf meta/app.rsf \
		-icon $(OUT)/$(NAME).smdh -banner $(ART)/banner.bnr -DAPP_ROMFS=romfs -DAPP_UNIQUE_ID=$(UNIQUE_ID) -DAPP_CODE=$(CODE)
	@$(PYTHON) tools/check_cia.py ../tools/ciainfo.py $@ $(ART)/banner.bnr $(KIND) "$(TITLE)" "$$(printf '%b' '$(ABOUT)')" "$(AUTHOR)"

HOSTFLAGS := -std=gnu11 -g -O1 $(WARN) -DFILES_FAULT -I../port/diag
hosttest:
	@mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) $(STANDINS) test/test_main.c -o $(OUT)/host/test_main
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=thread source/audio_ring.c test/ring_threads.c -o $(OUT)/host/ring_threads
	$(OUT)/host/test_main $(TMP)
	$(OUT)/host/ring_threads
	$(PYTHON) test/check_tiles.py $(OUT)/host/test_main $(TOOLS)/tex3ds $(TMP)
	@rm -rf $(TMP)/*

# test/net_peer.c plays without a screen; test/net_test.py runs server, delays and peers.
nettest:
	@mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -Isource -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) source/app_stub.c source/net_real.c $(NETLIB) test/net_peer.c -o $(OUT)/host/net_peer
	$(PYTHON) test/net_test.py $(OUT)/host/net_peer ../server/katam_server.py

clean:
	rm -rf $(OUT) $(TMP)

-include $(OBJ:.o=.d)
