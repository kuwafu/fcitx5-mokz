add_library(hp_ime_static STATIC
    src/mapped_file.cpp
    src/reranker_engine.cpp
    src/reranker_kernel_scalar.cpp
    src/reranker_kernel_avx2.cpp
    src/reranker_kernel_avx512.cpp
)

target_include_directories(hp_ime_static PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(hp_ime_static PUBLIC
    marisa_static
)

if(MSVC)
    target_compile_options(hp_ime_static PRIVATE
        /utf-8
        /W4
        /permissive-
        /Zc:__cplusplus
    )
    target_compile_definitions(hp_ime_static PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
        _WIN32_WINNT=0x0A00
    )
    set_source_files_properties(src/reranker_kernel_avx2.cpp PROPERTIES
        COMPILE_OPTIONS "/arch:AVX2"
    )
    set_source_files_properties(src/reranker_kernel_avx512.cpp PROPERTIES
        COMPILE_OPTIONS "/arch:AVX512"
    )
else()
    target_compile_options(hp_ime_static PRIVATE
        -Wall
        -Wextra
    )
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        set_source_files_properties(src/reranker_kernel_avx2.cpp PROPERTIES
            COMPILE_OPTIONS "-mavx2;-mfma"
        )
        set_source_files_properties(src/reranker_kernel_avx512.cpp PROPERTIES
            COMPILE_OPTIONS "-mavx512f;-mavx512bw;-mfma"
        )
    endif()
endif()
