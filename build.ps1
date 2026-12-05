#!/usr/bin/env pwsh
# ovv3 build script for Windows PowerShell
# Tries cmake, then MSVC cl, then MinGW gcc.

$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot

Write-Host "== ovv3 build (powershell) =="

if (Get-Command cmake -ErrorAction SilentlyContinue) {
    Write-Host "-- using cmake"
    cmake -S . -B build
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
    cmake --build build --config Release
    if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }
    & build\Release\ovv3.exe version
    exit 0
}

if (Get-Command cl -ErrorAction SilentlyContinue) {
    Write-Host "-- using MSVC cl"
    New-Item -ItemType Directory -Force -Path build | Out-Null
    cl /nologo /std:c11 /W4 /O2 /Fe:build\ovv3.exe src\ovv3.c src\engine.c
    if ($LASTEXITCODE -ne 0) { throw "cl failed" }
    cl /nologo /std:c11 /W4 /O2 /Fe:build\tved.exe src\tved.c
    if ($LASTEXITCODE -ne 0) { throw "cl failed" }
    & build\ovv3.exe version
    & build\tved.exe version
    exit 0
}

if (Get-Command gcc -ErrorAction SilentlyContinue) {
    Write-Host "-- using MinGW gcc"
    gcc -std=c11 -O2 -Wall -Wextra -o ovv3.exe src\ovv3.c src\engine.c
    if ($LASTEXITCODE -ne 0) { throw "gcc failed" }
    gcc -std=c11 -O2 -Wall -Wextra -o tved.exe src\tved.c
    if ($LASTEXITCODE -ne 0) { throw "gcc failed" }
    & .\ovv3.exe version
    & .\tved.exe version
    exit 0
}

throw "no cmake, cl or gcc found"
