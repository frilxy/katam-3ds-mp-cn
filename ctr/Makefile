# make -C ctr game       the whole thing: build/ctr/katam-full.3dsx and katam-full.cia
# make -C ctr GAME=1 NET=1 OWN=1 all cia     the same for yourself: build/ctr/own/katam-full.3dsx and .cia, a separate app
#                        that needs no version, no LIB_SHA1 and no banner files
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
PORTLIBS  ?= $(DEVKITPRO)/portlibs/3ds# libcurl, mbedTLS and zlib: dkp-pacman -S 3ds-curl 3ds-mbedtls 3ds-zlib
TOOLS     := $(DEVKITPRO)/tools/bin
MAKEROM    ?= ../third_party/makerom/makerom
BANNERTOOL ?= ../third_party/bannertool/bannertool
PYTHON     ?= python3
HOSTCC     ?= clang

TITLE   := Amazing Mirror 3DS
ABOUT   := $(TITLE)
AUTHOR  := nyannurs
GAME    ?= # 1 = the real game
AUTO    ?= # 1 = driven by a script
OWN     ?= # 1 = the real game, but not a release
NAME    := katam$(if $(GAME),-full)
OBJDIR   = $(OUT)/obj$(if $(GAME),,-menu)# the same source is another object with REAL_GAME

# Only a release has the title ID and name of the app, and the version in
# meta/version.txt, which must be raised for each one (tools/release.py). The other builds
# are a separate app. tools/check_cia.py checks this.
KIND    := $(if $(GAME),$(if $(AUTO)$(OWN)$(CN_TEST),test,release),test)
ifeq ($(KIND),release)
UNIQUE_ID := 0xFB5E3
CODE      := CTR-H-AMMP
VERSION   := $(shell cat meta/version.txt)
else
UNIQUE_ID := 0xFB5E4
CODE      := CTR-H-AMMT
TITLE     := $(if $(CN_TEST),Amazing Mirror 3DS CN (Test),Mirror test build)
VERSION   := $(or $(TEST_VERSION),0)
endif

OUT     := ../build/ctr$(if $(AUTO),/auto,$(if $(OWN),/own))$(if $(CN_TEST),/cn)
TMP     := ../tmp/ctr
ART     := $(if $(CN_TEST),$(OUT)/banner,../build/ctr/banner)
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
NET_SRC   ?= source/$(if $(NET),net_real,net_none).c# NET=1: with online play
EXTRA_OBJ := $(OBJDIR)/map/gbamap.o $(OBJDIR)/map/gbamap_svc.o $(GAMELIB)
ID_SRC    := ../probe/gbamap.c ../probe/gbamap.h ../probe/gbamap_svc.s $(OUT)/game.a
endif

# Parts with a stand-in: make GAME_SRC=... EXTRA_OBJ=...
GAME_SRC ?= source/app_stub.c source/stub/app_wide_stub.c
NET_SRC  ?= source/net_real.c
DIAGDIR  := ../port/diag
DIAG     ?= $(GAME)# 1 = with log files and the link to a computer
ifneq ($(DIAG),)
DIAG_SRC ?= $(addprefix $(DIAGDIR)/,diag_core.c diag_writer.c diag_hash.c diag_link.c diag_ctr.c)
LINK_SRC ?= $(DIAGDIR)/link_app.c
endif
DIAG_SRC ?= source/diag_none.c
LINK_SRC ?= source/link_none.c
EXTRA_OBJ ?=
ID_SRC   ?= # sources behind EXTRA_OBJ, so that they count towards the build id

NETDIR  := ../net
NETLIB  := $(addprefix $(NETDIR)/,proto.c rollback.c client.c session.c host.c udp.c)
NETUSED := $(if $(filter source/net_real.c,$(NET_SRC)),$(NETLIB))

STANDINS := source/app_stub.c source/stub/app_wide_stub.c source/net_fake.c source/diag_none.c source/link_none.c
COREDIR := ../port/core
SHARED  := $(COREDIR)/katam_save.c $(filter-out $(STANDINS) source/net_real.c source/net_none.c,$(wildcard source/*.c)) $(wildcard source/map/*.c source/ui/*.c)
PURE    := $(SHARED) $(GAME_SRC) $(NET_SRC) $(DIAG_SRC) $(LINK_SRC)
CONSOLE := $(filter-out source/console/gamemem$(if $(GAME),_none).c,$(wildcard source/console/*.c))
HEADERS := $(COREDIR)/katam_save.h $(wildcard source/*.h source/map/*.h source/ui/*.h source/ui/*.inc source/console/*.h $(NETDIR)/*.h ../port/diag/*.h)
OBJ     := $(patsubst $(NETDIR)/%.c,$(OBJDIR)/net/%.o,$(NETUSED)) \
           $(patsubst source/%.c,$(OBJDIR)/%.o,$(patsubst $(DIAGDIR)/%.c,$(OBJDIR)/diag/%.o,$(patsubst $(COREDIR)/%.c,$(OBJDIR)/core/%.o,$(PURE) $(CONSOLE))))

WARN    := -Wall -Wextra -Wshadow
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -std=gnu11 -g -O2 $(WARN) $(ARCH) -mword-relocations -ffunction-sections -ffile-prefix-map=$(abspath ..)=. -D__3DS__ \
           -isystem $(CTRULIB)/include -isystem $(PORTLIBS)/include -I$(OUT) -I../port/diag
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections,--no-enum-size-warning -Wl,-Map,$(OUT)/$(NAME).map
ifneq ($(GAME),)
CFLAGS  += -DREAL_GAME
ifneq ($(CN_TEST),)
CFLAGS  += -DCN_TEST
endif
LDFLAGS += -Wl,-u,ppu_bench # used through a weak reference
include ../port/core/lean.mk
LDFLAGS += $(KATAM_LEAN_LINK) # the game library needs it
endif
LIBS    := -L$(PORTLIBS)/lib -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm

ifneq ($(AUTO),)
CFLAGS  += -DAUTOTEST
OBJ     += $(OBJDIR)/autotest.o
$(OBJDIR)/autotest.o: test/autotest.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@
endif

.PHONY: all hosttest nettest autotest cia game clean FORCE
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
all: $(OUT)/$(NAME).3dsx

autotest:
	@$(MAKE) --no-print-directory AUTO=1 all

# A release takes the library as it is, and only the one that passed its own checks:
#   make game LIB_SHA1=...
game:
	@$(MAKE) --no-print-directory GAME=1 NET=1 all cia
.PHONY: lib-check
lib-check:
	@$(PYTHON) tools/release.py check
	@test -n "$(LIB_SHA1)" || { echo "A release needs LIB_SHA1=, the checked version of $(GAMELIB)."; exit 1; }
	@echo "$(LIB_SHA1)  $(GAMELIB)" | shasum -c - > /dev/null 2>&1 || { echo "$(GAMELIB) is not the checked version: no release."; exit 1; }

# Players must run identical builds, so this is a hash of what goes into one.
# The file is only touched when the hash changes.
$(OUT)/build_id.h: FORCE
	@mkdir -p $(OUT)
	@$(PYTHON) tools/build_id.py $@ $(VERSION) $(sort $(PURE) $(NETUSED) $(CONSOLE) $(HEADERS) $(ID_SRC)) Makefile
FORCE:

# The game without debug information, which holds paths of the computer it was built on.
$(OUT)/game.a: $(GAMELIB)
	@mkdir -p $(OUT)
	@$(DEVKITARM)/bin/arm-none-eabi-objcopy -D --strip-debug $< $@
$(OUT)/build_id.h: $(filter %.a,$(ID_SRC))

$(OBJDIR)/net/%.o: $(NETDIR)/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/diag/%.o: $(DIAGDIR)/%.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -Isource -MMD -MP -c $< -o $@

$(OBJDIR)/core/%.o: $(COREDIR)/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/map/%.o: ../probe/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/map/%.o: ../probe/%.s Makefile
	@mkdir -p $(dir $@)
	$(CC3DS) $(ARCH) -c $< -o $@

$(OBJDIR)/%.o: source/%.c Makefile | $(OUT)/build_id.h
	@mkdir -p $(dir $@)
	$(CC3DS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/$(NAME).elf: $(OBJ) $(EXTRA_OBJ)
	$(CC3DS) $(LDFLAGS) $(OBJ) $(EXTRA_OBJ) $(LIBS) -o $@

$(ART)/banner.bnr $(ART)/icon48.png $(ART)/icon24.png: banner ;
.PHONY: banner
# One at a time: several builds share these files.
banner:
ifneq ($(CN_TEST),)
	@mkdir -p $(ART)
	cp meta/cn/icon*.png $(ART)/
	$(PYTHON) -c 'import wave,sys; f=wave.open(sys.argv[1],"wb"); f.setparams((2,2,32000,0,"NONE","not compressed")); f.writeframes(bytes(12800)); f.close()' $(ART)/silent.wav
	$(BANNERTOOL) makebanner -i meta/cn/banner.png -a $(ART)/silent.wav -o $(ART)/banner.bnr
	$(PYTHON) banner/check.py $(ART)/banner.bnr $(ART)/silent.wav
	$(PYTHON) tools/check_cn_banner.py $(ART)/banner.bnr
else
	@mkdir -p $(ART)
	@lockf -k $(ART).lock $(MAKE) --no-print-directory -f banner/Makefile BANNER=$(BANNER) BANNER_OUT=$(abspath $(ART)) \
		BANNERTOOL=$(abspath $(BANNERTOOL)) PYTHON=$(PYTHON)
endif

$(OUT)/$(NAME).smdh: $(ART)/icon48.png $(ART)/icon24.png tools/smdh_flags.py Makefile
	$(TOOLS)/smdhtool --create "$(TITLE)" "$$(printf '%b' '$(ABOUT)')" "$(AUTHOR)" $(ART)/icon48.png $@ $(ART)/icon24.png
	@$(PYTHON) tools/smdh_flags.py $@

$(OUT)/$(NAME).3dsx: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(wildcard romfs/*)
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/$(NAME).smdh --romfs=romfs
	$(if $(GAME),@$(PYTHON) ../port/ctr/test/check_3dsx.py $@)

cia: $(if $(filter release,$(KIND)),lib-check banner-check) $(OUT)/$(NAME).cia
	$(if $(filter release,$(KIND)),@$(PYTHON) ../tools/diag.py keep-symbols $(OUT)/$(NAME).elf \
		$$(sed -n 's/^#define BUILD_ID_FULL "\(.*\)"/\1/p' $(OUT)/build_id.h))
	$(if $(filter release,$(KIND)),@$(PYTHON) tools/release.py add $(OUT)/$(NAME).cia \
		$$(sed -n 's/^#define BUILD_ID_TEXT "\(.*\)"/\1/p' $(OUT)/build_id.h))

# The banner of a release must be the one with the mirror and the song, not the one made without them.
BANNER_SHA1 := 33708d30192ffd9869d5ac66ae923ade3d28503f
.PHONY: banner-check
banner-check: $(ART)/banner.bnr
	@echo "$(BANNER_SHA1)  $(ART)/banner.bnr" | shasum -c - > /dev/null 2>&1 || \
		{ echo "banner.bnr is not the expected one: no release. If the mirror or the song changed, set BANNER_SHA1."; exit 1; }

$(if $(filter release,$(KIND)),$(OUT)/$(NAME).elf: | lib-check)
$(OUT)/$(NAME).cia: $(OUT)/$(NAME).elf $(OUT)/$(NAME).smdh $(ART)/banner.bnr meta/app.rsf tools/check_cia.py tools/set_version.py $(wildcard romfs/*)
	$(MAKEROM) -f cia -o $@ -ver 0 -target t -exefslogo -elf $< -rsf meta/app.rsf \
		-icon $(OUT)/$(NAME).smdh -banner $(ART)/banner.bnr -DAPP_ROMFS=romfs -DAPP_UNIQUE_ID=$(UNIQUE_ID) -DAPP_CODE=$(CODE)
	@$(PYTHON) tools/set_version.py $@ $(VERSION)
	@$(PYTHON) tools/check_cia.py ../tools/ciainfo.py $@ $(ART)/banner.bnr $(KIND) "$(TITLE)" "$$(printf '%b' '$(ABOUT)')" "$(AUTHOR)" $(VERSION)
	$(if $(filter release,$(KIND)),@$(PYTHON) tools/check_program.py $@ $(OUT)/$(NAME).elf ../KAtM_icon.png)

HOSTFLAGS := -std=gnu11 -g -O1 $(WARN) -DFILES_FAULT -I../port/diag
hosttest:
	@mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) $(STANDINS) test/test_main.c -o $(OUT)/host/test_main
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=thread source/audio_ring.c test/ring_threads.c -o $(OUT)/host/ring_threads
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all source/speedtest.c test/speedtest_test.c -o $(OUT)/host/speedtest_test
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) $(STANDINS) test/ui_test.c -o $(OUT)/host/ui_test
	for f in savelist files; do $(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all -include test/cut.h -c source/$$f.c -o $(OUT)/host/$$f.o || exit 1; done
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all $(COREDIR)/katam_save.c $(OUT)/host/savelist.o $(OUT)/host/files.o test/saves_test.c -o $(OUT)/host/saves_test
	awk '/^static .*(rom_has|rom_poll|net_close_step|net_close_now|net_drop|came_back|net_poll|dots|look_wait|rom_wait|near_end|near_step|connect_now|game_over|join)\([^;]*\{/ {on = 1} on {print} /^}|^static .*\}$$/ {on = 0}' \
		source/console/main.c > $(OUT)/host/start_parts.h
	$(HOSTCC) $(HOSTFLAGS) -I$(OUT)/host -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) $(filter-out source/net_fake.c,$(STANDINS)) test/start_test.c -o $(OUT)/host/start_test
	$(OUT)/host/start_test
	$(OUT)/host/test_main $(TMP)
	$(OUT)/host/saves_test $(TMP)/saves
	@mkdir -p $(TMP)/ui
	$(OUT)/host/ui_test - $(TMP)/ui
	$(OUT)/host/speedtest_test
	$(OUT)/host/ring_threads
	@$(MAKE) --no-print-directory -f test/picture.mk test TMP=$(TMP)/picture
	@if [ -x $(TOOLS)/tex3ds ]; then $(PYTHON) test/check_tiles.py $(OUT)/host/test_main $(TOOLS)/tex3ds $(TMP); \
	else echo "skipped: the comparison with tex3ds, which comes with devkitPro"; fi
	@rm -rf $(TMP)/*

# test/net_peer.c plays without a screen; test/net_test.py runs server, delays and peers.
# Its temporary folder is its own: "make test" empties $(TMP), also while this one still runs.
NETTMP := ../tmp/ctr-net
nettest: export TMPDIR := $(abspath $(NETTMP))
nettest:
	@mkdir -p $(OUT)/host $(NETTMP)
	$(HOSTCC) $(HOSTFLAGS) -Isource -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) source/app_stub.c source/stub/app_wide_stub.c source/net_real.c $(NETLIB) test/net_peer.c -o $(OUT)/host/net_peer
	$(HOSTCC) $(HOSTFLAGS) -DREAL_DIAG -Isource -fsanitize=address,undefined -fno-sanitize-recover=all $(SHARED) source/app_stub.c source/stub/app_wide_stub.c source/net_real.c $(NETLIB) $(addprefix $(DIAGDIR)/,diag_core.c diag_writer.c diag_hash.c diag_link.c diag_host.c) test/net_peer.c -o $(OUT)/host/net_peer_log
	$(PYTHON) test/net_test.py $(OUT)/host/net_peer ../server/katam_server.py
	@$(MAKE) --no-print-directory -f test/uds.mk test QUICK=quick TMP=$(NETTMP)/uds

clean:
	rm -rf $(OUT) $(TMP) $(NETTMP)

-include $(OBJ:.o=.d)
