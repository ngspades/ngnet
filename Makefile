# SPDX-License-Identifier: GPL-3.0-or-later
# A thin wrapper over CMake for POSIX make projects (LSD, ...):
#
#   make                 builds build/libngnet.a (and libdatachannel, fetched on first use)
#   make install PREFIX=/usr/local     installs the library, the headers and ngnet.pc
#   make test            runs the tests (ctest)
#
# then, in the other project:  CFLAGS += -include ngnet/enet.h -I<prefix>/include
#                              LDLIBS += $(shell pkg-config --libs ngnet)
# or without pkg-config:       -lngnet -ldatachannel -ljuice -lusrsctp -lstdc++ -lcurl -lcrypto -lpthread
#
# Variables: PREFIX, BUILD (build directory), CMAKE_ARGS (extra), e.g.
#   make CMAKE_ARGS="-DNGNET_ENET_HEADER=enet6/enet.h -DNGNET_ENET_INCLUDE_DIR=/path -DNGNET_ENET_LIBRARY=/path/libenet6.a"
PREFIX ?= /usr/local
BUILD ?= build
CMAKE ?= cmake
CMAKE_ARGS ?=

all: $(BUILD)/Makefile
	$(CMAKE) --build $(BUILD) --parallel --target ngnet

$(BUILD)/Makefile:
	$(CMAKE) -S . -B $(BUILD) -DCMAKE_BUILD_TYPE=Release -DNGNET_TESTS=OFF -DCMAKE_INSTALL_PREFIX=$(PREFIX) $(CMAKE_ARGS)

install: all
	$(CMAKE) --install $(BUILD)

test:
	$(CMAKE) -S . -B $(BUILD)-test -DCMAKE_BUILD_TYPE=Debug -DNGNET_TESTS=ON $(CMAKE_ARGS)
	$(CMAKE) --build $(BUILD)-test --parallel
	ctest --test-dir $(BUILD)-test --output-on-failure

clean:
	rm -rf $(BUILD) $(BUILD)-test

.PHONY: all install test clean
