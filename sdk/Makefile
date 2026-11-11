# CareOS SDK build. In-tree: `make -C sdk APP=hello` (used by the kernel Makefile).
# Standalone: see mk/care.mk and bin/care-cc.
OUT ?= build
APP ?= hello
SOURCE ?= examples/$(APP).c
EXAMPLES := hello wc fileio window
CARECC := CARE_SDK=$(CURDIR) CARE_BUILD=$(OUT)/sdk bin/care-cc

.PHONY: all examples sdk-test clean
all: $(OUT)/$(APP).elf

$(OUT)/$(APP).elf: $(SOURCE) include/care.h include/careos_abi.h include/care_gfx.h care.c care_gfx.c crt0.S app.ld bin/care-cc
	@mkdir -p $(OUT)
	$(CARECC) -o $@ $<

examples:
	for e in $(EXAMPLES); do $(MAKE) --no-print-directory APP=$$e || exit 1; done

# Builds + verifies every example from a pristine copy of the SDK only.
sdk-test:
	sh tests/sdk-test.sh

clean:
	rm -rf $(OUT)
