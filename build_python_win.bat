@echo off

echo ===========================================
echo   Building Python extensions (Windows)
echo ===========================================

REM The Python executable: the PY_EXE environment variable if set (quotes are stripped), else the
REM default per-user python.org Python 3.12 install (edit if needed)
if not defined PY_EXE set "PY_EXE=%LOCALAPPDATA%\Programs\Python\Python312\python.exe"
set "PY_EXE=%PY_EXE:"=%"

REM Ensure Python exists (no parenthesised block: the path may contain ")")
if exist "%PY_EXE%" goto have_py
echo ERROR: Python 3.12 executable not found:
echo   "%PY_EXE%"
echo Please install Python 3.12, set PY_EXE, or update PY_EXE in this script.
exit /b 1
:have_py

REM Create build directory if missing
if not exist build_python_win (
    echo Creating build_python_win directory...
    mkdir build_python_win
)

cd build_python_win

REM Detect target Windows architecture from the selected Python interpreter (ARM64 for win-arm64, else x64).
set "WIN_ARCH=x64"
for /f "usebackq delims=" %%A in (`call "%PY_EXE%" -c "import sysconfig; print('ARM64' if sysconfig.get_platform().lower() == 'win-arm64' else 'x64')"`) do set "WIN_ARCH=%%A"

REM No -G: CMake uses the CMAKE_GENERATOR environment variable if set, else the newest
REM Visual Studio installed. -A <arch> only for Visual Studio generators (Ninja etc. reject -A),
REM and not when CMAKE_GENERATOR_PLATFORM sets the platform (CMake ignores
REM CMAKE_GENERATOR_PLATFORM unless CMAKE_GENERATOR is set too). Same rule as python/build_wheel.py.
set "CMAKE_ARCH_ARG=-A %WIN_ARCH%"
if not defined CMAKE_GENERATOR goto have_cmake_arch
set "CMAKE_ARCH_ARG="
if /i "%CMAKE_GENERATOR:~0,13%"=="Visual Studio" set "CMAKE_ARCH_ARG=-A %WIN_ARCH%"
if defined CMAKE_GENERATOR_PLATFORM set "CMAKE_ARCH_ARG="
:have_cmake_arch

echo Running CMake configure...
cmake %CMAKE_ARCH_ARG% ^
    -DBASISU_BUILD_PYTHON=ON ^
    -DBASISU_BUILD_WASM=OFF ^
    -DPYTHON_EXECUTABLE="%PY_EXE%" ^
    ..

IF ERRORLEVEL 1 (
    echo.
    echo *** CMake configure FAILED ***
    exit /b 1
)

echo.
echo CMake configure OK.
echo Starting build...

cmake --build . --config Release --target basisu_python basisu_transcoder_python --parallel

IF ERRORLEVEL 1 (
    echo.
    echo *** Build FAILED ***
    exit /b 1
)

echo.
echo ===========================================
echo   Build SUCCESSFUL!
echo   Output in: python/basisu_py/
echo ===========================================

cd ..

exit /b 0
