# GameCube payload (payload.dol, gzipped into the stub). Run in WSL.
# Links against libogc2 70f80d8 built by tools/match_gc.sh.
DEVKITPRO ?= $(HOME)/fd-build/toolchain/devkitpro
DEVKITPPC := $(DEVKITPRO)/devkitPPC
OGC ?= $(HOME)/fd-build/libogc2-70f80d8
BUILD ?= $(HOME)/fd-build/gc-payload

CC := $(DEVKITPPC)/bin/powerpc-eabi-gcc
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
MACHDEP := -DGEKKO -mogc -mcpu=750 -meabi -mhard-float
CFLAGS := -g $(MACHDEP) -O2 -ffunction-sections -fdata-sections -I$(OGC)/gc -I$(OGC)/gc/ogc
ORIGINAL ?= ../../original/extracted/gc/payload.dol
ART ?= $(CURDIR)/../../build/art
TEXTURES := $(BUILD)/textures

# Link order is address order. All 55 application functions come from C.
OBJS := $(BUILD)/textures.o $(BUILD)/gfx_constants.o $(BUILD)/gfx.o $(BUILD)/flippy_sync.o $(BUILD)/flippy_ext.o \
	$(BUILD)/gc_dvd.o $(BUILD)/video.o $(BUILD)/main.o $(BUILD)/textf.o $(BUILD)/sidestep.o \
	$(BUILD)/ssaram.o

$(BUILD)/payload.dol: $(BUILD)/payload.elf
	$(ELF2DOL) $< $@

$(BUILD)/payload.elf: $(OBJS) $(OGC)/lib/cube/libogc.a
	$(CC) $(MACHDEP) -Wl,-Map,$(BUILD)/payload.map $(OBJS) -L$(OGC)/lib/cube -logc -lm -o $@

$(BUILD)/gfx_constants.o: source/gfx_constants.s | $(BUILD)
	$(CC) $(MACHDEP) -c $< -o $@

include ../textures.mk

$(BUILD)/textures.o: source/textures.s $(TEXTURES)/font.tpl $(TEXTURES)/logo.tpl | $(BUILD)
	$(CC) $(MACHDEP) -Wa,-I$(TEXTURES) -c $< -o $@

$(BUILD)/main.o: source/cubeboot/*.h

$(BUILD)/%.o: source/%.c source/*.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

# cubeboot (OffBroadway), GPLv2; see source/cubeboot/README.md.
$(BUILD)/%.o: source/cubeboot/%.c source/cubeboot/*.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD)

.PHONY: clean
