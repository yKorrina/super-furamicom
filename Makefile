# Plain make build for Linux, macOS and MSYS2. CMake works too (see README).

CXX      ?= g++
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++17 -Wall -Wextra -Isrc $(shell sdl2-config --cflags)
LDLIBS   += $(shell sdl2-config --libs)

CORE = cpu spc700 dsp apu ppu bus cartridge superfx sa1 dsp1 msu1 system
FRONT = main app ui settings library toolwindow visualizer manipulator
TESTS = superfx_test apu_test sa1_test dsp1_test

OBJ = build/obj
EXE =
ifeq ($(OS),Windows_NT)
  EXE = .exe
  LDLIBS += -lcomdlg32 -lole32 -lshell32 -mwindows
  RES = $(OBJ)/furamicom_res.o
endif

CORE_OBJS = $(CORE:%=$(OBJ)/%.o)
FRONT_OBJS = $(FRONT:%=$(OBJ)/%.o)

all: furamicom$(EXE)

furamicom$(EXE): $(CORE_OBJS) $(FRONT_OBJS) $(RES)
	$(CXX) $^ -o $@ $(LDLIBS)

$(OBJ)/%.o: src/%.cpp $(wildcard src/*.hpp src/*.inc) | $(OBJ)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ)/furamicom_res.o: assets/furamicom.rc assets/furamicom.ico | $(OBJ)
	windres $< -O coff -o $@

$(OBJ):
	mkdir -p $(OBJ)

build/%: tests/%.cpp $(CORE_OBJS)
	$(CXX) $(CXXFLAGS) $< $(CORE_OBJS) -o $@

test: $(TESTS:%=build/%)
	@for t in $(TESTS); do ./build/$$t || exit 1; done

clean:
	rm -rf build furamicom furamicom.exe

.PHONY: all test clean
