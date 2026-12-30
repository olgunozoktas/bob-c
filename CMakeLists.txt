cmake_minimum_required(VERSION 3.25)
project(bobc VERSION 1.0.0 LANGUAGES C)

if(MSVC)
    set(CMAKE_C_STANDARD 17)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
    set(CMAKE_C_STANDARD 23)
endif()
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BOBC_FORCE_SCALAR "Disable architecture SIMD dispatch" OFF)
option(BOBC_ENABLE_TESTS "Build test suite" ON)
option(BOBC_ENABLE_EXAMPLES "Build downstream C/C++ examples" ON)
option(BOBC_ENABLE_ASAN "Enable AddressSanitizer + UBSan" OFF)
option(BOBC_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(BOBC_STATIC_MUSL "Build fully static musl executable (sub-1ms CLI startup)" OFF)
option(BOBC_BUILD_SHARED "Build libbobc shared library (.so/.dylib/.dll) for FFI/game engines" ON)

if(BOBC_ENABLE_EXAMPLES AND NOT BOBC_STATIC_MUSL)
    enable_language(CXX)
endif()

set(BOBC_CORE_SOURCES
    src/core/mem.c
    src/core/simd.c
    src/kernel/closed.c
    src/kernel/glb_pack.c
    src/kernel/invariants.c
    src/geom/mesh.c
    src/geom/primitives.c
    src/geom/sketch2d.c
    src/geom/csg.c
    src/geom/modifiers.c
    src/geom/beyond_blender.c
    src/geom/queries.c
    src/anim/anim.c
    src/anim/physics.c
    src/lang/lexer.c
    src/lang/parser.c
    src/lang/eval.c
    src/lang/spec.c
    src/render/draft.c
    src/render/pathtrace.c
    src/render/svg_draw.c
    src/codec/png_gif_y4m.c
    src/codec/mesh_export.c
    src/codec/mesh_import.c
    src/codec/img_import.c
    src/core/api.c
)

add_library(bobc STATIC ${BOBC_CORE_SOURCES})
target_include_directories(bobc
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(NOT MSVC)
    target_compile_options(bobc PRIVATE
        -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Wno-unused-parameter
    )
endif()

if(BOBC_FORCE_SCALAR)
    target_compile_definitions(bobc PRIVATE BOBC_FORCE_SCALAR=1)
endif()

if(BOBC_ENABLE_ASAN)
    target_compile_options(bobc PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(bobc PUBLIC -fsanitize=address,undefined)
elseif(BOBC_ENABLE_TSAN)
    target_compile_options(bobc PUBLIC -fsanitize=thread -fno-omit-frame-pointer -g)
    target_link_options(bobc PUBLIC -fsanitize=thread)
endif()

# Architecture-specific isolated SIMD translation unit (x86_64 AVX2)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND NOT BOBC_FORCE_SCALAR)
    target_sources(bobc PRIVATE src/core/simd_avx2.c)
    if(NOT MSVC)
        set_source_files_properties(src/core/simd_avx2.c PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
    else()
        set_source_files_properties(src/core/simd_avx2.c PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    endif()
    target_compile_definitions(bobc PRIVATE BOBC_HAS_AVX2_TU=1)
endif()

find_package(Threads REQUIRED)
target_link_libraries(bobc PUBLIC Threads::Threads)
if(UNIX)
    target_link_libraries(bobc PUBLIC m)
endif()
if(BOBC_STATIC_MUSL)
    target_compile_definitions(bobc PUBLIC BOBC_STATIC_MUSL=1)
    target_link_options(bobc PUBLIC -static)
endif()

# Shared library for direct FFI (Blender ctypes, Unity DllImport, Godot GDExtension, Unreal, Defold)
if(BOBC_BUILD_SHARED AND NOT BOBC_STATIC_MUSL AND NOT BOBC_ENABLE_ASAN AND NOT BOBC_ENABLE_TSAN)
    add_library(bobc_shared SHARED ${BOBC_CORE_SOURCES})
    set_target_properties(bobc_shared PROPERTIES OUTPUT_NAME "bobc" POSITION_INDEPENDENT_CODE ON)
    if(WIN32)
        set_target_properties(bobc_shared PROPERTIES ARCHIVE_OUTPUT_NAME "bobc_shared")
    endif()
    target_compile_definitions(bobc_shared PRIVATE BOBC_BUILD_SHARED=1)
    target_include_directories(bobc_shared
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    if(NOT MSVC)
        target_compile_options(bobc_shared PRIVATE
            -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Wno-unused-parameter -fvisibility=hidden
        )
    endif()
    if(BOBC_FORCE_SCALAR)
        target_compile_definitions(bobc_shared PRIVATE BOBC_FORCE_SCALAR=1)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND NOT BOBC_FORCE_SCALAR)
        target_sources(bobc_shared PRIVATE src/core/simd_avx2.c)
        target_compile_definitions(bobc_shared PRIVATE BOBC_HAS_AVX2_TU=1)
    endif()
    target_link_libraries(bobc_shared PUBLIC Threads::Threads)
    if(UNIX)
        target_link_libraries(bobc_shared PUBLIC m)
    endif()
endif()

# Native CLI + embedded Node-free stdio MCP server
add_executable(bobc-cli
    src/cli/main.c
    src/mcp/mcp_server.c
)
set_target_properties(bobc-cli PROPERTIES OUTPUT_NAME "bobc")
target_include_directories(bobc-cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(bobc-cli PRIVATE bobc)

# Downstream C & C++ consumer examples
if(BOBC_ENABLE_EXAMPLES)
    add_executable(example_c_consumer examples/c_consumer.c)
    target_link_libraries(example_c_consumer PRIVATE bobc)

    if(NOT BOBC_STATIC_MUSL)
        add_executable(example_cpp_consumer examples/cpp_consumer.cpp)
        set_target_properties(example_cpp_consumer PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
        target_link_libraries(example_cpp_consumer PRIVATE bobc)
    endif()
endif()

# Tests
if(BOBC_ENABLE_TESTS)
    enable_testing()
    add_executable(bobc_unit_tests tests/test_all.c)
    target_include_directories(bobc_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(bobc_unit_tests PRIVATE bobc)
    add_test(NAME bobc_unit_tests COMMAND bobc_unit_tests)

    add_executable(bobc_stress_tests tests/test_stress.c)
    target_include_directories(bobc_stress_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(bobc_stress_tests PRIVATE bobc)
    add_test(NAME bobc_stress_tests COMMAND bobc_stress_tests)
endif()
