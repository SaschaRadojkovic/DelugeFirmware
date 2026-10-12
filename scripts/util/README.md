# scripts/util

This path is for standalone scripts that run without DBT or that DBT needs to invoke a new python subprocess for.

## song_sorter.py

Sorts Deluge songs into DJ-mode compatibility circles (`KREIS-1/2/3`) based on
the `inputTickMagnitude` tag in each song XML. Real firmware files write it
as an attribute on the `<song>` opening tag — `inputTickMagnitude="N"`
(`song.cpp` `writeAttribute`, one attribute per line); the standalone forms
`<inputTickMagnitude value="N"/>` and `<inputTickMagnitude>N</inputTickMagnitude>`
are also accepted. Crossload
(DJ mode) only works between songs that share the same tick magnitude; a
missing tag means the firmware default magnitude 2. Other magnitudes
("exotics") and `__`-prefixed system files are listed but never moved.
Genre subfolders are kept under `KREIS-x/`, so a move looks like
`TECHNO-120/Gorg 2.XML -> KREIS-2/TECHNO-120/Gorg 2.XML`.

The default mode is a dry-run that prints the report (per-circle counts,
exotics, system skips, planned moves, mismatches, conflicts). `--move`
actually moves the files; existing target files are never overwritten
(reported as CONFLICT).

### GUI (no terminal needed)

`python3 song_sorter.py --gui` opens a small tkinter window (tkinter is
part of standard Python 3; on some Linux distros install `python3-tk`):
pick the SONGS folder, click **Analyse (Dry-run)** to see the report in
the window, then **Sortieren (Move)** to apply (with confirmation). The
wrappers below launch the GUI directly.

```bash
python3 song_sorter.py                      # dry-run, default SONGS dir
python3 song_sorter.py /Volumes/DELUGE/SONGS   # dry-run, explicit path
python3 song_sorter.py /Volumes/DELUGE/SONGS --move   # apply the moves
```

Double-click wrappers (launch the GUI, no terminal needed):

| OS      | File              |
|---------|-------------------|
| macOS   | `dj-songs.command` |
| Windows | `dj-songs.bat`     |
| Linux   | `dj-songs.sh`      |

CLI on any OS (Python script itself is cross-platform):

```bash
python3 song_sorter.py <SONGS-dir> [--move]
```

Tests: `python3 test_song_sorter.py` (plain stdlib + pytest, temp-dir based).
