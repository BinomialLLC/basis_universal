@echo off
rem build.bat - builds the Rust CLIs (xuastc-dec, rt-pack) in Release and copies them into ..\bin.
rem Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved. Licensed under the Apache License, Version 2.0.
rem
rem Windows (cmd or PowerShell). Needs Rust 1.87 or newer (https://rustup.rs). See README.md, "Building and testing".
rem Takes no arguments (for other targets or profiles, run cargo yourself).

setlocal
pushd "%~dp0"

where cargo >nul 2>nul
if errorlevel 1 (
   echo build.bat: cargo not found. Install Rust from https://rustup.rs
   popd
   exit /b 1
)

rem The build date shown by "xuastc-dec --help" (UTC). The CLI rebuilds when it changes. No date if PowerShell isn't available.
set "XUASTC_DEC_BUILD_DATE="
for /f %%d in ('powershell -NoProfile -Command "(Get-Date).ToUniversalTime().ToString('yyyy-MM-dd')" 2^>nul') do set "XUASTC_DEC_BUILD_DATE=%%d"

cargo build --release --locked -p xuastc-dec-cli -p rt-pack-cli
if errorlevel 1 (
   echo build.bat: cargo build failed
   popd
   exit /b 1
)

rem CARGO_TARGET_DIR moves cargo's output; follow it.
set "OUT=target\release"
if defined CARGO_TARGET_DIR set "OUT=%CARGO_TARGET_DIR%\release"

if not exist "..\bin" mkdir "..\bin"
copy /y "%OUT%\xuastc-dec.exe" "..\bin\" >nul || (echo build.bat: copying xuastc-dec.exe failed & popd & exit /b 1)
copy /y "%OUT%\rt-pack.exe" "..\bin\" >nul || (echo build.bat: copying rt-pack.exe failed & popd & exit /b 1)

echo Copied xuastc-dec.exe and rt-pack.exe to "%~dp0..\bin"
popd
endlocal
