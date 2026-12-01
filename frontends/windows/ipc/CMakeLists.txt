# mokz_ipc: Named Pipe IPC プロトコル＋トランスポートライブラリ
# - mokz_core / hp_ime_static / marisa_static に一切依存しない（x86 TSF DLL から直接リンク可能）
# - Linux では OS 非依存プロトコル層のみをビルドし、CTest (test_ipc_protocol) で検証する
# - Windows では x64 / x86 双方で Named Pipe セキュリティ・クライアント・サーバーを含む全機能をビルドする

set(MOKZ_IPC_SOURCES
    src/utf8.cpp
    src/protocol.cpp
    src/messages.cpp
    src/pipe_names.cpp
)

if(WIN32)
    list(APPEND MOKZ_IPC_SOURCES
        src/pipe_security_win32.cpp
        src/pipe_io_win32.cpp
        src/pipe_client_win32.cpp
        src/pipe_server_win32.cpp
    )
endif()

add_library(mokz_ipc STATIC ${MOKZ_IPC_SOURCES})

target_include_directories(mokz_ipc PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(WIN32)
    target_link_libraries(mokz_ipc PUBLIC
        advapi32
        kernel32
    )
    target_compile_definitions(mokz_ipc PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
    )
endif()

if(MSVC)
    target_compile_options(mokz_ipc PRIVATE
        /utf-8
        /W4
        /permissive-
        /EHsc
        /Zc:__cplusplus
        /guard:cf
    )
    target_compile_definitions(mokz_ipc PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
else()
    target_compile_options(mokz_ipc PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
endif()
