#pragma once

#include <ostream>
#include <vector>

/// Read-only snapshot of the facts the Song Transition Mode preflight
/// (DESIGN-song-transition-mode.md 4.3 Phase A) needs from one song.
/// It deliberately contains no production Song types so the plan stays
/// host-testable (DESIGN-song-transition-mode.md 8/D1); the production wiring that fills
/// these descriptors from a real Song is a later milestone.

/// UI- and Song-independent session layout kind, mirroring the production
/// `SessionLayoutType` (Rows vs Grid, src/definitions_cxx.hpp:1074-1077).
enum class CrossloadSessionLayout {
	ROWS,
	GRID,
};

struct CrossloadSongDescriptor {
	/// true if the song plays in session mode, false if in arrangement mode.
	bool sessionMode = false;
	/// Arrangement playback is currently running in this song.
	bool arrangementPlaybackActive = false;
	/// Arrangement recording is currently running in this song.
	bool arrangementRecordingActive = false;
	/// A track recording is currently running in this song.
	bool recordingActive = false;
	/// An overdub is currently running in this song.
	bool overdubActive = false;
	/// The song's insideWorldTickMagnitude (DESIGN-song-transition-mode.md 3.2).
	int insideWorldTickMagnitude = 0;
	/// The song's session layout kind (Rows vs Grid).
	CrossloadSessionLayout sessionLayout = CrossloadSessionLayout::GRID;
	/// Section IDs currently occupied by this song's tracks.
	/// Input order and duplicates are irrelevant; the plan normalizes them
	/// to the set of unique IDs.
	std::vector<int> occupiedSectionIds;
	/// Section IDs free in this song's session layout.
	/// Input order and duplicates are irrelevant; the plan normalizes them
	/// to the set of unique IDs.
	std::vector<int> freeSectionIds;
	/// Largest contiguous free RAM block in bytes.
	/// Only read from the current (old) song's descriptor.
	int freeLargestBlockBytes = 0;
	/// RAM reserve the graft requires in bytes (DESIGN-song-transition-mode.md 5).
	/// Only read from the preloaded (new) song's descriptor.
	int requiredReserveBytes = 0;
};

/// One deterministic preflight rejection reason.
/// Every reason is individually named and host-testable
/// (DESIGN-song-transition-mode.md 8/D1 exit criterion).
enum class CrossloadRejectReason {
	/// The current song is not in session mode; V1 supports session playback only.
	NOT_SESSION_MODE,
	/// Arrangement playback or arrangement recording is running in the current song.
	ARRANGEMENT_PLAYBACK_ACTIVE,
	/// A track recording or overdub is running in either song.
	RECORDING_OR_OVERDUB_ACTIVE,
	/// The songs use different insideWorldTickMagnitude; V1 rejects instead of converting silently.
	TICK_MAGNITUDE_MISMATCH,
	/// The songs use different session layout kinds (Rows vs Grid).
	SESSION_LAYOUT_MISMATCH,
	/// The current song has fewer free section IDs than the preloaded song has occupied sections.
	SECTION_SPACE_EXHAUSTED,
	/// The current song's largest free RAM block is smaller than the required reserve.
	INSUFFICIENT_RAM,
};

/// One entry of the deterministic section mapping table.
struct CrossloadSectionMapping {
	/// Section ID in the preloaded (new) song.
	int sourceId;
	/// Section ID in the current (old) song the new section is mapped onto.
	int targetId;

	bool operator==(const CrossloadSectionMapping& other) const {
		return sourceId == other.sourceId && targetId == other.targetId;
	}

	friend std::ostream& operator<<(std::ostream& os, const CrossloadSectionMapping& mapping) {
		return os << mapping.sourceId << " -> " << mapping.targetId;
	}
};

/// Result of the read-only crossload preflight (DESIGN-song-transition-mode.md 4.3 Phase A).
/// Building a plan never mutates its inputs. No allocation happens while any
/// check can still reject; only after every check passed does the plan
/// allocate its temporary sorted working copies and the section mapping
/// table, all inside the preflight (DESIGN-song-transition-mode.md 4.3 Phase A).
struct CrossloadPlan {
	/// true if the graft may proceed; false if rejected with exactly one reason.
	bool accepted = false;
	/// The single deterministic rejection reason; meaningful only when !accepted.
	CrossloadRejectReason rejectReason = CrossloadRejectReason::NOT_SESSION_MODE;
	/// The deterministic section mapping (source -> target); meaningful only when accepted.
	std::vector<CrossloadSectionMapping> sectionMapping;
};

/**
 * @brief Build the read-only crossload plan for grafting preloadedSong into currentSong.
 *
 * Pure function: no side effects, no mutation of the inputs, no
 * hardware/UI dependency. All allocations (the temporary sorted working
 * copies and the section mapping table) happen only after every check
 * passed, inside the preflight (DESIGN-song-transition-mode.md 4.3 Phase A).
 *
 * Check order; the first failing check decides the single reject reason:
 *  1. currentSong is in session mode (V1: session playback only)
 *  2. no arrangement playback or arrangement recording in currentSong
 *  3. no track recording or overdub in either song
 *  4. equal insideWorldTickMagnitude (no silent conversion in V1)
 *  5. equal session layout kind (Rows vs Grid)
 *  6. at least as many unique free section IDs in currentSong as unique
 *     occupied sections in preloadedSong
 *  7. currentSong's largest free RAM block covers preloadedSong's
 *     required reserve
 *
 * Section mapping rule (deterministic, no hashing, no time dependence):
 * the occupied section IDs of preloadedSong are normalized to their unique
 * values, sorted ascending, and mapped one-to-one onto the free section IDs
 * of currentSong, likewise normalized and sorted ascending, smallest onto
 * smallest. The input order and duplicate entries of both ID lists are
 * therefore irrelevant, and no target ID is ever used twice.
 */
CrossloadPlan buildCrossloadPlan(const CrossloadSongDescriptor& currentSong,
                                 const CrossloadSongDescriptor& preloadedSong);
