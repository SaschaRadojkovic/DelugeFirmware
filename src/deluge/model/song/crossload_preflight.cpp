#include "model/song/crossload_preflight.h"

#include "definitions_cxx.hpp"
#include "io/debug/print.h"
#include "memory/general_memory_allocator.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"

#include <vector>

/// Conservative V1 reserve the graft keeps free before Phase B
/// (DESIGN-song-transition-mode.md 5: "konservative Mindestreserve vor Phase B"). A
/// constant until hardware tests tune it (D4 telemetry).
static constexpr uint32_t kCrossloadMinReserveBytes = 262144;

bool crossloadTransitionModeEnabled() {
	return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::SongTransitionMode);
}

static void fillCommonDescriptorFields(Song* song, CrossloadSongDescriptor& descriptor) {
	descriptor.insideWorldTickMagnitude = song->insideWorldTickMagnitude;
	switch (song->sessionLayout) {
	case SessionLayoutTypeRows:
		descriptor.sessionLayout = CrossloadSessionLayout::ROWS;
		break;
	case SessionLayoutTypeGrid:
		descriptor.sessionLayout = CrossloadSessionLayout::GRID;
		break;
	case SessionLayoutTypeMaxElement:
		break;
	}
}

static void fillRecordingAndOverdub(Song* song, CrossloadSongDescriptor& descriptor) {
	for (int32_t c = 0; c < song->sessionClips.getNumElements(); c++) {
		if (song->sessionClips.getClipAtIndex(c)->getCurrentlyRecordingLinearly()) {
			descriptor.recordingActive = true;
			break;
		}
	}
	descriptor.overdubActive = song->hasAnyPendingNextOverdubs();
}

CrossloadPlan runCrossloadPreflight(Song* currentSong, Song* preLoadedSong, bool sessionPlaybackActive,
                                    bool arrangementPlaybackActive) {
	CrossloadSongDescriptor currentDescriptor;
	CrossloadSongDescriptor preloadedDescriptor;

	currentDescriptor.sessionMode = sessionPlaybackActive;
	preloadedDescriptor.sessionMode = sessionPlaybackActive;
	currentDescriptor.arrangementPlaybackActive = arrangementPlaybackActive;
	preloadedDescriptor.arrangementPlaybackActive = false; // the preloaded song is not playing

	// Occupied sections: which clips occupy which sections.
	std::vector<int> currentOccupied;
	for (int32_t c = 0; c < currentSong->sessionClips.getNumElements(); c++) {
		currentOccupied.push_back(currentSong->sessionClips.getClipAtIndex(c)->section);
	}
	for (int32_t c = 0; c < preLoadedSong->sessionClips.getNumElements(); c++) {
		preloadedDescriptor.occupiedSectionIds.push_back(preLoadedSong->sessionClips.getClipAtIndex(c)->section);
	}

	// Free sections for the current song: every valid section ID the current
	// song's session clips do not already occupy.
	std::vector<bool> sectionOccupied(kMaxNumSections, false);
	for (int section : currentOccupied) {
		if (section >= 0 && section < kMaxNumSections) {
			sectionOccupied[section] = true;
		}
	}
	for (int32_t section = 0; section < kMaxNumSections; section++) {
		if (!sectionOccupied[section]) {
			currentDescriptor.freeSectionIds.push_back(section);
		}
	}

	// Conservative RAM probe (DESIGN 5): the plan's INSUFFICIENT_RAM check
	// passes only when a block of the reserve size is allocatable now.
	void* probe = GeneralMemoryAllocator::get().allocMaxSpeed(kCrossloadMinReserveBytes);
	if (probe) {
		// HW-1 telemetry (temporary): allocMaxSpeed tries internal first and
		// silently falls back to external/stealable — record which region
		// served the probe (0=stealable 1=internal 2=external 3=ext-small
		// 4=int-small) so a passing check can't hide internal exhaustion.
		D_PRINTLN("xla-ram: ctx=preflight-probe region=%d", GeneralMemoryAllocator::get().getRegion(probe));
		GeneralMemoryAllocator::get().dealloc(probe);
		currentDescriptor.freeLargestBlockBytes = kCrossloadMinReserveBytes;
	}
	preloadedDescriptor.requiredReserveBytes = kCrossloadMinReserveBytes;

	fillCommonDescriptorFields(currentSong, currentDescriptor);
	fillCommonDescriptorFields(preLoadedSong, preloadedDescriptor);
	fillRecordingAndOverdub(currentSong, currentDescriptor);
	fillRecordingAndOverdub(preLoadedSong, preloadedDescriptor);

	return buildCrossloadPlan(currentDescriptor, preloadedDescriptor);
}
