# Run with GNU make inside WSL. Same compiler and libogc2 as the boot menu.
DEVKITPRO ?= $(HOME)/fd-build/toolchain/devkitpro
DEVKITPPC := $(DEVKITPRO)/devkitPPC
OGC ?= $(HOME)/fd-build/libogc2-70f80d8
BUILD ?= ../../build/remote
ORIGINAL ?= ../../original/extracted/remote.dol
PAYLOAD := ../payload/source
CC := $(DEVKITPPC)/bin/powerpc-eabi-gcc
OBJCOPY := $(DEVKITPPC)/bin/powerpc-eabi-objcopy
NM := $(DEVKITPPC)/bin/powerpc-eabi-nm
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
MACHDEP := -DGEKKO -mogc -mcpu=750 -meabi -mhard-float
CFLAGS := -g $(MACHDEP) -O2 -ffunction-sections -fdata-sections -I$(PAYLOAD) -I$(OGC)/gc -I$(OGC)/gc/ogc
OBJECTS := $(addprefix $(BUILD)/,textures.o constants.o gfx.o flippy_ext.o di.o video.o main.o textf.o)

# Keep the float pool and pull in LWP_GetSelf and strncpy on the first
# archive scan to reproduce the order of libogc2 and newlib in the release.
LINK_ORDER := -Wl,-u,remote_signed_bias,-u,LWP_GetSelf,-u,strncpy

all: $(BUILD)/remote.dol $(BUILD)/remote.sym

$(BUILD)/remote.dol: $(BUILD)/remote.elf
	$(ELF2DOL) $< $@

$(BUILD)/remote.sym: $(BUILD)/remote.elf
	$(NM) -nS --defined-only $< > $@

$(BUILD)/remote.elf: Makefile $(OBJECTS) $(OGC)/lib/cube/libogc.a
	$(CC) $(MACHDEP) $(LINK_ORDER) -Wl,-Map,$(BUILD)/remote.map \
		$(OBJECTS) -L$(OGC)/lib/cube -logc -lm -o $@

include ../textures.mk

# Keep all GX literals in one mergeable .rodata.cst4 section.
$(BUILD)/constants.o: constants.c | $(BUILD)
	$(CC) $(MACHDEP) -O2 -G 0 -fno-data-sections -fmerge-all-constants -c $< -o $@

# The data needs to be writable for TPL_OpenTPLFromMemory. Preserve the
# .data flags while assigning the two arrays the original linker section names.
$(BUILD)/textures.o: textures.c $(BUILD)/font.tpl $(BUILD)/logo.tpl
	$(CC) $(CFLAGS) --embed-dir=$(BUILD) -c $< -o $(BUILD)/images.o
	$(OBJCOPY) --rename-section .data.font_tpl=.rodata.font_tpl \
		--rename-section .data.logo_tpl=.rodata.logo_tpl $(BUILD)/images.o $@

$(BUILD)/%.o: %.c remote.h $(PAYLOAD)/*.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: $(PAYLOAD)/%.c $(PAYLOAD)/*.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $@

.PHONY: all check
check: $(BUILD)/remote.dol $(BUILD)/remote.sym
	cmp $(ORIGINAL) $<
	echo '4d40eb8e48cecdda8b777533fa23e2f660012402842c28f4ce6155153674d97f  $<' | sha256sum -c -
	awk '$$3 == "T" && "x"$$1 >= "x80005348" && "x"$$1 < "x80006a10" \
		{ print "0x"$$1 "\t"$$4 }' $(BUILD)/remote.sym > $(BUILD)/app.tsv
	diff --strip-trailing-cr -u symbols.tsv $(BUILD)/app.tsv
