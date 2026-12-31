ZIG      ?= zig
PYTHON   ?= python3
TARGET   ?= rx100m2
ARM_TGT  := arm-linux-musleabi
ARM_CPU  := mpcorenovfp

ifeq ($(TARGET),rx100m1)
  TARGET_CPPFLAGS := -DRX100_TARGET_M1=1
  BUILD_DIR := build-rx100m1
else ifeq ($(TARGET),rx100m1_v110)
  TARGET_CPPFLAGS := -DRX100_TARGET_M1=1 -DRX100_TARGET_M1_V110=1
  BUILD_DIR := build-rx100m1_v110
else ifeq ($(TARGET),rx100m2)
  TARGET_CPPFLAGS :=
  BUILD_DIR := build
else
  $(error Unsupported TARGET '$(TARGET)'; use rx100m1, rx100m1_v110 or rx100m2)
endif

CFLAGS   := -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror \
            -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
            $(TARGET_CPPFLAGS) -Iinclude

.PHONY: all clean test presets verify-elf

all: $(BUILD_DIR)/rx100_isp_test $(BUILD_DIR)/bionz_im_launcher $(BUILD_DIR)/bionz_looks.so verify-elf presets

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Link-time stub so lld emits DT_NEEDED libsonydl.so cleanly
$(BUILD_DIR)/libsonydl.so: src/libsonydl_stub.c | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -shared -fPIC \
	  -Wl,-soname,libsonydl.so -Wl,--build-id=none -o $@ $<

# Zero-libc static ARMv6 SoftVFP binary for Linux 2.6.29 (pmca-console serviceshell testing)
$(BUILD_DIR)/rx100_isp_test: src/rx100_isp_test.c src/isp_engine.h src/osd_hud.h src/rx100_input.h src/linux_eabi_sys.h include/blook_format.h include/cxd4132_isp.h | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -static -Wl,--build-id=none -o $@ src/rx100_isp_test.c

# Tiny static ARMv6 im.elf wrapper for cold-boot persistence (no LD_PRELOAD, SD kill switch)
$(BUILD_DIR)/bionz_im_launcher: src/bionz_im_launcher.c src/linux_eabi_sys.h | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -static -Wl,--build-id=none -o $@ src/bionz_im_launcher.c

# Zero-libc LD_PRELOAD shared object: 2 PT_LOAD (RX+RW), SysV DT_HASH, lazy binding, DT_NEEDED libsonydl.so
$(BUILD_DIR)/bionz_looks.so: src/bionz_looks.c src/sonyld_2seg.ld $(BUILD_DIR)/libsonydl.so src/isp_engine.h src/linux_eabi_sys.h include/blook_format.h include/cxd4132_isp.h | $(BUILD_DIR)
	$(ZIG) cc -target $(ARM_TGT) -mcpu=$(ARM_CPU) $(CFLAGS) -nostdlib -shared -fPIC \
	  -Wl,-z,norelro -Wl,-z,lazy -Wl,--hash-style=sysv -Wl,--build-id=none \
	  -Wl,-T,src/sonyld_2seg.ld -L$(BUILD_DIR) -lsonydl -o $@ src/bionz_looks.c

verify-elf: $(BUILD_DIR)/rx100_isp_test $(BUILD_DIR)/bionz_im_launcher $(BUILD_DIR)/bionz_looks.so
	$(PYTHON) tools/check_elf.py $(BUILD_DIR)/rx100_isp_test $(BUILD_DIR)/bionz_looks.so $(BUILD_DIR)/bionz_im_launcher

presets: | $(BUILD_DIR)
	$(PYTHON) tools/cube_to_blook.py recipes presets/recipes.json -o $(BUILD_DIR)/LOOKS

test:
	$(PYTHON) -m unittest discover -s tests -v

clean:
	rm -rf $(BUILD_DIR)
