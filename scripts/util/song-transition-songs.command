#!/bin/bash
# song-transition-songs.command — macOS double-click wrapper around song_sorter.py.
# macOS-only convenience: opens the tkinter GUI (pick folder, scan,
# sort). CLI fallback (any OS):
#   python3 song_sorter.py <SONGS-dir> [--move]
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$DIR/song_sorter.py" --gui
