#!/usr/bin/env bash
# mk9-lauta (2026-12-26): a room of a local lobby with a sanitizer build (tools/linux/build_sanitizer.sh) on both sides,
# each with its own hidden display and save folder, and what the sanitizer found on each.
#
#   LOBBY=<lobby_server.py> tools/linux/sanitizer_room.sh address|thread <seconds> <host script> <guest script> [--cvar=value ...]
set -uo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
kind=${1:?address or thread}; seconds=${2:?seconds}; host_script=${3:?}; guest_script=${4:?}; shift 4
run="$root/out/linux_${kind:0:1}san"
. "$root/tools/linux/clang20_env.sh"
ulimit -c 1
reports="$run/reports/room_$(date +%m%d_%H%M%S)"
mkdir -p "$reports" "$run/user_host" "$run/user_guest"
symbolizer="${SYMBOLIZER:-$(dirname "$CXX")/llvm-symbolizer}"
common="halt_on_error=0:handle_segv=0:handle_sigbus=0:handle_abort=0:handle_sigill=0:handle_sigfpe=0:\
external_symbolizer_path=$symbolizer${SANITIZER_EXTRA:+:$SANITIZER_EXTRA}"
asan="detect_leaks=0:detect_stack_use_after_return=0:detect_odr_violation=0:malloc_context_size=16:$common"
tsan="report_thread_leaks=0:report_signal_unsafe=0:history_size=4:exitcode=0:$common"
aslr=(); [ "$kind" = thread ] && aslr=(setarch "$(uname -m)" -R)

(cd "$(dirname "$LOBBY")" && LOBBY_DATA="$reports/lobby.json" exec python3 "$LOBBY" 8791 --host 127.0.0.1) > "$reports/lobby.txt" 2>&1 &
lobby=$!
disp=120
while [ -e "/tmp/.X$disp-lock" ]; do disp=$((disp + 1)); done
Xvfb ":$disp" -screen 0 1280x720x24 -nolisten tcp > "$reports/xvfb.txt" 2>&1 &
xvfb=$!
shm_before="$(ls /dev/shm 2>/dev/null | grep '^xenia_memory_' || true)"
trap 'kill $lobby $xvfb $host $guest 2>/dev/null' EXIT
sleep 1
cd "$run"
one() {  # role, test, name, script, more options
  local role=$1 test=$2 name=$3 script=$4; shift 4
  rm -f "logs/room_$role.log"
  DISPLAY=":$disp" LD_LIBRARY_PATH="$run/sdk" ASAN_OPTIONS="$asan:log_path=$reports/$role" \
    TSAN_OPTIONS="$tsan:log_path=$reports/$role" REX_MK9_DISCORD_PRESENCE=false REX_AUDIO_MUTE=true \
    exec "${aslr[@]}" ./mk9 --audio_mute=true --window_start_minimized=false --log_file="logs/room_$role.log" \
    --user_data_root="$run/user_$role" --mk9_lobby_url="ws://127.0.0.1:8791/lobby?game=mk9pc" --mk9_update_check=false \
    --mk9_online_test="$test" --mk9_online_name="$name" --mk9_online_country=MX --mk9_net_timeout_s=240 \
    --mk9_skip_logos=true --mk9_input_script_frames=true --mk9_input_script_file="$script" "$@" > "$reports/$role.out" 2>&1
}
# a side's processes: the game starts itself again for the room's fight, and after it, with other folders
of() { pgrep -f -- "--log_file=logs/room_$1[.]log"; }
one host host Prueba1 "$host_script" "$@" & host=$!
for _ in $(seq 60); do grep -aq "\[room\] hosting" logs/room_host.log 2>/dev/null && break; sleep 1; done
one guest quick Prueba2 "$guest_script" "$@" & guest=$!
start=$(date +%s); gone=0
while [ $(($(date +%s) - start)) -lt "$seconds" ]; do
  sleep 5
  if of host > /dev/null && of guest > /dev/null; then gone=0; else gone=$((gone + 1)); fi
  [ $gone -ge 3 ] && { echo "== one side closed after $(($(date +%s) - start)) s"; break; }
done
kill $(of host) $(of guest) 2>/dev/null; sleep 3; kill -9 $(of host) $(of guest) 2>/dev/null
for f in $(ls /dev/shm 2>/dev/null | grep '^xenia_memory_' || true); do
  echo "$shm_before" | grep -qx "$f" || rm -f "/dev/shm/$f"
done
for role in host guest; do
  echo "== $role: $(cat "$reports/$role".[0-9]* 2>/dev/null | grep -cE "ERROR: AddressSanitizer|WARNING: ThreadSanitizer") reports ($reports)"
  grep -a "session started\|DESYNC\|sync checked\|session ended\|\[crash\]" "logs/room_$role.log" | tail -4 | cut -c1-260
done
cat "$reports"/*.[0-9]* 2>/dev/null | grep -E "ERROR: |WARNING: |SUMMARY|^    #[0-6] " | cut -c1-200 | head -"${LINES_SHOWN:-120}"
