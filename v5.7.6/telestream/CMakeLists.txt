# lib_telestream — Headless C++23 TeleStream Engine Static Library
# Compiled with /std:c++latest in strict isolation so upstream tdesktop stays on /std:c++20
# and warm sccache hits remain >99%. All UI is baked natively into Telegram Desktop's
# own GUI management protocol (settings/sections/settings_telestream.cpp, window_main_menu.cpp,
# history_view_context_menu.cpp) — ZERO HTML/JS/CSS/WebView and ZERO floating QWidget windows.

add_library(lib_telestream STATIC
    tsb_runtime.cpp
    tsb_bootstrap.cpp
)

target_include_directories(lib_telestream
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)

target_compile_definitions(lib_telestream
    PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
)

if (MSVC)
    target_compile_options(lib_telestream PRIVATE
        /std:c++latest
        /Zc:__cplusplus
        /permissive-
        /utf-8
        /EHsc
        /GS
        /guard:cf
        /W3
        /wd4267
        /wd4244
        /wd4996
    )
    target_link_libraries(lib_telestream
        PUBLIC
            ws2_32
            iphlpapi
            bcrypt
            mfplat
            mfreadwrite
            mfuuid
            windowscodecs
            ole32
            shlwapi
            crypt32
            shell32
    )
endif()
