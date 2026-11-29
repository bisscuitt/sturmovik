# Builds the tiny helper exes that live on the Win98 base image / test drive.
TC ?= ../../../build/toolchain/llvm-mingw-20261104-ucrt-ubuntu-22.04-x86_64/bin
CC := $(TC)/i686-w64-mingw32-gcc
OUT ?= ../../../build/vm/guest
W98 := -nostdlib -ffreestanding -fno-stack-protector -Os -s -e _start@0 \
       -Wl,--major-subsystem-version,4 -Wl,--minor-subsystem-version,0 \
       -Wl,--major-os-version,4 -Wl,--minor-os-version,0 -Wl,--disable-dynamicbase \
       -Wl,--disable-nxcompat -Wl,--disable-high-entropy-va -Wl,--no-insert-timestamp
all: $(OUT)/findrun.exe $(OUT)/w98shut.exe $(OUT)/hello98.exe $(OUT)/ddtest.exe
$(OUT)/w98shut.exe: w98shut.c | $(OUT)
	$(CC) $(W98) -mwindows -o $@ $< -lkernel32 -luser32
$(OUT)/hello98.exe: hello98.c | $(OUT)
	$(CC) $(W98) -mwindows -o $@ $< -lkernel32 -luser32 -lgdi32
$(OUT)/ddtest.exe: ddtest.c | $(OUT)
	$(CC) $(W98) -mwindows -o $@ $< -lkernel32 -luser32 -lgdi32 -lddraw -ldsound -lwinmm
$(OUT)/findrun.exe: findrun.c | $(OUT)
	$(CC) $(W98) -mwindows -o $@ $< -lkernel32
$(OUT):
	mkdir -p $@
