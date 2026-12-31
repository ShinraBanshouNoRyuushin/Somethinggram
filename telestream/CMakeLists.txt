# lib_telestream — Headless C++23 TeleStream Engine Static Library
# Wired into Telegram Desktop's stock programmatic foundation (desktop-app::lib_base,
# desktop-app::lib_crl, desktop-app::lib_rpl) per Bidivisional Foundation Law (v1.54).
# All UI is baked natively into Telegram Desktop's own ANGLE / lib_ui management protocol
# (settings/sections/settings_telestream.cpp, tsb_ui_widgets.cpp, sg_mpv_player.cpp,
# sg_media_player_window.cpp, window_main_menu.cpp, history_view_context_menu.cpp).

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

target_link_libraries(lib_telestream
    PUBLIC
        desktop-app::lib_base
        desktop-app::lib_crl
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
