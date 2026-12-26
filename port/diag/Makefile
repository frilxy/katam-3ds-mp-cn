# make -C port/diag            build/diag/libdiag.a for the 3DS
# make -C port/diag test       tests on this computer
# make -C port/diag cost       instructions per call on the 3DS, and time per frame here
# make -C port/diag emu        a test app, build/diag/diag-test.3dsx
# -DDIAG_DISABLED in the app's flags removes diagnostics; then leave the library out.
ROOT := ../..
OUT  := $(ROOT)/build/diag
TMP  := $(ROOT)/tmp/diag
export TMPDIR := $(abspath $(TMP))
export PYTHONDONTWRITEBYTECODE := 1
# An abort would make macOS write a crash report outside the project.
export ASAN_OPTIONS := abort_on_error=0
export UBSAN_OPTIONS := abort_on_error=0
export TSAN_OPTIONS := abort_on_error=0:halt_on_error=1
$(shell mkdir -p $(TMP) $(OUT))

DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
T       := $(DEVKITARM)/bin/arm-none-eabi-
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
WARN    := -Wall -Wextra -Wshadow
CFLAGS  := -std=gnu11 -O2 -g $(WARN) $(ARCH) -mword-relocations -ffunction-sections -fdata-sections \
           -D__3DS__ -isystem $(DEVKITPRO)/libctru/include
CORE    := diag_core.c diag_writer.c diag_link.c diag_hash.c
OBJ     := $(patsubst %.c,$(OUT)/obj/%.o,$(CORE) diag_ctr.c)
HOSTCC  ?= clang
HOST    := -std=gnu11 -g $(WARN)
HOSTSRC := $(CORE) diag_host.c test/test_diag.c $(ROOT)/net/rollback.c

.PHONY: all test programs host cost emu clean
all: $(OUT)/libdiag.a

$(OUT)/obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(T)gcc $(CFLAGS) -MMD -MP -c $< -o $@
$(OUT)/libdiag.a: $(OBJ)
	@rm -f $@
	$(T)ar rcs $@ $(OBJ)

HDR := $(wildcard *.h test/*.h) $(ROOT)/net/rollback.h
CARDSRC := $(CORE) diag_host.c test/test_card.c
host: $(OUT)/test_diag $(OUT)/test_asan
$(OUT)/test_card: $(CARDSRC) $(HDR) Makefile
	$(HOSTCC) $(HOST) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -include test/card.h $(CARDSRC) -o $@
$(OUT)/test_diag: $(HOSTSRC) $(HDR) Makefile
	$(HOSTCC) $(HOST) -O2 $(HOSTSRC) -o $@
$(OUT)/test_asan: $(HOSTSRC) $(HDR) Makefile
	$(HOSTCC) $(HOST) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all $(HOSTSRC) -o $@
$(OUT)/test_tsan: $(HOSTSRC) $(HDR) Makefile
	$(HOSTCC) $(HOST) -O1 -fsanitize=thread $(HOSTSRC) -o $@

programs: host $(OUT)/test_tsan $(OUT)/test_card
test: programs
	python3 $(ROOT)/tools/tests/run.py

cost: $(OBJ) $(OUT)/test_diag
	python3 test/cost.py $(T) $(OUT)/obj/diag_core.o $(TMP)
	@rm -f $(TMP)/cost.elf
	$(OUT)/test_diag bench $(TMP)/bench
	rm -rf $(TMP)/bench

# A test app for the console or an emulator.
emu: $(OUT)/diag-test.3dsx
$(OUT)/obj/emu.o: test/emu.c diag_int.h diag.h Makefile
	$(T)gcc $(CFLAGS) -c $< -o $@
$(OUT)/diag-test.3dsx: $(OUT)/obj/emu.o $(OUT)/libdiag.a
	$(T)gcc -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections $^ -L$(DEVKITPRO)/libctru/lib -lctru -lm -o $(OUT)/diag-test.elf
	$(DEVKITPRO)/tools/bin/3dsxtool $(OUT)/diag-test.elf $@

clean:
	rm -rf $(OUT)
-include $(OBJ:.o=.d)
