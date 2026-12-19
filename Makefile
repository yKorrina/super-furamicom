# Plain make build for Linux, macOS and MSYS2. CMake works too (see README).

CXX      ?= g++
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++17 -Wall -Wextra -Isrc $(shell sdl2-config --cflags)
LDLIBS   += $(shell sdl2-config --libs)
THREAD_FLAGS ?= -pthread

CORE = controller cpu spc700 dsp apu ppu bus cartridge superfx sa1 dsp1 necdsp sdd1 srtc spc7110 cx4 bsx msu1 system rewind analog crt audioout pacer runahead
FRONT = main app ui font settings library toolwindow visualizer manipulator netplay
TESTS = superfx_test apu_test sa1_test dsp1_test ppu_test necdsp_test pacer_test runahead_test spc7110_test cx4_test bsx_test controller_test cart_test cpu_test

OBJ = build/obj
EXE =
ifeq ($(OS),Windows_NT)
  EXE = .exe
  FRONT += win32_ui
  LDLIBS += -lcomctl32 -lcomdlg32 -lole32 -lshell32 -luuid -lws2_32 -lwinmm -luxtheme -mwindows
  RES = $(OBJ)/furamicom_res.o
endif

CORE_OBJS = $(CORE:%=$(OBJ)/%.o)
FRONT_OBJS = $(FRONT:%=$(OBJ)/%.o)

all: furamicom$(EXE)

furamicom$(EXE): $(CORE_OBJS) $(FRONT_OBJS) $(RES)
	$(CXX) $^ -o $@ $(THREAD_FLAGS) $(LDLIBS)

$(OBJ)/%.o: src/%.cpp $(wildcard src/*.hpp src/*.inc) | $(OBJ)
	$(CXX) $(CXXFLAGS) $(THREAD_FLAGS) -c $< -o $@

$(OBJ)/furamicom_res.o: assets/furamicom.rc assets/furamicom.ico assets/furamicom.manifest | $(OBJ)
	windres $< -O coff -o $@

$(OBJ):
	mkdir -p $(OBJ)

build/%: tests/%.cpp $(CORE_OBJS)
	$(CXX) $(CXXFLAGS) $(THREAD_FLAGS) $< $(CORE_OBJS) -o $@

test: $(TESTS:%=build/%)
	@for t in $(TESTS); do ./build/$$t || exit 1; done

clean:
	rm -rf build furamicom furamicom.exe

.PHONY: all test clean
