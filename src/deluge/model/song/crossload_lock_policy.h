#pragma once

#include <cstddef>
#include <vector>

#include "model/song/crossload_state.h"

/// Central lock policy for Song Transition Mode crossload
/// (DESIGN-song-transition-mode.md 3.3, 8/D3).
///
/// DESIGN 3.3 leaves the representation open ("direkt in `Output` oder über
/// eine zentrale Tabelle"): the D2 ownership spike (crossload_transfer.h)
/// established host-testable node seams keyed by opaque pointers, so this
/// policy uses a central table keyed the same way. All lock checks go through
/// the single policy function `evaluateCrossloadTrack`; no call site may
/// re-implement its own bit checks (DESIGN-song-transition-mode.md 3.3: "eine einzige
/// Policy-Funktion statt voneinander abweichender Checks").
///
/// The production `Song`/`Output` types are not built by the host test tree
/// (DESIGN-song-transition-mode.md 9), so the table key is an opaque identity: production
/// wiring (D3b) passes the real `Output*`, host tests pass a mirror pointer.
/// The policy never dereferences the key.
///
/// Activation ("Aktivierung eines neuen Tracks", DESIGN-song-transition-mode.md 3.3) lifts
/// the locks of one track atomically and no-fail (plain bit writes, no
/// allocation); the caller then schedules the clip over the existing session
/// quantization path. Launch scheduling itself is production wiring (D3b).

/// Opaque track identity for the lock table. ALWAYS the `Output*` of the
/// track — never a most-derived pointer: with multiple inheritance (e. g.
/// `SoundInstrument : public Sound, public MelodicInstrument`) the derived
/// address differs from the `Output` subobject address, so a raw `this`
/// would never match the registered key. Never dereferenced; production
/// wiring passes `Output*`, host tests pass `CrossloadOutput*`.
using CrossloadTrackKey = const void*;

/// Per-track runtime lock state over a transferred output
/// (DESIGN-song-transition-mode.md 3.3). Stored bits are state-independent; the
/// per-`CrossloadState` interpretation happens only in
/// `evaluateCrossloadTrack`.
struct CrossloadTrackLocks {
	/// Session launch and tick start are blocked.
	bool launchBlocked = true;
	/// The output is not rendered into the audio mix.
	bool audioMuted = true;
	/// MIDI/Gate note-on and arp/tick output are blocked.
	bool nonAudioMuted = true;
	/// Marks a preserved old (legacy) output; never set for a new track.
	bool isLegacyCrossload = false;

	/// A newly transferred track: fully locked, not legacy (D0 decision 1).
	static CrossloadTrackLocks lockedNewTrack() { return {}; }

	/// A preserved legacy track: runs unchanged, only marked
	/// (DESIGN-song-transition-mode.md 3.3: legacy tracks keep playing during OVERLAP).
	static CrossloadTrackLocks legacyTrack() {
		CrossloadTrackLocks locks;
		locks.launchBlocked = false;
		locks.audioMuted = false;
		locks.nonAudioMuted = false;
		locks.isLegacyCrossload = true;
		return locks;
	}

	bool operator==(const CrossloadTrackLocks& other) const {
		return launchBlocked == other.launchBlocked && audioMuted == other.audioMuted
		    && nonAudioMuted == other.nonAudioMuted && isLegacyCrossload == other.isLegacyCrossload;
	}
};

/// The effective, state-resolved decisions for one track. This is what every
/// call site consumes instead of re-checking bits (DESIGN-song-transition-mode.md 3.3).
struct CrossloadLockDecision {
	/// Session launch / tick start may proceed.
	bool launchAllowed = false;
	/// The output may render into the audio mix.
	bool renderToMix = false;
	/// MIDI/Gate note-on and arp/tick output may proceed.
	bool nonAudioOutAllowed = false;

	bool operator==(const CrossloadLockDecision& other) const {
		return launchAllowed == other.launchAllowed && renderToMix == other.renderToMix
		    && nonAudioOutAllowed == other.nonAudioOutAllowed;
	}
};

/// One lock table entry: identity plus stored lock bits.
struct CrossloadLockTableEntry {
	CrossloadTrackKey key = nullptr;
	CrossloadTrackLocks locks;
};

/// Central lock table for one crossload. Populated by the production wiring
/// when the graft commits: every preserved legacy output is registered
/// unlocked and marked, every transferred new output fully locked. Because
/// the no-fail commit (DESIGN-song-transition-mode.md 4.3 Phase C) must not allocate, the
/// wiring has to fully populate the table BEFORE the commit starts; `reserve`
/// exists for exactly that. The runtime hot path (evaluate/activate) never
/// allocates.
class CrossloadLockTable {
public:
	/// Pre-reserve capacity for `capacity` entries (optional; the table grows
	/// otherwise). Call before the no-fail commit phase.
	void reserve(std::size_t capacity);

	/**
	 * @brief Register one track. Rejects duplicates and invalid entries.
	 *
	 * May allocate (grow); call before the no-fail commit phase
	 * (DESIGN-song-transition-mode.md 4.3 Phase C). Returns false and changes nothing when:
	 *  - the key is nullptr, or
	 *  - the key is already registered, or
	 *  - the entry is invalid: a legacy entry must be unlocked (a legacy
	 *    track runs unchanged; state-dependent blocks for legacy tracks are
	 *    computed in evaluateCrossloadTrack, not stored).
	 */
	bool registerTrack(CrossloadTrackKey key, const CrossloadTrackLocks& locks);

	/// The stored locks for `key`, or nullptr when unregistered. The pointer
	/// is invalidated by any later `registerTrack` that grows the table:
	/// register all tracks first, then look up.
	const CrossloadTrackLocks* lookup(CrossloadTrackKey key) const;

	/// Mutable access for the activation path: a registered track is
	/// activated through the central table, never through a parallel lock
	/// store (DESIGN-song-transition-mode.md 3.3: one policy, no divergent state). Same
	/// invalidation caveat as the const overload.
	CrossloadTrackLocks* lookup(CrossloadTrackKey key);

	/// Drop all entries (the wiring does this when the crossload fully ends).
	/// Must also be called after a PREPARING -> FAILED failure before the hard
	/// swap runs: FAILED is terminal, and stale entries could collide with
	/// recycled allocations in a follow-up crossload.
	void clear();

	std::size_t size() const { return entries.size(); }

private:
	std::vector<CrossloadLockTableEntry> entries;
};

/// The single policy function (DESIGN-song-transition-mode.md 3.3): resolve one track's
/// stored locks into effective decisions for the given crossload phase.
///
/// `locks == nullptr` (unregistered track) is fail-safe: in phases where no
/// transferred tracks exist (NONE, PREPARING, FAILED — no mutation has
/// happened) everything is allowed, matching normal operation; in OVERLAP and
/// COMPLETING an unregistered track is fully blocked, so a wiring gap can
/// never make an unknown track audible (DESIGN-song-transition-mode.md 4.4).
///
/// Phase semantics:
///  - NONE / PREPARING / FAILED: no crossload effects exist; everything is
///    allowed. FAILED had no mutation (the hard swap stays available), so the
///    table is empty in practice.
///  - OVERLAP: legacy tracks run unchanged (all allowed); a new track is
///    blocked until activated, allowed afterwards; unregistered is blocked.
///  - COMPLETING: launches are blocked for every track (the finish sequence
///    runs at a quantization boundary, DESIGN-song-transition-mode.md 3.4); an activated
///    new track keeps playing with its live state (D0 decision 1: activated
///    tracks keep their state, no reset); a legacy track may still ring out
///    (render allowed) but produces no new legacy MIDI/Gate events
///    (DESIGN-song-transition-mode.md 3.4 "keine neuen Legacy-Events"); a still-locked new
///    track stays blocked; unregistered is blocked.
CrossloadLockDecision evaluateCrossloadTrack(CrossloadState state, const CrossloadTrackLocks* locks);

/// Atomically lift the locks of one new track (DESIGN-song-transition-mode.md 3.3):
/// launch, audio and non-audio bits are cleared together or not at all.
/// No-fail (plain bit writes, no allocation). Returns false — leaving the
/// bits unchanged — when:
///  - the phase is not OVERLAP (V1 activates tracks only during OVERLAP;
///    DESIGN-song-transition-mode.md 3.4: "Explizit während OVERLAP aktivierte ..."), or
///  - the entry is a legacy track (already live; there is nothing to
///    activate).
/// Activation is idempotent: activating an already-activated track succeeds
/// without changing anything (DESIGN-song-transition-mode.md 8/D3 exit criterion).
bool activateCrossloadTrack(CrossloadState state, CrossloadTrackLocks& locks);

/// Save is blocked while a crossload holds the song
/// (DESIGN-song-transition-mode.md V1 rules: blocked in PREPARING, OVERLAP and
/// COMPLETING). Allowed in NONE and FAILED: FAILED means no mutation
/// happened, the song (and its on-disk state) is unchanged.
bool crossloadSaveBlocked(CrossloadState state);
