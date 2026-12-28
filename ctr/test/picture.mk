# Tests of how the game picture is shown. From ctr/:
#   make -f test/picture.mk          the tests on the host
#   make -f test/picture.mk console  build/ctr/picture_test.3dsx: compares every pixel on the
#                                    screen with what it should be, in an emulator or on a console
#   make -f test/picture.mk run      builds that and runs it in the emulator
DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
CTRULIB   ?= $(DEVKITPRO)/libctru
HOSTCC    ?= clang
TMP       := ../tmp/ctr-picture
OUT       ?= ../build/ctr
PURE      := source/picture.c source/video_conv.c source/nametag.c
HEADERS   := $(wildcard source/*.h source/console/*.h source/stub/*.h)
WARN      := -Wall -Wextra -Wshadow
export TMPDIR := $(abspath $(TMP))
export ASAN_OPTIONS := abort_on_error=0

.PHONY: test console run
test:
	@mkdir -p $(TMP)
	$(HOSTCC) -std=gnu11 -g -O1 $(WARN) -fsanitize=address,undefined -fno-sanitize-recover=all $(PURE) source/app_stub.c \
		source/stub/app_wide_stub.c test/picture_test.c -o $(TMP)/picture_test
	$(TMP)/picture_test
	@rm -rf $(TMP)

console: $(OUT)/picture_test.3dsx

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
$(OUT)/picture_test.3dsx: test/picture_ctr.c source/console/video.c $(PURE) $(HEADERS) test/picture.mk
	@mkdir -p $(TMP) $(OUT)
	$(DEVKITARM)/bin/arm-none-eabi-gcc -std=gnu11 -O2 $(WARN) $(ARCH) -mword-relocations -D__3DS__ -DAUTOTEST -I../port/diag -isystem $(CTRULIB)/include \
		-specs=3dsx.specs -Wl,--no-enum-size-warning test/picture_ctr.c source/console/video.c $(PURE) \
		-L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm -o $(TMP)/picture_test.elf
	$(DEVKITPRO)/tools/bin/3dsxtool $(TMP)/picture_test.elf $@
	@rm -rf $(TMP)

run: console
	../tools/azahar.sh -t 240 -s 0 -r 3ds/katam/picture_test.txt -u END $(OUT)/picture_test.3dsx
