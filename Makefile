# SPDX-License-Identifier: MIT
# descent64 — clean-room MIT C99 N64 engine (Descent 1 & 2, multiplayer-first, libn64midi).
# Targets: provcheck, midi-lib, cook, host, unit, sdk-check, elf, rom, wasm, web, test-ares-4mb, test-ares-8mb, clean.
.DEFAULT_GOAL := host

BUILD_DIR       ?= build
BUILD_DIR       := $(abspath $(BUILD_DIR))
WEB_SYNTH_BUILD ?= $(BUILD_DIR)/web-synth
GEN := $(BUILD_DIR)/generated
PACK := $(BUILD_DIR)/descent64.pack

N64MIDI_DIR   ?= ../n64midi
N64MIDI_BUILD ?= $(BUILD_DIR)/n64midi
N64MIDI_HOST  := $(N64MIDI_BUILD)/libn64midi-host.a
N64MIDI_N64   := $(N64MIDI_BUILD)/libn64midi-n64.a

N64_INST      ?= /opt/libdragon
N64_GCCPREFIX ?= /opt/mips64-toolchain
LIBDRAGON_REV := 87ae4713d92227df32d9fee8fe2637786bd827c4
N64_TLBCODE   := 1
N64_TLBCODE_UNITS := $(BUILD_DIR)/units.json
export N64_INST N64_GCCPREFIX BUILD_DIR N64MIDI_DIR

HOST_CC ?= gcc
WASM_CC ?= clang
PYTHON  ?= python3
D64_TEST ?= 0
D64_PLAYTHROUGH ?= 0
D64_DATA ?= data/d1
D64_SF2  ?=

ifeq ($(D64_PLAYTHROUGH),1)
D64_TEST := 1
endif

WARN := -Wall -Wextra -Werror
COMMON := -I. -Iinclude -I$(GEN) -I$(N64MIDI_DIR)/include -ffp-contract=off -fno-fast-math
ifeq ($(D64_PLAYTHROUGH),1)
COMMON += -DD64_PLAYTHROUGH=1
endif
PREFIX_MAP_FLAGS := \
	$(if $(HOME),-ffile-prefix-map=$(HOME)=/build) \
	-ffile-prefix-map=$(BUILD_DIR)=/build \
	-ffile-prefix-map=$(abspath $(N64MIDI_BUILD))=/build/n64midi \
	-ffile-prefix-map=$(abspath $(N64MIDI_DIR))=/n64midi \
	-ffile-prefix-map=$(abspath $(N64_GCCPREFIX))=/toolchain \
	-ffile-prefix-map=$(abspath $(N64_INST))=/sdk \
	-ffile-prefix-map=$(abspath .)=.

ENGINE_SRCS := \
	engine/core/fmt.c \
	engine/core/log.c \
	engine/core/fixed.c \
	engine/core/app.c \
	engine/mem/budget.c \
	engine/mem/pool.c \
	engine/code/code.c \
	engine/code/init.c \
	engine/code/test.c \
	engine/io/io.c \
	engine/res/filetable.c \
	engine/res/res.c \
	engine/res/load_level.c \
	engine/render/portal.c \
	engine/render/render.c \
	engine/render/split.c \
	engine/snd/music.c \
	engine/snd/sd_wav.c \
	engine/save/save.c \
	engine/ui/font.c \
	engine/ui/front_state.c \
	engine/ui/front.c \
	game/game.c

HOST_SRCS := $(ENGINE_SRCS) \
	plat/host/sys.c \
	plat/host/sd_music.c \
	plat/host/gpu.c \
	plat/host/main.c

CART_SRCS := $(ENGINE_SRCS) \
	plat/n64/sys.c \
	plat/n64/surfaces.c \
	plat/n64/display.c \
	plat/n64/heap.c \
	plat/n64/code.c \
	plat/n64/fatal.c \
	plat/n64/fmt-sdk.c \
	plat/n64/snd.c \
	plat/n64/sd_music.c \
	plat/n64/gpu/gpu.c \
	plat/n64/main.c

COOK_SRCS := \
	tools/cook/cook_pack.c \
	tools/cook/d64_formats.c \
	tools/cook/d64_midi_cook.c

.PHONY: provcheck midi-lib cook host unit sdk-check elf rom wasm web test-ares-4mb test-ares-8mb clean

provcheck:
	@$(PYTHON) tools/run/provcheck.py

midi-lib:
	@$(MAKE) -C $(N64MIDI_DIR) BUILD_DIR=$(N64MIDI_BUILD) all

$(N64MIDI_HOST) $(N64MIDI_N64):
	@$(MAKE) -C $(N64MIDI_DIR) BUILD_DIR=$(N64MIDI_BUILD) all

# --- Generated TLB code unit tables (engine/code/units.def) ---
$(GEN)/units.h $(BUILD_DIR)/units.json: engine/code/units.def engine/code/units.py
	@mkdir -p $(GEN)
	$(PYTHON) engine/code/units.py engine/code/units.def $(BUILD_DIR)/units.json $(GEN)/units.h

# --- Host asset cooker (strict C99 + libn64midi HMP->SMF->MIDD/MIDB) ---
COOK_BIN := $(BUILD_DIR)/cook_pack
$(COOK_BIN): $(COOK_SRCS) tools/cook/d64_formats.h tools/cook/d64_midi_cook.h tools/cook/d64_cook.h include/d64/pack.h include/d64/gpu.h include/d64/limits.h | provcheck
	@mkdir -p $(BUILD_DIR)
	$(HOST_CC) -std=c99 -O2 -Wall -Wextra -Iinclude -Itools/cook $(COOK_SRCS) -lm -o $@

$(PACK): $(COOK_BIN)
	@if [ "$(DESCENT_BAKE_SYNTH)" = "1" ]; then \
	  $(COOK_BIN) --synth --out $(PACK); \
	  $(PYTHON) tools/cook/pack_midi.py --pack $(PACK) --synth; \
	else \
	  d2_hog=""; d2_ham=""; d1_hog=""; d1_pig=""; \
	  for f in DESCENT2.HOG descent2.hog; do [ -f "$(D64_DATA)/$$f" ] && d2_hog="$(D64_DATA)/$$f" && break; done; \
	  for f in DESCENT2.HAM descent2.ham; do [ -f "$(D64_DATA)/$$f" ] && d2_ham="$(D64_DATA)/$$f" && break; done; \
	  for f in DESCENT.HOG descent.hog;   do [ -f "$(D64_DATA)/$$f" ] && d1_hog="$(D64_DATA)/$$f" && break; done; \
	  for f in DESCENT.PIG descent.pig;   do [ -f "$(D64_DATA)/$$f" ] && d1_pig="$(D64_DATA)/$$f" && break; done; \
	  if [ -n "$$d2_hog" ] && [ -n "$$d2_ham" ]; then \
	    $(COOK_BIN) --data "$(D64_DATA)" --out $(PACK); \
	    $(PYTHON) tools/cook/pack_midi.py --pack $(PACK) --hog "$$d2_hog" $(if $(D64_SF2),--soundfont "$(D64_SF2)"); \
	  elif [ -n "$$d1_hog" ] && [ -n "$$d1_pig" ]; then \
	    $(COOK_BIN) --data "$(D64_DATA)" --out $(PACK); \
	    $(PYTHON) tools/cook/pack_midi.py --pack $(PACK) --hog "$$d1_hog" $(if $(D64_SF2),--soundfont "$(D64_SF2)"); \
	  else \
	    $(COOK_BIN) --synth --out $(PACK); \
	    $(PYTHON) tools/cook/pack_midi.py --pack $(PACK) --synth; \
	  fi; \
	fi

cook: $(PACK)

# --- 32-bit host build (-m32, strict C99, links libn64midi-host.a) ---
HOST_BIN  := $(BUILD_DIR)/d64-host
HOST_OBJS := $(patsubst %.c,$(BUILD_DIR)/host/%.o,$(HOST_SRCS))
HOST_CFLAGS := -std=c99 -m32 -O2 -g $(WARN) $(COMMON) -DD64_HOST=1 -DN64MIDI_HOST=1 $(if $(filter 1,$(D64_PLAYTHROUGH)),-DD64_TEST=1)

$(BUILD_DIR)/host/%.o: %.c $(GEN)/units.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -MMD -MP -c $< -o $@

$(HOST_BIN): $(HOST_OBJS) $(N64MIDI_HOST) | provcheck
	@mkdir -p $(dir $@)
	$(HOST_CC) -m32 -o $@ $(HOST_OBJS) $(N64MIDI_HOST) -lm

host: $(HOST_BIN) $(PACK)

unit: host
	D64_NO_PAK=1 $(HOST_BIN) --selftest --pack $(PACK)
	$(HOST_BIN) --selftest --pack $(PACK)

# --- N64 Cart Build (pinned libdragon tlbcode SDK + native RSP 3D + libn64midi-n64.a) ---
LIBDRAGON_PREVIEW := 2
-include $(N64_INST)/include/n64.mk

ELF := $(BUILD_DIR)/descent64.elf
ROM := $(BUILD_DIR)/descent64.z64

CART_OBJS := $(patsubst %.c,$(BUILD_DIR)/cart/%.o,$(CART_SRCS)) \
             $(BUILD_DIR)/cart/plat/n64/start.o \
             $(BUILD_DIR)/cart/plat/n64/gpu/rsp_d3gpu.o

N64_CFLAGS += -O2 -g $(WARN) $(COMMON) $(PREFIX_MAP_FLAGS) -DD64_TEST=$(D64_TEST) -isystem $(N64_INST)/mips64-elf/include
N64_CFLAGS += -ffunction-sections -fdata-sections -Wno-error=unused-function
N64_LDFLAGS += --gc-sections -Map=$(BUILD_DIR)/descent64.map
N64_LDFLAGS += --wrap __do_global_ctors
N64_LDFLAGS += --wrap malloc --wrap calloc --wrap realloc --wrap memalign --wrap free --wrap sbrk --wrap sbrk_top
N64_LDFLAGS += --wrap _malloc_r --wrap _calloc_r --wrap _realloc_r --wrap _memalign_r --wrap _free_r --wrap _sbrk_r
N64_LDFLAGS += --wrap malloc_usable_size --wrap mallinfo --wrap valloc --wrap pvalloc --wrap realloc_uncached --wrap _valloc_r --wrap _pvalloc_r
N64_LDFLAGS += --wrap _malloc_usable_size_r --wrap _mallinfo_r
N64_LDFLAGS += --wrap debug_assert_func_f --wrap setvbuf --wrap abort
N64_LDFLAGS += --wrap printf --wrap fprintf --wrap vprintf --wrap vfprintf --wrap snprintf --wrap vsnprintf --wrap sprintf --wrap vsprintf
N64_LDFLAGS += --wrap fwrite --wrap fputs --wrap puts --wrap fputc --wrap putchar
N64_LDFLAGS += --wrap disk_initialize --wrap disk_status --wrap disk_read --wrap disk_write --wrap disk_ioctl --wrap get_fattime
N64_LDFLAGS += --emit-relocs

N64_ROM_TITLE = "Descent 64"
N64_ROM_SAVETYPE = sram256k
N64_ROM_EXPANSIONPAK = unused
N64_TOOLFILES += --offset 1048576 $(PACK)

sdk-check:
	@$(PYTHON) plat/n64/sdk-check.py "$(N64_INST)/MANIFEST.json" "$(LIBDRAGON_REV)"

$(BUILD_DIR)/cart/%.o: %.c $(GEN)/units.h
	@mkdir -p $(dir $@)
	$(N64_CC) $(N64_CFLAGS) $(if $(filter plat/n64/%,$<),-std=gnu99,-std=c99) -MMD -MP -c $< -o $@

$(BUILD_DIR)/cart/plat/n64/start.o: plat/n64/start.S
	@mkdir -p $(dir $@)
	$(N64_CC) $(N64_ASFLAGS) -c $< -o $@

RSP_OBJ_DIR := $(BUILD_DIR)/cart/plat/n64/gpu
$(RSP_OBJ_DIR)/rsp_d3gpu.o: plat/n64/gpu/rsp_d3gpu.S plat/n64/gpu/rsp_d3gpu_tri.inc plat/n64/gpu/rsp_d3gpu.h
	@mkdir -p $(RSP_OBJ_DIR)
	$(N64_CC) $(N64_RSPASFLAGS) -Iplat/n64/gpu -L$(N64_LIBDIR) -nostartfiles -Wl,-Trsp.ld -Wl,--gc-sections \
	  -Wl,-Map=$(RSP_OBJ_DIR)/rsp_d3gpu.map -o $(RSP_OBJ_DIR)/rsp_d3gpu.elf $<
	set -e; cd $(RSP_OBJ_DIR); \
	$(N64_OBJCOPY) -O binary -j .text rsp_d3gpu.elf rsp_d3gpu.text.bin; \
	$(N64_OBJCOPY) -O binary -j .data rsp_d3gpu.elf rsp_d3gpu.data.bin; \
	$(N64_OBJCOPY) -O binary -j .meta --set-section-flags .meta=alloc,load rsp_d3gpu.elf rsp_d3gpu.meta.bin; \
	[ -s rsp_d3gpu.meta.bin ] || printf '\0' >rsp_d3gpu.meta.bin; \
	for s in text data meta; do \
	  $(N64_OBJCOPY) -I binary -O elf32-bigmips -B mips4300 \
	    --redefine-sym _binary_rsp_d3gpu_$${s}_bin_start=rsp_d3gpu_$${s}_start \
	    --redefine-sym _binary_rsp_d3gpu_$${s}_bin_end=rsp_d3gpu_$${s}_end \
	    --redefine-sym _binary_rsp_d3gpu_$${s}_bin_size=rsp_d3gpu_$${s}_size \
	    --set-section-alignment .data=16 rsp_d3gpu.$$s.bin rsp_d3gpu.$$s.o; \
	done; \
	$(N64_LD) -relocatable rsp_d3gpu.text.o rsp_d3gpu.data.o rsp_d3gpu.meta.o -o rsp_d3gpu.o; \
	rm -f rsp_d3gpu.text.bin rsp_d3gpu.data.bin rsp_d3gpu.meta.bin rsp_d3gpu.text.o rsp_d3gpu.data.o rsp_d3gpu.meta.o

$(ELF): CC=$(N64_CC)
$(ELF): CXX=$(N64_CXX)
$(ELF): LDFLAGS=$(N64_LDFLAGS)
$(ELF): $(CART_OBJS) $(N64MIDI_N64) $(N64_TLBCODE_UNITS) | provcheck sdk-check

elf: $(ELF)
	@$(PYTHON) tools/run/size_gate.py --pools include/d64/pools.def --json $(BUILD_DIR)/size.json $(ELF)
	@$(PYTHON) tools/run/fmt-link-gate.py $(ELF) --nm $(N64_GCCPREFIX)/bin/mips64-elf-nm --size-json $(BUILD_DIR)/size.json
	@$(PYTHON) tools/run/unit-refs.py $(ELF) engine/code/units.def

$(ROM): $(ELF) $(PACK) tools/run/size_gate.py tools/run/fmt-link-gate.py tools/run/unit-refs.py
	$(PYTHON) tools/run/size_gate.py $< --json $(BUILD_DIR)/size.json --pools include/d64/pools.def
	$(PYTHON) tools/run/fmt-link-gate.py $< --nm $(N64_GCCPREFIX)/bin/mips64-elf-nm --size-json $(BUILD_DIR)/size.json
	$(PYTHON) tools/run/unit-refs.py $< engine/code/units.def
	$(N64_TLBCODE_TOOL) pack $< $<.tlbcode
	$(N64_SYM) --all $< $<.sym
	cp $< $<.stripped
	$(N64_STRIP) -s $<.stripped
	$(N64_ELFCOMPRESS) -o $(dir $<) -c $(N64_ROM_ELFCOMPRESS) $<.stripped
	$(N64_TOOL) $(N64_TOOLFLAGS) --output $@.tmp --align 256 $<.stripped $<.sym $<.tlbcode $(N64_TOOLFILES)
	$(N64_ED64ROMCONFIG) $(N64_ED64ROMCONFIGFLAGS) $@.tmp
	@$(PYTHON) -c 'import os; sz=os.path.getsize("$@.tmp"); assert sz <= 64*1024*1024, f"ROM {sz} > 64 MiB"; print(f"rom PASS: {sz} bytes ({sz/1048576:.2f} MiB)")'
	mv $@.tmp $@

rom: $(ROM)

# --- Freestanding C99 WebAssembly ROM Patcher & Static Web Bundle ---
WASM_SRCS := tools/wasm/wasm_libc.c tools/wasm/patcher_wasm.c $(COOK_SRCS)
WASM_HDRS := $(wildcard tools/wasm/include/*.h) tools/cook/d64_formats.h tools/cook/d64_midi_cook.h tools/cook/d64_cook.h include/d64/pack.h include/d64/gpu.h include/d64/limits.h
WASM_OUT  := web/descent64-patcher.wasm
WASM_CFLAGS := --target=wasm32 -std=c99 -O2 -ffunction-sections -fdata-sections -Wall -Wextra \
	-ffreestanding -nostdlib -fno-builtin -DD64_WASM=1 -DD64_COOK_NO_MAIN=1 \
	-Itools/wasm/include -Iinclude -Itools/cook $(PREFIX_MAP_FLAGS)

$(WASM_OUT): $(WASM_SRCS) $(WASM_HDRS) | provcheck
	@mkdir -p $(dir $@)
	$(WASM_CC) $(WASM_CFLAGS) \
	  -Wl,--no-entry -Wl,--export=wasm_alloc -Wl,--export=wasm_reset -Wl,--export=wasm_patch_rom \
	  -Wl,--export=wasm_d2_clear -Wl,--export=wasm_d2_add_file -Wl,--export=wasm_patch_rom_d2 \
	  -Wl,--initial-memory=67108864 -Wl,--max-memory=536870912 -Wl,-z,stack-size=1048576 \
	  -Wl,--allow-undefined -Wl,--gc-sections -Wl,--strip-all \
	  $(WASM_SRCS) -o $@
	@ls -lh $@

wasm: $(WASM_OUT)

web:
	@rm -f web/descent64-base.z64
	@$(MAKE) wasm
	@$(MAKE) rom DESCENT_BAKE_SYNTH=1 D64_TEST=0 BUILD_DIR=$(WEB_SYNTH_BUILD)
	@mkdir -p web
	@cp $(WEB_SYNTH_BUILD)/descent64.z64 web/descent64-base.z64
	@ls -lh web/descent64-patcher.wasm web/descent64-base.z64 web/gm_bank.bin

test-ares-4mb:
	@$(MAKE) rom D64_TEST=1 BUILD_DIR=$(BUILD_DIR)-test
	@tools/run/ares.sh $(BUILD_DIR)-test/out-4mb $(BUILD_DIR)-test/descent64.z64 4mb 90

test-ares-8mb:
	@$(MAKE) rom D64_TEST=1 BUILD_DIR=$(BUILD_DIR)-test
	@tools/run/ares.sh $(BUILD_DIR)-test/out-8mb $(BUILD_DIR)-test/descent64.z64 8mb 90

clean:
	rm -rf $(BUILD_DIR) $(BUILD_DIR)-test

-include $(wildcard $(BUILD_DIR)/host/*/*.d $(BUILD_DIR)/host/*/*/*.d $(BUILD_DIR)/cart/*/*.d $(BUILD_DIR)/cart/*/*/*.d)
