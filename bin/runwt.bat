@ECHO OFF
REM Runs the multithreaded WASI tool basisu_mt.wasm (wasi-threads) with the wasmtime on PATH.
REM Example: "runwt.bat test_images/xmen.png"
REM Example: "runwt.bat /bik/bik1.png"
REM
REM The multithreaded (_mt) WASI modules need a wasmtime that still supports wasi-threads (--wasi threads): pinned to wasmtime 39
REM (verified 39.0.0 and 40.0.0-46.0.0; 40-46 also need --wasm shared-memory=yes, which 39 doesn't know). wasmtime 47 and later reject
REM "-S threads", so the _mt modules can't run there: this script then prints SKIP and exits with 77 without running. Use runw.bat
REM (basisu_st.wasm) on current wasmtime. See readme_wasi.md.
REM
REM wasmtime --wasm threads=yes --wasi threads=yes --dir=. --dir=.. --dir=..\test_files::/test_files --dir=<test_images>::/test_images --dir=<test_images>/bik::/bik basisu_mt.wasm %*

SETLOCAL
SET WTVER=
SET WTMAJ=
FOR /F "tokens=2" %%V IN ('wasmtime --version 2^>NUL') DO SET WTVER=%%V
IF "%WTVER%"=="" GOTO nowasmtime
FOR /F "tokens=1 delims=." %%M IN ("%WTVER%") DO SET WTMAJ=%%M
REM Numeric check: SET /A of a non-number gives 0 (or an error), which doesn't match the text.
SET WTNUM=
SET /A WTNUM=WTMAJ 2>NUL
IF NOT "%WTNUM%"=="%WTMAJ%" GOTO nowasmtime
IF %WTMAJ% GEQ 47 GOTO skip
SET WTFLAGS=--wasm threads=yes --wasi threads=yes
IF %WTMAJ% GEQ 40 SET WTFLAGS=%WTFLAGS% --wasm shared-memory=yes
wasmtime %WTFLAGS% --dir=. --dir=.. --dir=..\test_files::/test_files basisu_mt.wasm %*
EXIT /B %ERRORLEVEL%

:skip
ECHO SKIP: runwt.bat: wasmtime %WTVER% dropped wasi-threads (-S threads), which basisu_mt.wasm needs: install wasmtime 39.0.0 (see readme_wasi.md), or use runw.bat (single threaded)
EXIT /B 77

:nowasmtime
1>&2 ECHO runwt.bat: ERROR: no usable wasmtime on PATH (basisu_mt.wasm needs wasmtime 39, see readme_wasi.md)
EXIT /B 1
