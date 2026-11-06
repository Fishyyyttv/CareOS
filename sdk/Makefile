CC := gcc
LD := ld
PYTHON ?= python3
OUT ?= build
APP ?= hello
SOURCE ?= examples/$(APP).c
CFLAGS := -m64 -mcmodel=large -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables -mno-red-zone -mno-sse -mno-mmx -nostdlib -O2 -Wall -Wextra -Iinclude
.PHONY: all
all: $(OUT)/$(APP).elf
$(OUT):
	mkdir -p $@
$(OUT)/$(APP).o: $(SOURCE) include/care.h | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/care.o: care.c include/care.h | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/crt0.o: crt0.S | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/$(APP).elf: $(OUT)/$(APP).o $(OUT)/care.o $(OUT)/crt0.o app.ld stamp.py
	$(LD) -m elf_x86_64 -T app.ld -o $@ $(OUT)/crt0.o $(OUT)/$(APP).o $(OUT)/care.o
	$(PYTHON) stamp.py $@
