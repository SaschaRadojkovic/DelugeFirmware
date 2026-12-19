# Song Transition Mode (Transition Load) — How it works & Known Issues

This feature repo builds on the Deluge community firmware and adds a
**Song Transition Mode**: while the current song keeps playing, the next song
is loaded and "ingrafted" — you start the next track without the set briefly
stopping (no full song swap with silence).

Technical basis: `DESIGN-song-transition-mode.md` (semantics & invariants).

**Compatibility:** This is the tested `v1.3.0`-based line. It is **not currently compatible
with Nightly or the current `main` branch**; the 1.4 development line is separate.

**Firmware tag:** `transition-mode-1.3.0-b85fac25` (binary version `c1.3.0`, firmware commit
`b85fac25`).

**Device status:** The `b85fac25` build was confirmed working by the user on device; the open
issues below still apply.

## How it works

### The sequence of one transition

1. **Opt-in + running clock:** the mode must be enabled and the song must be
   playing (clock running).
2. **Pick a song & load:** load the next song in the song browser. The
   firmware checks before the load (**preflight**,
   `src/deluge/model/song/crossload_plan.cpp`):
   - current song plays in **session mode** (not arrangement)
   - no arrangement playback/recording, no track recording/overdub
   - **same tick magnitude** (→ the KREIS folders, see below)
   - **same session layout** (rows ↔ rows, grid ↔ grid)
   - enough free section IDs for the new sections
   - the new song's RAM requirement fits into the largest free block
3. **Graft at the bar boundary:** on accept, the new song is "ingrafted" at
   the next bar boundary (quantized) — both songs are loaded and the handover
   happens seamlessly.
4. **OVERLAP:** both songs coexist. Tracks of the new song stay
   **launch-locked and fully silent until you enable them** (design: nothing
   starts on its own). You can, for example, enable the new bass sound while
   the old drums keep running.
5. **Finish:** **long-press SAVE** during OVERLAP arms the finish and triggers
   it at the next bar boundary. **Tempo:** keep the **TEMPO button held** while
   doing so if the previous (legacy) tracks' tempo should be preserved
   (preserve-tempo, same convention as a normal song load). Without TEMPO the
   new song takes its own tempo. At the boundary:
   - legacy tracks are silenced after a **2 second tail** (ring-out) and the
     old song object is cleaned up,
   - global state is transferred (tempo per preserve-tempo, swing, key, name,
     global FX/reverb),
   - normal saving is possible again.

### Abort / rejection

If the preflight rejects the load (e.g. different magnitude, layout mismatch),
the load **silently falls back to the normal hard swap** (upstream behavior):
the old song is fully replaced, the new song is loaded fresh. There is no way
back once the load has started.

## The three circles (KREIS-1 / KREIS-2 / KREIS-3)

Deluge songs store a **tick magnitude** (`inputTickMagnitude` in the song XML,
as an attribute of the `<song>` tag). It defines the time resolution of the
song world. **Transitions only work between songs with the same magnitude** —
hence the three compatibility circles:

| Circle | Magnitude | Meaning |
|--------|-----------|---------|
| `KREIS-1` | 1 | fine tick basis |
| `KREIS-2` | 2 | **firmware default** (songs without the tag load as 2) |
| `KREIS-3` | 3 | coarse tick basis |

Songs with other values ("exotics", e.g. −1 or 5) belong to no circle. Within
one KREIS folder every song pair is transition-capable magnitude-wise;
switching folders means at most one planned hard swap.

**Tool:** `scripts/util/song_sorter.py` scans the `SONGS/` directories of a
Deluge card and sorts/lists the songs into the KREIS folders (dry-run by
default, `--move` to execute; double-click wrappers per OS:
`song-transition-songs.command` / `song-transition-songs.bat` /
`song-transition-songs.sh`). Details: `scripts/util/README.md`.

## Known Issues

(All tracked as issues in this repo; the HW-nn labels below are the issue
numbers on the original test log. Resolved issues - among them the locked-track
display and the instant-start resync, fixes `cabc82e` and `abff397`, both
verified on hardware around 2026-11-16 - stay listed in the closed issues.)

### 1. MIDI-transpose song freezes the load (HW-8, open)

**Symptom:** loading a song whose legacy song contains an **active clip on a
track with MIDI transpose** freezes the Deluge — a **high continuous "beep"**
(single-sample repetition, SSI-underrun symptom class). The freeze happens
**before OVERLAP**, i.e. during the load/preparation phase or at the graft
boundary; in this case the transition never reaches OVERLAP at all. With an
inactive clip (or without a transpose track) the load runs cleanly. Status:
**open, deliberately not yet investigated.** **Workaround:** don't leave
transpose tracks active in legacy songs when a transition is coming (mute or
remove the clip).

### 2. Transition popups sometimes not shown (HW-15, open)

**Symptom:** some of the popups added by this feature ("Transition ready" at
the graft, "Can't save during transition" on a SAVE tap, the low-RAM finish
warning) sometimes do not appear on screen. The underlying function still
works (finish arms, save stays blocked, the warning applies).

**Assessment:** not analyzed. Known from the code: regular popups go through
the upstream popup channel with the default 3 flashes (`display.h`), the
low-RAM message explicitly passes `numFlashes=0` to persist; the SAVE handling
only reacts when no other UI mode or Shift modifier is active (the debug build
has `xla-save-press-ignored` prints exactly for that case). Whether the miss
is the flash/display channel replacing popups or the input being swallowed is
not yet separated — that is the next test.
**Status: open, needs a repro description** (which popup, in which situation).

### 3. Transition never enters OVERLAP with a very long-bar song (HW-16, open)

**Symptom:** very rarely - in a library of about 1600 projects, with roughly
half of them actually played through with the feature so far, there are
probably 2 or 3 where it shows - when the playing song has very long bars,
the transition does not move into OVERLAP after being accepted. Pressing Stop
and then Play on the transport makes it continue with the new song.

**Assessment:** not analyzed. The graft is scheduled at the next bar
boundary, so the bar length of the playing song is the obvious lead - but
nothing is proven; most long-bar songs transition fine, so there is also a
project-specific factor. The single affected project is the fastest repro
lead.
**Status: open.** Workaround: Stop + Play continues with the new song.

### 4. Session → Grid: transition does not work (design limit V1)

Songs with **different session layouts** (rows vs. grid) are rejected by the
preflight with `SESSION_LAYOUT_MISMATCH` — the transition falls back to a
**hard swap**. This is **by design**: V1 only supports session playback, mixed
layouts are an explicit reject. Grid songs can always be loaded (normal swap),
you just cannot transition into them from a rows song. Grid transitions are a
post-V1 candidate.

## References

- `DESIGN-song-transition-mode.md` — full design semantics, invariants, phases
- The issue tracker of this repo holds the full history of reported hardware
  problems (HW-3 … HW-14), open and closed
- `src/deluge/model/song/crossload_*.cpp` — implementation
  (preflight, plan, graft, transfer, finish, lock policy)
