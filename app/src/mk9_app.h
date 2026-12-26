// Mortal Kombat Komplete Edition: the ReXGlue application object (paths, GPU plugin choice, analysis aids).

#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <system_error>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system.h>

#include "cpu/sa2_enhancements.h"
#include "me/me_native_system.h"
#include "sa2_capture.h"
#include "mk9_script_input.h"
#include "mk9_controls.h"
#include "mk9_localization.h"
#include "mk9_vita_costumes.h"
#include "mk9_installer.h"
#include "mk9_hardware.h"
#include "online/i18n.h"
#include "mk9_overlay_input.h"
#include "mk9_background.h"
#include "mk9_platform.h"
#include "mk9_crash_log.h"
#if MK9_PC
#include <rex/input/input_system.h>
#endif
#include "mk9_snapshot.h"
#include "mk9_hang_watch.h"
#include "mk9_last_exit.h"
#include "mk9_start_guard.h"
#include "mk9_log_cleanup.h"
#include "mk9_file_check.h"
#include "mk9_movie.h"
#include "mk9_kratos.h"
#include "mk9_old_nro.h"
#include "mk9_plugins.h"
#include "ui/mk_art.h"
#include "profiler/sa2_cpu_profile_pc.h"
#include "thorhax_intro.h"  // app/thorhax_intro (from usf4-nx)

// mk9-nx (2026-10-20): Renut's Direct3D-level renderer (src/renut_engine/gpu, from reNut by masterspike52 through
// banjo-nx and sa2-nx), chosen at boot with sa2_renderer = "renut" (docs/mk9-renut-census.md).
#if SA2_RENUT_RENDERER
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#include "renut_engine/gpu/banjo_renut_capture.h"
#include "renut_engine/gpu/render/gpu_self_test.h"
#endif

#if defined(MK9_BUILTIN_CONFIG)
#include "mk9_builtin_config.h"  // generated from app/mk9_switch_defaults.toml or mk9_pc_defaults.toml (CMake)
#endif

class Mk9App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Mk9App>(new Mk9App(ctx, "mk9", PPCImageConfig));
  }

  // The Switch build's fixed settings (app/mk9_switch_defaults.toml, compiled in), or the PC build's defaults
  // (app/mk9_pc_defaults.toml: the keyboard's layout): applied before mk9.toml, which holds only the player's options
  // (and may still override any of these).
  std::string_view BuiltInConfig() const override {
#if defined(MK9_BUILTIN_CONFIG)
    return kMk9BuiltInConfig;
#else
    return {};
#endif
  }
  // Without a mk9.toml next to the program, the player's default one is written there (app/mk9.toml; the NRO's,
  // app/mk9_switch.toml).
  std::string_view DefaultConfigFile() const override {
#if defined(MK9_BUILTIN_CONFIG)
    return kMk9PlayerConfig;
#else
    return {};
#endif
  }

  void OnPostInitLogging() override {
#if MK9_PC
    if (!mk9::platform::PortableNote().empty()) REXLOG_INFO("[paths] {}", mk9::platform::PortableNote());
#endif
    // mk9-lauta (2026-12-25): a phone: what the last start left, and the graphics settings of this one
    mk9::start_guard::Started();
    // The runtime defaults to no GPU plugin: select ReXGlue's Xenos implementation (stage 3, emulated GPU), keeping
    // an explicit command-line or config-file choice.
    if (!rex::cvar::HasNonDefaultValue("gpu_plugin")) {
      rex::cvar::SetFlagByName("gpu_plugin", "xenos");
    }
    // Which renderer enhancements run (sa2-nx's switchable set), in one line; before any guest thread exists.
    sa2::enh::Resolve();
#if MK9_PC
    // mk9-lauta (2026-11-17): the game in this PC's language unless the player chose one (i18n.h), before the game
    // reads it and before any window shows a text
    mk9::i18n::ApplyAtStart();
    // mk9-lauta (2026-11-09): this PC's defaults: the first start's preset, the memory saving (mk9_hardware.h)
    mk9::hardware::ApplyDefaults();
#endif
    // mk9-lauta (2026-11-15): the PC's one profile on every controller (the SDK's xam_signin_every_user): the game never
    // asks a controller to sign in ("No estás conectado... ¿Deseas hacerlo ahora?", whose "Iniciar sesión" sent the
    // player back to the main menu) and saves to it whichever controller plays, as a player's question asked (2026-11-15:
    // saving the Challenge Tower with a second pad). Not in an online session's game: there the other player is user 1
    // on both machines, unsigned as the sessions were made and tested (a fresh save, never kept).
    {
      const bool session = !rex::cvar::GetFlagByName("mk9_net_room").empty() ||
                           !rex::cvar::GetFlagByName("mk9_net_role").empty() ||
                           !rex::cvar::GetFlagByName("mk9_net_replay").empty() ||
                           !rex::cvar::GetFlagByName("mk9_net_join").empty() ||
                           (rex::cvar::GetFlagByName("mk9_net_host") != "0" &&
                            !rex::cvar::GetFlagByName("mk9_net_host").empty());
      const bool every = !session && rex::cvar::GetFlagByName("mk9_profile_every_controller") != "false";
      rex::cvar::SetFlagByName("xam_signin_every_user", every ? "true" : "false");
      REXLOG_INFO("[profile] every controller signed in with this PC's profile: {}",
                  every     ? "yes (no sign-in question; every one saves to it)"
                  : session ? "no (an online session's game: only player 1)"
                            : "no (mk9_profile_every_controller: only player 1)");
    }
#if SA2_RENUT_RENDERER && MK9_PC
    // mk9-lauta (2026-12-25): the GPU's test (mk9_gpu_test), with this device's settings: it ends the process
    if (renut::gpu::SelfTestAsked()) renut::gpu::RunSelfTest();
#endif
  }

  // Without --game_data_root, use a game_root/ folder next to the executable, and on a PC build tree the
  // repository's assets/game_root. The disc names the executable Default.xex. An explicit path always wins.
  void OnConfigurePaths(rex::PathConfig& paths) override {
#if MK9_PC
    // mk9-lauta (2026-11-17, issue #12): portable mode (portable.txt next to the executable), unless a user data folder
    // was given
    if (rex::cvar::GetFlagByName("user_data_root").empty()) {
      mk9::platform::ApplyPortable(paths.user_data_root, paths.cache_root,
                                   !rex::cvar::GetFlagByName("cache_root").empty());
    }
#if SA2_RENUT_RENDERER
    // mk9-lauta (2026-12-25): the GPU's test needs no game: it is all there is of this start (OnPostInitLogging)
    if (renut::gpu::SelfTestAsked()) return;
#endif
    // mk9-lauta (2026-11-09): the folder the installer kept in mk9.toml (read here: the SDK loads mk9.toml later)
    if (paths.game_data_root.empty()) {
      paths.game_data_root = mk9::installer::ConfiguredRoot(paths.config_path);
    }
#endif
    if (!paths.game_data_root.empty()) {
#if MK9_PC
      // mk9-lauta (2026-11-09): a configured folder that no longer holds the game: the installer again
      std::error_code missing;
      if (std::filesystem::is_regular_file(paths.game_data_root / "default.xex", missing) ||
          std::filesystem::is_regular_file(paths.game_data_root / "Default.xex", missing)) {
        return;
      }
      paths.game_data_root.clear();
#else
      return;
#endif
    }
    std::error_code ec;
    const auto folder = rex::filesystem::GetExecutableFolder();
    if (folder.empty()) {
      return;
    }
    for (auto candidate = folder; !candidate.empty(); candidate = candidate.parent_path()) {
      for (const auto& sub : {std::filesystem::path("game_root"),
                              std::filesystem::path("assets") / "game_root"}) {
        auto pack = candidate / sub;
        pack += ".nxpack";
        if (std::filesystem::is_regular_file(candidate / sub / "Default.xex", ec) ||
            std::filesystem::is_regular_file(candidate / sub / "default.xex", ec) ||
            std::filesystem::is_regular_file(pack, ec)) {
          paths.game_data_root = candidate / sub;
          return;
        }
      }
      if (candidate == candidate.parent_path()) {
        break;
      }
    }
#if MK9_PC
    // mk9-lauta (2026-11-09): no game files found: the first start's installer asks for the player's copy (an .iso
    // or a folder, mk9_installer.h); closed without one, the game ends
    const std::filesystem::path chosen = mk9::installer::Run(folder);
    if (chosen.empty()) {
      mk9::start_guard::EndedWell();
      std::_Exit(0);
    }
    paths.game_data_root = chosen;
#endif
  }

  // Input: the SDK's default devices plus, for tests, the scripted gamepad (mk9_input_script[_file]).
  // Stage 4: with sa2_renderer_native = true the graphics system is the native Vulkan renderer (src/me), and the
  // emulated Xenos GPU plugin is not loaded (ReXApp only loads it when config.graphics is empty).
  void OnPreSetup(rex::RuntimeConfig& config) override {
    // Switch (1.0.4): an older mk9.nro beside mk9-nx.nro made this game (or, started as that one, a newer mk9-nx.nro
    // started instead).
    mk9::old_nro::AtStart();
    // mk9-lauta: Kratos in these game files (mk9_kratos.h): his DLC folder for the content manager, the port's code
    // changes on; before the file check, which then takes the two files the port changes.
    mk9::kratos::AtStart(game_data_root());
    // mk9-lauta (2026-11-17, issue #11): the cutscenes' names (Movies\*.wmv opened), for their .bik (mk9_movie.h);
    // the Switch's file check below puts its own hook in its place, which tells the movies too
    rex::SetFileOpenedHook(&mk9::movie::NoteOpened);
    // Switch (1.0.1): the game files against the release's list; a bad one is named on screen and the game ends here.
    mk9::file_check::AtStart(game_data_root());
    // mk9-lauta (2026-11-22): the pack of the PS Vita costumes made of the Vita's own data, downloaded now when it is
    // not here yet, with a window as Kratos' (mk9_vita_costumes.h): its costumes are in from this start
    mk9::vita_costumes::AtStart(game_data_root());
    // The Thorhax intro video, while the game boots behind it (nothing has the window or the audio device yet).
    thorhax::intro::Start();
    mk9::file_check::TestAfterIntroStarted();
    config.input_factory = mk9::script_input::CreateInputSystem;
    sa2::enh::ApplyGpuBoost();
#if SA2_RENUT_RENDERER
    if (banjo::renut_gpu::Active()) {
      // No SDK graphics system and no GPU plugin: the renderer is the app's (its own window swapchain and thread).
      renut::gpu::ConfigureRuntime(config);
      REXLOG_INFO("graphics: Renut's Direct3D-level renderer (sa2_renderer = renut: no PM4 ring, no EDRAM)");
      return;
    }
#endif
    if (me::native::Enabled()) {
      config.graphics = me::native::CreateGraphicsSystem();
      REXLOG_INFO("graphics: native Vulkan renderer (PM4 ring)");
    }
  }

#if SA2_RENUT_RENDERER
  // Renut's renderer draws the SDK's menus through its own plume drawer, resizes its swapchain itself, and starts once
  // the window exists (here, before the game: the paths are final). As sa2-nx 1.0.3's Sa2App.
  std::unique_ptr<rex::ui::ImmediateDrawer> OnCreateImmediateDrawer() override {
    if (banjo::renut_gpu::Active()) return renut::gpu::CreateOverlayDrawer();
    return rex::ReXApp::OnCreateImmediateDrawer();
  }
  void OnWindowPixelSizeChanged(uint32_t pixel_width, uint32_t pixel_height) override {
    rex::ReXApp::OnWindowPixelSizeChanged(pixel_width, pixel_height);
    if (banjo::renut_gpu::Active()) renut::gpu::OnWindowResized();
  }
  std::optional<rex::PathConfig> OnFinalizePaths(const rex::PathConfig& defaults,
                                                 std::function<void(rex::PathConfig)> resume) override {
    if (banjo::renut_gpu::Active()) renut::gpu::StartRenderer(app_context(), [this] { return imgui_drawer(); });
    return rex::ReXApp::OnFinalizePaths(defaults, std::move(resume));
  }
#endif

  // Test snapshots of the game image (mk9_snapshot_s), read from the presenter's guest output.
  void OnPostSetup() override {
    // mk9-lauta (2026-11-13): Linux: the last chance in the SDK's fault chain, after its guest memory's (mk9_crash_log.h)
    mk9::crash_log::AfterRuntime();
    // The options' key capture, ahead of the game's keyboard (mk9_controls.h), on the window's thread.
    app_context().CallInUIThreadDeferred([this] { mk9::controls::AttachWindow(window()); });
#if MK9_PC
    // mk9-lauta: F1 and F2 with a controller, the game's input held while one is open, the window's close asked
    // first (mk9_overlay_input.h)
    mk9::overlay_input::Install(static_cast<rex::input::InputSystem*>(runtime()->input_system()));
    // mk9-lauta (2026-12-23): what the game does out of a phone's screen (mk9_background.h)
    app_context().CallInUIThreadDeferred([] { mk9::background::Install(); });
#endif
#if defined(MK9_LAUTA_VERSION)
    // mk9-lauta: the window's title names the port and its version (the SDK's names the build)
    app_context().CallInUIThreadDeferred(
        [this] { window()->SetTitle("mk9-lauta " MK9_LAUTA_VERSION " - Mortal Kombat Komplete Edition"); });
#endif
    // mk9-lauta: Kratos comes by himself: without him, the port's zip downloads now (installed at the next start)
    mk9::kratos::StartFetch();
    // thread stacks when no frame comes: Switch logs/rex/rex_crash.log (mk9_hang_dump_s), Windows logs/pilas_*.txt
    // (mk9_hang_stacks_s)
    mk9::hang_watch::Start();
    mk9::last_exit::Start();  // mk9-lauta (2026-12-22): why it closed the last time (Android)
    mk9::log_cleanup::Start();  // mk9-lauta (2026-12-23): the logs folder keeps the last starts'
    // mk9-nx online (2026-11-07): the PC sampling profiler and stack dumper (sa2_cpu_profile_from_s, sa2_stack_dump_s)
    // were built but never started.
    nfsmw::perfil_pc::Arrancar();
    // Every 10 s: how often each active enhancement was used (a log shows they really ran).
    sa2::enh::StartReport();
    // Short video recordings of the game image (sa2_video_s; sa2-nx's recorder, lockstep with vblank_per_swap): raw
    // frames + a per-frame XXH3 of the full-resolution image, to compare two runs frame for frame.
#if SA2_RENUT_RENDERER
    if (banjo::renut_gpu::Active()) {
      // mk9-lauta (2026-11-15): up to 15 s for the frame: on WARP (Direct3D 12 by software, the strict reference for
      // low-end GPUs) a fight's frame takes over a second, and the default 1 s gave "no guest output yet"
      auto grab = [](rex::ui::RawImage& image) { return renut::gpu::CaptureFrame(image, 15000); };
      sa2::capture::StartWithSource(grab);
      mk9::snapshot::StartWithSource(grab);
      return;
    }
#endif
    sa2::capture::Start([this]() -> rex::ui::Presenter* {
      const auto* rt = runtime();
      const auto* graphics = rt ? rt->graphics_system() : nullptr;
      return graphics ? graphics->presenter() : nullptr;
    });
    mk9::snapshot::Start([this]() -> rex::ui::Presenter* {
      const auto* rt = runtime();
      const auto* graphics = rt ? rt->graphics_system() : nullptr;
      return graphics ? graphics->presenter() : nullptr;
    });
  }

  // mk9-lauta (2026-11-16, issue #8): the code plugins, with the game's image loaded and before its first instruction
  // (mk9_plugins.h; off unless mk9_plugins = true)
  void OnPostLaunchModule(rex::system::XThread* thread) override {
    (void)thread;
    mk9::plugins::Load();
  }

  void OnProcessEnd() override { mk9::start_guard::EndedWell(); }

  void OnShutdown() override {
    mk9::plugins::Shutdown();
    nfsmw::perfil_pc::Parar();
#if SA2_RENUT_RENDERER
    if (banjo::renut_gpu::Active()) renut::gpu::ShutdownRenderer();
#endif
    sa2::capture::Stop();
    mk9::snapshot::Stop();
  }

  // Analysis aid: with MK9_DUMP_IMAGE=<file>, write the loaded guest image (image_base..image_base+image_size) so
  // code pointers stored in data can be scanned for (tools/pointer_scan.py). Does nothing unless the variable is set.
  void OnPostLoadXexImage() override {
    if (!runtime() || !runtime()->memory()) {
      return;
    }
    // mk9-nx online (2026-11-09): the Xbox LIVE entry's texts point to this version's online, F1 (mk9_localization.h)
    mk9::localization::Install(runtime()->file_system(), game_data_root());
    // mk9-lauta (2026-11-21): the PS Vita costumes, made from these game files and mounted over them
    // (mk9_vita_costumes.h)
    mk9::vita_costumes::Install(runtime()->file_system(), game_data_root());
    // mk9-lauta (2026-12-22): the menu's art, read from these files while the logos play (ui/mk_art.h)
    mk9::ui::Start(game_data_root());
    const char* path = std::getenv("MK9_DUMP_IMAGE");
    if (!path) {
      return;
    }
    const uint8_t* image =
        runtime()->memory()->TranslateVirtual<const uint8_t*>(PPCImageConfig.image_base);
    if (std::FILE* f = std::fopen(path, "wb")) {
      std::fwrite(image, 1, PPCImageConfig.image_size, f);
      std::fclose(f);
      REXLOG_INFO("guest image written to {}", path);
    }
  }
};
