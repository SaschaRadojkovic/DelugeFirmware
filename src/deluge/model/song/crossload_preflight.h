#pragma once

#include "model/song/crossload_plan.h"

class Song;

/// Production preflight wiring for Song Transition Mode
/// (DESIGN-song-transition-mode.md 4.3 Phase A, 7.1, 7.3): fills the host-testable
/// descriptors from the real Songs and runs the host-tested plan. This file
/// is firmware-only wiring; the production Song is not built by the host
/// test tree (DESIGN 9), so it carries no specs of its own — its logic lives
/// in crossload_plan (host-tested) and its mapping decisions are listed
/// here.
///
/// Descriptor mapping decisions:
///  - sessionMode: true when the current playback mode is the session (V1
///    grafts session playback only). Not a Song field: session/arrangement
///    is a playback-mode state.
///  - arrangementPlaybackActive: only meaningful for the current song (the
///    preloaded song is not playing).
///  - recordingActive / overdubActive: checked on BOTH songs (a freshly
///    loaded song should have neither; cheap to check).
///  - occupiedSectionIds (preloaded descriptor): the preloaded song's
///    session clips' sections. Arrangement-only clips do not launch in a V1
///    session transition.
///  - freeSectionIds (current descriptor): section IDs 0..kMaxNumSections-1
///    not occupied by the current song's session clips. Launch rules like
///    LAUNCH_EXCLUSIVE are launch-time concerns, not occupancy.
///  - RAM (DESIGN 5, conservative): the plan accepts only if a block of
///    kCrossloadMinReserveBytes is allocatable right now (probe alloc +
///    free). The reserve is a conservative V1 constant, to be tuned on
///    hardware; telemetry comes with the finish step (D4).
CrossloadPlan runCrossloadPreflight(Song* currentSong, Song* preLoadedSong, bool sessionPlaybackActive,
                                    bool arrangementPlaybackActive);

/// The opt-in setting gate (DESIGN-song-transition-mode.md 7.1): true when the user
/// enabled the Song Transition Mode community feature.
bool crossloadTransitionModeEnabled();
