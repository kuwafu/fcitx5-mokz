# mokz_bench.exe: コアエンジン単体 & Named Pipe E2E レイテンシ計測ベンチマーク
if(MOKZ_BUILD_WIN_BENCH)
    if(NOT WIN32)
        message(FATAL_ERROR "MOKZ_BUILD_WIN_BENCH is only supported on Windows")
    endif()
    if(NOT MOKZ_BUILD_CORE)
        message(FATAL_ERROR "MOKZ_BUILD_WIN_BENCH requires MOKZ_BUILD_CORE=ON")
    endif()
    if(NOT MOKZ_BUILD_IPC)
        message(FATAL_ERROR "MOKZ_BUILD_WIN_BENCH requires MOKZ_BUILD_IPC=ON")
    endif()

    add_executable(mokz_bench
        src/main.cpp
    )

    target_link_libraries(mokz_bench PRIVATE
        mokz_core
        mokz_ipc
    )

    if(MSVC)
        target_compile_options(mokz_bench PRIVATE
            /utf-8
            /W4
            /permissive-
            /EHsc
            /Zc:__cplusplus
        )
    else()
        target_compile_options(mokz_bench PRIVATE
            -Wall
            -Wextra
            -Wpedantic
        )
        if(MINGW)
            target_link_options(mokz_bench PRIVATE
                -static
                -static-libgcc
                -static-libstdc++
            )
        endif()
    endif()
endif()
