# Return stub (update.fpkg entry 4). The disc loader in ../stub is a separate program.
DEVKITPRO ?= $(HOME)/fd-build/toolchain/devkitpro
DEVKITPPC ?= $(DEVKITPRO)/devkitPPC
BUILD ?= $(HOME)/fd-build/gc-stub-bin
ORIGINAL ?= ../../original/extracted/stub.bin

CROSS := $(DEVKITPPC)/bin/powerpc-eabi-
CC := $(CROSS)gcc
MACHDEP := -DGEKKO -mogc -mcpu=750 -meabi -mhard-float
RUNTIME := ../stub/source
IPC := ../payload/source/cubeboot
OBJS := $(addprefix $(BUILD)/,start.o cache_asm.o system_asm.o main.o)

all: $(BUILD)/stub.bin

check: $(BUILD)/stub.bin
	cmp $< $(ORIGINAL)

$(BUILD)/stub.bin: $(BUILD)/stub.elf
	$(CROSS)objcopy -O binary $< $@

$(BUILD)/stub.elf: $(OBJS) stub.ld
	$(CROSS)ld -T stub.ld -Map $(BUILD)/stub.map -o $@ $(OBJS)

$(BUILD)/main.o: main.c $(IPC)/ipc.h Makefile | $(BUILD)
	$(CC) -g $(MACHDEP) -Wall -Os -fno-asynchronous-unwind-tables -fno-unwind-tables -I$(IPC) -c $< -o $@

vpath %.S $(RUNTIME)
$(BUILD)/%.o: %.S $(RUNTIME)/asm.h Makefile | $(BUILD)
	$(CC) -g $(MACHDEP) -I$(RUNTIME) -c $< -o $@

$(BUILD):
	mkdir -p $@

.PHONY: all check
