#!/bin/sh
# song-transition-songs.sh — Linux double-click wrapper around song_sorter.py.
# Linux convenience: opens the tkinter GUI (pick folder, scan, sort).
# CLI fallback (any OS):
#   python3 song_sorter.py <SONGS-dir> [--move]
DIR="$(cd "$(dirname "$0")" && pwd)"
python3 "$DIR/song_sorter.py" --gui
