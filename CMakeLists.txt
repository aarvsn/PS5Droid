# PS5Droid - build system.
#
# Host build (development, CI):
#   cmake -B build && cmake --build build && ctest --test-dir build
#
# PS5 payload build (requires ps5-payload-sdk, see docs/development.md):
#   cmake -B build-ps5 \
#     -DCMAKE_TOOLCHAIN_FILE=$PS5_PAYLOAD_SDK/toolchain/prospero.cmake \
#     -DPS5DROID_BUILD_PS5=ON
#   cmake --build build-ps5 --target ps5droid
#
# Toolchain path note: the ps5-payload-sdk RELEASE zip installs the
# toolchain at <sdk>/toolchain/prospero.cmake; a source checkout of the
# SDK keeps it under <sdk>/host/toolchain/prospero.cmake. Both layouts are
# documented in docs/development.md.
cmake_minimum_required(VERSION 3.16)

project(ps5droid
    VERSION 1.10.0
    DESCRIPTION "PS5Droid - native Android runtime research for PS5"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(PS5DROID_BUILD_PS5 "Build the native PS5 payload (needs
ps5-payload-sdk toolchain)" OFF)
option(PS5DROID_BUILD_HOST "Build host runtime and tests" ON)
option(PS5DROID_BUILD_TESTS "Build host unit tests" ON)

# ---------------------------------------------------------------------------
# Official Vulkan driver support (v1.0.7, PS5_Vulkan / RADV).
#
# Payload builds can link the homebrew Vulkan driver built by
# https://github.com/mihawk-99/PS5_Vulkan (Mesa RADV on a PS5 winsys,
# Vulkan 1.4; legacy ps5vk driver: Vulkan 1.1) through that project's
# own link recipe (tools/radv-link.sh). Nothing is downloaded or
# vendored: the user provides a PS5_Vulkan checkout whose native
# dependencies are built (tools/setup-native-dependencies.sh +
# tools/build-radv.sh release), and the payload link applies the
# official recipe (tools/ps5/emit-radv-link-options.sh). Host builds
# never link the driver; the support layer reports the classification
# honestly either way (src/android/vulkan_driver.cpp).
set(PS5DROID_VULKAN_ROOT "" CACHE PATH
    "PS5_Vulkan checkout providing the official RADV link recipe (PS5 payload builds only)")
set(PS5DROID_VULKAN_ARCHIVE "" CACHE FILEPATH
    "RADV release archive (default: <root>/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a)")
set(PS5DROID_VULKAN_SDK "" CACHE PATH
    "PS5_PayloadSDK fork root with target/lib/libps5platform.a (default: <root>/.deps/native/ps5-payload-sdk)")

if(PS5DROID_VULKAN_ROOT AND NOT PROSPERO)
    message(FATAL_ERROR
        "PS5DROID_VULKAN_ROOT links the Vulkan driver into the PS5 payload only; "
        "configure with the ps5-payload-sdk toolchain and -DPS5DROID_BUILD_PS5=ON, "
        "or unset PS5DROID_VULKAN_ROOT for a host build")
endif()

if(PS5DROID_VULKAN_ROOT AND PROSPERO)
    # Mirrors the payload target gating (PROSPERO): whenever a payload
    # link exists, the driver inputs are validated and the recipe run.
    if(NOT PS5DROID_VULKAN_ARCHIVE)
        set(PS5DROID_VULKAN_ARCHIVE
            "${PS5DROID_VULKAN_ROOT}/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a")
    endif()
    if(NOT PS5DROID_VULKAN_SDK)
        set(PS5DROID_VULKAN_SDK "${PS5DROID_VULKAN_ROOT}/.deps/native/ps5-payload-sdk")
    endif()

    # Fail loudly on missing inputs; never build a payload that silently
    # claims driver support it does not have (no silent fake builds).
    foreach(driver_input IN ITEMS
            "${PS5DROID_VULKAN_ROOT}/tools/radv-link.sh"
            "${PS5DROID_VULKAN_ARCHIVE}"
            "${PS5DROID_VULKAN_SDK}/target/lib/libps5platform.a")
        if(NOT EXISTS "${driver_input}")
            message(FATAL_ERROR
                "PS5Droid: Vulkan driver input not found: ${driver_input}. "
                "Build the PS5_Vulkan native dependencies first "
                "(tools/setup-native-dependencies.sh, tools/build-radv.sh release)")
        endif()
    endforeach()

    # Ask the official recipe for the exact link inputs (one per line).
    execute_process(
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tools/ps5/emit-radv-link-options.sh"
                "${PS5DROID_VULKAN_ROOT}" "${PS5DROID_VULKAN_SDK}" "${PS5DROID_VULKAN_ARCHIVE}"
        OUTPUT_VARIABLE ps5droid_vulkan_link_output
        RESULT_VARIABLE ps5droid_vulkan_link_rc
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT ps5droid_vulkan_link_rc EQUAL 0)
        message(FATAL_ERROR
            "PS5Droid: the official PS5_Vulkan link recipe failed "
            "(rc=${ps5droid_vulkan_link_rc}); see the messages above")
    endif()
    string(REPLACE "\n" ";" PS5DROID_VULKAN_LINK_OPTIONS "${ps5droid_vulkan_link_output}")
    list(FILTER PS5DROID_VULKAN_LINK_OPTIONS EXCLUDE REGEX "^$")
    if(NOT PS5DROID_VULKAN_LINK_OPTIONS)
        message(FATAL_ERROR "PS5Droid: the PS5_Vulkan link recipe returned no options")
    endif()
endif()

# The ps5-payload-sdk toolchain file sets PROSPERO/PS5 and CMAKE_SYSROOT.
if(PS5DROID_BUILD_PS5 AND NOT PROSPERO)
    message(FATAL_ERROR
        "PS5DROID_BUILD_PS5=ON requires the ps5-payload-sdk toolchain file: "
        "-DCMAKE_TOOLCHAIN_FILE=$PS5_PAYLOAD_SDK/toolchain/prospero.cmake "
        "(release zip layout; source checkouts keep it under host/toolchain/)")
endif()

if(PROSPERO)
    set(PS5DROID_PLATFORM_PS5_VALUE ON)
else()
    set(PS5DROID_PLATFORM_PS5_VALUE OFF)
endif()

# ---------------------------------------------------------------------------
# Portable core library (no OS headers leak through this target's API).
# ---------------------------------------------------------------------------
add_library(ps5droid_core STATIC
    src/platform/log.cpp
    src/platform/memory.cpp
    src/platform/threads.cpp
    src/platform/filesystem.cpp
    src/platform/display.cpp
    src/platform/audio.cpp
    src/compat/linux_abi.cpp
    src/compat/memory_compat.cpp
    src/compat/syscall_dispatch.cpp
    src/compat/ipc_compat.cpp
    src/compat/fd_table.cpp
    src/compat/net_compat.cpp
    src/compat/bionic_loader.cpp
    src/compat/elf_dynamic.cpp
    src/android/sha256.cpp
    src/android/image_manager.cpp
    src/android/runtime_manager.cpp
    src/android/vulkan_driver.cpp
    src/android/bionic_runtime.cpp
    src/android/android_fs.cpp
    src/android/apk_archive.cpp
    src/android/activity_host.cpp
    src/android/dex_runtime.cpp
    src/android/framework.cpp
    src/android/res_table.cpp
    src/android/audio_runtime.cpp
    src/android/graphics_runtime.cpp
    src/android/binder/binder_engine.cpp
    src/android/binder/parcel.cpp
    src/ui/launcher.cpp
    src/ui/bitmap_font.cpp
    src/ui/screens.cpp
)

target_include_directories(ps5droid_core PUBLIC src)
target_compile_features(ps5droid_core PUBLIC cxx_std_17)
target_compile_options(ps5droid_core PRIVATE -Wall -Wextra)

if(PS5DROID_PLATFORM_PS5_VALUE)
    target_compile_definitions(ps5droid_core PUBLIC PS5DROID_PLATFORM_PS5)
endif()

# ---------------------------------------------------------------------------
# Host runtime (CLI research harness). Never built for the PS5.
# ---------------------------------------------------------------------------
if(PS5DROID_BUILD_HOST AND NOT PROSPERO)
    add_executable(ps5droid-host src/app/main.cpp)
    if(APPLE)
        enable_language(OBJCXX)
        target_sources(ps5droid-host PRIVATE src/app/activity_window.mm)
        set_source_files_properties(src/app/activity_window.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        set_target_properties(ps5droid-host PROPERTIES OBJCXX_STANDARD 17)
        target_link_libraries(ps5droid-host PRIVATE "-framework AppKit")
    endif()
    target_link_libraries(ps5droid-host PRIVATE ps5droid_core)
    target_compile_options(ps5droid-host PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Unit tests (host only).
# ---------------------------------------------------------------------------
if(PS5DROID_BUILD_TESTS AND PS5DROID_BUILD_HOST AND NOT PROSPERO)
    enable_testing()

    add_executable(ps5droid_tests
        tests/host_main.cpp
        tests/test_platform_memory.cpp
        tests/test_platform_threads.cpp
        tests/test_compat_dispatch.cpp
        tests/test_compat_matrix.cpp
        tests/test_compat_fs_syscalls.cpp
        tests/test_compat_net.cpp
        tests/test_compat_signals.cpp
        tests/test_elf_dynamic.cpp
        tests/test_bionic_runtime.cpp
        tests/test_android_fs.cpp
        tests/test_binder_extended.cpp
        tests/test_graphics_audio.cpp
        tests/test_compat_debt.cpp
        tests/test_ipc_ring.cpp
        tests/test_image_manager.cpp
        tests/test_runtime_manager.cpp
        tests/test_vulkan_driver.cpp
        tests/test_ui.cpp
        tests/test_screens.cpp
        tests/test_bionic_and_fd.cpp
        tests/test_binder_and_apk.cpp
        tests/test_dex_runtime.cpp
        tests/test_activity_runtime.cpp
        tests/test_resources.cpp
        tests/dex_builder.cpp
    )
    target_include_directories(ps5droid_tests PRIVATE tests src)
    target_link_libraries(ps5droid_tests PRIVATE ps5droid_core)
    target_compile_options(ps5droid_tests PRIVATE -Wall -Wextra)
    target_compile_definitions(ps5droid_tests PRIVATE
        PS5DROID_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")

    add_test(NAME ps5droid_unit_tests
             COMMAND ps5droid_tests
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()

# ---------------------------------------------------------------------------
# Native PS5 payload (ps5droid.elf). Built ONLY with the SDK toolchain.
# ---------------------------------------------------------------------------
set(PS5DROID_APK "" CACHE FILEPATH "Optional trusted single-Activity APK to bundle in the PS5 build")
if(PS5DROID_APK AND NOT PROSPERO)
    message(FATAL_ERROR "PS5DROID_APK requires the PS5 toolchain. Use --run-apk on the host.")
endif()
if(PROSPERO)
    add_executable(ps5droid_console
        src/app/ps5_main.cpp
        src/platform/ps5/display_ps5.cpp
        src/platform/ps5/input_ps5.cpp
    )
    set(activity_hash "standard")
    if(PS5DROID_APK)
        find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
        # Give each APK a distinct translation unit. Coarse Make timestamps can
        # otherwise leave the previous app linked after rapid reconfiguration.
        file(SHA256 "${PS5DROID_APK}" activity_hash)
        set(activity_data "${CMAKE_CURRENT_BINARY_DIR}/activity_${activity_hash}.cpp")
        set(embed_script "${CMAKE_CURRENT_SOURCE_DIR}/tools/ps5/embed_activity.py")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PS5DROID_APK}")
        add_custom_command(OUTPUT "${activity_data}"
            COMMAND "${Python3_EXECUTABLE}" "${embed_script}" "${PS5DROID_APK}"
                    "${activity_data}" "${activity_hash}"
            DEPENDS "${PS5DROID_APK}" "${embed_script}"
            VERBATIM)
        target_sources(ps5droid_console PRIVATE src/ui/activity_screen.cpp
                       "${activity_data}")
        target_compile_definitions(ps5droid_core PUBLIC PS5DROID_EMBED_ACTIVITY)
    endif()
    # Keep one linked image per selection. Re-selecting a cached APK must
    # publish its ELF even when Make sees no reason to relink that image.
    set_target_properties(ps5droid_console PROPERTIES OUTPUT_NAME "ps5droid.elf"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/images/${activity_hash}")
    add_custom_target(ps5droid ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:ps5droid_console>"
                "${CMAKE_CURRENT_BINARY_DIR}/ps5droid.elf"
        DEPENDS ps5droid_console
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/ps5droid.elf"
        VERBATIM)
    target_link_libraries(ps5droid_console PRIVATE ps5droid_core)
    target_compile_options(ps5droid_console PRIVATE -Wall -Wextra)
    # Firmware stub libraries provided by ps5-payload-sdk (sce_stubs).
    target_link_libraries(ps5droid_console PRIVATE
        kernel SceVideoOut ScePad SceSystemService SceUserService)

    # Optional official Vulkan driver link (PS5_Vulkan / RADV archive
    # via the upstream recipe). The emitted options are -Wl,-wrapped
    # tokens of the official recipe; classification is compile-time and
    # the runtime manager and ui screens report it honestly.
    if(PS5DROID_VULKAN_ROOT)
        target_link_options(ps5droid_console PRIVATE ${PS5DROID_VULKAN_LINK_OPTIONS})
        target_compile_definitions(ps5droid_core PUBLIC PS5DROID_VULKAN_DRIVER_LINKED=1)
        message(STATUS "PS5Droid: Vulkan driver link enabled "
                       "(PS5_Vulkan RADV archive via tools/radv-link.sh)")
    endif()
    message(STATUS "PS5Droid: PS5 payload target enabled (ELF, not PKG)")
else()
    message(STATUS "PS5Droid: PS5 payload disabled "
                   "(configure with the ps5-payload-sdk toolchain to enable)")
endif()
