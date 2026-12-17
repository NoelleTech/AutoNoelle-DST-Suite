cmake_minimum_required(VERSION 3.16)

if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "x86_64" CACHE STRING "Build architectures for macOS" FORCE)
endif()

project(dst_native_batch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Active V3 render batching core (no V4 atlases, no FPS unlock)
set(CORE_BATCH_SOURCES
    src/platform/host.cpp
    src/batch/registry.cpp
    src/batch/batch_patch.cpp
    src/batch/engine_opt_patch.cpp
)

# Legacy proxy / macOS host sources (V3 batching + optional anim_interp sidecar loader, no FPS unlock)
set(CORE_PROXY_SOURCES
    ${CORE_BATCH_SOURCES}
    src/platform/sidecar_loader.cpp
)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

    add_library(dst_batch SHARED
        ${CORE_PROXY_SOURCES}
        src/platform/macos/entry_macos.mm
    )
    set_target_properties(dst_batch PROPERTIES
        OUTPUT_NAME "dst_batch"
    )
    target_compile_definitions(dst_batch PRIVATE GL_SILENCE_DEPRECATION=1)
    target_compile_options(dst_batch PRIVATE -Wall -Wextra)
    target_link_libraries(dst_batch PRIVATE
        "-framework OpenGL"
        objc
    )
    target_link_options(dst_batch PRIVATE "-Wl,-undefined,dynamic_lookup")

    add_library(dst_anim_interp SHARED
        src/platform/macos/binary_hook_macos.cpp
        archive/anim_interp/anim_interp_patch.cpp
    )
    set_target_properties(dst_anim_interp PROPERTIES
        OUTPUT_NAME "dst_anim_interp"
    )
    target_compile_options(dst_anim_interp PRIVATE -Wall -Wextra)
elseif(WIN32)
    # Primary DontStarveLuaJit2 native plugin target (plugin_dst_batch.dll):
    # Pure V3 render batching only (no V4 mode switching, no FPS unlock, no anim_interp sidecar).
    add_library(dst_jit2_plugin SHARED
        ${CORE_BATCH_SOURCES}
        src/platform/win32/entry_jit2_plugin.cpp
    )
    set_target_properties(dst_jit2_plugin PROPERTIES
        PREFIX ""
        OUTPUT_NAME "plugin_dst_batch"
        SUFFIX ".dll"
    )
    target_compile_definitions(dst_jit2_plugin PRIVATE
        DST_BATCH_ONLY=1
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    if(MSVC)
        set_property(TARGET dst_jit2_plugin PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(dst_jit2_plugin PRIVATE /W3 /utf-8 /Zi)
        target_link_options(dst_jit2_plugin PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    else()
        target_compile_options(dst_jit2_plugin PRIVATE -Wall -Wextra)
        target_link_options(dst_jit2_plugin PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    target_link_libraries(dst_jit2_plugin PRIVATE kernel32)

    # Legacy Windows OpenGL proxy (opengl32.dll)
    add_library(opengl32 SHARED
        ${CORE_PROXY_SOURCES}
        src/platform/win32/proxy/entry_win32.cpp
    )
    if(NOT MSVC)
        target_sources(opengl32 PRIVATE src/platform/win32/proxy/opengl32.def)
    endif()
    set_target_properties(opengl32 PROPERTIES
        PREFIX ""
        OUTPUT_NAME "opengl32"
        SUFFIX ".dll"
    )
    target_compile_definitions(opengl32 PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    if(MSVC)
        set_property(TARGET opengl32 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(opengl32 PRIVATE /W3 /utf-8)
    else()
        target_compile_options(opengl32 PRIVATE -Wall -Wextra)
        target_link_options(opengl32 PRIVATE -static -static-libgcc -static-libstdc++)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(opengl32 PRIVATE -Wl,--enable-stdcall-fixup)
        endif()
    endif()
    # IMPORTANT: Never link against opengl32 here (we ARE the opengl32.dll proxy).
    target_link_libraries(opengl32 PRIVATE gdi32 kernel32)

    # Legacy Windows ANGLE (OpenGL ES 2.0 -> D3D9) proxies used by Steam Windows DST.
    if(MSVC)
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            set(DST_MSVC_MACHINE "X64")
        else()
            set(DST_MSVC_MACHINE "X86")
        endif()
        set(DST_GLES2_EXP "${CMAKE_CURRENT_BINARY_DIR}/libGLESv2_fwd.exp")
        set(DST_GLES2_IMPLIB "${CMAKE_CURRENT_BINARY_DIR}/libGLESv2_fwd.lib")
        add_custom_command(
            OUTPUT "${DST_GLES2_EXP}" "${DST_GLES2_IMPLIB}"
            COMMAND "${CMAKE_AR}" /NOLOGO "/MACHINE:${DST_MSVC_MACHINE}"
                    "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/platform/win32/proxy/libGLESv2.def"
                    "/OUT:${DST_GLES2_IMPLIB}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/win32/proxy/libGLESv2.def"
            COMMENT "Generating libGLESv2 export object"
        )
        set(DST_EGL_EXP "${CMAKE_CURRENT_BINARY_DIR}/libEGL_fwd.exp")
        set(DST_EGL_IMPLIB "${CMAKE_CURRENT_BINARY_DIR}/libEGL_fwd.lib")
        add_custom_command(
            OUTPUT "${DST_EGL_EXP}" "${DST_EGL_IMPLIB}"
            COMMAND "${CMAKE_AR}" /NOLOGO "/MACHINE:${DST_MSVC_MACHINE}"
                    "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/platform/win32/proxy/libEGL.def"
                    "/OUT:${DST_EGL_IMPLIB}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/win32/proxy/libEGL.def"
            COMMENT "Generating libEGL export object"
        )
        add_custom_target(dst_angle_gles2_exp DEPENDS "${DST_GLES2_EXP}")
        add_custom_target(dst_angle_egl_exp DEPENDS "${DST_EGL_EXP}")
    endif()

    add_library(dst_angle_gles2 SHARED
        ${CORE_PROXY_SOURCES}
        src/platform/win32/proxy/entry_angle_gles2.cpp
    )
    if(MSVC)
        add_dependencies(dst_angle_gles2 dst_angle_gles2_exp)
        target_link_options(dst_angle_gles2 PRIVATE "${DST_GLES2_EXP}")
    else()
        target_sources(dst_angle_gles2 PRIVATE src/platform/win32/proxy/libGLESv2.def)
    endif()
    set_target_properties(dst_angle_gles2 PROPERTIES
        PREFIX ""
        OUTPUT_NAME "libGLESv2"
        SUFFIX ".dll"
    )
    target_compile_definitions(dst_angle_gles2 PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    if(MSVC)
        set_property(TARGET dst_angle_gles2 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(dst_angle_gles2 PRIVATE /W3 /utf-8)
    else()
        target_compile_options(dst_angle_gles2 PRIVATE -Wall -Wextra)
        target_link_options(dst_angle_gles2 PRIVATE -static -static-libgcc -static-libstdc++)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(dst_angle_gles2 PRIVATE -Wl,--enable-stdcall-fixup)
        endif()
    endif()
    target_link_libraries(dst_angle_gles2 PRIVATE kernel32)

    add_library(dst_angle_egl SHARED
        src/platform/win32/proxy/entry_angle_egl.cpp
    )
    if(MSVC)
        add_dependencies(dst_angle_egl dst_angle_egl_exp)
        target_link_options(dst_angle_egl PRIVATE "${DST_EGL_EXP}")
    else()
        target_sources(dst_angle_egl PRIVATE src/platform/win32/proxy/libEGL.def)
    endif()
    set_target_properties(dst_angle_egl PROPERTIES
        PREFIX ""
        OUTPUT_NAME "libEGL"
        SUFFIX ".dll"
    )
    target_compile_definitions(dst_angle_egl PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    if(MSVC)
        set_property(TARGET dst_angle_egl PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(dst_angle_egl PRIVATE /W3 /utf-8)
    else()
        target_compile_options(dst_angle_egl PRIVATE -Wall -Wextra)
        target_link_options(dst_angle_egl PRIVATE -static -static-libgcc -static-libstdc++)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(dst_angle_egl PRIVATE -Wl,--enable-stdcall-fixup)
        endif()
    endif()
    target_link_libraries(dst_angle_egl PRIVATE kernel32)

    # Archived / optional sidecar DLL (dst_anim_interp.dll)
    add_library(dst_anim_interp SHARED
        src/platform/win32/binary_hook_win32.cpp
        archive/anim_interp/anim_interp_patch.cpp
    )
    set_target_properties(dst_anim_interp PROPERTIES
        PREFIX ""
        OUTPUT_NAME "dst_anim_interp"
        SUFFIX ".dll"
    )
    target_compile_definitions(dst_anim_interp PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    if(MSVC)
        set_property(TARGET dst_anim_interp PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(dst_anim_interp PRIVATE /W3 /utf-8)
    else()
        target_compile_options(dst_anim_interp PRIVATE -Wall -Wextra)
        target_link_options(dst_anim_interp PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    target_link_libraries(dst_anim_interp PRIVATE kernel32)
endif()

add_executable(test_batch_math tests/test_batch_math.cpp)
if(WIN32)
    target_compile_definitions(test_batch_math PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    set_property(TARGET test_batch_math PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(test_batch_math PRIVATE /W3 /utf-8)
else()
    target_compile_options(test_batch_math PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_options(test_batch_math PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()

add_executable(test_anim_interp tests/test_anim_interp.cpp)
if(WIN32)
    target_compile_definitions(test_anim_interp PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    set_property(TARGET test_anim_interp PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(test_anim_interp PRIVATE /W3 /utf-8)
else()
    target_compile_options(test_anim_interp PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_options(test_anim_interp PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()

add_executable(test_host_config tests/test_host_config.cpp)
if(WIN32)
    target_compile_definitions(test_host_config PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    set_property(TARGET test_host_config PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(test_host_config PRIVATE /W3 /utf-8)
else()
    target_compile_options(test_host_config PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_options(test_host_config PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()

enable_testing()
add_test(NAME batch_math COMMAND test_batch_math)
add_test(NAME anim_interp COMMAND test_anim_interp)
add_test(NAME host_config COMMAND test_host_config)
