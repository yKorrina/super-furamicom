cmake_minimum_required(VERSION 3.16)
project(SuperFuramicom VERSION 1.0.0 LANGUAGES CXX)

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
  src/cpu.cpp src/spc700.cpp src/dsp.cpp src/apu.cpp src/ppu.cpp src/bus.cpp
  src/cartridge.cpp src/superfx.cpp src/sa1.cpp src/dsp1.cpp src/msu1.cpp src/system.cpp)
target_include_directories(furamicom_core PUBLIC src)

set(FRONTEND_SOURCES
  src/main.cpp src/app.cpp src/ui.cpp src/settings.cpp src/library.cpp
  src/toolwindow.cpp src/visualizer.cpp src/manipulator.cpp)
if(WIN32)
  enable_language(RC)
  list(APPEND FRONTEND_SOURCES assets/furamicom.rc)
endif()

add_executable(furamicom WIN32 ${FRONTEND_SOURCES})
target_link_libraries(furamicom PRIVATE furamicom_core)
if(TARGET SDL2::SDL2main)
  target_link_libraries(furamicom PRIVATE SDL2::SDL2main)
endif()
target_link_libraries(furamicom PRIVATE SDL2::SDL2)
if(WIN32)
  target_link_libraries(furamicom PRIVATE comdlg32 ole32 shell32)
endif()

if(FURAMICOM_TESTS)
  enable_testing()
  foreach(t superfx_test apu_test sa1_test dsp1_test)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE furamicom_core)
    add_test(NAME ${t} COMMAND ${t})
  endforeach()
  # these need the SingleStepTests JSON files (tests/fetch_vectors.sh)
  add_executable(cpu_vectors tests/cpu_vectors.cpp)
  target_link_libraries(cpu_vectors PRIVATE furamicom_core)
  add_executable(spc_vectors tests/spc_vectors.cpp)
  target_link_libraries(spc_vectors PRIVATE furamicom_core)
endif()
