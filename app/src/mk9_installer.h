// mk9-lauta (2026-11-09): the first start's installer, as other recompiled ports have one. With no game files found
// (no game_root beside the executable, none configured), a window of its own asks for the player's copy of the game
// before anything else starts: an .iso of the Xbox 360 disc, or a folder where it is already extracted. The disc's
// default.xex must be the one this build was made from (its SHA-256); from an .iso, the 1,263 files the game uses
// (app/mk9_game_files.txt: $SystemUpdate and the like stay out) are extracted to game_root beside the executable, each
// checked against its SHA-256 as it is written; a folder is checked (default.xex's hash, every file's size) and used
// where it is, its path kept in mk9.toml (game_data_root).
//
// MK9_INSTALL_FROM=<.iso or folder> (the environment) picks it without the window's buttons, for a launcher that asked
// the player for it already (app/recomplauncher.json); the window still shows the work, and says what is wrong with it.
// MK9_TEST_INSTALL is the same, for the tests.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace mk9::installer {

// The game's folder to use, or empty when the player closed the window (the game then ends). Blocks until done.
std::filesystem::path Run(const std::filesystem::path& exe_folder);

#if defined(__ANDROID__)
// mk9-lauta (2026-12-26): a phone's repair of the game it has. Its player cannot reach the game's folder (Android keeps it
// from every other app), so files that are missing or damaged (wrong: their paths) are copied again from the image, only
// those, each checked; the saves and the options stay. With none named the player asked for it: every file is looked at
// inside (their SHA-256), and the image is asked for only if something is wrong. What the game makes again by itself (its
// caches, Kratos' files) goes too when it is damaged. Blocks until done: kRepaired, the game is to start again; kAnyway,
// the player goes on with the files there are; kLeft, the player left.
enum class Repaired { kRepaired, kAnyway, kLeft };
Repaired Repair(const std::filesystem::path& game_root, std::vector<std::string> wrong);
#endif

// The folder an earlier start chose (mk9.toml's game_data_root), read here: the SDK reads mk9.toml only after it has
// set the paths up, so its game_data_root reaches the paths only from the command line. Empty: none.
std::filesystem::path ConfiguredRoot(const std::filesystem::path& config_path);

}  // namespace mk9::installer
