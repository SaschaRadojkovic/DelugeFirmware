#!/bin/sh
# dj-songs.sh — Linux double-click wrapper around song_sorter.py.
# Linux convenience: opens a terminal, runs the sorter with any
# passed arguments, and keeps the window open for the report.
# Cross-platform fallback (macOS/Windows):
#   python3 song_sorter.py <SONGS-dir> [--move]
DIR="$(cd "$(dirname "$0")" && pwd)"
python3 "$DIR/song_sorter.py" "$@"
echo
read -r -p "Press return to exit"
