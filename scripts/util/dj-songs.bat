@echo off
rem dj-songs.bat — Windows double-click wrapper around song_sorter.py.
rem Windows convenience: opens a console, runs the sorter with any
rem passed arguments, and keeps the window open for the report.
rem Cross-platform fallback (macOS/Linux):
rem   python3 song_sorter.py <SONGS-dir> [--move]
python "%~dp0song_sorter.py" %*
echo.
pause
