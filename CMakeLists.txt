cmake_minimum_required(VERSION 3.25)
project(SwitchGamesRecomp C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The game this build is for: games/<NX_GAME>/ holds what only that game needs (game.cpp: nx/game.h), the shared
# runtime is the rest. One build directory per game.
set(NX_GAME "shinobi" CACHE STRING "Game to build (a folder under games/)")
set(NX_GAME_DIR "${CMAKE_SOURCE_DIR}/games/${NX_GAME}")
if(NOT EXISTS "${NX_GAME_DIR}/game.cpp")
    message(FATAL_ERROR "games/${NX_GAME}/game.cpp not found")
endif()

# Generated code of the game (python -m recomp <nso> <gen dir>/<module> --name <module> --base ...). Never committed.
# Hades keeps the layout from before there were other games (private/gen); the others use private/<game>/gen.
if(NX_GAME STREQUAL "hades")
    set(NX_GEN_DEFAULT "${CMAKE_SOURCE_DIR}/private/gen")
else()
    set(NX_GEN_DEFAULT "${CMAKE_SOURCE_DIR}/private/${NX_GAME}/gen")
endif()
set(NX_GEN_DIR "${NX_GEN_DEFAULT}" CACHE PATH "Recompiled module sources")
set(NX_GEN_OPT "-O2" CACHE STRING "Android: optimization flags of the generated code (e.g. \"-O3 -mtune=cortex-a75\")")

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wno-unused-label -Wno-unused-value -Wno-parentheses-equality -Wno-unused-variable
                        -Wno-unused-but-set-variable -Wno-constant-logical-operand -Wno-unused-function)
endif()
if(MSVC)
    add_compile_options(/arch:AVX2)
endif()
if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# Unit tests of runtime pieces that build without the game (docs/nvn/WINDOWS-PLAN.md, "Test plan"): ctest.
option(NX_TESTS "Build the standalone unit tests" OFF)
if(NX_TESTS AND NOT ANDROID)
    enable_testing()
    add_executable(gpu_pick_test tests/gpu_pick_test.cpp runtime/src/nvn/nvn_gpu_pick.cpp)
    target_compile_definitions(gpu_pick_test PRIVATE NX_GPU_PICK_STANDALONE)
    target_include_directories(gpu_pick_test PRIVATE runtime/src/nvn)
    add_test(NAME gpu_pick COMMAND gpu_pick_test)
    foreach(game castlevania-full wonder)
        add_executable(touch_layout_test_${game} tests/touch_layout_test.cpp runtime/src/touch_layout.cpp)
        target_compile_definitions(touch_layout_test_${game} PRIVATE TOUCH_TEST_GAME="${game}")
        target_include_directories(touch_layout_test_${game} PRIVATE runtime/include runtime/src)
        add_test(NAME touch_layout_${game} COMMAND touch_layout_test_${game})
    endforeach()
    add_executable(tiling_test tests/tiling_test.cpp runtime/src/nvn/nvn_tiling.cpp)
    target_include_directories(tiling_test PRIVATE runtime/src/nvn)
    add_test(NAME tiling COMMAND tiling_test --selftest)
    add_executable(astc_test tests/astc_test.cpp runtime/src/nvn/nvn_astc.cpp)
    target_include_directories(astc_test PRIVATE runtime/src/nvn)
    add_test(NAME astc COMMAND astc_test --selftest)
    add_executable(shader_cache_test tests/shader_cache_test.cpp runtime/src/nvn/nvn_shaders.cpp
                   runtime/src/nvn/nvn_spirv_reflect.cpp)
    target_compile_definitions(shader_cache_test PRIVATE NX_SHADERS_STANDALONE)
    target_include_directories(shader_cache_test PRIVATE runtime/src/nvn)
    if(EXISTS "${CMAKE_SOURCE_DIR}/private/wonder/spirv")  # the game's own shaders: never in the repository
        add_test(NAME shader_cache COMMAND shader_cache_test "${CMAKE_SOURCE_DIR}/private/wonder")
    endif()
    if(WIN32)
        add_executable(memguard_test tests/memguard_test.cpp)
        target_link_libraries(memguard_test PRIVATE psapi)
        add_test(NAME memguard COMMAND memguard_test)
    endif()
endif()

# Without the generated code (a checkout with no game data) only the tests above are built.
file(GLOB NX_GEN_PROBE "${NX_GEN_DIR}/main/*.cpp")
if(NOT NX_GEN_PROBE)
    message(WARNING "No generated code in ${NX_GEN_DIR}/main: building the unit tests only")
    return()
endif()

# x86-64 desktop builds (Linux, macOS Intel): -march for the generated code, empty (the default) for the compiler's
# baseline (SSE2, no FMA). The recompiler turns every fmadd/fmla into std::fma (~28k sites in Castlevania's main): on
# the baseline each one is a call into libm, with x86-64-v3 (Haswell and later: FMA, AVX2, BMI2, LZCNT) one
# instruction. -ffp-contract=off keeps separate fmul/fadd unfused, as the guest wrote them. Changing it rebuilds all of
# the generated code. docs/castlevania/studies/performance-1510.md.
set(NX_HOST_ARCH "" CACHE STRING "x86-64 desktop: -march of the generated code (e.g. x86-64-v3); empty: the default")

foreach(mod main sdk)
    file(GLOB src CONFIGURE_DEPENDS "${NX_GEN_DIR}/${mod}/*.cpp")
    add_library(game_${mod} STATIC ${src})
    target_include_directories(game_${mod} PRIVATE runtime/include "${NX_GEN_DIR}/${mod}")
    if(ANDROID)
        # Hidden visibility: calls between recompiled functions are direct, not through the PLT.
        # armv8-a+crypto: cpu.h's AES/SHA paths need __ARM_FEATURE_AES/SHA2 (the NDK default armv8-a has neither). NOT
        # armv8.2-a: it makes the compiler emit LSE atomics (cas, ldadd, swp: 5,158 of them in the lifted code), which
        # raise SIGILL at start on ARMv8.0 cores (Cortex-A73/A53: Snapdragon 680, Redmi 10-class phones).
        # NX_GEN_OPT: the generated code's optimization and tuning (A/B on the Galaxy A32: a32-performance-0212.md);
        # -mtune keeps every ARMv8.0 core able to run it, -mcpu / -march would not.
        separate_arguments(NX_GEN_OPT_LIST UNIX_COMMAND "${NX_GEN_OPT}")
        target_compile_options(game_${mod} PRIVATE ${NX_GEN_OPT_LIST} -fPIC -fvisibility=hidden -fno-semantic-interposition
                               -march=armv8-a+crypto)
    elseif(APPLE OR UNIX)
        target_compile_options(game_${mod} PRIVATE -O2 -fvisibility=hidden)
        if(NX_HOST_ARCH)
            target_compile_options(game_${mod} PRIVATE -march=${NX_HOST_ARCH} -ffp-contract=off)
        endif()
    endif()
endforeach()

set(NX_RUNTIME_SOURCES
    runtime/src/main.cpp
    runtime/src/loader.cpp
    runtime/src/native_arm64.cpp
    runtime/src/memory.cpp
    runtime/src/kernel.cpp
    runtime/src/kernel_watch.cpp
    runtime/src/ipc.cpp
    runtime/src/svc_am.cpp
    runtime/src/svc_misc.cpp
    runtime/src/svc_time.cpp
    runtime/src/svc_process.cpp
    runtime/src/hle_fs.cpp
    runtime/src/svc_account.cpp
    runtime/src/hle_ro.cpp
    runtime/src/hle_vi.cpp
    runtime/src/hle_hid.cpp
    runtime/src/hle_net.cpp
    runtime/src/hle_audio.cpp
    runtime/src/hle_pl.cpp
    runtime/src/hle_nfp.cpp
    runtime/src/hle_opus.cpp
    runtime/src/dbg_ring.cpp
    runtime/src/input_script.cpp
    runtime/src/touch_layout.cpp
    runtime/src/perf_hint.cpp
    runtime/src/frame_stats.cpp
    runtime/src/write_watch.cpp
    runtime/src/nvn/nvn_caps.cpp
    runtime/src/nvn/nvn_renderpass.cpp
    runtime/src/nvn/nvn_gpu_busy.cpp
    runtime/src/nvn/nvn_janitor.cpp
    runtime/src/nvn/nvn_trace.cpp
    runtime/src/nvn/nvn_device.cpp
    runtime/src/nvn/nvn_objects.cpp
    runtime/src/nvn/nvn_incarnation.cpp
    runtime/src/nvn/nvn_texture_layout.cpp
    runtime/src/nvn/nvn_program.cpp
    runtime/src/nvn/nvn_queue.cpp
    runtime/src/nvn/nvn_cmd.cpp
    runtime/src/nvn/nvn_state.cpp
    runtime/src/nvn/nvn_format.cpp
    runtime/src/nvn/nvn_enums.cpp
    runtime/src/nvn/nvn_sampler.cpp
    runtime/src/nvn/nvn_sampler_objects.cpp
    runtime/src/nvn/nvn_draw_state.cpp
    runtime/src/nvn/nvn_raster.cpp
    runtime/src/nvn/nvn_worker.cpp
    runtime/src/nvn/nvn_shaders.cpp
    runtime/src/nvn/nvn_spirv_reflect.cpp
    runtime/src/nvn/nvn_tiling.cpp
    runtime/src/nvn/nvn_vk.cpp
    runtime/src/nvn/nvn_gpu_pick.cpp
    runtime/src/nvn/nvn_image.cpp
    runtime/src/nvn/nvn_frames.cpp
    runtime/src/nvn/nvn_dedup.cpp
    runtime/src/nvn/nvn_written.cpp
    runtime/src/nvn/nvn_replay.cpp
    runtime/src/nvn/nvn_debug.cpp
    runtime/src/nvn/nvn_binds.cpp
    runtime/src/nvn/nvn_copy.cpp
    runtime/src/nvn/nvn_pipeline.cpp
    runtime/src/nvn/nvn_dummy.cpp
    runtime/src/nvn/nvn_pipeline_cache.cpp
    runtime/src/nvn/nvn_pipeline_warm.cpp
    runtime/src/nvn/nvn_pipeline_graphics.cpp
    runtime/src/nvn/nvn_upload.cpp
    runtime/src/nvn/nvn_astc.cpp
    runtime/src/nvn/nvn_spirv_patch.cpp
    runtime/src/nvn/nvn_uniform_extent.cpp
    runtime/src/nvn/nvn_spirv_quad.cpp
    runtime/src/nvn/nvn_persist.cpp
    runtime/src/nvn/nvn_spirv_clip.cpp
    runtime/src/nvn/nvn_spirv_stretch.cpp
    runtime/src/nvn/nvn_spirv_interlock.cpp
    runtime/src/nvn/nvn_spirv_subgroup.cpp
    runtime/src/nvn/nvn_present.cpp
    runtime/src/nvn/nvn_aa.cpp
    runtime/src/nvn/nvn_bc.cpp
    runtime/src/nvn/nvn_draw.cpp
    runtime/src/nvn/nvn_sets.cpp
    runtime/src/nvn/nvn_clears.cpp
    runtime/src/nvn/nvn_mask_clear.cpp
    runtime/src/nvn/nvn_draw_trace.cpp
    runtime/src/vk_bridge.cpp
    runtime/src/vk_swapchain.cpp
    runtime/src/vk_gen.cpp
    runtime/src/vk_present.cpp
)
file(GLOB NX_GAME_SOURCES CONFIGURE_DEPENDS "${NX_GAME_DIR}/*.cpp")
list(APPEND NX_RUNTIME_SOURCES ${NX_GAME_SOURCES})

# Vulkan headers (the same registry version tools/gen_vk.py generated from). The loader comes with the GPU driver.
if(DEFINED ENV{VULKAN_SDK})
    set(NX_VULKAN_SDK "$ENV{VULKAN_SDK}" CACHE PATH "Vulkan SDK")
else()
    set(NX_VULKAN_SDK "C:/VulkanSDK/1.4.357.0" CACHE PATH "Vulkan SDK")
endif()

if(ANDROID)
    # NativeActivity app: lib<game>.so, entry android_main (android_native_app_glue).
    set(GLUE "${ANDROID_NDK}/sources/android/native_app_glue")
    enable_language(ASM)  # native mode's gates (runtime/src/native_gate.S)
    add_library(${NX_GAME} SHARED ${NX_RUNTIME_SOURCES} runtime/src/platform_android.cpp runtime/src/platform_android_assets.cpp
        runtime/src/platform_android_input.cpp runtime/src/platform_android_audio.cpp runtime/src/memguard_android.cpp
        runtime/src/native_gate.S "${GLUE}/android_native_app_glue.c")
    target_include_directories(${NX_GAME} PRIVATE runtime/include runtime/src "${NX_GAME_DIR}" "${NX_VULKAN_SDK}/Include" "${GLUE}")
    # Castlevania's launcher (android/castlevania): GameActivity's native methods (touch layout, overlay state, FPS).
    if(NX_GAME MATCHES "^castlevania")
        # JNI_OnLoad: the signing-certificate check (fail-closed, _Exit(78)); the only JNI_OnLoad of the library.
        target_sources(${NX_GAME} PRIVATE android/castlevania/jni/game_activity_jni.cpp runtime/src/sig_guard.cpp)
    endif()
    # Our ANativeActivity_onCreate (platform_android.cpp) runs first, on the UI thread, then calls the glue's.
    set_source_files_properties("${GLUE}/android_native_app_glue.c" PROPERTIES
        COMPILE_DEFINITIONS "ANativeActivity_onCreate=glue_ANativeActivity_onCreate")
    # mediandk: AMediaExtractor/AMediaCodec for the Castlevania videos (games/castlevania/video_libmovie.cpp).
    target_link_libraries(${NX_GAME} PRIVATE game_main game_sdk android log aaudio mediandk)
    # libopus built into the app (hwopus music: runtime/src/hle_opus.cpp); the clone is private/third_party/opus (tag v1.5.2).
    if(EXISTS "${CMAKE_SOURCE_DIR}/private/third_party/opus/CMakeLists.txt")
        set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
        set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
        set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
        set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
        add_subdirectory(private/third_party/opus ${CMAKE_BINARY_DIR}/opus EXCLUDE_FROM_ALL)
        target_link_libraries(${NX_GAME} PRIVATE opus)
        target_compile_definitions(${NX_GAME} PRIVATE NX_STATIC_OPUS=1)
        target_include_directories(${NX_GAME} PRIVATE private/third_party/opus/include)
    endif()
    target_compile_options(${NX_GAME} PRIVATE -fvisibility=hidden -fno-semantic-interposition -march=armv8-a+crypto)
    # The glue's ANativeActivity_onCreate must be exported. 16 KB page alignment: Android 15+ devices with 16 KB pages.
    target_link_options(${NX_GAME} PRIVATE -u ANativeActivity_onCreate -Wl,-z,max-page-size=16384)
elseif(APPLE)
    # macOS: SDL3 (window, input, audio) and the Vulkan loader + MoltenVK from Homebrew
    # (brew install sdl3 vulkan-headers vulkan-loader molten-vk).
    find_package(SDL3 REQUIRED CONFIG)
    find_path(NX_VULKAN_INCLUDE vulkan/vulkan.h HINTS /opt/homebrew/include /usr/local/include)
    add_executable(${NX_GAME} ${NX_RUNTIME_SOURCES} runtime/src/platform_mac.cpp runtime/src/memguard_mac.cpp)
    target_include_directories(${NX_GAME} PRIVATE runtime/include runtime/src "${NX_GAME_DIR}" "${NX_VULKAN_INCLUDE}")
    target_link_libraries(${NX_GAME} PRIVATE game_main game_sdk SDL3::SDL3)
    target_compile_options(${NX_GAME} PRIVATE -fvisibility=hidden)
    # FFmpeg headers for games/shinobi/video_libmovie.cpp (the libraries are dlopen'ed at run time): the intro cutscene.
    # NX_FFMPEG_INCLUDE: ffmpeg-8.0.1-headers in private/third_party, else Homebrew's (brew install ffmpeg).
    set(NX_FFMPEG_INCLUDE "${CMAKE_SOURCE_DIR}/private/third_party/ffmpeg-8.0.1-headers" CACHE PATH "FFmpeg headers")
    if(NOT EXISTS "${NX_FFMPEG_INCLUDE}/libavformat/avformat.h" AND EXISTS "/opt/homebrew/include/libavformat/avformat.h")
        set(NX_FFMPEG_INCLUDE "/opt/homebrew/include")
    endif()
    if(EXISTS "${NX_FFMPEG_INCLUDE}/libavformat/avformat.h")
        set_source_files_properties("${NX_GAME_DIR}/video_libmovie.cpp" PROPERTIES INCLUDE_DIRECTORIES "${NX_FFMPEG_INCLUDE}")
    endif()
    # The executable loads near 0x1_0000_0000, below the guest ranges (0x40_0000_0000 and up). The game runs on its
    # own thread with a 64 MiB stack (platform_mac.cpp), so the main thread's stack size does not matter.
elseif(UNIX)
    # Linux desktop: SDL3 (window, input, audio; private/third_party/SDL3/install, or SDL3_DIR), the system Vulkan
    # loader (loaded at run time) and the Vulkan-Headers release tools/gen_vk.py generated from (distribution headers
    # are older: vk_gen.h names commands they lack).
    find_package(SDL3 REQUIRED CONFIG HINTS "${CMAKE_SOURCE_DIR}/private/third_party/SDL3/install")
    set(NX_VULKAN_INCLUDE "${CMAKE_SOURCE_DIR}/private/third_party/Vulkan-Headers-1.4.357/include" CACHE PATH
        "Vulkan-Headers include directory (1.4.357)")
    add_executable(${NX_GAME} ${NX_RUNTIME_SOURCES} runtime/src/platform_linux.cpp runtime/src/memguard_linux.cpp)
    target_include_directories(${NX_GAME} PRIVATE runtime/include runtime/src "${NX_GAME_DIR}" "${NX_VULKAN_INCLUDE}")
    target_link_libraries(${NX_GAME} PRIVATE game_main game_sdk SDL3::SDL3 pthread dl atomic)  # atomic: 128-bit CAS (casp, ldxp)
    target_compile_options(${NX_GAME} PRIVATE -fvisibility=hidden)
    # The SDL3 we built lives next to the build: find it at run time without LD_LIBRARY_PATH.
    set_target_properties(${NX_GAME} PROPERTIES BUILD_RPATH "${CMAKE_SOURCE_DIR}/private/third_party/SDL3/install/lib")
    # FFmpeg 8 headers for games/castlevania/video_libmovie.cpp (NX_VIDEO=1; the libraries are dlopen'ed at run time).
    # Without them that file builds without the decoder and the video stub plays.
    set(NX_FFMPEG_INCLUDE "${CMAKE_SOURCE_DIR}/private/third_party/ffmpeg-8.0.1-headers" CACHE PATH
        "FFmpeg 8 headers (libavformat/avformat.h ...), only for the Castlevania videos")
    if(EXISTS "${NX_FFMPEG_INCLUDE}/libavformat/avformat.h")
        set_source_files_properties("${NX_GAME_DIR}/video_libmovie.cpp" PROPERTIES
            INCLUDE_DIRECTORIES "${NX_FFMPEG_INCLUDE}")
    endif()
else()
    add_executable(${NX_GAME} ${NX_RUNTIME_SOURCES} runtime/src/platform_win.cpp runtime/src/memguard_win.cpp)
    target_include_directories(${NX_GAME} PRIVATE runtime/include runtime/src "${NX_GAME_DIR}" "${NX_VULKAN_SDK}/Include")
    target_link_libraries(${NX_GAME} PRIVATE game_main game_sdk xinput xaudio2 ole32 psapi)
    # The runtime uses the portable C library (getenv, fopen, ...) on every host: no "_s" variants.
    target_compile_definitions(${NX_GAME} PRIVATE _CRT_SECURE_NO_WARNINGS _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
    if(MSVC)
        # Keep host allocations low so the guest ranges (0x40_0000_0000..0x70_0000_0000) are always free; a big
        # main-thread stack (recompiled calls nest deeply); a link map for tools/symbolize.py.
        target_link_options(${NX_GAME} PRIVATE /STACK:67108864 /HIGHENTROPYVA:NO /MAP)
    endif()
endif()
