DEVKITPRO   ?= /opt/devkitpro
LIBOUNCE    ?= $(DEVKITPRO)/libounce
LOADER_MAIN ?= ../loader_main
OUT_NRO     ?= ../sw2-nro-forwarder.nro
PYTHON      ?= python3
SKIP_EMBED  ?= 0

APP_TITLE   := SW2 NRO Forwarder
APP_AUTHOR  := ImDella
APP_VERSION := 1.1.0

PREFIX      := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC          := $(PREFIX)gcc
NACPTOOL    := $(DEVKITPRO)/tools/bin/nacptool
ELF2NRO     := $(DEVKITPRO)/tools/bin/elf2nro

BUILD_DIR   := build
ELF_OUT     := $(BUILD_DIR)/sw2-nro-forwarder.elf
NACP_OUT    := $(BUILD_DIR)/sw2-nro-forwarder.nacp
EMBED_C     := $(BUILD_DIR)/embedded_loader.c
EMBED_H     := $(BUILD_DIR)/embedded_loader.h

ARCH_FLAGS  := -mcpu=cortex-a78c+crypto -mtp=soft -fPIE
COMMON_DEFS := -D__SWITCH__ -D__SWITCH2__ -isystem $(LIBOUNCE)/include -Isource -Ithird_party -I$(BUILD_DIR)
CFLAGS_BASE := -std=c11 $(ARCH_FLAGS) -O2 -ffunction-sections -fdata-sections $(COMMON_DEFS) -MMD -MP
CFLAGS_WARN := -Wall -Wextra -Werror
CFLAGS_STB  := -Wno-unused-function -Wno-sign-compare -Wno-unused-but-set-variable
LDFLAGS     := -specs=$(LIBOUNCE)/switch.specs $(ARCH_FLAGS) -L$(LIBOUNCE)/lib
LIBS        := -lounce -lm

CORE_SRCS := \
	source/sha256.c \
	source/lz4_min.c \
	source/nsp_core.c \
	source/nro_scan.c \
	source/gfx.c \
	source/ui.c \
	source/main_switch.c

CORE_OBJS  := $(patsubst source/%.c,$(BUILD_DIR)/%.o,$(CORE_SRCS))
STB_OBJ    := $(BUILD_DIR)/stb_impl.o
EMBED_OBJ  := $(BUILD_DIR)/embedded_loader.o
ALL_OBJS   := $(CORE_OBJS) $(STB_OBJ) $(EMBED_OBJ)
DEPS       := $(ALL_OBJS:.o=.d)

.PHONY: all clean

all: $(OUT_NRO)

ifeq ($(SKIP_EMBED),1)
$(EMBED_C) $(EMBED_H):
	@test -f "$(EMBED_C)" && test -f "$(EMBED_H)"
else
$(EMBED_C) $(EMBED_H): $(LOADER_MAIN) tools/embed_bin.py
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) tools/embed_bin.py "$(LOADER_MAIN)" "$(EMBED_C)" "$(EMBED_H)" EMBEDDED_LOADER_MAIN
endif

$(BUILD_DIR)/%.o: source/%.c $(EMBED_H)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_WARN) -c $< -o $@

$(STB_OBJ): source/stb_impl.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_STB) -c $< -o $@

$(EMBED_OBJ): $(EMBED_C) $(EMBED_H)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_WARN) -c $< -o $@

$(ELF_OUT): $(ALL_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) $(ALL_OBJS) $(LIBS) -o $@

$(NACP_OUT): Makefile
	@mkdir -p $(dir $@)
	$(NACPTOOL) --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(OUT_NRO): $(ELF_OUT) $(NACP_OUT) assets/icon.jpg
	@mkdir -p $(dir $@)
	$(ELF2NRO) $< $@ --icon=assets/icon.jpg --nacp=$(NACP_OUT)

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
