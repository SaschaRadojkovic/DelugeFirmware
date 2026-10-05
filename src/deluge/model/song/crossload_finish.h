#pragma once

class Song;

/// D4 finish (DESIGN-dj-mode.md 3.4): boundary sequence and tail teardown of
/// the explicit transition finish. The trigger arms the finish
/// (`Session::armCrossloadFinish`); the sequence runs here at the armed
/// quantization boundary, and the forced teardown of the legacy tracks runs
/// at the 2 s tail deadline (polled via `crossloadFinishRoutine`). Legacy
/// render objects (voices, clips, outputs, backed-up param managers) stay
/// alive until the tail deadline or forced stop - never freed earlier.
/// Global-state adoption and source-song destruction are the next step (D4-a
/// Step 3); until then the machine intentionally remains in COMPLETING.

/// Run the finish sequence at the quantization boundary. Called from
/// `Session::considerLaunchEvent` (after the preLoadedSong branch, before the
/// clip-launch branch, DESIGN 3.4 ordering). No-op unless
/// `crossloadRuntime.finishArmed` is set and the machine sits in OVERLAP.
/// Transitions OVERLAP -> COMPLETING, stops legacy events (controlled
/// MIDI/Gate note-offs first - the D3b-ii-b deferral about stranded post-arp
/// notes - then active-clip detach), drops stale clip arming, and schedules
/// the forced legacy teardown at the 2 s tail deadline. Explicitly activated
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
