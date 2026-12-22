#!/usr/bin/env bash
# macOS version of tools/online/pair_test.ps1 (2026-12-21): two copies of out/mac/mk9 joined by the online session over local UDP
# (no lobby at all: --mk9_lobby_url=off), host = player 1, guest = player 2, each with its own save folder
# (out/online/<PROFILES>_host / _guest) and log (out/mac/logs/pair_<role>.log), driven by fight_script.py scripts.
#
#   tools/online/pair_test_mac.sh NAME [SECONDS] [-- extra flags for both]
#   env: HOST_EXTRA, GUEST_EXTRA, PROFILES (default inst), SNAPSHOTS ("60,90"), HASH=1, SEED_HOST/SEED_GUEST
set -uo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
name=$1; shift
# the boot and its logo movies take ~66 s before the session starts
seconds=${1:-240}; [ $# -gt 0 ] && shift
[ "${1:-}" = "--" ] && shift
dir="$root/out/mac"
runs="$root/out/online/runs/$name"
profiles=${PROFILES:-inst}
mkdir -p "$runs" "$dir/logs" "$root/out/online/${profiles}_host" "$root/out/online/${profiles}_guest"
py="$root/out/pyenv/bin/python"; [ -x "$py" ] || py=python3
"$py" "$root/tools/online/fight_script.py" host "$runs/host_fight.txt" --seed "${SEED_HOST:-1}" >/dev/null
"$py" "$root/tools/online/fight_script.py" guest "$runs/guest_fight.txt" --seed "${SEED_GUEST:-2}" >/dev/null
rm -f "$dir/logs/pair_host.log" "$dir/logs/pair_guest.log"

args_for() {
  local role=$1
  local a=(--audio_mute=true --window_start_minimized=true --mnk_mouse=false
           "--log_file=$dir/logs/pair_$role.log" "--user_data_root=$root/out/online/${profiles}_$role"
           --mk9_net_delay=2 --mk9_net_skip_logos=false --mk9_discord_presence=false --mk9_lobby_url=off
           "--mk9_input_script_file=$runs/${role}_fight.txt")
  if [ "$role" = host ]; then a+=(--mk9_net_host=7777); else a+=(--mk9_net_join=127.0.0.1:7777); fi
  if [ -n "${SNAPSHOTS:-}" ]; then
    if [ "$role" = host ]; then a+=("--mk9_snapshot_s=$SNAPSHOTS")
    else a+=("--mk9_snapshot_s=$(echo "$SNAPSHOTS" | tr ',' '\n' | awk '{printf "%s%d", (NR>1?",":""), $1+1}')"); fi
  fi
  if [ -n "${HASH:-}" ]; then a+=("--mk9_state_hash=$runs/${role}_hash.txt" --mk9_state_hash_from=1); fi
  local own; if [ "$role" = host ]; then own=${HOST_EXTRA:-}; else own=${GUEST_EXTRA:-}; fi
  printf '%s\n' "${a[@]}" "$@" $own
}

cd "$dir"
mapfile_host=(); while IFS= read -r l; do mapfile_host+=("$l"); done < <(args_for host "$@")
mapfile_guest=(); while IFS= read -r l; do mapfile_guest+=("$l"); done < <(args_for guest "$@")
DYLD_LIBRARY_PATH="$dir/vulkan/lib" ./mk9 "${mapfile_host[@]}" > "$runs/host.stdout.log" 2>&1 &
hp=$!
sleep 0.3
DYLD_LIBRARY_PATH="$dir/vulkan/lib" ./mk9 "${mapfile_guest[@]}" > "$runs/guest.stdout.log" 2>&1 &
gp=$!
echo "host $hp, guest $gp; $seconds s"
for ((i = 0; i < seconds; i++)); do
  kill -0 $hp 2>/dev/null || kill -0 $gp 2>/dev/null || break
  sleep 1
done
kill $hp $gp 2>/dev/null; sleep 3; kill -9 $hp $gp 2>/dev/null
wait 2>/dev/null
for role in host guest; do
  cp "$dir/logs/pair_$role.log" "$runs/$role.log" 2>/dev/null
  echo "== $role"
  if [ -f "$runs/$role.log" ]; then
    grep -E '\[net\]|DESYNC|\[error\]|differs' "$runs/$role.log" | tail -14 | cut -c1-260
    grep -E '\[fps\]' "$runs/$role.log" | tail -2 | cut -c1-200
  else echo "no log"; fi
done
