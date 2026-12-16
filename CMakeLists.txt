cmake_minimum_required(VERSION 3.16)

if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "x86_64" CACHE STRING "Build architectures for macOS" FORCE)
endif()

project(dst_native_batch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CORE_SOURCES
    platform/host.cpp
    platform/sidecar_loader.cpp
    patch/registry.cpp
    patch/batch/batch_patch.cpp
)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

    add_library(dst_batch SHARED
        ${CORE_SOURCES}
        platform/macos/entry_macos.mm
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
        platform/macos/binary_hook_macos.cpp
        patch/anim_interp/anim_interp_patch.cpp
    )
    set_target_properties(dst_anim_interp PROPERTIES
        OUTPUT_NAME "dst_anim_interp"
    )
    target_compile_options(dst_anim_interp PRIVATE -Wall -Wextra)
elseif(WIN32)
    add_library(opengl32 SHARED
        ${CORE_SOURCES}
        platform/win32/entry_win32.cpp
    )
    if(NOT MSVC)
        target_sources(opengl32 PRIVATE platform/win32/opengl32.def)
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

    add_library(dst_anim_interp SHARED
        platform/win32/binary_hook_win32.cpp
        patch/anim_interp/anim_interp_patch.cpp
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

add_executable(test_batch_math patch/batch/test_batch_math.cpp)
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

add_executable(test_anim_interp patch/anim_interp/test_anim_interp.cpp)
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

add_executable(test_host_config platform/test_host_config.cpp)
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
