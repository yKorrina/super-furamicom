cmake_minimum_required(VERSION 3.16)
project(SuperFuramicom VERSION 0.3.7 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(FURAMICOM_TESTS "Build the unit tests" ON)

find_package(SDL2 CONFIG QUIET)
if(NOT SDL2_FOUND)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
  add_library(SDL2::SDL2 ALIAS PkgConfig::SDL2)
endif()

if(MSVC)
  add_compile_options(/W3 /permissive- /D_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

# the emulated machine; no SDL in here
add_library(furamicom_core STATIC
  src/controller.cpp src/cpu.cpp src/spc700.cpp src/dsp.cpp src/apu.cpp src/ppu.cpp src/bus.cpp
  src/cartridge.cpp src/superfx.cpp src/sa1.cpp src/dsp1.cpp src/necdsp.cpp src/sdd1.cpp src/srtc.cpp src/spc7110.cpp src/cx4.cpp src/bsx.cpp src/msu1.cpp
  src/system.cpp src/rewind.cpp src/analog.cpp src/crt.cpp src/audioout.cpp src/pacer.cpp src/runahead.cpp)
target_include_directories(furamicom_core PUBLIC src)
find_package(Threads REQUIRED)
target_link_libraries(furamicom_core PUBLIC Threads::Threads)

set(FRONTEND_SOURCES
  src/main.cpp src/app.cpp src/ui.cpp src/font.cpp src/settings.cpp src/library.cpp src/netplay.cpp
  src/toolwindow.cpp src/visualizer.cpp src/manipulator.cpp)
if(WIN32)
  enable_language(RC)
  list(APPEND FRONTEND_SOURCES src/win32_ui.cpp assets/furamicom.rc)
  set_source_files_properties(assets/furamicom.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/furamicom.ico;${CMAKE_CURRENT_SOURCE_DIR}/assets/furamicom.manifest")
endif()

add_executable(furamicom WIN32 ${FRONTEND_SOURCES})
target_link_libraries(furamicom PRIVATE furamicom_core)
if(TARGET SDL2::SDL2main)
  target_link_libraries(furamicom PRIVATE SDL2::SDL2main)
endif()
target_link_libraries(furamicom PRIVATE SDL2::SDL2)
if(WIN32)
  target_link_libraries(furamicom PRIVATE comctl32 comdlg32 ole32 shell32 uuid ws2_32 winmm uxtheme)
endif()

if(FURAMICOM_TESTS)
  enable_testing()
  foreach(t superfx_test apu_test sa1_test dsp1_test ppu_test necdsp_test pacer_test perf_test telemetry_test memory_edits_test runahead_test spc7110_test cx4_test bsx_test controller_test cart_test cpu_test crt_test analog_test)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE furamicom_core)
    add_test(NAME ${t} COMMAND ${t})
  endforeach()
  add_executable(settings_test tests/settings_test.cpp src/settings.cpp)
  target_link_libraries(settings_test PRIVATE furamicom_core SDL2::SDL2)
  add_test(NAME settings_test COMMAND settings_test "${CMAKE_CURRENT_BINARY_DIR}/settings_test.ini")
  if(WIN32)
    add_executable(windows_path_test tests/windows_path_test.cpp)
    add_test(NAME windows_path_test COMMAND windows_path_test)
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
      add_test(NAME win32_ui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/win32_ui_test.py $<TARGET_FILE:furamicom>)
      set_tests_properties(win32_ui_test PROPERTIES TIMEOUT 40 ENVIRONMENT "SDL_RENDER_DRIVER=software")
    endif()
  endif()
  # these need the SingleStepTests JSON files (tests/fetch_vectors.sh)
  add_executable(cpu_vectors tests/cpu_vectors.cpp)
  target_link_libraries(cpu_vectors PRIVATE furamicom_core)
  add_executable(spc_vectors tests/spc_vectors.cpp)
  target_link_libraries(spc_vectors PRIVATE furamicom_core)
endif()
