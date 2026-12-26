#!/usr/bin/env bash
# mk9-lauta (2026-12-26): one run of a sanitizer build (tools/linux/build_sanitizer.sh) through boot_test.sh, and what it
# found: the game goes on after an error, and each place is said once.
#
#   tools/linux/sanitizer_run.sh address|thread [-t SECONDS] [-s "S1 S2 ..."] [-- --cvar=value ...]
#
# The reports stay in out/linux_?san/reports/<time>/. SANITIZER_EXTRA: more options for it (symbolize=0: addresses only,
# faster to start). For threads, tools/linux/sanitizer_report.py groups them.
set -uo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
kind=${1:?address or thread}; shift
export RUN="$root/out/linux_${kind:0:1}san" SDK_LIBS="$root/out/linux_${kind:0:1}san/sdk"
. "$root/tools/linux/clang20_env.sh"
reports="$RUN/reports/$(date +%m%d_%H%M%S)"
mkdir -p "$reports"
symbolizer="${SYMBOLIZER:-$(dirname "$CXX")/llvm-symbolizer}"
# the game handles its own memory faults (the guest's watched pages), and its crash log the rest
common="halt_on_error=0:handle_segv=0:handle_sigbus=0:handle_abort=0:handle_sigill=0:handle_sigfpe=0:\
log_path=$reports/e:external_symbolizer_path=$symbolizer${SANITIZER_EXTRA:+:$SANITIZER_EXTRA}"
if [ "$kind" = address ]; then
  export ASAN_OPTIONS="detect_leaks=0:detect_stack_use_after_return=0:detect_odr_violation=0:malloc_context_size=16:\
quarantine_size_mb=256:$common"
  "$root/tools/linux/boot_test.sh" "$@"
else
  export TSAN_OPTIONS="report_thread_leaks=0:report_signal_unsafe=0:history_size=4:exitcode=0:$common"
  # setarch -R: ThreadSanitizer does not start with this kernel's address randomization
  setarch "$(uname -m)" -R "$root/tools/linux/boot_test.sh" "$@"
fi
echo "== $kind: $(cat "$reports"/e* 2>/dev/null | grep -cE "ERROR: AddressSanitizer|WARNING: ThreadSanitizer") reports ($reports)"
cat "$reports"/e* 2>/dev/null | grep -E "ERROR: |WARNING: |SUMMARY|^    #[0-6] " | cut -c1-200 | head -"${LINES_SHOWN:-120}"
