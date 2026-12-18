# Song Transition Mode (Transition Load) — How it works & Known Issues

This feature repo builds on the Deluge community firmware and adds a
**Song Transition Mode**: while the current song keeps playing, the next song
is loaded and "ingrafted" — you start the next track without the set briefly
stopping (no full song swap with silence).

Technical basis: `DESIGN-song-transition-mode.md` (semantics & invariants).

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
numbers on the original test log.)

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

### 2. Session → Grid: transition does not work (design limit V1)

Songs with **different session layouts** (rows vs. grid) are rejected by the
preflight with `SESSION_LAYOUT_MISMATCH` — the transition falls back to a
**hard swap**. This is **by design**: V1 only supports session playback, mixed
layouts are an explicit reject. Grid songs can always be loaded (normal swap),
you just cannot transition into them from a rows song. Grid transitions are a
post-V1 candidate.

### 3. Loaded (locked) tracks light up green — activation only on second press (HW-9, open)

**Symptom:** after the graft into OVERLAP, tracks of the new song are indeed
silent and launch-locked, but a track that was **not saved as muted** lights up
**green**. The display shows the saved state instead of the actual lock state —
correct would be all new tracks red (or dimmed). To start the track you have to
press **twice**: the first press switches to red (toggle to inactive), only the
second press actually activates and plays the track.

**Assessment:** display/toggle-sequence problem, not an audio problem (the lock
policy itself works correctly — the track really is silent). Related to HW-3
(locked tracks not dimmed) and the known `activeIfNoSolo` behavior. **Status:
fix on this branch (`cabc82e`), hardware re-test pending.** Originally found on
an earlier test build of this branch (2026-11-17).

### 4. Clip cursors run per-track inconsistently during OVERLAP (HW-10, open)

**Symptom:** after loading in transition mode (OVERLAP, before the finish), the
running-light cursors of the tracks run **inconsistently** — some tracks count
backwards, some forwards.

**Assessment:** originally found on an earlier test build of this branch
(2026-11-17), initially without analysis. Notable is that the graft takes
clips over unchanged (only the section is re-routed) and the new clips are
never started during OVERLAP — their position may therefore be undefined.
Whether the cursor direction is also **audibly** wrong (actual playback
position) or **only the display** was the decisive next test: activate a track
and watch whether the cursor then runs correctly.
**Status: fix on this branch (`cabc82e`), hardware re-test pending — root cause
found.**

### 5. SHIFT + Mute during OVERLAP: new track starts off-phase (HW-11, fixed & verified)

**Symptom:** pressing the new track's Mute/track button **normally** starts it
quantized in the bar — everything stays in sync. With **SHIFT + Mute**
(instant start) it starts **off-phase**; only stop and a fresh play on the
transport bring clean synchronization again.

**Assessment:** originally found on an earlier test build of this branch
(2026-11-17), initially without analysis. The SHIFT path uses the upstream
"late start", i.e. start at the current tick instead of on the grid. For clips
that were only just taken over (grafted) into the running song, the anchor to
the current session bar apparently is missing. **Status: fixed on this branch
(`abff397`, re-sync on instant activation) and verified on hardware
(2026-12-18): SHIFT + Mute now starts the grafted track in phase.**

## References

- `DESIGN-song-transition-mode.md` — full design semantics, invariants, phases
- Known-issue history (HW-3, HW-6, HW-8, HW-9, HW-10, HW-11, HW-12, HW-14) is
  tracked as issues in this repo
- `src/deluge/model/song/crossload_*.cpp` — implementation
  (preflight, plan, graft, transfer, finish, lock policy)
