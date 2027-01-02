Windows Native Python Build Instructions
========================================

This project uses pybind11 to build Python .pyd extension modules on Windows.
Because Windows installs multiple Python versions, and a .pyd only loads into the
Python version it was built for, you must follow these steps exactly. The steps
below use Python 3.12 as an example (or build/install a local wheel for any
Python 3.11+ version with `python/build_wheel.py`; see `WHEELS.md`); for another
version, substitute it everywhere and use a pybind11 release that supports it.

Requirements
------------
- Visual Studio with the C++ build tools, and CMake on PATH (the Developer Command Prompt has Visual Studio's own CMake)
- Python 3.12 (or the version you want to build for, see above)
- pybind11 installed into that same Python

Check installed Python versions:
    py -0

If Python 3.12 is missing:
    winget install Python.Python.3.12

Install pybind11 for Python 3.12:
    py -3.12 -m pip install pybind11

IMPORTANT:
You must build AND run with the same Python interpreter version (3.12).

Building the .pyd Modules
-------------------------
Open the "Developer Command Prompt for Visual Studio" (or any command prompt where `cmake` runs: the Visual Studio
generator below finds the compiler by itself).

From the project root:

    mkdir build_python_win
    cd build_python_win

Run CMake using the exact path to python.exe for Python 3.12:

    cmake -A x64 -DBASISU_BUILD_PYTHON=ON -DBASISU_BUILD_WASM=OFF -DPYTHON_EXECUTABLE="C:\Users\<YOU>\AppData\Local\Programs\Python\Python312\python.exe" ..

With no `-G`, CMake uses the newest Visual Studio installed (e.g. VS 2026). To pick a specific one (optional), add it to the
command, e.g. `-G "Visual Studio 17 2022"`, or set CMake's `CMAKE_GENERATOR` environment variable first, e.g.
`set CMAKE_GENERATOR=Visual Studio 17 2022`. A build directory keeps the generator it was first configured with, so use a fresh
one to switch Visual Studio. `-A x64` is for Visual Studio generators only: leave it out for e.g. Ninja.
`build_python_win.bat` in the project root runs these steps and follows the same rules.

Build:

    cmake --build . --config Release

Output files will be created in:

    python/basisu_py/basisu_python.pyd
    python/basisu_py/basisu_transcoder_python.pyd

Running the Modules
-------------------
Always run using Python 3.12:

    py -3.12

Inside Python:

    import basisu_py
    print("Modules loaded OK.")
	
While in the "python" directory, check that both backends load (the tests are pytest files, so run them
through pytest; py -3.12 -m pip install pytest):

     py -3.12 -m pytest tests/test_backend_loading.py -rs

Running the pytest tests (py -3.12 -m pip install pytest; see README.md), from the
"python" directory, requiring both backends - cmd:

    set BASISU_PY_REQUIRE_BACKENDS=native,wasm
    py -3.12 -m pytest tests -rs

PowerShell:

    $env:BASISU_PY_REQUIRE_BACKENDS="native,wasm"
    py -3.12 -m pytest tests -rs

In source-tree runs where you have also built the optional `*_mt.wasm` modules
into `basisu_py/wasm/`, requiring wasm also needs the wasmtime command line tool
(wasmtime.exe) version 39.0.0 on PATH (or in ~/tools), for
tests/test_wasm_mt_modules.py; without a usable one those 3 tests fail (on a
clean checkout without `*_mt.wasm`, those 3 tests skip). 40-46 also work; 47 and
later dropped the wasi-threads support the *_mt.wasm modules need (see
readme_wasi.md section 1). Get wasmtime-v39.0.0-x86_64-windows.zip from
https://github.com/bytecodealliance/wasmtime/releases/tag/v39.0.0 (this is the command line
tool; the pip package below is wasmtime-py, the Python WASM backend's runtime).

WASM Backend (Optional)
-----------------------
Install wasmtime:

    py -3.12 -m pip install wasmtime

Ensure these files exist:

    python/basisu_py/wasm/*.wasm

Common Problems
---------------
1. "pybind11 not found"
   -> Installed into wrong Python version. Use:
        py -3.12 -m pip install pybind11

2. "Python config failure"
   -> CMake found a different Python than the one pybind11 is installed into, or that
      pybind11 version doesn't support it. Pass -DPYTHON_EXECUTABLE explicitly and use
      the same interpreter for pip, building and running.

3. Modules not loading
   -> You must run them with the same interpreter used to build them:
        py -3.12
		
