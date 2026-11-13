#include "model/song/crossload_plan.h"

#include <algorithm>

namespace {

CrossloadPlan rejected(CrossloadRejectReason reason) {
	CrossloadPlan plan;
	plan.rejectReason = reason;
	return plan;
}

/// Number of unique values in ids, without allocating a working copy.
/// The ID lists are bounded by the session layout, so the quadratic scan
/// is fine.
std::size_t uniqueCount(const std::vector<int>& ids) {
	std::size_t count = 0;
	for (std::size_t i = 0; i < ids.size(); ++i) {
		bool firstOccurrence = true;
		for (std::size_t j = 0; j < i; ++j) {
			if (ids[j] == ids[i]) {
				firstOccurrence = false;
				break;
			}
		}
		if (firstOccurrence) {
			++count;
		}
	}
	return count;
}

/// Sorted copy of ids with duplicates removed.
/// Only called after every check passed (see buildCrossloadPlan).
std::vector<int> uniqueSortedCopy(const std::vector<int>& ids) {
	std::vector<int> sorted = ids;
	std::sort(sorted.begin(), sorted.end());
	sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
	return sorted;
}

} // namespace

CrossloadPlan buildCrossloadPlan(const CrossloadSongDescriptor& currentSong,
                                 const CrossloadSongDescriptor& preloadedSong) {
	// 1. V1 supports session playback only (DESIGN-song-transition-mode.md 3.2).
	if (!currentSong.sessionMode) {
		return rejected(CrossloadRejectReason::NOT_SESSION_MODE);
	}
	// 2. No arrangement playback or arrangement recording may run.
	if (currentSong.arrangementPlaybackActive || currentSong.arrangementRecordingActive) {
		return rejected(CrossloadRejectReason::ARRANGEMENT_PLAYBACK_ACTIVE);
	}
	// 3. No track recording or overdub may run in either song.
	if (currentSong.recordingActive || currentSong.overdubActive ||
	    preloadedSong.recordingActive || preloadedSong.overdubActive) {
		return rejected(CrossloadRejectReason::RECORDING_OR_OVERDUB_ACTIVE);
	}
	// 4. Equal tick magnitude; V1 rejects instead of converting silently.
	if (currentSong.insideWorldTickMagnitude != preloadedSong.insideWorldTickMagnitude) {
		return rejected(CrossloadRejectReason::TICK_MAGNITUDE_MISMATCH);
	}
	// 5. Equal session layout kind (Rows vs Grid).
	if (currentSong.sessionLayout != preloadedSong.sessionLayout) {
		return rejected(CrossloadRejectReason::SESSION_LAYOUT_MISMATCH);
	}
	// 6. Enough free section IDs in the current song for all new sections.
	//    Duplicate IDs count only once on both sides (unique counts, no allocation).
	if (uniqueCount(preloadedSong.occupiedSectionIds) > uniqueCount(currentSong.freeSectionIds)) {
		return rejected(CrossloadRejectReason::SECTION_SPACE_EXHAUSTED);
	}
	// 7. RAM reserve covered by the current song's largest free block.
	if (currentSong.freeLargestBlockBytes < preloadedSong.requiredReserveBytes) {
		return rejected(CrossloadRejectReason::INSUFFICIENT_RAM);
	}

	// Every check passed: from here on only the mapping table and its
	// temporary sorted working copies may allocate (DESIGN-song-transition-mode.md 4.3 Phase A).
	const std::vector<int> sourceIds = uniqueSortedCopy(preloadedSong.occupiedSectionIds);
	const std::vector<int> targetIds = uniqueSortedCopy(currentSong.freeSectionIds);

	CrossloadPlan plan;
	plan.accepted = true;
	plan.sectionMapping.reserve(sourceIds.size());
	for (std::size_t i = 0; i < sourceIds.size(); ++i) {
		plan.sectionMapping.push_back({sourceIds[i], targetIds[i]});
	}
	return plan;
}
