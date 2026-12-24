# ps4rt GPU library: shadPS4 video core + shader recompiler + Gnm/VideoOut
# drivers, adapted to the PS4RT runtime through shims in shim/.
cmake_minimum_required(VERSION 3.24)
project(ps4rtgpu LANGUAGES C CXX)
if (WIN32)
    # Prevent target -isystem <sysroot>/include from shadowing libc++ c++/v1 headers when built via subst/relocated paths
    get_filename_component(_ps4rt_cc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_ps4rt_cc_root "${_ps4rt_cc_bin}" DIRECTORY)
    list(APPEND CMAKE_C_IMPLICIT_INCLUDE_DIRECTORIES "${_ps4rt_cc_root}/include")
    list(APPEND CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES "${_ps4rt_cc_root}/include")
endif()
if (NOT WIN32)
    message(FATAL_ERROR "This source checkout targets native Windows 10/11 x64. Use MSYS2 CLANG64.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" PS4RT_VERSION)
string(STRIP "${PS4RT_VERSION}" PS4RT_VERSION)
if (NOT PS4RT_VERSION MATCHES "^([0-9]+)[.]([0-9]+)[.]([0-9]+)$")
    message(FATAL_ERROR "VERSION must contain major.minor.patch")
endif()
set(PS4RT_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(PS4RT_VERSION_MINOR "${CMAKE_MATCH_2}")
set(PS4RT_VERSION_PATCH "${CMAKE_MATCH_3}")
configure_file(../packaging/windows/version.h.in include/ps4rt_version.h @ONLY)
include_directories("${CMAKE_CURRENT_BINARY_DIR}/include")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
# Frame pointers keep the loader's thread dumps (watchdog, SIGUSR2 sampling) walkable.
add_compile_options(-fno-omit-frame-pointer)
if (WIN32)
    # Release binaries must not expose the absolute path of the developer's checkout through
    # __FILE__, assertions, diagnostics, or debug metadata. Keep stable project-relative paths
    # regardless of where the repository is cloned or built.
    get_filename_component(PS4RT_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    file(TO_CMAKE_PATH "${PS4RT_REPOSITORY_ROOT}" PS4RT_REPOSITORY_ROOT)
    add_compile_options(
        "-ffile-prefix-map=${PS4RT_REPOSITORY_ROOT}=PS4RT"
        "-fmacro-prefix-map=${PS4RT_REPOSITORY_ROOT}=PS4RT"
        "-fdebug-prefix-map=${PS4RT_REPOSITORY_ROOT}=PS4RT")

    # FidelityFX sources use a few MSVC CRT spellings even when built with clang/MinGW.
    # Use include_directories + bare header name so spaces/Unicode in repo paths never split flags.
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/shim")
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-include> $<$<COMPILE_LANGUAGE:C,CXX>:ps4rt_win_compat.h>)
    add_compile_definitions(VK_USE_PLATFORM_WIN32_KHR VK_ENABLE_BETA_EXTENSIONS
                            WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

# ps4rt: link-time optimization (PS4RT_LTO, default on) and profile-guided optimization
# (PS4RT_PGO: off, generate = instrumented build writing into PS4RT_PGO_DIR, use = build with that
# profile). Covers ps4rtgpu and the static libraries linked into it. No -march: retain
# compatibility across supported Windows x64 processors.
option(PS4RT_LTO "Link-time optimization of ps4rtgpu" ON)
set(PS4RT_PGO "off" CACHE STRING "Profile-guided optimization: off, generate, use")
set(PS4RT_PGO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../pgo" CACHE PATH "Profile directory")
if (PS4RT_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ps4rt_ipo_ok OUTPUT ps4rt_ipo_error)
    if (ps4rt_ipo_ok)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    else()
        message(WARNING "LTO unavailable: ${ps4rt_ipo_error}")
    endif()
endif()
if (PS4RT_PGO STREQUAL "generate")
    # Atomic counters: the GPU, recording, preparation and copy threads run the same code.
    add_compile_options(-fprofile-generate=${PS4RT_PGO_DIR} -fprofile-update=atomic)
    add_link_options(-fprofile-generate=${PS4RT_PGO_DIR})
    add_compile_definitions(PS4RT_PGO_GENERATE)
elseif (PS4RT_PGO STREQUAL "use")
    # Partial training keeps unprofiled code optimized normally; counters from concurrent
    # threads can be slightly inconsistent (correction). Functions changed since the profile
    # (or built differently for it, ps4rtgpu_init) are compiled without it.
    add_compile_options(-fprofile-use=${PS4RT_PGO_DIR} -fprofile-partial-training
                        -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch)
endif()

find_package(Vulkan REQUIRED)
find_package(fmt REQUIRED)
set(Boost_USE_STATIC_LIBS ON)
find_package(Boost CONFIG REQUIRED OPTIONAL_COMPONENTS charconv)
# ps4rt (Windows): MSYS2 has no magic_enum/miniz packages; the submodules are used instead.
find_package(magic_enum QUIET)
if (NOT magic_enum_FOUND)
    add_library(magic_enum INTERFACE)
    add_library(magic_enum::magic_enum ALIAS magic_enum)
    target_include_directories(magic_enum INTERFACE third_party/magic_enum/include
                                                    third_party/magic_enum/include/magic_enum)
endif()
find_package(tsl-robin-map REQUIRED)
find_package(VulkanMemoryAllocator CONFIG QUIET)
if (NOT VulkanMemoryAllocator_FOUND)
    # MSYS2 ships the header (include/vma/vk_mem_alloc.h) without a CMake package.
    find_path(VMA_INCLUDE_DIR vk_mem_alloc.h PATH_SUFFIXES vma REQUIRED)
    add_library(VulkanMemoryAllocator INTERFACE)
    add_library(GPUOpen::VulkanMemoryAllocator ALIAS VulkanMemoryAllocator)
    target_include_directories(VulkanMemoryAllocator INTERFACE ${VMA_INCLUDE_DIR})
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(XXHASH REQUIRED IMPORTED_TARGET libxxhash)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
if (WIN32)
    # The MSYS2 SDL3 pkg-config file adds -mwindows.  ps4rt is also a command-line
    # loader whose diagnostics must remain visible, so retain the console subsystem;
    # SDL still creates the native Win32 game window normally.
    get_target_property(SDL3_LINK_OPTIONS PkgConfig::SDL3 INTERFACE_LINK_OPTIONS)
    if (SDL3_LINK_OPTIONS)
        list(FILTER SDL3_LINK_OPTIONS EXCLUDE REGEX "^-mwindows$")
        set_property(TARGET PkgConfig::SDL3 PROPERTY INTERFACE_LINK_OPTIONS "${SDL3_LINK_OPTIONS}")
    endif()
endif()
find_package(miniz QUIET)
if (NOT miniz_FOUND)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    add_subdirectory(third_party/miniz EXCLUDE_FROM_ALL)
    unset(CMAKE_POLICY_VERSION_MINIMUM)
    add_library(miniz::miniz ALIAS miniz)
endif()
find_package(Zydis CONFIG QUIET)
if (NOT TARGET Zydis::Zydis)
    # Fedora's zydis-devel supplies pkg-config metadata, without a CMake config.
    pkg_check_modules(ZYDIS REQUIRED IMPORTED_TARGET zydis)
    add_library(Zydis::Zydis ALIAS PkgConfig::ZYDIS)
endif()
find_program(GLSLANG_COMPILER NAMES glslang glslangValidator REQUIRED)

set(SIRIT_USE_SYSTEM_SPIRV_HEADERS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/sirit EXCLUDE_FROM_ALL)

# ps4rt: FSR 3.1 temporal upscaling / frame generation, native Vulkan (MIT, FireBurn/FSR-Vulkan).
set(FFX_VK_PORTABLE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FFX_VK_PORTABLE_BUILD_PROBE OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/fsr-vulkan EXCLUDE_FROM_ALL)

# Host shaders -> headers (same scheme as shadPS4's host_shaders/CMakeLists.txt).
set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shadps4/video_core/host_shaders)
set(SHADER_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/include)
set(SHADER_DIR ${SHADER_INCLUDE}/video_core/host_shaders)
set(SHADER_HEADERS "")
function(add_host_shader FILENAME SHADER_NAME)
    set(OUT ${SHADER_DIR}/${SHADER_NAME}.h)
    string(TOUPPER ${SHADER_NAME} SYMBOL)
    set(DEFINES ${ARGN})
    list(TRANSFORM DEFINES PREPEND "-D")
    add_custom_command(OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_DIR}
        COMMAND ${GLSLANG_COMPILER} --target-env vulkan1.3 -o ${OUT} --vn ${SYMBOL} ${DEFINES} ${SHADER_SRC}/${FILENAME}
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${OUT}" -P ${SHADER_SRC}/AddShaderHeaderInclude.cmake
        DEPENDS ${SHADER_SRC}/${FILENAME} VERBATIM)
    set(SHADER_HEADERS ${SHADER_HEADERS} ${OUT} PARENT_SCOPE)
endfunction()
add_host_shader(color_to_ms_depth.frag color_to_ms_depth_frag)
add_host_shader(color_to_ms_depth.frag color_to_ms_depth_fallback_frag SAMPLE_FALLBACK=1)
add_host_shader(ms_image_blit.frag ms_image_blit_frag)
add_host_shader(ms_image_blit.frag ms_image_blit_msaa_frag SRC_MSAA=1)
add_host_shader(fault_buffer_process.comp fault_buffer_process_comp)
add_host_shader(fs_tri.vert fs_tri_vert)
add_host_shader(fsr.comp fsr_easu_comp SAMPLE_EASU=1)
add_host_shader(fsr.comp fsr_rcas_comp SAMPLE_RCAS=1)
add_host_shader(fsr4_rcas.comp fsr4_rcas_comp)
add_host_shader(spatial_aa.comp spatial_aa_comp)
add_host_shader(post_process.frag post_process_frag)
add_host_shader(camera_motion.comp camera_motion_comp)
add_host_shader(transition_alpha.comp transition_alpha_comp)
add_host_shader(upscale_merge.comp upscale_merge_comp)
add_host_shader(upscale_reactive.comp upscale_reactive_comp)
add_host_shader(taa.comp taa_comp)
add_host_shader(taa_sharpen.comp taa_sharpen_comp)
add_host_shader(taa_sharpen.comp taa_sharpen_ldr_comp LDR_OUTPUT=1)
add_host_shader(buffer_multi_copy.comp buffer_multi_copy_comp)
add_host_shader(depth_resample.frag depth_resample_frag)
add_host_shader(depth_resample.frag depth_stencil_resample_frag HAS_STENCIL=1)
add_host_shader(depth_resample.frag depth_stencil_bits_frag STENCIL_BITS=1)
foreach(BPP IN ITEMS 8 16 32 64 96 128)
    add_host_shader(tiling.comp tiling_micro_${BPP}_comp BITS_PER_PIXEL=${BPP} IS_MACRO_TILED=0)
    add_host_shader(tiling.comp tiling_macro_${BPP}_comp BITS_PER_PIXEL=${BPP} IS_MACRO_TILED=1)
endforeach()
add_custom_target(host_shaders DEPENDS ${SHADER_HEADERS})

# Verify exact licensed binaries before staging if present locally (not stored in clean-room git).
set(FSR_SDK24_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/amd-fsr-sdk24")
if (EXISTS "${FSR_SDK24_ROOT}/bin/amd_fidelityfx_loader_vk.dll")
    file(READ "${FSR_SDK24_ROOT}/binaries.json" FSR_SDK24_MANIFEST)
    string(JSON FSR_SDK24_COUNT LENGTH "${FSR_SDK24_MANIFEST}" binaries)
    math(EXPR FSR_SDK24_LAST "${FSR_SDK24_COUNT}-1")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FSR_SDK24_ROOT}/binaries.json")
    foreach(FSR_INDEX RANGE ${FSR_SDK24_LAST})
        string(JSON FSR_DLL MEMBER "${FSR_SDK24_MANIFEST}" binaries ${FSR_INDEX})
        string(JSON FSR_HASH GET "${FSR_SDK24_MANIFEST}" binaries "${FSR_DLL}")
        file(SHA256 "${FSR_SDK24_ROOT}/bin/${FSR_DLL}" FSR_ACTUAL)
        if(NOT FSR_ACTUAL STREQUAL FSR_HASH)
            message(FATAL_ERROR "AMD SDK 2.4 binary verification failed: ${FSR_DLL}")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FSR_SDK24_ROOT}/bin/${FSR_DLL}")
    endforeach()
    # Official signed provider binaries and their app-local Microsoft dependencies.
    # No import library: an unavailable SDK cannot prevent the application starting.
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/third_party/amd-fsr-sdk24/bin/"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/amd-fsr-sdk24")
endif()
file(GLOB_RECURSE VIDEO_CORE CONFIGURE_DEPENDS shadps4/video_core/*.cpp)
file(GLOB_RECURSE RECOMPILER CONFIGURE_DEPENDS shadps4/shader_recompiler/*.cpp)
list(FILTER VIDEO_CORE EXCLUDE REGEX "renderdoc\\.cpp$")
set(COMMON
    shadps4/common/decoder.cpp shadps4/common/error.cpp
    shadps4/common/io_file.cpp shadps4/common/native_clock.cpp shadps4/common/number_utils.cpp
    shadps4/common/path_util.cpp shadps4/common/rdtsc.cpp shadps4/common/spin_lock.cpp shadps4/common/recursive_lock.cpp
    shadps4/common/string_util.cpp shadps4/common/thread.cpp shadps4/common/signal_context.cpp
    shim/common/logging/log.cpp)
file(GLOB AVPLAYER CONFIGURE_DEPENDS shadps4/core/libraries/avplayer/*.cpp)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
file(GLOB SHIM_SOURCES CONFIGURE_DEPENDS shim/*.cpp shim/*/*.cpp)
# Runtime symbols resolve inside the native executable through this static library.
add_library(ps4rtgpu STATIC ${VIDEO_CORE} ${RECOMPILER} ${COMMON} ${SHIM_SOURCES} ../launcher/localization.cpp
    shadps4/core/libraries/gnmdriver/gnmdriver.cpp
    shadps4/core/libraries/videoout/driver.cpp shadps4/core/libraries/videoout/video_out.cpp
    shadps4/core/libraries/kernel/equeue.cpp shadps4/core/libraries/kernel/event_flag.cpp ${AVPLAYER}
    shadps4/core/libraries/videodec/video_utils.cpp)
add_dependencies(ps4rtgpu host_shaders)
# In-game settings menu: Dear ImGui (third_party/imgui, MIT) with its Vulkan backend, and an
# embedded Cyrillic font (third_party/fonts).
target_sources(ps4rtgpu PRIVATE third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_vulkan.cpp)
target_include_directories(ps4rtgpu PRIVATE third_party/imgui third_party/imgui/backends)
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/DejaVuSans.ttf"
     DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(ps4rtgpu PRIVATE IMGUI_IMPL_VULKAN_NO_PROTOTYPES
    PS4RT_FONT_PATH="DejaVuSans.ttf")
set_source_files_properties(shim/ps4rt_overlay.cpp PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/DejaVuSans.ttf")
target_include_directories(ps4rtgpu PRIVATE shim shadps4 ${SHADER_INCLUDE} third_party/gcn/include third_party/half/include)
target_compile_definitions(ps4rtgpu PRIVATE BOOST_ASIO_STANDALONE NDEBUG)
target_compile_options(ps4rtgpu PRIVATE -Wno-deprecated-declarations -Wno-missing-field-initializers)
target_link_libraries(ps4rtgpu PRIVATE ffx-vulkan::portable ffx-vulkan::fsr4-v07-vulkan)
target_link_libraries(ps4rtgpu PUBLIC Vulkan::Headers fmt::fmt Boost::headers magic_enum::magic_enum
    tsl::robin_map GPUOpen::VulkanMemoryAllocator PkgConfig::XXHASH PkgConfig::SDL3 PkgConfig::FFMPEG miniz::miniz Zydis::Zydis sirit)
target_include_directories(ps4rtgpu PRIVATE third_party/xbyak)
if (WIN32)
    # Guest code is entered with the System V ABI; NOMINMAX/WIN32_LEAN_AND_MEAN keep
    # <windows.h> out of the way of std::min/max and the Vulkan/SDL headers.
    # Every translation unit must see the same vulkan-hpp dispatcher layout.
    # Defining the Win32 platform only in vk_platform.cpp corrupts access to the
    # global dynamic dispatcher stored in vk_common.cpp.
    target_compile_definitions(ps4rtgpu PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(ps4rtgpu PUBLIC Vulkan::Vulkan onecore ws2_32 bcrypt ntdll synchronization winmm pdh shell32 gdi32)
endif()

# Native Windows targets for SRWOGMDRecomp (RecompLauncher Format 1 compliant).
if (WIN32)
    enable_language(RC)
    set_property(SOURCE ../packaging/windows/srwogmd.rc APPEND PROPERTY OBJECT_DEPENDS
        "${CMAKE_CURRENT_BINARY_DIR}/include/ps4rt_version.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../packaging/windows/srwogmd.manifest")

    # Shared HUD & synchronization telemetry libraries required by ps4rtgpu
    add_library(so5-hud-layout STATIC ../tools/hud/hud_layout.cpp ../tools/hud/hud_runtime_model.cpp
        ../tools/hud/hud_live.cpp ../tools/hud/hud_preset_library.cpp)
    target_include_directories(so5-hud-layout PUBLIC ../tools/hud)
    target_link_libraries(so5-hud-layout PUBLIC Boost::headers ole32 advapi32)
    if (TARGET Boost::charconv)
        target_link_libraries(so5-hud-layout PUBLIC Boost::charconv)
    endif()
    target_link_libraries(ps4rtgpu PUBLIC so5-hud-layout)

    add_library(so5-diagnostic-trace STATIC ../src/diagnostic_trace.c ../src/srwogmd_cheats.c)
    set_target_properties(so5-diagnostic-trace PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF)
    target_compile_definitions(so5-diagnostic-trace PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(so5-diagnostic-trace PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(ps4rtgpu PUBLIC so5-diagnostic-trace)

    # Independent native PKG/PFS/PFSC reader (bcrypt + miniz, zero external extractors)
    add_library(hmv-pkg STATIC ../launcher/pkg/archive.cpp)
    target_include_directories(hmv-pkg PUBLIC ../launcher/pkg)
    target_compile_definitions(hmv-pkg PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(hmv-pkg PUBLIC miniz::miniz bcrypt)

    # Front-door unified RecompLauncher executable: handles --prepare, settings, Job Object lifecycle
    add_executable(srwogmd-launcher
        ../launcher/srwogmd_main.cpp
        ../launcher/native_preparer.cpp
        ../launcher/zhcn_builder.cpp
        ../packaging/windows/srwogmd.rc)
    set_target_properties(srwogmd-launcher PROPERTIES OUTPUT_NAME "SRWOGMDRecomp")
    target_compile_definitions(srwogmd-launcher PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(srwogmd-launcher PRIVATE ../launcher "${CMAKE_CURRENT_BINARY_DIR}/include")
    target_link_libraries(srwogmd-launcher PRIVATE hmv-pkg bcrypt gdi32)
    target_link_options(srwogmd-launcher PRIVATE -municode -static)

    # Native PS4 x86-64 guest runtime worker (launched by SRWOGMDRecomp.exe under a Win32 Job Object)
    file(GLOB PS4RT_RUNTIME CONFIGURE_DEPENDS ../src/runtime*.c)
    file(GLOB PS4RT_ATRAC9 CONFIGURE_DEPENDS ../third_party/LibAtrac9/C/src/*.c)

    add_library(atrac9 STATIC ${PS4RT_ATRAC9})
    target_compile_options(atrac9 PRIVATE -w)
    set_target_properties(atrac9 PROPERTIES C_STANDARD 99 INTERPROCEDURAL_OPTIMIZATION OFF)

    add_executable(ps4rt ../src/loader.c ${PS4RT_RUNTIME} ../src/compat_win.c
        ../src/cpu_check.c ../src/isa_rewrite.c ../src/isa_emulate.c
        ../packaging/windows/srwogmd.rc)
    set_target_properties(ps4rt PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF OUTPUT_NAME "srwogmd_runtime")
    target_compile_definitions(ps4rt PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN PS4RT_RUNTIME)
    target_compile_options(ps4rt PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Werror>)
    set_source_files_properties(../src/isa_emulate.c PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only")
    target_include_directories(ps4rt PRIVATE .. ../src)
    target_link_libraries(ps4rt PRIVATE ps4rtgpu atrac9 onecore bcrypt ws2_32 -pthread)
    target_link_options(ps4rt PRIVATE -Wl,--disable-high-entropy-va
        "SHELL:-Xlinker --stack -Xlinker 4194304,1048576")
endif()
