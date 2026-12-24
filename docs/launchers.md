# Launchers

`app/recomplauncher.json` tells a launcher how to set the game up, start it and show its main settings. It is the open
format of RecompLauncher (https://recomplauncher.com, guide and schema in https://github.com/elripalda/RecompLauncher,
`docs/DEVELOPERS.md`), which other launchers read too. Both packages carry it beside the program
(`tools/release/make_release.ps1`, `tools/linux/make_release_linux.sh`). It has no game files and nothing depends on it:
the game starts by itself as always.

What the game does for it (issue #26):

- **`MK9_INSTALL_FROM=<.iso or folder>`**: the first start's installer takes that copy instead of asking for one. Its
  window still shows the work, checks the version, and asks for another copy when that one does not work. With the game
  already installed it is not looked at.
- **`RECOMPLAUNCHER=1`**: the launcher installs the new versions, so the game does not look for them (the menu's Acerca
  de page says so).
- **`RECOMPLAUNCHER_DATA=<folder>`** (`recompdata`, in the game's folder): the player's saves go to its `user_data`,
  which the launcher backs up, and the shader cache to its `cache`, which it does not. The first time, the progress so
  far is copied there (from `Documents\mk9`, `~/.local/share/mk9`, or the portable mode's folder). From then on it is
  used however the game is started, so there is one progress and not two. `--user_data_root` still wins.
- **No `mk9.toml` in the packages**: a launcher's update, or a new version unpacked over the old one by hand, used to
  put the template over the player's options. The game writes it at its first start when there is none
  (`DefaultConfigFile`, `src/mk9_app.h`), and `app/mk9_pc_defaults.toml` has the settings it cannot do without.

The settings in the file are the ones of F2 > Gráficos (the same presets as `Presets()` in `src/options_ui.cpp`: change
both together), the window, vertical sync and the button prompts.

Checking it after a change: validate it against `docs/recomplauncher.schema.json` of the launcher's repository (any JSON
schema tool), and start a package with the three variables set, as the launcher does.
