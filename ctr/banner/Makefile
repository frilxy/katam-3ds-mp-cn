# make -f ctr/banner/Makefile               build/ctr/banner/banner.bnr, icon48.png, icon24.png, checked
# make -f ctr/banner/Makefile BANNER=flat   the same with a flat picture instead of the 3D model
# make -f ctr/banner/Makefile sheet         build/shots/banner.png: the finished banner from 12 angles
# make -f ctr/banner/Makefile test          show that the checks find faults, such as those that freeze a console
# make -f ctr/banner/Makefile same KNOWN=x.cgfx    rebuild a model known to work from its parts and compare
#
# Needs Python 3 (nothing installed with it), ffmpeg and bannertool. The logo (a mirror), the song and
# the icon are not in the repository. Without them the build says so and uses generated art.
HERE := $(dir $(lastword $(MAKEFILE_LIST)))
ROOT := $(abspath $(HERE)../..)

PYTHON     ?= python3
FFMPEG     ?= ffmpeg
BANNERTOOL ?= $(ROOT)/third_party/bannertool/bannertool
LOGO       ?= $(ROOT)/KAtM_mirror.png
SONG       ?= $(ROOT)/kirby_theme.mp3
ICON       ?= $(ROOT)/KAtM_icon.png
BANNER     ?= 3d
BANNER_OUT ?= $(ROOT)/build/ctr/banner
SHEET      ?= $(ROOT)/build/shots/banner.png
ART        := $(HERE)../meta/make_art.py

ifeq ($(filter 3d flat,$(BANNER)),)
$(error BANNER is 3d or flat)
endif

export PYTHONDONTWRITEBYTECODE := 1

SCRIPTS := $(addprefix $(HERE),build.py extrude.py cgfx.py picture.py images.py jingle.py check.py view.py bannerfile.py)
SOURCES := $(wildcard $(LOGO) $(SONG) $(ICON))

.PHONY: all sheet test same FORCE
.DELETE_ON_ERROR:
all: $(BANNER_OUT)/banner.bnr

$(BANNER_OUT)/banner.bnr: $(SCRIPTS) $(ART) $(BANNERTOOL) $(SOURCES) $(BANNER_OUT)/made-of
	@$(PYTHON) $(HERE)build.py $(BANNER_OUT) --logo $(LOGO) --song $(SONG) --icon $(ICON) --art $(ART) \
		--bannertool $(BANNERTOOL) --ffmpeg $(FFMPEG) $(if $(filter flat,$(BANNER)),--flat)

# Touched only when the kind of banner changes, or one of the three files appears or goes.
$(BANNER_OUT)/made-of: FORCE
	@mkdir -p $(BANNER_OUT)
	@echo '$(BANNER) $(notdir $(SOURCES))' | cmp -s - $@ || echo '$(BANNER) $(notdir $(SOURCES))' > $@
FORCE:

sheet: $(BANNER_OUT)/banner.bnr
	@mkdir -p $(dir $(SHEET))
	@$(PYTHON) $(HERE)view.py $< $(SHEET)

test:
	@$(PYTHON) $(HERE)test.py $(BANNERTOOL) $(ROOT)/tmp/banner-test

same:
	@$(PYTHON) $(HERE)same.py $(KNOWN)
