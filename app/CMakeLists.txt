# Mortal Kombat Komplete Edition (Xbox 360): static recompilation host application.
#
# The game code is not in this repository: run the code generator first (tools/codegen.sh), which writes generated/
# from your own default.xex together with the CMake glue (generated/rexglue.cmake, made by `rexglue codegen`).
#
# Stage 3, PC (Linux):
#   cmake -S app -B out/pc -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang \
#         -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2
#   cmake --build out/pc

cmake_minimum_required(VERSION 3.25)
project(mk9 VERSION 1.0.4 LANGUAGES CXX)
# The release version, shown in the homebrew menu (the NRO's NACP); the installer's manifest names the same.
set(MK9_VERSION "${PROJECT_VERSION}")
# mk9-lauta: the PC port's own version (the window's title, the release's zip); MK9_VERSION stays mk9-nx's
set(MK9_LAUTA_VERSION "1.5.1")
# mk9-lauta (2026-12-15): the Android build of that version: 1 to 98 its betas (vX.Y.Z-android.N on GitHub), 99 its
# release (vX.Y.Z). The APK's versionCode is the version's number times 100 plus it (app/android/app/build.gradle).
set(MK9_ANDROID_BUILD "4")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The SDK is built from source in this repository unless another tree is given.
set(REXSDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sdk" CACHE PATH "Path to the ReXGlue SDK source tree")

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/rexglue.cmake")
    message(FATAL_ERROR "app/generated/rexglue.cmake is missing: run tools/codegen.sh first")
endif()

# mk9-lauta (2026-12-26): tests only (tools/linux/build_sanitizer.sh): "address" (memory used out of its place or after
# it was freed) or "thread" (two threads on the same data with no order between them, which an ARM phone's processor
# shows and a PC's hides) in the engine, the renderer, the menus and the online. The game's translated code stays as it
# is: it takes an hour to compile, and its memory is not malloc's.
set(MK9_SANITIZE "" CACHE STRING "Tests: address or thread, that sanitizer in everything but the translated code")
set(MK9_SANITIZE_OPTIONS "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=${MK9_SANITIZE}>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize-recover=${MK9_SANITIZE}>"  # goes on after an error: every one of a run
    "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>")
if(MK9_SANITIZE)
    add_compile_options(${MK9_SANITIZE_OPTIONS})
    add_link_options(-fsanitize=${MK9_SANITIZE})
endif()
include(generated/rexglue.cmake)

# The build re-runs the generator by itself whenever an input in codegen.d changes (manifest, toml, xex, the generator
# binary). That rewrites app/generated and would silently drop the codegen flavour's post-codegen steps (no-volatile
# pch + loop barriers, direct calls): they are appended to the same command (sa2-nx). The Switch cross build has no
# generator target, so this only applies on the PC.
if(TARGET mk9_codegen)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/codegen.build.stamp" APPEND
        COMMAND "${CMAKE_COMMAND}" -E env "REXSDK_DIR=${REXSDK_DIR}"
                "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/post_codegen.py")
endif()

set(MK9_SOURCES
    src/main.cpp
    # Linux: logs fatal host signals the SDK does not report (illegal instruction, ...) with the executable offset.
    src/mk9_crash_log.cpp
    # Switch (1.0.1): the game files on the SD against the release's list (sizes each start, hashes after a crash).
    src/mk9_file_check.cpp
    src/mk9_old_nro.cpp
    # Still snapshots of the game image for testing (cvar mk9_snapshot_s).
    src/mk9_snapshot.cpp
    # Scripted gamepad on player 1 for automated tests (cvars mk9_input_script, mk9_input_script_file).
    src/mk9_script_input.cpp
    # Presented frames per second in the log (hook on the game's Direct3D swap, sub_82BF6D58).
    src/mk9_frame_counter.cpp
    src/mk9_frame_budget.cpp
    src/mk9_frame_hint.cpp
    # mk9-lauta (2026-12-25): Android: the game's thread waiting for its rendering commands' ring without a core at full speed
    src/mk9_ring_wait.cpp
    # mk9-lauta (2026-12-23): the game out of a phone's screen (mk9_background.h)
    src/mk9_background.cpp
    # The job system: a parent job waiting for its children keeps popping them (jobs.toml; the Krypt hang).
    src/mk9_jobs.cpp
    # mk9-lauta: Kratos from the community's Xbox 360 port, when the player installed it (kratos.toml).
    src/mk9_kratos.cpp
    # mk9-lauta (2026-11-22): the window before the game while Kratos or the PS Vita costumes' pack downloads.
    src/mk9_fetch_window.cpp
    src/mk9_movie.cpp
    # Switch: every thread's stack in logs/rex/rex_crash.log when no frame is presented for a while (mk9_hang_dump_s).
    src/mk9_hang_watch.cpp
    # Recordings of the game image for frame-by-frame comparisons (sa2-nx's recorder: sa2_video_s, lockstep).
    src/sa2_capture.cpp
    # Stage 4: the native renderer (src/me, sa2-nx's copy of masseffect-nx's PM4-ring Vulkan renderer as adapted by
    # banjo-nx and tuned in usf4-nx; files kept as there so fixes can be taken over). It replaces the emulated Xenos GPU
    # with sa2_renderer_native = true. MK9's own Direct3D hooks are in src/me/mk9_me_hooks.cpp
    # (docs/mk9-notes.md); usf4-nx's are at USF4 addresses and are not built here.
    src/me/me_native_system.cpp
    src/me/me_ring_wait.cpp
    src/me/me_renderdoc.cpp
    src/me/native/sa2_native_draws.cpp
    src/me/native/sa2_deferred_recording.cpp
    src/me/native/sa2_native_targets.cpp
    src/me/native/sa2_native_shaders.cpp
    src/me/native/sa2_native_textures_pool.cpp
    src/me/native/sa2_shader_library.cpp
    src/me/native/sa2_native_glue.cpp
    # MK9's Direct3D addresses (shader load, Draw*, shader container parse) and the shader dump (mk9_dump_shaders).
    src/me/mk9_me_hooks.cpp
    # CPU enhancement: Direct3D's GPU wait (sub_82BF5680) sleeps until the ring progresses (from usf4-nx).
    src/mk9_gpu_wait.cpp
    # CPU enhancement: the sound engine's mix-matrix routine (sub_82E1E148, float16 gain ramps) native.
    src/mk9_native_mix.cpp
    src/mk9_button_icons.cpp
    # A player with no gamer profile (player 2, the online guest) continues without saving, with no sign-in question.
    src/mk9_profile_prompt.cpp
    # The players' options in Spanish (F2): graphics presets and options, the controls (the keyboard's keys, its
    # player, the pads), the screen and the language, the online fights' input delay.
    src/options_ui.cpp
    src/first_run_ui.cpp
    # mk9-lauta (2026-12-22): the one menu (F1 and F2) in the game's style, with its art read from the player's packages.
    src/mk9_package.cpp
    src/ui/mk_art.cpp
    src/ui/mk_style.cpp
    src/ui/hub.cpp
    src/ui/notices.cpp
    src/ui/start_screens.cpp
    # The release's logo and Lauta's networks: the welcome, F2, the main menu's corner (mk9_brand.h).
    src/mk9_brand.cpp
    # mk9-lauta (2026-12-15): the on-screen touch controls (Android; a PC with mk9_touch_controls = on)
    src/mk9_touch.cpp
    src/mk9_gpu_driver_android.cpp
    # mk9-lauta (2026-12-22): how the game ended the last time, as Android tells it (mk9_last_exit.h)
    src/mk9_last_exit.cpp
    # mk9-lauta (2026-12-25): a phone's start, watched: one that closes by itself goes on another way
    src/mk9_start_guard.cpp
    # mk9-lauta (2026-12-23, issue #33): the logs folder keeps the last starts' (mk9_logs_keep)
    src/mk9_log_cleanup.cpp
    src/mk9_input_display.cpp
    # mk9-lauta (2026-11-17): frame data in Practice: each attack's startup and advantage (mk9_frame_data.h).
    src/mk9_frame_data.cpp
    src/mk9_practice_record.cpp
    # mk9-lauta (2026-12-24): the offline modes' cheats (mk9_cheats.h)
    src/mk9_cheats.cpp
    # mk9-lauta (2026-11-23): the character select's fighters in 3D (mk9_select_preview.h)
    src/mk9_select_preview.cpp
    # mk9-lauta (2026-11-21): the PS Vita version's extra costumes, made from the player's files (mk9_vita_costumes.h).
    src/mk9_vita_costumes.cpp
    src/mk9_controls.cpp
    src/mk9_release_check.cpp
    src/mk9_input_test.cpp
    # The main menu's Xbox LIVE entry and its message, in the game's languages, point to this version's online (F1).
    src/mk9_localization.cpp
    # The first start's installer: the player's .iso or folder of the game, checked and extracted (mk9_installer.h).
    src/mk9_installer.cpp
    # This PC's defaults: the first start's quality preset by the graphics and the memory (mk9_hardware.h).
    src/mk9_hardware.cpp
    # mk9-lauta's updater: a newer release from GitHub, signed, installed at a restart (mk9_updater.h).
    src/mk9_updater.cpp
    src/mk9_renderer_start.cpp
    # F1 and F2 with a controller; the game's input held while one is open; the close asked first.
    src/mk9_overlay_input.cpp
    # mk9-lauta (2026-11-16, issue #8): code plugins (plugins/*.dll, rex_mod.h), off by default.
    src/mk9_plugins.cpp
    src/mk9_native_bones.cpp
    # mk9-lauta (2026-12-09): the game's deferred deletions checked before they run (online crashes of 1.4.4).
    src/mk9_cleanup_guard.cpp
    src/mk9_heap_check.cpp
    src/mk9_trace_7b08.cpp
    src/mk9_native_constants.cpp
    # The SA2-only parts of the renderer glue that are not ported (native Direct3D layer, census): off.
    src/me/mk9_api_stubs.cpp
    # Render resolution per console mode (docked / handheld) and MSAA: sa2_render_height_*, sa2_msaa.
    src/me/sa2_render_mode.cpp
    # Switchable enhancements (sa2-nx docs/enhancements.md): masters sa2_cpu_enhancements / sa2_noncpu_enhancements.
    src/cpu/sa2_enhancements.cpp
    src/cpu/sa2_gpu_boost.cpp
    # Online (docs/online): the gamepad capture interface (record / replay frame by frame) and per-frame state hashes
    # for the determinism tests (F2), and the two-player session at the frame boundary (F3).
    src/online/mk9_capture.cpp
    src/online/netplay.cpp
    src/online/online_buttons.cpp
    src/online/net_udp.cpp
    src/online/transport.cpp
    src/online/lobby.cpp
    src/online/ice_link.cpp
    src/online/room.cpp
    src/online/session.cpp
    src/online/online_ui.cpp
    src/online/online_hud.cpp
    src/online/flags.cpp
    src/online/avatars.cpp
    src/online/profiles.cpp
    src/online/notify.cpp
    src/online/i18n.cpp
    src/online/discord.cpp
    src/online/fight_state.cpp
    src/online/stats.cpp
    src/online/feed.cpp
    src/online/virtual_time.cpp
    src/online/sound_replay.cpp
    src/online/hidden_draw.cpp
    src/online/sound_sync.cpp
    src/online/sound_stream.cpp
    src/online/host_stack.cpp
    src/online/loading.cpp
    src/online/guest_memory.cpp
    src/online/snapshot.cpp
    src/online/heap_undo.cpp
    src/online/quiesce.cpp
    src/online/sound_memory.cpp
    src/online/write_trace.cpp
    src/online/nan_trace.cpp
    src/online/seed.cpp
    # mk9-lauta (2026-11-13): what the game asks its operating system for, on Windows and on Linux
    src/mk9_platform.cpp
)
if(NOT REXGLUE_PLATFORM_SWITCH)
    # Switch profiler counters the native renderer calls (no-ops on PC).
    list(APPEND MK9_SOURCES src/me/me_pc_stubs.cpp)
    # Sampling CPU profiler for PC tests (from nfsmw-nx via banjo-nx and sa2-nx).
    list(APPEND MK9_SOURCES src/profiler/sa2_cpu_profile_pc.cpp)
endif()

# Diagnostic builds only (temporary hooks generated under out/diag): extra sources, empty by default.
set(MK9_EXTRA_SOURCES "" CACHE STRING "Extra source files for diagnostic builds (empty for normal builds)")
if(MK9_EXTRA_SOURCES)
    list(APPEND MK9_SOURCES ${MK9_EXTRA_SOURCES})
endif()

if(WIN32)
    add_executable(mk9 WIN32 ${MK9_SOURCES} mk9.manifest)  # (the linker embeds it)
elseif(ANDROID)
    # mk9-lauta (2026-12-15): Android. The game is libmain.so: the app's Java activity (app/android, SDL's
    # SDLActivity) loads it and starts it through SDL_main (docs/android/plan.md).
    add_library(mk9 SHARED ${MK9_SOURCES})
    set_target_properties(mk9 PROPERTIES OUTPUT_NAME main)
    # The library's own (strong) functions bind to themselves, as an executable's do: FFmpeg's aarch64 assembly
    # branches to its own global names with conditional branches (±1 MB), which cannot go through a PLT.
    target_link_options(mk9 PRIVATE -Wl,-Bsymbolic-non-weak-functions)
else()
    add_executable(mk9 ${MK9_SOURCES})
endif()

# The Thorhax intro video at startup (app/thorhax_intro, from usf4-nx; plays on the Switch only).
include(thorhax_intro/thorhax_intro.cmake)
thorhax_intro_add(mk9)

# The codegen flavour (tools/codegen.sh --flavor) names the build in the first "[enh]" log line (sa2-nx).
set(MK9_FLAVOR_FILE "${CMAKE_CURRENT_SOURCE_DIR}/generated/codegen_flavor.txt")
set(MK9_BUILD_FLAVOR "classic codegen")
if(EXISTS "${MK9_FLAVOR_FILE}")
    file(READ "${MK9_FLAVOR_FILE}" MK9_BUILD_FLAVOR)
    string(STRIP "${MK9_BUILD_FLAVOR}" MK9_BUILD_FLAVOR)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MK9_FLAVOR_FILE}")
endif()
set_source_files_properties(src/cpu/sa2_enhancements.cpp PROPERTIES
    COMPILE_DEFINITIONS "SA2_BUILD_FLAVOR=\"${MK9_BUILD_FLAVOR}\"")

# Link the SDK. Stage 3 draws with ReXGlue's Xenos GPU emulation; the native renderer replaces it in stage 4.
rexglue_setup_target(mk9 GPU_PLUGINS xenos)
if(MK9_SANITIZE AND TARGET mk9_recomp)
    get_target_property(_mk9_recomp_options mk9_recomp COMPILE_OPTIONS)
    list(REMOVE_ITEM _mk9_recomp_options ${MK9_SANITIZE_OPTIONS})
    set_target_properties(mk9_recomp PROPERTIES COMPILE_OPTIONS "${_mk9_recomp_options}")
endif()

# mk9-nx (2026-10-24): the SDK's FFmpeg (its WMV3 decoder) for the cutscenes: src/mk9_movie.cpp.
target_link_libraries(mk9 PRIVATE libavcodec)

# mk9-nx online (2026-11-08): libjuice 1.7.4 (thirdparty/libjuice, MPL-2.0): ICE, the players' direct UDP path through
# their NATs or a TURN relay (src/online/ice_link.cpp); the lobby is WinHTTP's WebSocket (src/online/lobby.cpp).
if(WIN32 OR (UNIX AND NOT REXGLUE_PLATFORM_SWITCH))
    enable_language(C)
    file(GLOB MK9_JUICE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libjuice/src/*.c")
    add_library(mk9_juice STATIC ${MK9_JUICE_SOURCES})
    target_include_directories(mk9_juice
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libjuice/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libjuice/include/juice" "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libjuice/src")
    target_include_directories(mk9 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/thirdparty/inja/third_party/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/plume")  # the online screens: Renut's overlay header
endif()
# miniz (thirdparty/miniz, MIT), without zlib's names: on Linux the Kratos port's .zip unpacked inside the program (Windows'
# build: tar.exe); mk9-lauta (2026-11-17), every PC build: the spectators' feed deflated (online/feed.cpp). Hidden on
# Linux (nothing shared with the SDK's libraries).
if(WIN32 OR (UNIX AND NOT REXGLUE_PLATFORM_SWITCH))
    add_library(mk9_miniz STATIC thirdparty/miniz/miniz.c)
    target_include_directories(mk9_miniz PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/miniz")
    target_compile_definitions(mk9_miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_ARCHIVE_WRITING_APIS)
    if(NOT WIN32)
        target_compile_options(mk9_miniz PRIVATE -fvisibility=hidden)
    endif()
    target_link_libraries(mk9 PRIVATE mk9_miniz)
    # mk9-lauta (2026-11-21): the PS Vita costumes (src/mk9_vita_costumes.cpp: their patches, app/costumes/
    # vita_costumes.bin, compiled in with #embed; miniz for them)
    target_compile_definitions(mk9 PRIVATE MK9_VITA_COSTUMES=1)
endif()
if(WIN32)
    target_compile_definitions(mk9_juice PUBLIC JUICE_STATIC PRIVATE USE_NETTLE=0 NO_SERVER WIN32_LEAN_AND_MEAN NOMINMAX
        _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(mk9_juice PRIVATE ws2_32 bcrypt)
    target_link_libraries(mk9 PRIVATE mk9_juice winhttp ws2_32 shell32 bcrypt comctl32 ole32 winmm)
elseif(UNIX AND NOT REXGLUE_PLATFORM_SWITCH)
    # mk9-lauta (2026-11-13): the native Linux build. libjuice on POSIX sockets; the lobby, downloads and the updater
    # on the system's libcurl, loaded at run time (src/online/curl_http.cpp: only its headers are needed here).
    target_compile_definitions(mk9_juice PUBLIC JUICE_STATIC PRIVATE USE_NETTLE=0 NO_SERVER)
    find_package(Threads REQUIRED)
    target_link_libraries(mk9_juice PRIVATE Threads::Threads)
    if(ANDROID)
        # mk9-lauta (2026-12-15): Android has no system libcurl: curl 8.24.0 (thirdparty/curl, curl licence) is built
        # in, static, over mbedTLS 3.6.8 (thirdparty/mbedtls, Apache-2.0), with only what the game uses (HTTP and
        # HTTPS: the lobby's WebSocket is the game's own over a connect-only link) and Mozilla's CA bundle built in
        # (src/online/cacert.pem, curl_http.cpp).
        file(GLOB MK9_MBEDTLS_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/mbedtls/library/*.c")
        add_library(mk9_mbedtls STATIC ${MK9_MBEDTLS_SOURCES})
        target_include_directories(mk9_mbedtls
            PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/mbedtls/include"
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/mbedtls/library")
        target_compile_options(mk9_mbedtls PRIVATE -w -fvisibility=hidden)
        set_target_properties(mk9_mbedtls PROPERTIES POSITION_INDEPENDENT_CODE ON)
        set(MBEDTLS_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/mbedtls/include" CACHE PATH "" FORCE)
        set(MBEDTLS_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
        set(MBEDX509_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
        set(MBEDCRYPTO_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
        foreach(_mk9_curl_off BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_TESTING BUILD_LIBCURL_DOCS BUILD_MISC_DOCS
                ENABLE_CURL_MANUAL CURL_USE_OPENSSL CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_USE_LIBSSH CURL_ZLIB
                CURL_BROTLI CURL_ZSTD USE_NGHTTP2 USE_LIBIDN2 CURL_USE_GSSAPI CURL_USE_PKGCONFIG CURL_USE_CMAKECONFIG
                CURL_ENABLE_EXPORT_TARGET ENABLE_UNIX_SOCKETS BUILD_EXAMPLES)
            set(${_mk9_curl_off} OFF CACHE BOOL "" FORCE)
        endforeach()
        foreach(_mk9_curl_on BUILD_STATIC_LIBS CURL_USE_MBEDTLS HTTP_ONLY CURL_DISABLE_INSTALL)
            set(${_mk9_curl_on} ON CACHE BOOL "" FORCE)
        endforeach()
        # no Perl: curl would add its documentation (not in the vendored copy) when it finds one
        set(CMAKE_DISABLE_FIND_PACKAGE_Perl TRUE)
        set(CURL_CA_BUNDLE "none" CACHE STRING "" FORCE)
        set(CURL_CA_PATH "none" CACHE STRING "" FORCE)
        add_subdirectory(thirdparty/curl EXCLUDE_FROM_ALL)
        target_compile_options(libcurl_static PRIVATE -fvisibility=hidden)
        target_link_libraries(mk9 PRIVATE CURL::libcurl_static android log)
        target_compile_definitions(mk9 PRIVATE MK9_CURL_STATIC=1 CURL_STATICLIB)
        if(ANDROID_ABI STREQUAL "arm64-v8a")
            # mk9-lauta (2026-12-16): libadrenotools (thirdparty/libadrenotools, BSD-2-Clause): Mesa's Turnip
            # (android/prebuilt, tools/android/build_turnip.sh) on an Adreno whose own Vulkan driver falls short
            # (src/mk9_gpu_driver_android.cpp). Its hooks are libraries of their own, packaged beside libmain.so
            # (tools/android/build_apk.ps1): the driver's loader finds them in the app's native library folder.
            add_subdirectory(thirdparty/libadrenotools)
            target_link_libraries(mk9 PRIVATE adrenotools)
            add_dependencies(mk9 main_hook file_redirect_hook gsl_alloc_hook hook_impl)
            target_compile_definitions(mk9 PRIVATE MK9_ADRENOTOOLS=1)
        endif()
    elseif(APPLE)
        # macOS: libcurl ships with the system (/usr/lib/libcurl.4.dylib, loaded at run time by curl_http.cpp); its
        # headers are in the SDK.
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(MK9_CURL REQUIRED libcurl)
        target_include_directories(mk9 PRIVATE ${MK9_CURL_INCLUDE_DIRS})
    endif()
    target_sources(mk9 PRIVATE src/online/curl_http.cpp src/mk9_sha256.c src/mk9_small_window_linux.cpp)
    # the first start's installer's window (src/mk9_installer.cpp): Dear ImGui's SDL 3 backends (the SDK's copy of
    # them, 1.92.5 as Renut's ImGui), hidden as Renut's ImGui is (renut_engine/gpu/gpu.cmake)
    set(MK9_IMGUI_BACKENDS "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/thirdparty/imgui/backends/imgui_impl_sdl3.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/thirdparty/imgui/backends/imgui_impl_sdlrenderer3.cpp")
    target_sources(mk9 PRIVATE ${MK9_IMGUI_BACKENDS})
    set_source_files_properties(${MK9_IMGUI_BACKENDS} PROPERTIES COMPILE_OPTIONS "-fvisibility=hidden"
        SKIP_PRECOMPILE_HEADERS ON)
    # the release signature's check (BCrypt's on Windows): micro-ecc's P-256 (thirdparty/micro-ecc, BSD-2-Clause)
    add_library(mk9_uecc STATIC thirdparty/micro-ecc/uECC.c)
    target_include_directories(mk9_uecc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/micro-ecc")
    target_compile_definitions(mk9_uecc PUBLIC uECC_SUPPORTS_secp160r1=0 uECC_SUPPORTS_secp192r1=0
        uECC_SUPPORTS_secp224r1=0 uECC_SUPPORTS_secp256k1=0)
    # (miniz: below, for every PC build)
    target_link_libraries(mk9 PRIVATE mk9_juice mk9_uecc ${CMAKE_DL_LIBS} Threads::Threads)
endif()
# An emulator (Eden, Ryujinx) starts NROs without argv[0]: the SDK then takes the NRO's usual place on the SD for its
# folder (sdk/src/core/filesystem_posix.cpp, from banjo-nx through sa2-nx). hbloader on the console always passes argv[0].
if(REXGLUE_PLATFORM_SWITCH AND TARGET rexcore)
    target_compile_definitions(rexcore PRIVATE REX_SWITCH_FALLBACK_EXE="/switch/mk9-nx/mk9-nx.nro")
endif()

# SPIR-V initializers of the native renderer's EDRAM transfer / utility shaders (src/me/native/shaders), compiled
# on the host with glslangValidator (built from the SDK's glslang into out/glslang: cmake -S sdk/thirdparty/glslang -B out/glslang, target glslangValidator). The Switch build
# uses the same host tool: SPIR-V is platform independent.
set(SA2_GLSLANG_VALIDATOR "${CMAKE_CURRENT_SOURCE_DIR}/../out/glslang/StandAlone/glslangValidator${CMAKE_EXECUTABLE_SUFFIX}"
    CACHE FILEPATH "Host glslangValidator")
set(SA2_GENERATED_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-shaders")
set(SA2_EDRAM_SHADER_INCLUDES)
foreach(_shader sa2_edram_7e3_to_rgba8 sa2_edram_rgba8_to_7e3 sa2_edram_16f_to_16f me_resolve_exp_bias me_edram_depth_to_rgba8 me_edram_depth_to_16f me_edram_import me_edram_color_to_depth me_edram_depth_to_depth me_edram_depth_to_stencil me_edram_color_to_stencil me_edram_depth_to_depth_msaa2 me_edram_depth_msaa2_to_depth_1x me_edram_depth_to_stencil_msaa2 me_edram_depth_msaa2_to_stencil_1x me_edram_raw64_to_rgba8 me_edram_rgba8_to_raw64 me_edram_raw64_to_16f me_edram_16f_to_raw64 me_edram_raw64_to_raw64 me_edram_depth_to_raw64 me_edram_raw64_to_depth me_depth_resolve_guestspace me_depth_resolve_guestspace_msaa2 me_edram_stencil_to_buffer me_edram_stencil_msaa2_to_buffer me_edram_color_stencil_to_buffer me_edram_color_to_color me_edram_r64_to_r64 sa2_resolve_copy sa2_depth_resolve_ms)
    set(_extension comp)
    if(_shader STREQUAL "me_edram_import")
        set(_extension vert)
    elseif(_shader MATCHES "^me_edram_(color_to_depth|depth_to_depth|depth_to_stencil|color_to_stencil|depth_to_depth_msaa2|depth_msaa2_to_depth_1x|depth_to_stencil_msaa2|depth_msaa2_to_stencil_1x|raw64_to_depth|color_to_color|r64_to_r64)$" OR _shader STREQUAL "sa2_resolve_copy" OR
           _shader STREQUAL "sa2_depth_resolve_ms")
        set(_extension frag)
    endif()
    set(_source "${CMAKE_CURRENT_SOURCE_DIR}/src/me/native/shaders/${_shader}.${_extension}")
    set(_output "${SA2_GENERATED_SHADER_DIR}/${_shader}.inc")
    set(_target_flags)
    if(_shader MATCHES "^me_edram_(stencil_to_buffer|color_stencil_to_buffer|stencil_msaa2_to_buffer|depth_to_depth_msaa2|depth_msaa2_to_depth_1x|depth_to_stencil_msaa2|depth_msaa2_to_stencil_1x)$" OR _shader STREQUAL "me_depth_resolve_guestspace_msaa2")
        set(_target_flags --target-env vulkan1.2)
        set(_output "${SA2_GENERATED_SHADER_DIR}/${_shader}_generated.inc")
    endif()
    add_custom_command(OUTPUT "${_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${SA2_GENERATED_SHADER_DIR}"
        COMMAND "${SA2_GLSLANG_VALIDATOR}" -V ${_target_flags} -x -o "${_output}" "${_source}"
        DEPENDS "${_source}" VERBATIM)
    list(APPEND SA2_EDRAM_SHADER_INCLUDES "${_output}")
endforeach()
add_custom_target(sa2_edram_shaders DEPENDS ${SA2_EDRAM_SHADER_INCLUDES})
add_dependencies(mk9 sa2_edram_shaders)
target_include_directories(mk9 PRIVATE
    "${SA2_GENERATED_SHADER_DIR}"
    src
    src/me
    src/me/native
    src/me/native/shaders
    "${REXSDK_DIR}/src/core"
    # Precompiled SPIR-V of the SDK presenter (vulkan_spirv/guest_output_*): the renderer draws into its output.
    "${REXSDK_DIR}/src/ui/shaders")

# CPU-only SDK sources the native renderer reuses (draw-extent estimation, shader microcode interpretation): the
# GPU plugin's private symbols cannot satisfy application-side use.
target_sources(mk9 PRIVATE
    "${REXSDK_DIR}/src/graphics/register_file.cpp"
    "${REXSDK_DIR}/src/graphics/format/ucode.cpp"
    "${REXSDK_DIR}/src/graphics/pipeline/shader/interpreter.cpp")

# The renderer includes xxhash.h and renderdoc_app.h directly; when the SDK is built from source they are private to
# its libraries.
foreach(_dep xxhash renderdoc)
    if(TARGET ${_dep})
        target_include_directories(mk9 PRIVATE $<TARGET_PROPERTY:${_dep},INTERFACE_INCLUDE_DIRECTORIES>)
    endif()
endforeach()

# Settings template next to the executable, only when there is none yet (the copy there is the user's to edit).
if(NOT REXGLUE_PLATFORM_SWITCH)  # the Switch writes its mk9.toml itself (DefaultConfigFile)
    add_custom_command(TARGET mk9 POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/mk9.toml -DDST=$<TARGET_FILE_DIR:mk9>/mk9.toml
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_if_missing.cmake"
        VERBATIM)
    # SDL's controller mappings from the community database (github.com/mdqinc/SDL_GameControllerDB, zlib licence:
    # app/gamecontrollerdb.LICENSE.txt), beside the executable: pads SDL does not know by itself (generic USB pads,
    # arcade sticks' encoders) play too. Copied on every build (it is not the player's to edit).
    add_custom_command(TARGET mk9 POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/gamecontrollerdb.txt"
                "$<TARGET_FILE_DIR:mk9>/gamecontrollerdb.txt"
        VERBATIM)
    # The PC build's defaults compiled in (app/mk9_pc_defaults.toml: the keyboard's fighting layout, the SDK's
    # developer screens off), applied before mk9.toml (src/mk9_app.h BuiltInConfig).
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_pc_defaults.toml" MK9_BUILTIN_CONFIG)
    if(ANDROID)
        # mk9-lauta (2026-12-15): Android's own defaults after the PC's (no mk9.toml template beside an APK)
        set(MK9_PLAYER_CONFIG "")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_android_defaults.toml" MK9_ANDROID_DEFAULTS)
        string(APPEND MK9_BUILTIN_CONFIG "\n${MK9_ANDROID_DEFAULTS}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     "${CMAKE_CURRENT_SOURCE_DIR}/mk9_android_defaults.toml")
    else()
        # mk9-lauta (2026-12-24): the template, written beside the executable when there is none (DefaultConfigFile): the
        # packages do not bring one, so a new version unpacked over the old one leaves the player's options alone
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9.toml" MK9_PLAYER_CONFIG)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mk9.toml")
    endif()
    # the game files' sizes, checked at every start (src/mk9_file_check.cpp)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_game_files.txt" MK9_GAME_FILES)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mk9_pc_defaults.toml"
                 "${CMAKE_CURRENT_SOURCE_DIR}/mk9_game_files.txt")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/mk9_builtin_config.h.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/builtin_config/mk9_builtin_config.h" @ONLY)
    target_include_directories(mk9 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/builtin_config")
    target_compile_definitions(mk9 PRIVATE MK9_BUILTIN_CONFIG=1 MK9_LAUTA_VERSION="${MK9_LAUTA_VERSION}"
                               MK9_ANDROID_BUILD=${MK9_ANDROID_BUILD})
endif()

# The SDK compiles itself with these (directory scope), but they do not reach the generated game code, which is
# built in this directory. Fused multiply-add from separate PPC fmul/fadd drifts from the Xbox 360's results, and
# strict aliasing is unsafe for recompiled code (as in sa2-nx).
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(target mk9 mk9_recomp)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE -ffp-contract=off -fno-strict-aliasing)
        endif()
    endforeach()
endif()

# --- Nintendo Switch (stage 5) ------------------------------------------------------------------------------------
# Configure with the devkitA64 toolchain and the Mesa Horizon SDK (docs/building.md, "Switch"):
#   cmake -S app -B out/nx -G Ninja -DCMAKE_BUILD_TYPE=Release
#         -DCMAKE_TOOLCHAIN_FILE=tools/switch/cmake/switch-devkitA64.cmake
#         -DREXGLUE_SWITCH_NVK_SDK=<mesa-...-horizon-sdk>/opt/devkitpro/portlibs/switch -DSA2_GLSLANG_VALIDATOR=<host tool>
# Ported from sa2-nx's app/CMakeLists.txt (the parts that apply: no stage DLL, no PGO profile and no hot-function
# order for MK9 yet).
# mk9_register.cpp is one generated function of ~40,000 SetFunction calls that runs once at startup: GCC -O3
# spends many minutes on it for nothing measurable (sa2-nx, from sasrt-nx). macOS too: Apple clang took 20-45 minutes
# on it at -O2; and Android's arm64, 12 of the build's 13.
if(REXGLUE_PLATFORM_SWITCH OR APPLE OR ANDROID)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/mk9_register.cpp" APPEND PROPERTY
                 COMPILE_OPTIONS -O0)
endif()
if(APPLE OR ANDROID)
    # clang refuses a precompiled header built with optimisation in an -O0 file
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/generated/default/mk9_register.cpp" PROPERTIES
                                SKIP_PRECOMPILE_HEADERS ON)
    # and arm64's -O0 instruction selector (GlobalISel) is quadratic in its one huge block (Localizer): 10+ minutes;
    # SelectionDAG's fast path compiles it in seconds
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/mk9_register.cpp" APPEND PROPERTY
                 COMPILE_OPTIONS -mllvm -global-isel=0)
endif()
if(APPLE)
    # The Switch's patched-Mesa hooks (me/native/sa2_native_draws.cpp) are weak references: null when absent, as on
    # Linux; Apple's linker wants to be told they may stay undefined
    target_link_options(mk9 PRIVATE -Wl,-U,_nvk_switch_draw -Wl,-U,_nvk_switch_dibujo -Wl,-U,_nvk_switch_set4
                        -Wl,-U,_vk_switch_preload_pipeline)
endif()
if(REXGLUE_PLATFORM_SWITCH)

    # Link-time optimisation of the game code and the app (sa2-nx: nfsmw-nx / UnleashedRecomp-NX's set). The link
    # repeats -ffp-contract=off and -fno-strict-aliasing; xxHash without its aliasing-unsafe default under LTO.
    option(MK9_SWITCH_LTO "Link-time optimisation of the game code and the app (Switch)" ON)
    set(MK9_SWITCH_LTO_JOBS "4" CACHE STRING "Parallel LTRANS jobs of the Switch LTO link")
    target_compile_definitions(mk9 PRIVATE XXH_FORCE_MEMORY_ACCESS=0)
    if(MK9_SWITCH_LTO)
        foreach(target mk9_recomp mk9)
            if(TARGET ${target})
                target_compile_options(${target} PRIVATE -flto -fno-fat-lto-objects -fipa-pta)
            endif()
        endforeach()
        target_link_options(mk9 PRIVATE -flto=${MK9_SWITCH_LTO_JOBS} -flto-partition=balanced -fipa-pta
                            -ffp-contract=off -fno-strict-aliasing)
        message(STATUS "mk9: Switch LTO on (${MK9_SWITCH_LTO_JOBS} LTRANS jobs)")
    endif()
    # Line tables for the app's own code, so console crash and profile addresses map to source lines (addr2line on
    # the archived ELF); DWARF 4, as sa2-nx found DWARF 5 mixed up files under LTO. The game code stays without.
    target_compile_options(mk9 PRIVATE -g1 -gdwarf-4)
    target_link_options(mk9 PRIVATE -g1 -gdwarf-4)

    # Fixed settings compiled in, and the player's mk9.toml written next to the NRO when missing.
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_switch_defaults.toml" MK9_BUILTIN_CONFIG)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_switch.toml" MK9_PLAYER_CONFIG)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mk9_game_files.txt" MK9_GAME_FILES)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 "${CMAKE_CURRENT_SOURCE_DIR}/mk9_switch_defaults.toml" "${CMAKE_CURRENT_SOURCE_DIR}/mk9_switch.toml"
                 "${CMAKE_CURRENT_SOURCE_DIR}/mk9_game_files.txt")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/mk9_builtin_config.h.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/builtin_config/mk9_builtin_config.h" @ONLY)
    target_include_directories(mk9 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/builtin_config")
    target_compile_definitions(mk9 PRIVATE MK9_BUILTIN_CONFIG=1)

    # The homebrew menu's entry (app/icon.jpg: an original 256x256 JPEG made for this port by tools/make_icon.py, no game artwork). A personal
    # app/icon_local.jpg (256x256 JPEG, git-ignored: it may be game artwork) replaces it when present.
    # (1.0.0 went out with no icon: this line read set(MK9_NRO_ICON "${MK9_NRO_ICON}"), empty unless given with -D.)
    if(NOT MK9_NRO_ICON)
        set(MK9_NRO_ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/icon_local.jpg")
        set(MK9_NRO_ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon_local.jpg")
    endif()
    rexglue_switch_add_nro(mk9
        NAME "Mortal Kombat Komplete Edition"
        AUTHOR "Thorhax"
        VERSION "${MK9_VERSION}"
        ICON "${MK9_NRO_ICON}")
endif()

# mk9-nx (2026-10-20): Renut's Direct3D-level renderer (reNut by masterspike52, through banjo-nx and sa2-nx 1.0.3;
# docs/mk9-renut-census.md): no PM4 ring and no EDRAM model, plume's deko3d back end on the Switch. Chosen at boot with
# sa2_renderer = "renut" (the renderer keeps sa2-nx's key names, as src/me keeps its own).
option(MK9_RENUT_RENDERER "Link Renut's Direct3D-level renderer (sa2_renderer = renut)" ON)
if(MK9_RENUT_RENDERER)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/mk9_renut_gpu.cmake")
endif()

# mk9-lauta (2026-12-26): the Android build laid out by how the game is really run (docs/android/building.md, "The
# profile"): the translated code is tens of megabytes, and a phone's cores have small instruction caches. "make" builds the
# one that counts (x86_64, played in the emulator), "use" the ones that are played. Arithmetic is not touched by it.
if(ANDROID)
    set(MK9_PGO "off" CACHE STRING "Profile-guided build: off, make or use (MK9_PGO_PROFILE)")
    set(MK9_PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/../out/pgo/mk9.profdata" CACHE FILEPATH "MK9_PGO=use: the profile")
    if(MK9_PGO STREQUAL "make")
        # (no inlining before the counters are put in: it goes by the processor, and the profile is for another)
        set(MK9_PGO_FLAGS -fprofile-generate "SHELL:-mllvm -disable-preinline")
        target_link_options(mk9 PRIVATE -fprofile-generate)
        target_compile_definitions(mk9 PRIVATE MK9_PGO_MAKE=1)
    elseif(MK9_PGO STREQUAL "use")
        if(NOT EXISTS "${MK9_PGO_PROFILE}")
            message(FATAL_ERROR "No ${MK9_PGO_PROFILE} (tools/android/pgo.py)")
        endif()
        # A copy named by what is in it: with another profile every object has another command, and is made again (ninja
        # does not know that the compiler reads it).
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MK9_PGO_PROFILE}")
        file(SHA256 "${MK9_PGO_PROFILE}" mk9_pgo_hash)
        string(SUBSTRING "${mk9_pgo_hash}" 0 12 mk9_pgo_hash)
        set(mk9_pgo_copy "${CMAKE_BINARY_DIR}/mk9_${mk9_pgo_hash}.profdata")
        if(NOT EXISTS "${mk9_pgo_copy}")
            file(GLOB mk9_pgo_old "${CMAKE_BINARY_DIR}/mk9_*.profdata")
            if(mk9_pgo_old)
                file(REMOVE ${mk9_pgo_old})
            endif()
            file(COPY_FILE "${MK9_PGO_PROFILE}" "${mk9_pgo_copy}")
        endif()
        set(MK9_PGO_FLAGS "-fprofile-use=${mk9_pgo_copy}" "SHELL:-mllvm -disable-preinline"
            -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-backend-plugin)
        # The busy functions in a section of their own: the linker leaves them where they come otherwise, all over the 55 MB.
        target_link_options(mk9 PRIVATE -Wl,-z,keep-text-section-prefix)
    endif()
    if(MK9_PGO_FLAGS)
        message(STATUS "mk9: profile-guided build: ${MK9_PGO}")
        foreach(target mk9 mk9_recomp mk9_renut_gpu plume)
            if(TARGET ${target})
                target_compile_options(${target} PRIVATE ${MK9_PGO_FLAGS})
            endif()
        endforeach()
    endif()
endif()
