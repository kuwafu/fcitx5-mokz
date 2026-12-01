# mokz_ipc_cli.exe: Windows x64 / x86 両対応の IPC 結合・耐性・負荷テスト CLI
# mokz_core には一切依存せず、mokz_ipc と OS 標準ライブラリのみリンクする。

if(MOKZ_BUILD_WIN_CLI)
    if(NOT WIN32)
        message(FATAL_ERROR "MOKZ_BUILD_WIN_CLI is only supported on Windows")
    endif()
    if(NOT MOKZ_BUILD_IPC)
        message(FATAL_ERROR "MOKZ_BUILD_WIN_CLI requires MOKZ_BUILD_IPC=ON")
    endif()

    add_executable(mokz_ipc_cli
        src/main.cpp
    )

    target_link_libraries(mokz_ipc_cli PRIVATE
        mokz_ipc
    )

    if(MSVC)
        target_compile_options(mokz_ipc_cli PRIVATE
            /utf-8
            /W4
            /permissive-
            /EHsc
            /Zc:__cplusplus
            /guard:cf
        )
        target_link_options(mokz_ipc_cli PRIVATE
            /guard:cf
        )
    else()
        target_compile_options(mokz_ipc_cli PRIVATE
            -Wall
            -Wextra
            -Wpedantic
        )
    endif()
endif()
