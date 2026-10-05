#include "model/song/crossload_finish.h"

#include "definitions_cxx.hpp"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "io/midi/midi_follow.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/crossload_lock_policy.h"
#include "model/song/crossload_runtime.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_instrument.h"

/// DESIGN 3.4: legacy audio tails may ring out for at most 2 seconds.
/// User-confirmed constant: 2 x kSampleRate = 88200 samples (the 176400 named
/// in D4-TASK.md would be 4 s and was corrected).
constexpr uint32_t kCrossloadTailLengthSamples = 2 * kSampleRate;

namespace {

/// Sample deadline of the forced legacy teardown; 0 = none scheduled.
uint32_t tailDeadlineSample = 0;

/// Teardown targeting (not an output gate - gates go exclusively through
/// evaluateCrossloadTrack): the central lock table is the single source of
/// truth for which outputs are preserved legacy tracks.
bool isLegacyOutput(Output* output) {
	CrossloadTrackLocks* locks = crossloadRuntime.lockTable.lookup(output);
	return locks && locks->isLegacyCrossload;
}

/// Delete every legacy clip in one clip array (production order as in
/// ClipIteratorBase::deleteClip: deleteClipObject, then deleteAtIndex),
/// clearing session macros that target the clip (production pattern:
/// Song::removeSessionClipLowLevel). InstrumentRemoval::NONE leaves the
/// outputs alone; they are deleted separately below. Both arrays matter:
/// the graft transfers the source song's arrangementOnlyClips into the
/// merged song, and Song::removeSessionClip moves session clips with
/// arranger instances into arrangementOnlyClips at runtime - a legacy
/// output can have clips in either array.
void deleteLegacyClipsFromArray(ClipArray* clips, Song* song) {
	for (int32_t c = clips->getNumElements() - 1; c >= 0; c--) {
		Clip* clip = clips->getClipAtIndex(c);
		if (isLegacyOutput(clip->output)) {
			song->deleteClipObject(clip, false, InstrumentRemoval::NONE);
			for (auto& macro : song->sessionMacros) {
				if (macro.kind == CLIP_LAUNCH && macro.clip == clip) {
					macro.kind = NO_MACRO;
				}
			}
			clips->deleteAtIndex(c);
		}
	}
}

/// Forced stop at the tail deadline (DESIGN 3.4 steps 2-3): per-type voice
/// kill on the legacy outputs, then delete legacy clips and legacy outputs
/// (with their backed-up param managers) via the production delete paths.
/// The machine stays in COMPLETING; adoption, flag cleanup and the
/// transition to NONE belong to the next D4-a step.
void teardownLegacyTracks(Song* song) {

	// 1. Per-type voice kill (D4-TASK 4). V1 guarantees no infinite FX tails.
	for (Output* output = song->firstOutput; output; output = output->next) {
		if (!isLegacyOutput(output)) {
			continue;
		}
		switch (output->type) {
		case OutputType::SYNTH:
			static_cast<SoundInstrument*>(output)->killAllVoices();
			break;
		case OutputType::KIT:
			static_cast<Kit*>(output)->cutAllSound();
			break;
		case OutputType::AUDIO:
			static_cast<AudioOutput*>(output)->cutAllSound();
			break;
		case OutputType::MIDI_OUT:
			static_cast<MIDIInstrument*>(output)->allNotesOff();
			break;
		case OutputType::CV:
			// CV gates are momentary and were closed at the boundary
			// (stopAllNotesPlaying); no sounding state is left to kill.
			break;
		case OutputType::NONE:
			break;
		}
	}

	// 2. Delete legacy clips from BOTH arrays (see deleteLegacyClipsFromArray),
	// then the legacy outputs themselves.
	deleteLegacyClipsFromArray(&song->sessionClips, song);
	deleteLegacyClipsFromArray(&song->arrangementOnlyClips, song);

	Output* next = nullptr;
	for (Output* output = song->firstOutput; output; output = next) {
		next = output->next;
		if (isLegacyOutput(output)) {
			// Production delete path: unlink + prepareForHibernationOrDeletion
			// + deleteOutput (deleteBackedUpParamManagers + ~Output + dealloc).
			song->deleteOutputThatIsInMainList(output);
		}
	}

	// Stored clip pointers would dangle after the deletions (same reasoning
	// as the doSongSwap cleanup).
	midiFollow.clearStoredClips();

	sessionView.requestRendering(getRootUI());
}

} // namespace

void runCrossloadFinish(Song* song) {
	if (!crossloadRuntime.finishArmed || crossloadRuntime.machine.state() != CrossloadState::OVERLAP) {
		return;
	}

	// Unreachable given the guards above (OVERLAP -> COMPLETING is legal);
	// kept fail-safe so a wiring gap can never half-run the sequence. The
	// cancel also disarms the finish flag, so the launch-event machinery
	// cannot wedge on a half-consumed finish.
	if (!crossloadRuntime.machine.transition(CrossloadState::COMPLETING)) {
		session.cancelAllLaunchScheduling();
		return;
	}
	crossloadRuntime.finishArmed = false;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, song);

	// 1. Stop legacy events (DESIGN 3.4 step 1). Controlled MIDI/Gate
	// note-offs first (the D3b-ii-b deferral: post-arp notes strand otherwise),
	// then detach the active clip so no further legacy clip events fire.
	// Policy COMPLETING blocks launches and non-audio output for legacy
	// tracks already; activated new tracks keep playing (D0 decision 1).
	for (Output* output = song->firstOutput; output; output = output->next) {
		if (!isLegacyOutput(output)) {
			continue;
		}

		// A legacy recording must not survive into teardown:
		// Song::deleteClipObject FREEZEs on an AudioClip with a recorder.
		Clip* activeClip = output->getActiveClip();
		if (activeClip && activeClip->type == ClipType::AUDIO) {
			static_cast<AudioClip*>(activeClip)->abortRecording();
		}
		else if (activeClip) {
			static_cast<InstrumentClip*>(activeClip)->stopAllNotesPlaying(modelStack->addTimelineCounter(activeClip));
		}

		output->detachActiveClip(song);
	}

	// 2. Drop stale arming: a clip armed between the finish trigger and this
	// boundary is not launched (the finish branch precedes the launch branch),
	// and must not resurface later. Activated (already playing) tracks are
	// untouched - cancelAnyArming only clears pending arm states.
	for (int32_t c = 0; c < song->sessionClips.getNumElements(); c++) {
		song->sessionClips.getClipAtIndex(c)->cancelAnyArming();
	}
	session.cancelAllLaunchScheduling();

	// 3. Schedule the forced teardown at the tail deadline (DESIGN 3.4
	// step 2). Legacy render objects stay alive until then.
	tailDeadlineSample = AudioEngine::audioSampleTimer + kCrossloadTailLengthSamples;

	sessionView.requestRendering(getRootUI());
}

void crossloadFinishRoutine() {
	if (crossloadRuntime.machine.state() != CrossloadState::COMPLETING || tailDeadlineSample == 0) {
		return;
	}
	if ((int32_t)(AudioEngine::audioSampleTimer - tailDeadlineSample) < 0) {
		return;
	}
	tailDeadlineSample = 0;

	teardownLegacyTracks(currentSong);
}
