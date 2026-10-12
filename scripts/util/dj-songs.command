#!/bin/bash
# dj-songs.command — macOS double-click wrapper around song_sorter.py.
# macOS-only convenience: opens a terminal, runs the sorter with any
# passed arguments, and keeps the window open for the report.
# The Python script itself is cross-platform; on Windows/Linux use:
#   python3 song_sorter.py <SONGS-dir> [--move]
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$DIR/song_sorter.py" "$@"
echo
read -r -p "Press return to exit"
