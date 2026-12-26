@echo off
rem Build hydrogen.exe with MinGW-w64 on Windows (cmd.exe; no make/sh needed).
rem Requirements: g++ (MinGW-w64, e.g. MSYS2 mingw64/ucrt64 or w64devkit) and
rem windres on PATH (both ship with MinGW-w64).  Run from the repository root.
setlocal enabledelayedexpansion
if "%CXX%"=="" set CXX=g++
if "%WINDRES%"=="" set WINDRES=windres
if not exist build mkdir build
if not exist build\obj mkdir build\obj
echo [1/3] compiling manifest resource...
%CXX% --version >nul 2>nul || (echo error: g++ not found on PATH & exit /b 1)
%WINDRES% --version >nul 2>nul || (echo error: windres not found on PATH & exit /b 1)
%WINDRES% -I resources resources\hydrogen.rc -O coff -o build\obj\hydrogen.res.o || exit /b 1
echo [2/3] compiling sources...
set "OBJS="
for %%f in (src\*.cpp) do (
  %CXX% -std=gnu++20 -O2 -Wall -Wextra -Wno-unused-parameter -fwrapv -Isrc -c "%%f" -o "build\obj\%%~nf.o" || exit /b 1
  set "OBJS=!OBJS! build\obj\%%~nf.o"
)
echo [3/3] linking build\hydrogen.exe...
%CXX% -std=gnu++20 -O2 !OBJS! build\obj\hydrogen.res.o -o build\hydrogen.exe -static -static-libgcc -static-libstdc++ || exit /b 1
echo built build\hydrogen.exe
endlocal
