#!/bin/bash
# Non-privileged ALSA test: silent unless analog loopback is requested.
set -eu
cd -- "$(dirname -- "$0")/.."
card=${1:-eX}
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/probe" "$tmp/note" "$tmp/module"; rmdir -- "$tmp"' EXIT
if ! pkg-config --exists alsa; then
  echo "Install libasound2-dev, pkg-config and a C compiler first." >&2
  exit 1
fi
cc -std=gnu11 -Wall -Wextra -Werror tests/sync-probe.c -o "$tmp/probe" $(pkg-config --cflags --libs alsa) -lm
printf 'kernel=%s card=%s\n' "$(uname -r)" "$card"
note=/sys/module/snd_maya44ex/notes/.note.gnu.build-id
if [[ -r $note && -f snd-maya44ex.ko ]]; then
  # Specify an output file so objcopy never rewrites the module.
  objcopy --dump-section .note.gnu.build-id="$tmp/note" snd-maya44ex.ko "$tmp/module"
  if ! cmp -s "$note" "$tmp/note"; then
    echo "Loaded driver differs from the local build; reload it before testing." >&2
    exit 1
  fi
fi
irq_counts() {
  awk '/snd_maya44ex|snd-maya44ex/ {
    n=0; for (i=2; i<=NF && $i ~ /^[0-9]+$/; i++) n+=$i
    printf "shared IRQ %s total %.0f\n", $1, n
  }' /proc/interrupts
}
failed=0
run() {
  printf 'rate=%s mask=%s: ' "$1" "$2"
  if timeout -k 2 8 "$tmp/probe" "$card" "$1" "$2"; then
    echo PASS
  else
    echo "FAIL (exit $?)"
    failed=1
  fi
  irq_counts
}
irq_counts
for mask in 1 2 4 8; do run 48000 "$mask"; done
for rate in 32000 44100 48000 44100; do run "$rate" 15; done
exit "$failed"
