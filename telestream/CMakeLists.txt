# Isolated C++23 TeleStream static library linked into Telegram.exe
# Keeps upstream tdesktop targets on /std:c++20 so warm sccache stays 100% intact.

add_library(lib_telestream STATIC
    tsb_bootstrap.hpp
    tsb_bootstrap.cpp
    tsb_runtime.hpp
    tsb_runtime.cpp
    tsb_control_room.hpp
    tsb_control_room.cpp
    tsb_security.hpp
    tsb_version.hpp
    config.hpp
    console_hub.hpp
    crypto_utils.hpp
    network_interfaces.hpp
    adapter_proxy.hpp
    video_thumb_extractor.hpp
)

target_include_directories(lib_telestream
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)

if (MSVC)
    target_compile_options(lib_telestream PRIVATE
        /std:c++latest
        /Zc:__cplusplus
        /permissive-
        /EHsc
        /GS
        /guard:cf
        /utf-8
        /bigobj
        /W3
    )
    target_compile_definitions(lib_telestream PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
    )
else()
    target_compile_features(lib_telestream PRIVATE cxx_std_23)
endif()

if (TARGET desktop-app::external_qt)
    target_link_libraries(lib_telestream PRIVATE desktop-app::external_qt)
else()
    find_package(Qt6 COMPONENTS Core Gui Widgets REQUIRED)
    target_link_libraries(lib_telestream PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
endif()

if (WIN32)
    target_link_libraries(lib_telestream PRIVATE
        ws2_32
        iphlpapi
        bcrypt
        mfplat
        mfreadwrite
        mfuuid
        windowscodecs
        ole32
        psapi
        shell32
    )
endif()
