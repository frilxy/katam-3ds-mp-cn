# make -C probe        build/probe/probe.3dsx and build/probe/probe.cia
# make -C probe clean
DEVKITPRO ?= /opt/devkitpro
DEVKITARM ?= $(DEVKITPRO)/devkitARM
CTRULIB   ?= $(DEVKITPRO)/libctru
TOOLS      := $(DEVKITPRO)/tools/bin
ROOT       := $(abspath ..)
MAKEROM    ?= $(ROOT)/third_party/makerom/makerom
BANNERTOOL ?= $(ROOT)/third_party/bannertool/bannertool
OUT        := $(ROOT)/build/probe
CC3DS      := $(DEVKITARM)/bin/arm-none-eabi-gcc

# Nothing may be written outside the project, compiler temporaries included.
export TMPDIR := $(ROOT)/tmp/probe
export PYTHONDONTWRITEBYTECODE := 1
$(shell mkdir -p $(TMPDIR) $(OUT))

ARCH   := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := -std=gnu11 -g -O2 -Wall -Wextra -Wno-missing-field-initializers $(ARCH) -mword-relocations \
          -ffunction-sections -D__3DS__ -isystem $(CTRULIB)/include
OBJ    := $(addprefix $(OUT)/,main.o gbamap.o gbamap_svc.o autoinput.o)

all: $(OUT)/probe.3dsx $(OUT)/probe.cia

$(OUT)/%.o: %.c $(wildcard *.h) Makefile
	$(CC3DS) $(CFLAGS) -c $< -o $@
$(OUT)/%.o: %.s Makefile
	$(CC3DS) $(ARCH) -c $< -o $@
$(OUT)/probe.elf: $(OBJ)
	$(CC3DS) -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections,-Map,$(OUT)/probe.map $(OBJ) -L$(CTRULIB)/lib -lctru -lm -o $@

$(OUT)/icon.png: make_art.py
	python3 make_art.py $(OUT)
$(OUT)/probe.smdh: $(OUT)/icon.png Makefile
	$(BANNERTOOL) makesmdh -s "KATAM probe" -l "KATAM hardware probe (New 3DS)" -p "katam-3ds-mp" \
		-i $< -f visible,allow3d,recordusage,new3ds -r regionfree -o $@
$(OUT)/probe.bnr: $(OUT)/icon.png
	$(BANNERTOOL) makebanner -i $(OUT)/banner.png -a $(OUT)/banner.wav -o $@
$(OUT)/probe.3dsx: $(OUT)/probe.elf $(OUT)/probe.smdh
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/probe.smdh
$(OUT)/probe.cia: $(OUT)/probe.elf $(OUT)/probe.smdh $(OUT)/probe.bnr probe.rsf
	$(MAKEROM) -f cia -o $@ -target t -exefslogo -elf $< -rsf probe.rsf \
		-icon $(OUT)/probe.smdh -banner $(OUT)/probe.bnr \
		-DAPP_TITLE=KATAMProbe -DAPP_PRODUCT_CODE=CTR-H-KPRB -DAPP_UNIQUE_ID=0xF5A30

clean:
	rm -rf $(OUT)
.PHONY: all clean
