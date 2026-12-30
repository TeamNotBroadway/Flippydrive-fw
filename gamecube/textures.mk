# Each program imports only missing PNGs. The TPLs used for linking always
# come from the editable artwork, even on a fresh build.
HOSTCC ?= cc
ART ?= $(BUILD)/art
TEXTURES ?= $(BUILD)
TPL_TOOL := $(BUILD)/gc_textures

$(TPL_TOOL): ../../tools/gc_textures.c | $(BUILD)
	$(HOSTCC) -std=c99 -O2 $< -lpng -o $@

$(ART)/font.png $(ART)/logo.png: $(ART)/%.png: | $(TPL_TOOL)
	@set -e; \
	if test -e "$@" || test -L "$@"; then exit 0; fi; \
	mkdir -p "$(ART)" "$(BUILD)/import"; \
	python3 -I ../../tools/gcdisc.py --texture "$(ORIGINAL)" "$(BUILD)/import/$*.tpl"; \
	set -- "$(ART)/$*.scf"; \
	if test -e "$$1" || test -L "$$1"; then set --; fi; \
	$(TPL_TOOL) decode "$(BUILD)/import/$*.tpl" "$@" "$$@"

$(TEXTURES)/%.tpl: $(ART)/%.png $(TPL_TOOL)
	mkdir -p $(TEXTURES)
	$(TPL_TOOL) encode $< $@
