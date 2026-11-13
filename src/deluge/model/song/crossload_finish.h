#pragma once

class Song;

/// D4 finish (DESIGN-song-transition-mode.md 3.4): boundary sequence, tail teardown and
/// completion of the explicit transition finish. The trigger arms the finish
/// (`Session::armCrossloadFinish`); the sequence runs here at the armed
/// quantization boundary, the forced teardown of the legacy tracks runs at
/// the 2 s tail deadline (polled via `crossloadFinishRoutine`), and the same
/// routine then adopts the staged global state, destroys the grafted source
/// song (Phase D) and ends the crossload (COMPLETING -> NONE). Legacy render
/// objects stay alive until the tail deadline or forced stop - never freed
/// earlier. The staged global state (incl. the source song's global
/// FX/Reverb param collections, adopted via the production steal mechanism)
/// is taken over and the source song destroyed (Phase D) at the tail
/// deadline; then the crossload ends (COMPLETING -> NONE).

/// Run the finish sequence at the quantization boundary. Called from
/// `Session::considerLaunchEvent` (after the preLoadedSong branch, AFTER the
/// clip-launch branch, D5 2026-10-08 ordering: still-armed user clips launch
/// first in OVERLAP, then the finish runs). No-op unless
/// `crossloadRuntime.finishArmed` is set and the machine sits in OVERLAP.
/// Transitions OVERLAP -> COMPLETING, stops legacy events (controlled
/// MIDI/Gate note-offs, closing the D3b-ii-b deferral about stranded post-arp
/// notes; the active clips stay ATTACHED so the render path keeps mixing the
/// audible tails - the COMPLETING policy blocks every legacy note-on), drops
/// stale clip arming, and schedules the forced legacy teardown at the 2 s
/// tail deadline. Explicitly activated
/// new tracks keep playing untouched (D0 decision 1).
void runCrossloadFinish(Song* currentSong);

/// Tail-deadline poll, called from `PlaybackHandler::routine` on every audio
/// render (independent of the playback clock, so the teardown also fires when
/// nothing is playing). Cheap no-op unless the machine sits in COMPLETING
/// past the deadline; at the deadline it force-kills legacy voices per output
/// type and deletes legacy clips/outputs/backups via the production delete
/// paths. A stale deadline after an abandoned crossload (hard swap) is
/// ignored via the state guard.
void crossloadFinishRoutine();
