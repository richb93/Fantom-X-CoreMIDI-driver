ARCH ?= universal
ifeq ($(ARCH),universal)
ARCHS := x86_64 arm64
MIN_OS := 10.15
else ifeq ($(ARCH),arm64)
ARCHS := arm64
MIN_OS := 11.0
else
$(error Use ARCH=universal or ARCH=arm64)
endif
export ARCH ARCHS MIN_OS LIBUSB_SRC

.PHONY: all driver test clean
all: driver
	bash installer/build.sh

driver:
	bash driver/build.sh

test: driver
	clang++ -std=c++17 $(addprefix -arch ,$(ARCHS)) driver/test.cpp -framework CoreFoundation -framework CoreMIDI -o build/test
	cd build && ./test

clean:
	rm -rf build dist
