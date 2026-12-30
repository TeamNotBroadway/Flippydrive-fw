# devkitPPC r47.1 and libogc2 as used by the payload. Run inside WSL.
DEVKITPRO ?= $(HOME)/fd-build/toolchain/devkitpro
OGC ?= $(HOME)/fd-build/libogc2-70f80d8
BUILD ?= $(CURDIR)/../../build/backup
ORIGINAL ?= ../../original/extracted/backup.dol
TITLE_DIR ?= $(BUILD)
PAYLOAD := ../payload/source
PPC := $(DEVKITPRO)/devkitPPC/bin/powerpc-eabi
PORTLIBS := $(DEVKITPRO)/portlibs/ppc
# Swiss builds the vendor zlib-ng in zlib compatibility mode. Prefer that
# archive. Stock portlibs zlib also links, with different code and addresses.
SWISS := $(or $(FD_THIRD_PARTY),$(HOME)/fd-build/third-party)/swiss
SWISS_ZLIB := $(and $(wildcard $(SWISS)/libbuild/portlibs.done),$(wildcard $(SWISS)/dkp/portlibs/ppc/lib/libz.a))
ZLIB ?= $(or $(SWISS_ZLIB),$(PORTLIBS)/lib/libz.a)
RELEASE ?= $(if $(filter $(SWISS)/dkp/portlibs/ppc/lib/libz.a,$(ZLIB)),true,false)
CC := $(PPC)-gcc
MACHDEP := -DGEKKO -mogc -mcpu=750 -meabi -mhard-float
CFLAGS := -g $(MACHDEP) -O2 -ffunction-sections -fdata-sections -MMD -MP \
          -I$(PAYLOAD) -I$(OGC)/gc -I$(OGC)/gc/ogc -I$(PORTLIBS)/include -I$(TITLE_DIR)
# GCC emits one .eh_frame per object. Give each DI routine its own object
# so both the code and the unwinding records follow release order.
SHARED_DI := dvd_custom_close dvd_read dvd_custom_status dvd_custom_open dvd_custom_bypass
BACKUP_DI := dvd_write_chunk dvd_read_yield dvd_custom_rename dvd_leave_bypass
DI_ORDER := dvd_custom_close dvd_write_chunk dvd_read dvd_read_yield dvd_custom_status \
            dvd_custom_rename dvd_custom_open dvd_custom_bypass dvd_leave_bypass
# Link the title strings before the framebuffer and worker diagnostics.
OBJS := $(addprefix $(BUILD)/,constants.o titles.o layout.o textures.o gfx.o $(addsuffix .o,$(DI_ORDER)) \
                            gc_dvd.o backup_video.o backup.o textf.o)

all: $(BUILD)/backup.dol

$(addprefix $(BUILD)/,$(addsuffix .o,$(SHARED_DI))): $(BUILD)/flippy_sync.o
$(addprefix $(BUILD)/,$(addsuffix .o,$(BACKUP_DI))): $(BUILD)/backup_di.o
$(addprefix $(BUILD)/,$(addsuffix .o,$(DI_ORDER))):
	$(PPC)-ld -r --gc-sections --entry=$(@F:.o=) $< -o $@

$(BUILD)/backup.dol: $(BUILD)/backup.elf
	$(DEVKITPRO)/tools/bin/elf2dol $< $@

$(BUILD)/backup.elf: $(OBJS) $(OGC)/lib/cube/libogc.a $(ZLIB) order.ld
	$(CC) $(MACHDEP) -Wl,-u,backup_floats \
		-Wl,--section-ordering-file,order.ld,-Map,$(BUILD)/backup.map $(OBJS) -L$(OGC)/lib/cube \
		-logc $(ZLIB) -lm -o $@

include ../textures.mk

# Import the database once so that local edits survive package extraction.
$(TITLE_DIR)/titles.inc: | $(BUILD)
	@if test ! -e "$@" && test ! -L "$@"; then \
		mkdir -p "$(TITLE_DIR)" && python3 -B assets.py "$(ORIGINAL)" "$(TITLE_DIR)"; \
	fi

$(BUILD)/textures.o: $(PAYLOAD)/textures.s $(BUILD)/font.tpl $(BUILD)/logo.tpl
	$(CC) $(MACHDEP) -Wa,-I$(BUILD) -c $< -o $@

$(BUILD)/constants.o: constants.s | $(BUILD)
	$(CC) $(MACHDEP) -c $< -o $@

$(BUILD)/titles.o: $(TITLE_DIR)/titles.inc

vpath %.c . $(PAYLOAD) $(PAYLOAD)/cubeboot
$(BUILD)/%.o: %.c Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $@

check: $(BUILD)/backup.dol
	python3 -B verify.py $(ORIGINAL) $(BUILD) $(PPC)-nm $(if $(filter true,$(RELEASE)),--release)

-include $(OBJS:.o=.d) $(BUILD)/flippy_sync.d $(BUILD)/backup_di.d
.PHONY: all check
