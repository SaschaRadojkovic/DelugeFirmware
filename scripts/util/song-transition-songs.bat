@echo off
rem song-transition-songs.bat — Windows double-click wrapper around song_sorter.py.
rem Windows convenience: opens the tkinter GUI (pick folder, scan,
rem sort). CLI fallback (any OS):
rem   python3 song_sorter.py <SONGS-dir> [--move]
python "%~dp0song_sorter.py" --gui
