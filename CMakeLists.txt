cmake_minimum_required(VERSION 3.21)

project(EveryTwins LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "EveryTwins is a Windows-only application.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Compile the official Everything 1.5 SDK 3 named-pipe client into our
# executable. This avoids a second SDK DLL deployment dependency; Everything
# itself must still be installed and running on the user's machine.
add_library(everything_sdk3 OBJECT
    third_party/everything-sdk3/src/Everything3.c
)

target_include_directories(everything_sdk3 PRIVATE
    third_party/everything-sdk3/include
)

target_compile_definitions(everything_sdk3 PRIVATE
    EVERYTHING3_LIB
    UNICODE
    _UNICODE
)

add_executable(everytwins_cli
    src/cli/main.cpp
    src/core/everything_client.cpp
    src/core/size_candidate_group.cpp
    $<TARGET_OBJECTS:everything_sdk3>
)

target_include_directories(everytwins_cli PRIVATE
    src/core/include
    third_party/everything-sdk3/include
)

target_compile_definitions(everytwins_cli PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(everytwins_cli PRIVATE user32 shell32)

if(MSVC)
    # SDK3 is vendored upstream C code. Keep its diagnostics separate so that
    # warnings emitted by EveryTwins itself remain actionable.
    target_compile_options(everything_sdk3 PRIVATE /W0 /utf-8)
    # The SDK source is linked statically. Its public header defaults to
    # dllimport, so the consumer must explicitly make the API decoration empty.
    target_compile_options(everytwins_cli PRIVATE /DEVERYTHING3_USERAPI= /W4 /wd4201 /permissive- /EHsc /utf-8)
else()
    message(FATAL_ERROR "EveryTwins currently targets the Microsoft C++ toolchain.")
endif()
