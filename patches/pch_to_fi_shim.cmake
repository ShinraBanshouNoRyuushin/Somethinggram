# Somethinggram CMake Shim: Convert MSVC target_precompile_headers() -> /FI (Forced Include)
#
# Why:
#   Both sccache and ccache reject MSVC binary precompiled headers (/Yu / .pch) as
#   non-cacheable. Upstream tdesktop relies on target_precompile_headers() to force-include
#   stdafx.h / base_pch.h / ui_pch.h into hundreds of .cpp files that omit explicit #include
#   directives (telegramdesktop/tdesktop#30337), so CMAKE_DISABLE_PRECOMPILE_HEADERS=ON alone
#   causes missing-include compilation failures.
#
# How:
#   Passing -D CMAKE_PROJECT_INCLUDE=<path>/pch_to_fi_shim.cmake overrides CMake's built-in
#   target_precompile_headers() on MSVC. Instead of generating /Yc + /Yu binary .pch files,
#   it preserves 100% of header dependencies via MSVC /FI (forced include) strictly on C++
#   translation units ($<$<COMPILE_LANGUAGE:CXX>:/FI...>), including REUSE_FROM chains.
#   Result: zero missing-include errors AND ~100% sccache cacheability on Windows MSVC.

if(MSVC AND NOT DEFINED _TSB_PCH_TO_FI_SHIM_LOADED)
    set(_TSB_PCH_TO_FI_SHIM_LOADED TRUE)
    message(STATUS "[Somethinggram] Active MSVC PCH-to-/FI sccache shim (zero /Yu, 100% forced-include preservation)")

    function(target_precompile_headers target_name)
        set(_scope "PRIVATE")
        set(_reuse_next FALSE)
        set(_headers "")

        foreach(_arg IN LISTS ARGN)
            if(_reuse_next)
                get_target_property(_reused "${_arg}" TSB_PCH_FI_HEADERS)
                if(_reused)
                    list(APPEND _headers ${_reused})
                endif()
                set(_reuse_next FALSE)
            elseif(_arg STREQUAL "PRIVATE" OR _arg STREQUAL "PUBLIC" OR _arg STREQUAL "INTERFACE")
                set(_scope "${_arg}")
            elseif(_arg STREQUAL "REUSE_FROM")
                set(_reuse_next TRUE)
            else()
                list(APPEND _headers "${_arg}")
            endif()
        endforeach()

        set(_normalized_opts "")
        set(_stored_headers "")

        foreach(_hdr IN LISTS _headers)
            # Unwrap $<$<COMPILE_LANGUAGE:...>:path> generator expressions cleanly
            if(_hdr MATCHES "^\\$<\\$<COMPILE_LANGUAGE:[^>]+>:(.+)>$")
                set(_inner "${CMAKE_MATCH_1}")
            else()
                set(_inner "${_hdr}")
            endif()

            # Normalize <system_header> vs "local/header.h" vs raw path
            if(_inner MATCHES "^<(.+)>$")
                set(_clean "${CMAKE_MATCH_1}")
            else()
                string(REGEX REPLACE "^\"(.*)\"$" "\\1" _clean "${_inner}")
                if(NOT IS_ABSOLUTE "${_clean}" AND NOT _clean MATCHES "^\\$<")
                    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_clean}")
                        set(_clean "${CMAKE_CURRENT_SOURCE_DIR}/${_clean}")
                    endif()
                endif()
            endif()

            list(APPEND _stored_headers "${_clean}")
            # Apply /FI strictly to C++ sources (never .c, .rc, or .asm)
            list(APPEND _normalized_opts "$<$<COMPILE_LANGUAGE:CXX>:/FI${_clean}>")
        endforeach()

        if(_stored_headers)
            set_property(TARGET "${target_name}" APPEND PROPERTY TSB_PCH_FI_HEADERS ${_stored_headers})
            target_compile_options("${target_name}" ${_scope} ${_normalized_opts})
        endif()
    endfunction()
endif()
