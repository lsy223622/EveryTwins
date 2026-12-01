cmake_minimum_required(VERSION 3.21)

project(EveryTwins VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)

if(NOT WIN32)
    message(FATAL_ERROR "EveryTwins is a Windows-only application.")
endif()

if(NOT MSVC)
    message(FATAL_ERROR "EveryTwins currently targets the Microsoft C++ toolchain.")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "EveryTwins currently targets 64-bit Windows (x64).")
endif()

enable_language(ASM_MASM)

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

add_library(everytwins_blake3 STATIC
    third_party/blake3/c/blake3.c
    third_party/blake3/c/blake3_dispatch.c
    third_party/blake3/c/blake3_portable.c
    third_party/blake3/c/blake3_avx2_x86-64_windows_msvc.asm
    third_party/blake3/c/blake3_avx512_x86-64_windows_msvc.asm
    third_party/blake3/c/blake3_sse2_x86-64_windows_msvc.asm
    third_party/blake3/c/blake3_sse41_x86-64_windows_msvc.asm
)

target_include_directories(everytwins_blake3 PUBLIC
    third_party/blake3/c
)

target_compile_definitions(everytwins_blake3 PRIVATE
    BLAKE3_USE_NEON=0
)

if(MSVC)
    set_source_files_properties(
        third_party/blake3/c/blake3.c
        third_party/blake3/c/blake3_dispatch.c
        third_party/blake3/c/blake3_portable.c
        PROPERTIES COMPILE_FLAGS "/W0 /utf-8")
    set_source_files_properties(
        third_party/blake3/c/blake3_avx2_x86-64_windows_msvc.asm
        third_party/blake3/c/blake3_avx512_x86-64_windows_msvc.asm
        third_party/blake3/c/blake3_sse2_x86-64_windows_msvc.asm
        third_party/blake3/c/blake3_sse41_x86-64_windows_msvc.asm
        PROPERTIES LANGUAGE ASM_MASM)
endif()

add_library(everytwins_core STATIC
    src/core/byte_comparator.cpp
    src/core/cleanup_batch.cpp
    src/core/file_identity.cpp
    src/core/everything_client.cpp
    src/core/candidate_scope.cpp
    src/core/full_hasher.cpp
    src/core/localization.cpp
    src/core/localization_en_us.cpp
    src/core/localization_zh_cn.cpp
    src/core/physical_space.cpp
    src/core/recycle_bin_cleanup.cpp
    src/core/sample_hasher.cpp
    src/core/scan_session.cpp
    src/core/storage_class.cpp
    src/core/size_candidate_group.cpp
    $<TARGET_OBJECTS:everything_sdk3>
)

target_include_directories(everytwins_core PUBLIC
    src/core/include
)

target_include_directories(everytwins_core PRIVATE
    third_party/everything-sdk3/include
)

target_compile_definitions(everytwins_core PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(everytwins_core
    PUBLIC user32 shell32 ole32
    PRIVATE everytwins_blake3)

if(MSVC)
    # SDK3 is vendored upstream C code. Keep its diagnostics separate so that
    # warnings emitted by EveryTwins itself remain actionable.
    target_compile_options(everything_sdk3 PRIVATE /W0 /utf-8)
    # The SDK source is linked statically. Its public header defaults to
    # dllimport, so the consumer must explicitly make the API decoration empty.
    target_compile_options(everytwins_core PRIVATE /DEVERYTHING3_USERAPI= /W4 /wd4201 /permissive- /EHsc /utf-8)
else()
    message(FATAL_ERROR "EveryTwins currently targets the Microsoft C++ toolchain.")
endif()

add_executable(everytwins_cli
    src/cli/main.cpp
    src/cli/everytwins_cli.manifest
)

target_link_libraries(everytwins_cli PRIVATE everytwins_core)
target_compile_options(everytwins_cli PRIVATE /W4 /wd4201 /permissive- /EHsc /utf-8)

add_executable(everytwins_gui WIN32
    src/gui/main.cpp
    src/gui/gui_common.cpp
    src/gui/range_editor_dialog.cpp
    src/gui/scan_diagnostics_window.cpp
    src/gui/cleanup_results_window.cpp
    src/gui/main_window.cpp
    src/gui/everytwins_gui.manifest
    src/gui/everytwins.rc
)

target_link_libraries(everytwins_gui PRIVATE everytwins_core comctl32 shell32 uxtheme)
target_compile_options(everytwins_gui PRIVATE /W4 /wd4201 /permissive- /EHsc /utf-8)
# Let MSVC embed manifest resource #1. CMake maps the manifest source above
# to AdditionalManifestFiles, so this Common Controls v6 dependency is merged
# with the generated execution-level manifest instead of being overwritten.

if(BUILD_TESTING)
    add_executable(everytwins_core_tests
        tests/core_tests.cpp
    )

    target_link_libraries(everytwins_core_tests PRIVATE everytwins_core)
    target_compile_options(everytwins_core_tests PRIVATE /W4 /wd4201 /permissive- /EHsc /utf-8)

    add_test(NAME everytwins_core_tests COMMAND everytwins_core_tests)
endif()

# v0.1 is distributed as a portable ZIP. The package contains only the two
# user-facing executables and the documents/licenses needed to run and audit
# them; Everything 1.5 remains an explicit external prerequisite.
install(TARGETS everytwins_cli everytwins_gui
    RUNTIME DESTINATION .)
install(FILES
    LICENSE
    README.md
    README.zh-CN.md
    TESTING.md
    THIRD_PARTY_NOTICES.md
    DESTINATION .)
install(FILES
    third_party/blake3/LICENSE_A2
    third_party/blake3/LICENSE_A2LLVM
    third_party/blake3/LICENSE_CC0
    DESTINATION licenses/blake3)
install(FILES
    third_party/everything-sdk3/Changes.txt
    DESTINATION licenses/everything-sdk3)

set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_NAME "EveryTwins")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "EveryTwins-${PROJECT_VERSION}-win-x64")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Windows-native duplicate-file finder")
set(CPACK_PACKAGE_VENDOR "EveryTwins contributors")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
include(CPack)
