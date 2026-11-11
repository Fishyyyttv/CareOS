# care.mk -- Makefile template for CareOS programs built outside the kernel tree.
#
#   SDK  ?= path to the CareOS SDK (directory containing bin/care-cc)
#   APP  =  program name   (output: $(BUILD)/$(APP).elf)
#   SRCS =  C sources
#
# Include it from your own Makefile:   include $(SDK)/mk/care.mk
SDK    ?= $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))/..
BUILD  ?= build
CARECC := $(SDK)/bin/care-cc
CAREFLAGS ?=

.PHONY: all clean
all: $(BUILD)/$(APP).elf

$(BUILD)/$(APP).elf: $(SRCS) $(wildcard *.h) $(SDK)/include/care.h $(SDK)/include/careos_abi.h
	@mkdir -p $(BUILD)
	CARE_SDK=$(SDK) CARE_BUILD=$(BUILD)/.care $(CARECC) $(CAREFLAGS) -o $@ $(SRCS)

clean:
	rm -rf $(BUILD)
