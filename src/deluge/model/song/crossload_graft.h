#pragma once

class Song;

/// The production graft (Transition Load Mode, DESIGN-dj-mode.md 4.3 Phase
/// A-C, 7.5): transfers the preloaded song's owning structures into the
/// current song at a quantization boundary, following the stage order,
/// invariants and no-fail discipline proven by the host-tested seam
/// (`crossload_transfer.{h,cpp}` — the seam stays the reference
/// implementation and regression spec; production drives the real Song
/// structures directly, because the real container types are not host-
/// buildable, DESIGN 9).
///
/// The source song is NOT destroyed here: during OVERLAP its global state
/// (tempo, swing, key, global FX, DESIGN 3.1) still governs. It stays alive
/// via `crossloadRuntime.sourceSong` until the finish step (D4) adopts the
/// global state and destroys it.
///
/// V1 graft coverage: session clips (with section remap from the plan),
/// arrangement-only clips, outputs (adopted into the defined inactive
/// state), the hibernation list and the hibernating MIDI instrument slot.
/// Backed-up param managers are a follow-up step (iii-b-2): during OVERLAP
/// the transferred tracks are inactive, so their backed-up params are not
/// needed until activation; the entries stay valid in the source song until
/// D4.

/// Attempt the full graft at a quantization boundary (Phases A-C).
///
/// Returns false — having mutated nothing — when the feature is off, the
/// preflight rejects (caller shows its own reason handling then), the
/// machine is not in NONE (a crossload is already running or was abandoned:
/// hard swap is the fallback, DESIGN 4.4), or Phase A could not reserve
/// everything. On success the machine sits in OVERLAP, the lock table
/// covers every output of the merged song, and `preLoadedSong`'s owning
/// lists are empty; the caller clears the `preLoadedSong` global and keeps
/// the source alive.
bool attemptCrossloadGraft(Song* currentSong, Song* preLoadedSong);
