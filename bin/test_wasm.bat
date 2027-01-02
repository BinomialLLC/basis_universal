@ECHO OFF
wasmtime --dir=. --dir=.. --dir=..\test_files::/test_files "%~dp0basisu_st.wasm" -test %*

