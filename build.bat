@echo off
rem Builds furamicom.exe with MinGW-w64 g++ and SDL2 (for example from MSYS2).
rem Run it from a prompt where g++, windres and the SDL2 headers/libraries are on the path.

if not exist build mkdir build
windres assets\furamicom.rc -O coff -o build\furamicom_res.o || goto :fail
g++ -std=c++17 -O2 -Isrc src\*.cpp build\furamicom_res.o -o furamicom.exe -mwindows -lmingw32 -lSDL2main -lSDL2 -lcomctl32 -lcomdlg32 -lole32 -lshell32 -luuid -lws2_32 -lwinmm -luxtheme || goto :fail
echo Built furamicom.exe
exit /b 0

:fail
echo Build failed.
exit /b 1
