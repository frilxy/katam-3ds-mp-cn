# Tests of local wireless. From ctr/:
#   make -f test/uds.mk            the tests on the host, three minutes. QUICK=quick: two
#   make -f test/uds.mk threads    the same with the thread checker
#   make -f test/uds.mk console    build/ctr/uds_test.3dsx: all that one console can do alone, then the measuring page
#   make -f test/uds.mk run        builds that and runs it in the emulator. MODEL=old
HOSTCC ?= clang
TMP    ?= ../tmp/ctr-uds
QUICK  ?=
NET    := $(addprefix ../net/,proto.c rollback.c client.c session.c host.c)
LINK   := source/console/uds_link.c source/console/uds_frame.c source/nametag.c test/uds_fake.c
HEAD   := $(wildcard source/console/uds_*.h ../net/*.h) test/uds_fake.h test/uds.mk
FLAGS  := -std=gnu11 -g -O1 -Wall -Wextra -Wshadow
SAFE   := -fsanitize=address,undefined -fno-sanitize-recover=all
export TMPDIR := $(abspath $(TMP))
export ASAN_OPTIONS := abort_on_error=0

.PHONY: test threads
test: $(TMP)/uds_air_test $(TMP)/uds_link_test $(TMP)/uds_measure_test
	$(TMP)/uds_air_test
	$(TMP)/uds_link_test $(QUICK)
	$(TMP)/uds_measure_test
threads: $(TMP)/uds_air_threads $(TMP)/uds_link_threads $(TMP)/uds_measure_threads
	$(TMP)/uds_air_threads
	$(TMP)/uds_link_threads quick
	$(TMP)/uds_measure_threads 0
$(TMP)/uds_air_test: test/uds_air_test.c $(LINK) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) $(SAFE) test/uds_air_test.c $(LINK) -o $@
$(TMP)/uds_air_threads: test/uds_air_test.c $(LINK) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) -fsanitize=thread test/uds_air_test.c $(LINK) -o $@
$(TMP)/uds_link_test: test/uds_link_test.c $(LINK) $(NET) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) $(SAFE) test/uds_link_test.c $(LINK) $(NET) -o $@
$(TMP)/uds_measure_test: test/uds_measure_test.c source/console/uds_measure.c $(LINK) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) $(SAFE) -DMEASURE_SHORT=4 test/uds_measure_test.c source/console/uds_measure.c $(LINK) -o $@
$(TMP)/uds_measure_threads: test/uds_measure_test.c source/console/uds_measure.c $(LINK) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) -fsanitize=thread -DMEASURE_SHORT=4 test/uds_measure_test.c source/console/uds_measure.c $(LINK) -o $@
$(TMP)/uds_link_threads: test/uds_link_test.c $(LINK) $(NET) $(HEAD)
	@mkdir -p $(TMP)
	$(HOSTCC) $(FLAGS) -fsanitize=thread test/uds_link_test.c $(LINK) $(NET) -o $@

DEVKITPRO ?= /opt/devkitpro
CTRULIB   ?= $(DEVKITPRO)/libctru
OUT       ?= ../build/ctr
MODEL     ?= new
ARCH      := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CONSOLE   := $(wildcard source/console/uds_*.c) source/console/video.c source/console/ui_draw.c source/picture.c source/video_conv.c \
             source/nametag.c $(wildcard source/ui/*.c source/map/*.c) source/rom_ranges.c source/sha1.c
.PHONY: console run
console: $(OUT)/uds_test.3dsx
$(OUT)/uds_test.3dsx: test/uds_ctr.c $(CONSOLE) $(HEAD) $(wildcard source/ui/*.h source/console/*.h)
	@mkdir -p $(TMP) $(OUT)
	$(DEVKITPRO)/devkitARM/bin/arm-none-eabi-gcc -std=gnu11 -g -O2 -Wall -Wextra -Wshadow $(ARCH) -mword-relocations -ffunction-sections -D__3DS__ -DAUTOTEST \
		-I../port/diag -isystem $(CTRULIB)/include -specs=3dsx.specs -Wl,--gc-sections,--no-enum-size-warning test/uds_ctr.c $(CONSOLE) \
		-L$(CTRULIB)/lib -lcitro2d -lcitro3d -lctru -lm -o $(TMP)/uds_test.elf
	$(DEVKITPRO)/tools/bin/3dsxtool $(TMP)/uds_test.elf $@
run: console
	../tools/azahar.sh -m $(MODEL) -t 240 -d '3ds/katam/uds_page.txt' -d '3ds/katam/uds_test.txt' -r 3ds/katam/uds_test.txt -u END $(OUT)/uds_test.3dsx
