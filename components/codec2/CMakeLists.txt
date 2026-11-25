idf_component_register(
    SRCS "src/codebooks.cpp" "src/codec2.cpp" "src/kiss_fft.cpp" "src/lpc.cpp" "src/nlp.cpp"
         "src/pack.cpp" "src/qbase.cpp" "src/quantise.cpp" "src/codec2_c.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-variable -Wno-unused-but-set-variable
                       -Wno-maybe-uninitialized -Wno-unused-function)
