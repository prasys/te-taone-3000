cmake_minimum_required(VERSION 3.24)
project(TeTaone3000 LANGUAGES C CXX OBJCXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_OSX_ARCHITECTURES "arm64")
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)

set(HOMEBREW_PREFIX "/opt/homebrew" CACHE PATH "Homebrew prefix")
list(APPEND CMAKE_PREFIX_PATH "${HOMEBREW_PREFIX}/opt/sdl3" "${HOMEBREW_PREFIX}")
find_package(SDL3 CONFIG REQUIRED)

set(SC3K_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(WIN32HLE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcrecomp/runtime/win32hle")
set(RECOMP32_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcrecomp/runtime/recomp32")
set(SC3K_LIFTED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/work/lifted" CACHE PATH "Lifted C output (gitignored)")
# Lifted shards and every register-file consumer must agree on this ABI.
set(SC3K_RECOMP_DEFS RECOMP_X87_RING RECOMP_MEM_BASE=0x100000000000ull)
set(SC3K_WARN -Wall -Wextra -Werror)

# tools/package_app.sh owns the release number (build_installer.sh stamps it there); the app reads the same one.
set(SC3K_PACKAGE_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/tools/package_app.sh")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SC3K_PACKAGE_SCRIPT}")
file(STRINGS "${SC3K_PACKAGE_SCRIPT}" SC3K_APP_VERSION REGEX "^APP_VERSION=\"[0-9.]+\"$")
string(REGEX REPLACE "^APP_VERSION=\"([0-9.]+)\"$" "\\1" SC3K_APP_VERSION "${SC3K_APP_VERSION}")
if(NOT SC3K_APP_VERSION MATCHES "^[0-9]+(\\.[0-9]+)*$")
    message(FATAL_ERROR "cannot read APP_VERSION from ${SC3K_PACKAGE_SCRIPT}")
endif()

set(SC3K_FRAMEWORKS
    "-framework Metal"
    "-framework QuartzCore"
    "-framework Cocoa"
    "-framework AudioToolbox"
    "-framework CoreGraphics"
    "-framework CoreServices"
    "-framework CoreText"
    "-framework ImageIO"
    "-framework Foundation"
    "-weak_framework MetalFX"
)

# ---- shaders: embedded MSL (runtime compile) always; offline metallib when the toolchain has it ----
set(SC3K_SHADER_SRC "${SC3K_SRC}/metal/sc3k_shaders.metal")
set(SC3K_GEN_DIR "${CMAKE_BINARY_DIR}/gen")
file(READ "${SC3K_SHADER_SRC}" SC3K_MSL)
file(WRITE "${SC3K_GEN_DIR}/sc3k_shaders_msl.h"
     "static const char k_sc3k_shaders_msl[] = R\"SC3KMSL(\n${SC3K_MSL})SC3KMSL\";\n")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SC3K_SHADER_SRC}")

execute_process(COMMAND xcrun -sdk macosx -f metal OUTPUT_VARIABLE SC3K_METAL_CC
                OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _metal_rc)
set(SC3K_METALLIB "")
if(_metal_rc EQUAL 0 AND SC3K_METAL_CC)
    set(SC3K_METALLIB "${CMAKE_BINARY_DIR}/sc3k_shaders.metallib")
    add_custom_command(
        OUTPUT "${SC3K_METALLIB}"
        COMMAND xcrun -sdk macosx metal -std=metal3.0 -Werror -c "${SC3K_SHADER_SRC}" -o "${CMAKE_BINARY_DIR}/sc3k_shaders.air"
        COMMAND xcrun -sdk macosx metallib "${CMAKE_BINARY_DIR}/sc3k_shaders.air" -o "${SC3K_METALLIB}"
        DEPENDS "${SC3K_SHADER_SRC}"
        COMMENT "Compiling sc3k_shaders.metallib")
    add_custom_target(sc3k_shaders ALL DEPENDS "${SC3K_METALLIB}")
endif()

# ---- win32hle (HLE_BASED arm64): no standalone selftests, no SDL2-era presenter/audio/font files ----
file(GLOB WIN32HLE_ALL_SRCS "${WIN32HLE_DIR}/*.c")
set(WIN32HLE_SRCS)
foreach(_src IN LISTS WIN32HLE_ALL_SRCS)
    # host.c's recomp_host_init registers the excluded dsound/gdidc tables; main_macos.c registers its own set.
    if(NOT _src MATCHES "_selftest\\.c$" AND NOT _src MATCHES "/(dsound|gdidc|screen|present|host)\\.c$")
        list(APPEND WIN32HLE_SRCS "${_src}")
    endif()
endforeach()
add_library(win32hle_sc3k STATIC ${WIN32HLE_SRCS})
target_include_directories(win32hle_sc3k SYSTEM PUBLIC "${WIN32HLE_DIR}" "${RECOMP32_DIR}")
target_compile_definitions(win32hle_sc3k PUBLIC ${SC3K_RECOMP_DEFS})
target_compile_options(win32hle_sc3k PRIVATE -O2 -g -fwrapv -fno-strict-aliasing -w)

# ---- first-party: Metal presenter + DirectDraw bridge ----
add_library(sc3k_metal STATIC
    "${SC3K_SRC}/metal/sc3k_metal.mm"
    "${SC3K_SRC}/metal/sc3k_vglyph.mm"
    "${SC3K_SRC}/metal/sc3k_ddraw_bridge.c")
target_include_directories(sc3k_metal PUBLIC "${SC3K_SRC}/metal" "${SC3K_SRC}/runtime" PRIVATE "${SC3K_GEN_DIR}")
target_link_libraries(sc3k_metal PUBLIC win32hle_sc3k ${SC3K_FRAMEWORKS})
target_compile_options(sc3k_metal PRIVATE ${SC3K_WARN} -O2 -g
                       $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
set_source_files_properties("${SC3K_SRC}/metal/sc3k_metal.mm" PROPERTIES OBJECT_DEPENDS "${SC3K_SHADER_SRC}")

add_library(sc3k_config STATIC "${SC3K_SRC}/runtime/sc3k_config.c")
target_include_directories(sc3k_config PUBLIC "${SC3K_SRC}/runtime")
target_compile_options(sc3k_config PRIVATE ${SC3K_WARN} -O2 -g)

# ---- selftests (the standalone test_*.sh scripts build the same sources) ----
option(SC3K_BUILD_SELFTESTS "Build selftest_metal and selftest_host" ON)
if(SC3K_BUILD_SELFTESTS)
    add_executable(selftest_metal
        "${SC3K_SRC}/metal/selftest_metal.mm"
        "${SC3K_SRC}/metal/sc3k_metal.mm"
        "${SC3K_SRC}/metal/sc3k_vglyph.mm"
        "${SC3K_SRC}/metal/sc3k_ddraw_bridge.c")
    target_include_directories(selftest_metal PRIVATE
        "${SC3K_SRC}/metal" "${SC3K_SRC}/runtime" "${SC3K_GEN_DIR}")
    target_include_directories(selftest_metal SYSTEM PRIVATE "${WIN32HLE_DIR}" "${RECOMP32_DIR}")
    target_compile_definitions(selftest_metal PRIVATE ${SC3K_RECOMP_DEFS})
    target_compile_options(selftest_metal PRIVATE ${SC3K_WARN} -O2 -g $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(selftest_metal PRIVATE sc3k_config ${SC3K_FRAMEWORKS})

    add_executable(selftest_host
        "${SC3K_SRC}/host/selftest_host.c"
        "${SC3K_SRC}/host/guest_eh_posix.c"
        "${SC3K_SRC}/host/main_macos.c"
        "${SC3K_SRC}/runtime/sc3k_content.c"
        "${WIN32HLE_DIR}/host_lite.c"
        "${WIN32HLE_DIR}/guest_mem.c")
    target_include_directories(selftest_host PRIVATE "${SC3K_SRC}/metal" "${SC3K_SRC}/runtime")
    target_include_directories(selftest_host SYSTEM PRIVATE "${WIN32HLE_DIR}" "${RECOMP32_DIR}")
    target_compile_definitions(selftest_host PRIVATE ${SC3K_RECOMP_DEFS} SC3K_HOST_NO_MAIN)
    target_link_libraries(selftest_host PRIVATE sc3k_config SDL3::SDL3 z)
    target_link_options(selftest_host PRIVATE "-Wl,-stack_size,0x4000000")
    set_source_files_properties("${SC3K_SRC}/host/selftest_host.c" "${SC3K_SRC}/host/guest_eh_posix.c"
                                "${SC3K_SRC}/host/main_macos.c" "${SC3K_SRC}/runtime/sc3k_content.c"
                                TARGET_DIRECTORY selftest_host
                                PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
    set_source_files_properties("${WIN32HLE_DIR}/host_lite.c" "${WIN32HLE_DIR}/guest_mem.c"
                                TARGET_DIRECTORY selftest_host
                                PROPERTIES COMPILE_OPTIONS "-w;-fwrapv;-fno-strict-aliasing")
endif()

# ---- the application: only when the lifted module graph has been generated ----
if(EXISTS "${SC3K_LIFTED_DIR}/lifted_sources.cmake")
    include("${SC3K_LIFTED_DIR}/lifted_sources.cmake")
    add_library(sc3k_lifted STATIC ${SC3K_LIFTED_SOURCES})
    target_include_directories(sc3k_lifted SYSTEM PRIVATE "${RECOMP32_DIR}" "${SC3K_LIFTED_DIR}")
    target_compile_definitions(sc3k_lifted PRIVATE
        RECOMP_GENERATED_CODE RECOMP_LOCAL_REGS RECOMP_X87_LOCAL ${SC3K_RECOMP_DEFS})
    target_compile_options(sc3k_lifted PRIVATE -O2 -g0 -fwrapv -ffp-contract=off -fno-strict-aliasing -w)

    file(GLOB SC3K_RUNTIME_SRCS "${SC3K_SRC}/runtime/*.c")
    list(FILTER SC3K_RUNTIME_SRCS EXCLUDE REGEX "/(selftest_[^/]*|sc3k_config)\\.c$")
    set(SC3K_APP_ICON "")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/TeTaone3000.icns")
        set(SC3K_APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/TeTaone3000.icns")
    endif()
    add_executable(TeTaone3000 MACOSX_BUNDLE
        "${SC3K_SRC}/host/main_macos.c"
        "${SC3K_SRC}/host/guest_eh_posix.c"
        "${SC3K_SRC}/host/sc3k_macos_ui.mm"
        "${SC3K_SRC}/host/sc3k_macos_update.mm"
        "${SC3K_SRC}/host/sc3k_macos_photo.mm"
        "${SC3K_SRC}/host/sc3k_cloud.mm"
        ${SC3K_RUNTIME_SRCS}
        ${SC3K_METALLIB}
        ${SC3K_APP_ICON})
    target_include_directories(TeTaone3000 PRIVATE "${SC3K_SRC}/runtime" "${SC3K_SRC}/metal")
    target_compile_definitions(TeTaone3000 PRIVATE ${SC3K_RECOMP_DEFS} SC3K_APP_VERSION="${SC3K_APP_VERSION}")
    target_compile_options(TeTaone3000 PRIVATE ${SC3K_WARN} -O2 -g -fwrapv -fno-strict-aliasing
                           $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(TeTaone3000 PRIVATE sc3k_lifted sc3k_metal sc3k_config win32hle_sc3k SDL3::SDL3 z m pthread
                          ${SC3K_FRAMEWORKS})
    target_link_options(TeTaone3000 PRIVATE
        "-Wl,-stack_size,0x4000000"
        "-Wl,-rpath,@executable_path/../Frameworks"
        "-Wl,-rpath,${HOMEBREW_PREFIX}/opt/sdl3/lib")
    set_target_properties(TeTaone3000 PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "Te Taone 3000"
        MACOSX_BUNDLE_GUI_IDENTIFIER "nz.tetaone.sc3k"
        MACOSX_BUNDLE_EXECUTABLE_NAME "TeTaone3000"
        MACOSX_BUNDLE_ICON_FILE "TeTaone3000.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${SC3K_APP_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${SC3K_APP_VERSION}"
        MACOSX_BUNDLE_LONG_VERSION_STRING "${SC3K_APP_VERSION} (dev build)")
    if(SC3K_METALLIB)
        set_source_files_properties("${SC3K_METALLIB}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources GENERATED TRUE)
    endif()
    if(SC3K_APP_ICON)
        set_source_files_properties("${SC3K_APP_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    endif()
    add_custom_command(TARGET TeTaone3000 POST_BUILD
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:TeTaone3000>"
        COMMAND /bin/sh -c "\"${CMAKE_CURRENT_SOURCE_DIR}/tools/register_bundle.sh\" \"$<TARGET_BUNDLE_DIR:TeTaone3000>\""
        COMMENT "Ad-hoc signing TeTaone3000.app and refreshing its LaunchServices record")
endif()
