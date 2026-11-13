#include "model/song/crossload_lock_policy.h"

void CrossloadLockTable::reserve(std::size_t capacity) {
	entries.reserve(capacity);
}

bool CrossloadLockTable::registerTrack(CrossloadTrackKey key, const CrossloadTrackLocks& locks) {
	if (key == nullptr) {
		return false;
	}
	if (locks.isLegacyCrossload
	    && (locks.launchBlocked || locks.audioMuted || locks.nonAudioMuted)) {
		// A legacy track runs unchanged; the state-dependent COMPLETING blocks
		// for legacy tracks are computed in evaluateCrossloadTrack, never
		// stored (DESIGN-song-transition-mode.md 3.3, 3.4).
		return false;
	}
	for (const CrossloadLockTableEntry& entry : entries) {
		if (entry.key == key) {
			return false;
		}
	}
	entries.push_back({key, locks});
	return true;
}

const CrossloadTrackLocks* CrossloadLockTable::lookup(CrossloadTrackKey key) const {
	for (const CrossloadLockTableEntry& entry : entries) {
		if (entry.key == key) {
			return &entry.locks;
		}
	}
	return nullptr;
}

CrossloadTrackLocks* CrossloadLockTable::lookup(CrossloadTrackKey key) {
	return const_cast<CrossloadTrackLocks*>(
	    static_cast<const CrossloadLockTable*>(this)->lookup(key));
}

void CrossloadLockTable::clear() {
	entries.clear();
}

CrossloadLockDecision evaluateCrossloadTrack(CrossloadState state, const CrossloadTrackLocks* locks) {
	// Phases without crossload effects (DESIGN-song-transition-mode.md 3.3, 4.3): NONE is
	// normal operation; PREPARING has not mutated anything yet; FAILED had no
	// mutation at all (hard swap stays available). A missing entry cannot be
	// a wiring gap here, so unregistered tracks behave normally.
	if (state == CrossloadState::NONE || state == CrossloadState::PREPARING
	    || state == CrossloadState::FAILED) {
		return {/*launchAllowed*/ true, /*renderToMix*/ true, /*nonAudioOutAllowed*/ true};
	}

	// Unregistered track inside an active crossload: fail-safe, fully blocked
	// (DESIGN-song-transition-mode.md 4.4) — a wiring gap must never make an unknown track
	// audible.
	if (locks == nullptr) {
		return {/*launchAllowed*/ false, /*renderToMix*/ false, /*nonAudioOutAllowed*/ false};
	}

	if (state == CrossloadState::OVERLAP) {
		// Legacy tracks keep playing unchanged; new tracks stay blocked until
		// activated (D0 decision 1).
		if (locks->isLegacyCrossload) {
			return {/*launchAllowed*/ true, /*renderToMix*/ true, /*nonAudioOutAllowed*/ true};
		}
		return {/*launchAllowed*/ !locks->launchBlocked && !locks->audioMuted
		            && !locks->nonAudioMuted,
		        /*renderToMix*/ !locks->audioMuted,
		        /*nonAudioOutAllowed*/ !locks->nonAudioMuted};
	}

	// COMPLETING: the finish sequence runs at a quantization boundary
	// (DESIGN-song-transition-mode.md 3.4). No launches for any track.
	//
	// Activated new tracks keep playing with their live state (D0 decision 1:
	// activated tracks keep their state, no reset). Legacy tracks may ring
	// out but produce no new legacy MIDI/Gate events ("keine neuen
	// Legacy-Events"). A still-locked new track stays blocked. Unlike the
	// per-bit OVERLAP evaluation, partial lifts are blocked wholesale here:
	// before the finish, the pre-activation invariant is that a
	// non-activated new track is fully locked, so anything else is a wiring
	// bug and must fail closed.
	if (locks->isLegacyCrossload) {
		return {/*launchAllowed*/ false, /*renderToMix*/ true, /*nonAudioOutAllowed*/ false};
	}
	if (locks->launchBlocked || locks->audioMuted || locks->nonAudioMuted) {
		return {/*launchAllowed*/ false, /*renderToMix*/ false, /*nonAudioOutAllowed*/ false};
	}
	return {/*launchAllowed*/ false, /*renderToMix*/ true, /*nonAudioOutAllowed*/ true};
}

bool activateCrossloadTrack(CrossloadState state, CrossloadTrackLocks& locks) {
	if (state != CrossloadState::OVERLAP) {
		// V1 activates tracks only during OVERLAP (DESIGN-song-transition-mode.md 3.4).
		return false;
	}
	if (locks.isLegacyCrossload) {
		// A legacy track is already live; there is nothing to activate.
		return false;
	}
	// Atomic no-fail lift: plain bit writes (DESIGN-song-transition-mode.md 3.3).
	locks.launchBlocked = false;
	locks.audioMuted = false;
	locks.nonAudioMuted = false;
	return true;
}

bool crossloadSaveBlocked(CrossloadState state) {
	return state == CrossloadState::PREPARING || state == CrossloadState::OVERLAP
	    || state == CrossloadState::COMPLETING;
}
