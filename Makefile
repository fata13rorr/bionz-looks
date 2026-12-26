ZIG      ?= zig
PYTHON   ?= python3
ARM_TGT  := arm-linux-musleabi
ARM_CPU  := mpcorenovfp
CFLAGS   := -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -Iinclude

BUILD_DIR := build

.PHONY: all clean test presets

all: $(BUILD_DIR)/rx100_isp_test $(BUILD_DIR)/bionz_looks.so presets

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Zero-libc static ARMv6 SoftVFP binary for Linux 2.6.29 (pmca-console serviceshell testing)
$(BUILD_DIR)/rx100_isp_test: src/rx100_isp_test.c src/isp_engine.h src/linux_eabi_sys.h include/blook_format.h include/cxd4132_isp.h | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -static -Wl,--build-id=none -o $@ src/rx100_isp_test.c

# Zero-libc LD_PRELOAD shared object for Sony im.elf (/lib/libsonyld.so + libsonydl.so)
$(BUILD_DIR)/bionz_looks.so: src/bionz_looks.c src/isp_engine.h src/linux_eabi_sys.h include/blook_format.h include/cxd4132_isp.h | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -shared -fPIC -Wl,--allow-shlib-undefined -Wl,--build-id=none -o $@ src/bionz_looks.c

presets: | $(BUILD_DIR)
	$(PYTHON) tools/cube_to_blook.py recipes presets/recipes.json -o $(BUILD_DIR)/LOOKS

test:
	$(PYTHON) -m unittest discover -s tests -v

clean:
	rm -rf $(BUILD_DIR)
