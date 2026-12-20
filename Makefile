# SPDX-License-Identifier: MIT
# Original Zoom H4n, 0.6.131
TI_CGT ?= /opt/ti/ti-cgt-c5500_4.4.1
VOICE_MODEL ?= $(wildcard assets/v27.dat)
TI := $(abspath $(TI_CGT))
export PATH := $(TI)/bin:$(PATH)
HOST_FLAGS := -std=c99 -Wall -Wextra -Werror -pedantic -Isrc -O2
DSP_FLAGS := -v5509A -ml -O2 -I../../src -I../../target -I../../voice -I. -I"$(TI)/include"
CORE := $(sort $(wildcard src/*.c))
DRIVERS := $(sort $(wildcard target/*.c))
# Keep the same link order and size optimization as the distributed firmware.
SMALL := src/display.c src/panel.c src/wav.c src/app.c src/menu.c src/preferences.c \
         src/format.c src/storage.c src/media.c src/takes.c src/checksum.c voice/entry.c
ifeq ($(strip $(VOICE_MODEL)),)
OUT := build/manual
CORE += voice/entry.c
else
OUT := build/v27
CORE += voice/fixed.c voice/entry.c voice/acoustic.c
SMALL += voice/fixed.c voice/acoustic.c
DSP_FLAGS += -dWITH_SPEECH=1
CPP_FLAGS := -DWITH_SPEECH
MODEL := model.asm
MODEL_SHA := 03f2490d6460b90a90b993ea0805831a25a981d6c06f4d36118f67dec747e3f1
endif
SMALL += src/player.c src/card.c src/transport.c src/leds.c
FAST := $(filter-out $(SMALL),$(CORE)) $(DRIVERS)
OBJECTS := start.obj verify_pairs.obj $(notdir $(CORE:.c=.obj) $(DRIVERS:.c=.obj)) artwork.obj $(MODEL:.asm=.obj)
HEADERS := $(wildcard src/*.h target/*.h voice/*.h)

.PHONY: all check
.DELETE_ON_ERROR:
all: $(OUT)/BOOT_DATA.BIN $(OUT)/SYSTEM.BIN

$(OUT):
	mkdir -p $@
	printf "*\n" > $@/.gitignore

$(OUT)/mkart: tools/artwork.c Makefile | $(OUT)
	$(CC) $(HOST_FLAGS) $< -o $@

$(OUT)/artwork.h $(OUT)/artwork.c &: $(OUT)/mkart assets/layout.txt $(wildcard assets/*.pbm)
	cd assets && ../$(OUT)/mkart ../$(OUT)/artwork.h ../$(OUT)/artwork.c < layout.txt

$(OUT)/pack: tools/pack.c src/layout.h Makefile | $(OUT)
	$(CC) $(HOST_FLAGS) $< -o $@

ifneq ($(MODEL),)
.PHONY: check-model
check-model:
	@printf '%s  %s\n' $(MODEL_SHA) "$(VOICE_MODEL)" | sha256sum -c -

$(OUT)/model.asm: tools/model.c Makefile | $(OUT) check-model
	$(CC) $(HOST_FLAGS) $< -o $(OUT)/model
	$(OUT)/model < "$(VOICE_MODEL)" > $@
endif

$(OUT)/revision.h: $(CORE) $(DRIVERS) $(HEADERS) $(wildcard assets/*) target/start.asm target/verify_pairs.asm target/memory.cmd Makefile | $(OUT)
ifeq ($(MODEL),)
	@id=$$(sha256sum $^ | sha256sum | cut -c1-8 | tr a-f A-F); \
	printf '#define BUILD_ID "%s"\n' "$$id" > $@
else
	printf '#define BUILD_ID "E0C6C832"\n' > $@
endif

$(OUT)/start.asm: target/start.asm src/layout.h Makefile | $(OUT)
	$(CC) -E -P -Isrc -x assembler-with-cpp $< -o $@

$(OUT)/memory.cmd: target/memory.cmd src/layout.h Makefile | $(OUT)
	$(CC) -E -P $(CPP_FLAGS) -Isrc -x c $< -o $@

$(OUT)/recorder.out: target/verify_pairs.asm $(CORE) $(DRIVERS) $(HEADERS) $(addprefix $(OUT)/,$(MODEL)) \
                     $(OUT)/revision.h $(OUT)/artwork.h $(OUT)/artwork.c $(OUT)/start.asm $(OUT)/memory.cmd
	cd $(OUT) && cl55 $(DSP_FLAGS) -c $(addprefix ../../,$(FAST)) artwork.c start.asm ../../target/verify_pairs.asm $(MODEL)
	cd $(OUT) && cl55 $(DSP_FLAGS) -ms2 -c $(addprefix ../../,$(SMALL))
	cd $(OUT) && lnk55 -e entry -m recorder.map -o recorder.out $(OBJECTS) memory.cmd "$(TI)/lib/rts55x.lib"

$(OUT)/BOOT_DATA.BIN $(OUT)/SYSTEM.BIN &: $(OUT)/recorder.out $(OUT)/pack
	$(OUT)/pack $< $(OUT)/BOOT_DATA.BIN $(OUT)/SYSTEM.BIN

check: all
ifeq ($(MODEL),)
	@echo "Manual folder entry only. Images are in $(OUT)/."
else
	cmp BOOT_DATA.BIN $(OUT)/BOOT_DATA.BIN
	cmp SYSTEM.BIN $(OUT)/SYSTEM.BIN
endif
