# scripts/util

This path is for standalone scripts that run without DBT or that DBT needs to invoke a new python subprocess for.

## song_sorter.py

Sorts Deluge songs into Song Transition Mode compatibility circles (`KREIS-1/2/3`) based on
the `inputTickMagnitude` tag in each song XML. Real firmware files write it
as an attribute on the `<song>` opening tag — `inputTickMagnitude="N"`
(`song.cpp` `writeAttribute`, one attribute per line); the standalone forms
`<inputTickMagnitude value="N"/>` and `<inputTickMagnitude>N</inputTickMagnitude>`
are also accepted. Crossload
(Song Transition Mode) only works between songs that share the same tick magnitude; a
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
| macOS   | `song-transition-songs.command` |
| Windows | `song-transition-songs.bat`     |
| Linux   | `song-transition-songs.sh`      |

CLI on any OS (Python script itself is cross-platform):

```bash
python3 song_sorter.py <SONGS-dir> [--move]
```

Tests: `python3 test_song_sorter.py` (plain stdlib + pytest, temp-dir based).

## song_magnitude_convert.py — tick magnitude converter

Rewrites every song XML from its `inputTickMagnitude` to a target magnitude
(default 3) so the whole library is in one Song Transition Mode circle. Files are treated as
text (no XML parser: 284 of 1540 library files are not well formed), only the
tick-carrying attributes/hex blobs change, everything else stays byte-exact.

**STATUS (2026-10-17): not the product path.** Both converted libraries — the
first one (SyncLevel `+delta`) and the corrected one (commit `04f4c3b4`) —
failed the on-device hearing test; `Firewall 4.XML` played a completely
irregular rhythm. The card was restored from the untouched backup
(`~/DelugeBackup-2026-10-17/SONGS`, `diff -rq` = 0 differences). Passing all of
this tool's own invariants only proves self-consistency, not that the format
model is complete. Keep the tool and its documented format facts; do not
convert the production library again until the tick/sync semantics are proven on
a single song on the device. Song Transition Mode V1 stays with same-magnitude folders
(KREIS circles, `song_sorter.py`).

```bash
# dry-run, writes nothing, prints the per-file report + summary
python3 song_magnitude_convert.py SRC_DIR DST_DIR

# write the converted copy (never touches SRC_DIR, never overwrites a
# destination file); also writes DST_DIR/conversion-report.txt
python3 song_magnitude_convert.py SRC_DIR DST_DIR --move --jobs 8

# like --move, but rejected files are additionally copied byte-identical so no
# song disappears from the tree (they keep the source magnitude)
python3 song_magnitude_convert.py SRC_DIR DST_DIR --move --keep-rejected

# check the copy against the invariants (exit code != 0 on a violation;
# repeat --keep-rejected if the copy was made with it)
python3 song_magnitude_convert.py --verify SRC_DIR DST_DIR
```

Scaled: note blobs (`noteData`/`noteDataWithLift`/`noteDataWithSplitProb`/
`noteDataWithIteranceAndFill`), `clipInstances` and its alias `trackInstances`
(pos+length, not the clip code), automation node positions (bit 31 =
"interpolated" is kept), decimal `length`/`trackLength`/
`currentTrackInstanceArrangementPos`/`tripletsLevel`, the
`xZoom*`/`xScroll*` display fields, and the 64.32 tempo pair so BPM stays
identical. Not scaled: sample positions, `preview`, `notePattern`, row-based
`yScroll*`/`drums*`.

SyncLevel has two encodings in one file, and they move in opposite directions:
the internal SyncLevel is magnitude-relative (`sync.cpp:56-78` turns it into
`3 << (9 - level)` ticks and names that against the song magnitude), so

* every `syncLevel`/`swingInterval` the firmware reads through
  `convertSyncLevelFromFileValueToInternalValue` — the output-level arpeggiator,
  the LFOs, delay, sidechain, `swingInterval`, and the reverb `<compressor>`
  syncLevel — **keeps its file value** (`synclevel_kept`): the file value is the
  magnitude-independent note value, and the new `inputTickMagnitude` re-derives
  the internal value. Writing `+delta` here (the first version of this tool)
  made synced delays/LFOs/swing play `2^delta` too fast — heard as "the rhythm
  is wrong" in `Firewall 4.XML`.
* the **raw** values — `syncLevel` inside an `<arpeggiator>` directly under
  `instrumentClip`/`audioClip` (clip override) or inside a non-audio drum block
  (`midiOutput`/`gateOutput`) — hold the internal value of the old magnitude and
  are shifted by `-delta` (`synclevel_raw_shifted`, clamped to 1..9 like the
  firmware -> `synclevel_clamped`).

`0` means "off" and stays `0`. If a kept file value would make the firmware
clamp the internal value outside 1..9 at the target magnitude, the value cannot
be carried exactly and is reported as `synclevel_out_of_range`.

Rejects (file untouched unless `--keep-rejected`): `lossy_downscale`,
`tick_overflow`, `unknown_note_format`, `ambiguous_note_stride` (a note blob
that is plausible at two strides), `legacy_note_xml` (pre-V1.4
`<notes><note pos= length= /></notes>`), `tempo_missing`, `tempo_precision`.

KREIS paths are resolved back to the original layout through a map file given
with `--moves-map` (one `ORIGINALPATH<TAB>KREISPATH` pair per line); without it
the leading `KREIS-<n>/` prefix is stripped. The report shows
`map_duplicate_keys=N` for KREIS keys that appear more than once
(last entry wins). A file is never written when its target path already exists
or when two sources map to the same target (`conflict`).

Tests: `python3 -m pytest test_song_magnitude_convert.py` (stdlib only,
synthetic mini songs in temp dirs).
