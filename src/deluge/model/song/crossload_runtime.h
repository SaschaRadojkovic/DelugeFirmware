#pragma once

#include "model/song/crossload_lock_policy.h"
#include "model/song/crossload_state.h"

class Song;

/// Global runtime holder for the one active Song Transition Mode
/// crossload (DESIGN-song-transition-mode.md 3.3). There is exactly one crossload at a
/// time (V1 rule: one currentSong), and it spans currentSong and
/// preLoadedSong, so its state lives outside both songs — mirroring the
/// currentSong/preLoadedSong globals (song.h).
///
/// The production wiring (D3b) populates lockTable before the no-fail
/// transfer commit and calls clear() when the crossload fully ends —
/// including after a PREPARING->FAILED failure, before the hard swap runs.
struct CrossloadRuntime {
	/// The crossload phase state machine (the single source for the phase).
	CrossloadStateMachine machine;
	/// Central lock table for transferred and legacy tracks (DESIGN 3.3).
	CrossloadLockTable lockTable;
	/// The grafted source song, kept alive during OVERLAP because its global
	/// state still governs (DESIGN 3.1); adopted by the finish step (D4)
	/// and destroyed afterwards. Null outside a graft.
	Song* sourceSong = nullptr;
	/// D4 finish (DESIGN 3.4): set by the long-press-SAVE trigger; the finish
	/// sequence runs at the next 1-bar quantization boundary
	/// (Session::considerLaunchEvent) and clears it again.
	bool finishArmed = false;
	/// Preserve-tempo decision captured at trigger time (TEMPO_ENC held,
	/// mirroring songSwapShouldPreserveTempo at load time,
	/// load_song_ui.cpp); consumed by the global-state adoption (D4).
	bool finishPreserveTempo = false;
};

/// The one global crossload runtime instance.
extern CrossloadRuntime crossloadRuntime;
