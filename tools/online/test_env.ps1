# mk9-lauta (2026-12-23): what every script that starts the game for a test sets first (". tools\online\test_env.ps1"):
# no lobby, no Discord status, no sound, no window in the way. A test's own command line says so too and wins over
# this; but one the game cannot read leaves it with the player's settings, and with them it once joined the real lobby.
$env:REX_MK9_LOBBY_URL = 'off'
$env:REX_MK9_DISCORD_PRESENCE = 'false'
$env:REX_AUDIO_MUTE = 'true'
$env:REX_WINDOW_START_MINIMIZED = 'true'
