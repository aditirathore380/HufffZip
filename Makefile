# GNU make. On Windows with MinGW use:  mingw32-make
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude
CORE      = src/crc32.cpp src/huffman.cpp src/archive.cpp src/utils.cpp

ifeq ($(OS),Windows_NT)
  EXE    = .exe
  RUN    =
  LDFLAGS += -static
  RM     = del /Q
else
  EXE    =
  RUN    = ./
  RM     = rm -f
endif

all: huffzip$(EXE)

huffzip$(EXE): $(CORE) src/main.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

huffzip_tests$(EXE): $(CORE) tests/test_main.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

test: huffzip_tests$(EXE)
	$(RUN)huffzip_tests$(EXE)

clean:
	$(RM) huffzip$(EXE) huffzip_tests$(EXE)

.PHONY: all test clean
