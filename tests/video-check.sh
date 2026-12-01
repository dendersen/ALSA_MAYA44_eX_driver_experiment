#!/bin/bash
# Record both stereo line returns while the user's video player owns playback.
set -eu
if (( $# < 2 || $# > 4 )); then
  echo "Usage: bash tests/video-check.sh INPUT12_SOURCE INPUT34_SOURCE [seconds] [OUTPUT_MONITOR]" >&2
  echo "Available Pulse/PipeWire sources:" >&2
  pactl list short sources >&2
  exit 2
fi
seconds=${3:-30}
if [[ ! $seconds =~ ^[1-9][0-9]{0,3}$ || $1 == "$2" ]]; then
  echo "Use two different stereo input source names and a duration of 1-9999 seconds." >&2
  exit 2
fi
sources=$(pactl list short sources)
for source in "$1" "$2"; do
  if [[ $source == *.monitor ]] || ! awk -v name="$source" \
      '$2 == name && $5 == "2ch" {found=1} END {exit !found}' <<< "$sources"; then
    echo "Not a listed stereo input: $source (use source names, not IDs or output monitors)." >&2
    exit 2
  fi
done
monitor=${4:-}
if [[ -n $monitor ]]; then
  if [[ $monitor != *.monitor ]] || ! awk -v name="$monitor" \
      '$2 == name && $5 == "2ch" {found=1} END {exit !found}' <<< "$sources"; then
    echo "Not a listed stereo output monitor: $monitor" >&2
    exit 2
  fi
fi
mkdir -p -- "$(dirname -- "$0")/logs"
dir=$(mktemp -d "$(dirname -- "$0")/logs/video-check-XXXXXXXX")
printf 'In 1/2: %s\nIn 3/4: %s\nDuration: %s seconds\n' "$1" "$2" "$seconds" > "$dir/setup.txt"
printf 'Output monitor: %s\n' "${monitor:-not recorded}" >> "$dir/setup.txt"
stdbuf -oL pw-top -b > "$dir/pw-top.log" &
top_pid=$!
stop_top() {
  if kill -0 "$top_pid" 2>/dev/null; then
    kill "$top_pid"
  fi
}
trap stop_top EXIT
echo "Recording to $dir; play the video through ONE output pair now."
extra_input=()
extra_output=()
if [[ -n $monitor ]]; then
  extra_input=(-thread_queue_size 256 -f pulse -channels 2 -i "$monitor")
  extra_output=(-map 2:a -c:a pcm_s16le -t "$seconds" "$dir/monitor.wav")
fi
timeout -k 3 "$((seconds + 15))" ffmpeg -nostdin -hide_banner -loglevel warning \
  -thread_queue_size 256 -f pulse -channels 2 -i "$1" \
  -thread_queue_size 256 -f pulse -channels 2 -i "$2" \
  "${extra_input[@]}" \
  -map 0:a -c:a pcm_s16le -t "$seconds" "$dir/in12.wav" \
  -map 1:a -c:a pcm_s16le -t "$seconds" "$dir/in34.wav" \
  "${extra_output[@]}"
if ! kill -0 "$top_pid" 2>/dev/null; then
  echo "pw-top stopped before capture finished; check the PipeWire session." >&2
  exit 1
fi
echo "Saved recordings and the PipeWire counters in $dir."
