@echo off
rem ovv3 build script for Windows (cmd.exe)
rem Tries cmake, then MSVC cl, then MinGW gcc.
setlocal

cd /d "%~dp0"

echo == ovv3 build (windows) ==

where cmake >nul 2>nul
if %ERRORLEVEL%==0 (
  echo -- using cmake
  cmake -S . -B build
  if errorlevel 1 goto :fail
  cmake --build build --config Release
  if errorlevel 1 goto :fail
  echo -- built: build\Release\ovv3.exe
  build\Release\ovv3.exe version
  goto :eof
)

where cl >nul 2>nul
if %ERRORLEVEL%==0 (
  echo -- using MSVC cl
  if not exist build mkdir build
  cl /nologo /std:c11 /W4 /O2 /Fe:build\ovv3.exe src\ovv3.c src\engine.c
  if errorlevel 1 goto :fail
  cl /nologo /std:c11 /W4 /O2 /Fe:build\tved.exe src\tved.c
  if errorlevel 1 goto :fail
  build\ovv3.exe version
  build\tved.exe version
  goto :eof
)

where gcc >nul 2>nul
if %ERRORLEVEL%==0 (
  echo -- using MinGW gcc
  gcc -std=c11 -O2 -Wall -Wextra -o ovv3.exe src\ovv3.c src\engine.c
  if errorlevel 1 goto :fail
  gcc -std=c11 -O2 -Wall -Wextra -o tved.exe src\tved.c
  if errorlevel 1 goto :fail
  ovv3.exe version
  tved.exe version
  goto :eof
)

echo error: no cmake, cl or gcc found
exit /b 1

:fail
echo build failed
exit /b 1
