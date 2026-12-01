# LEGO Ninjago: Tournament loader for Linux handhelds
#
#   make arm      armhf binary for the handheld (zig cc, glibc >= 2.28)
#   make x86      i386 binary for testing on a PC with lib/x86/libLEGO_M1.so
#   make armtest  armhf binary with fake SDL/GL, runs under qemu-arm (logic tests)
#   make package  NextUI release zip in dist/
#
# The ARM build links against a stub libSDL2 (tools/sdl_stub.c), so no armhf SDL
# is needed at build time; the device's own libSDL2 is used at runtime.

SRC = src/main.c src/so_loader.c src/bionic.c src/jni.c src/gl.c src/sles.c src/atc.c
HDR = src/port.h src/so_loader.h
WARN = -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-result \
	-Wno-format-truncation -Wno-missing-field-initializers -Wno-sign-compare
CFLAGS_COMMON = -O2 -g $(WARN) -Isrc -Ithird_party -Ithird_party/SDL2 -D_REENTRANT -fno-strict-aliasing \
	-DSDL_DISABLE_IMMINTRIN_H -DSDL_DISABLE_MMINTRIN_H -DSDL_DISABLE_XMMINTRIN_H \
	-DSDL_DISABLE_EMMINTRIN_H -DSDL_DISABLE_PMMINTRIN_H
LIBS = -ldl -lpthread -lm
ZIG = tools/zigcc -target arm-linux-gnueabihf.2.28 -mcpu=cortex_a53

all: arm

build/arm/stub/libSDL2-2.0.so.0: tools/sdl_stub.c
	mkdir -p build/arm/stub
	$(ZIG) -shared -fPIC -o $@ -Wl,-soname,libSDL2-2.0.so.0 $<

arm: build/arm/ninjago
build/arm/ninjago: $(SRC) $(HDR) build/arm/stub/libSDL2-2.0.so.0
	$(ZIG) $(CFLAGS_COMMON) -o $@ $(SRC) build/arm/stub/libSDL2-2.0.so.0 $(LIBS) -Wl,-rpath,'$$ORIGIN/libs'

armtest: build/armtest/ninjago
build/armtest/ninjago: $(SRC) $(HDR) test/fakegl.c test/fake_sdl.c
	mkdir -p build/armtest
	$(ZIG) $(CFLAGS_COMMON) -DFAKE_PLATFORM -o $@ $(SRC) test/fakegl.c test/fake_sdl.c $(LIBS)

x86: build/x86/ninjago
build/x86/ninjago: $(SRC) $(HDR)
	mkdir -p build/x86
	gcc -m32 $(CFLAGS_COMMON) -o $@ $(SRC) -lSDL2 $(LIBS)

package: arm
	tools/package.sh

clean:
	rm -rf build dist
.PHONY: all arm x86 armtest package clean
