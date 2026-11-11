#include "model/song/crossload_finish.h"

#include "definitions_cxx.hpp"
#include "dsp/timestretch/time_stretcher.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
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
#include "model/voice/voice_sample.h"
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

	// HW-12: the low-RAM popups are persistent (numFlashes=0, view.cpp) - drop
	// them when the tail ends, otherwise "Finishing despite low RAM" sits on the
	// display after the finished finish (Nutzer-Befund 18.11.).
	deluge::hid::display::OLED::removePopup();

	// HW-14: drop the Undo log before anything is freed. The Action-Log owns the
	// model objects it references - upstream never really frees those (see
	// ConsequenceOutputExistence::revert, which deliberately does NOT delete, and
	// Song::deleteOrHibernateOutput, which hibernates edited Instruments). Our
	// deletions below would leave ConsequenceParamChange entries pointing at the
	// freed ParamCollections of the legacy Outputs (and at the Song's own FX
	// collections, destructed in adoptGlobalStateAndComplete), and the next UNDO
	// reverts them through a dead vtable (hardfault).
	// Must run HERE, i.e. before the deletions: destructing the log deletes the
	// Clips it logged (ConsequenceClipExistence::prepareForDestruction), so the
	// log can only go while everything it points at is still alive.
	actionLogger.deleteAllLogs();

	// 1. Per-type voice kill (D4-TASK 4). V1 guarantees no infinite FX tails.
	// Kill runs BEFORE detaching: AudioOutput::cutAllSound is guarded by
	// activeClip (unassignVoiceSample/abortRecording would never run on a
	// detached output and the VoiceSample would never return to the pool),
	// while the SYNTH/KIT/MIDI kills are activeClip-independent. The detach
	// then clears inValidState so the render path stops visiting these
	// outputs, and prevents a dangling activeClip across the clip deletions
	// below (prepareForHibernationOrDeletion does NOT detach).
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
		output->detachActiveClip(song);
	}

	// 2. Delete legacy clips from BOTH arrays (see deleteLegacyClipsFromArray),
	// then the legacy outputs themselves.
	deleteLegacyClipsFromArray(&song->sessionClips, song);
	deleteLegacyClipsFromArray(&song->arrangementOnlyClips, song);

	// HW-1 telemetry (temporary): pool drain over repeated transitions.
	D_PRINTLN("xla-teardown: VoiceSamplePool %d/%d, TimeStretcherPool %d/%d",
	          (int)AudioEngine::VoiceSamplePool::get().size(), (int)AudioEngine::VoiceSamplePool::get().capacity(),
	          (int)AudioEngine::TimeStretcherPool::get().size(), (int)AudioEngine::TimeStretcherPool::get().capacity());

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

/// DESIGN 3.4 steps 4-7, run after the legacy teardown: validate that the
/// grafted source song is fully detached (Phase D), adopt its staged global
/// state, destroy the source, send MIDI PGMs for the now-active tracks and
/// end the crossload (COMPLETING -> NONE, lock table cleared, save unlocked
/// via crossloadSaveBlocked).
void adoptGlobalStateAndComplete(Song* song) {
	Song* source = crossloadRuntime.sourceSong;
	if (!source) {
		FREEZE_WITH_ERROR("D4ns"); // COMPLETING without a grafted source is a wiring bug.
	}

	// Phase D validation: the graft transferred every owning structure, so
	// all source lists must be empty. Both clip arrays matter (the graft
	// transfers arrangementOnlyClips too, and Song::removeSessionClip moves
	// clips between them at runtime).
	if (source->sessionClips.getNumElements() != 0 || source->arrangementOnlyClips.getNumElements() != 0
	    || source->firstOutput != nullptr || source->firstHibernatingInstrument != nullptr
	    || source->hibernatingMIDIInstrument != nullptr || source->backedUpParamManagers.getNumElements() != 0) {
		FREEZE_WITH_ERROR("D4sd"); // Ownership violation: source song not fully detached.
	}

	// DESIGN 3.4 step 4: adopt the staged global state of the new song.
	// Tempo per the preserve rule: the graft guarantees equal
	// insideWorldTickMagnitude (crossload_plan.cpp), so adopting is a plain
	// timePerTimerTickBig copy - the same precedent as the hard-swap preserve
	// path (playback_handler.cpp). Preserving keeps the legacy tempo already
	// live in the current song.
	if (!crossloadRuntime.finishPreserveTempo) {
		song->timePerTimerTickBig = source->timePerTimerTickBig;
	}
	song->swingAmount = source->swingAmount;
	song->swingInterval = source->swingInterval;
	song->key = source->key;
	song->name.set(&source->name);
	song->dirPath.set(&source->dirPath);

	// D4-b: adopt the source song's global FX/Reverb state (DESIGN 3.4 step
	// 4). It spans THREE stores: the param collections (stolen below via the
	// production steal mechanism - dispose-before-steal as in NoteRow::
	// setDrum, stealInto precedent song.cpp:3848), the plain Song fields
	// (reverb tone/sidechain, read from Song members per render via
	// getReverbParamsFromSong, audio_engine.cpp:1407-1413) and the master
	// compressor object (rendered live from currentSong, audio_engine.cpp:
	// 939; pointer-free DSP value class). Adopting all three mirrors the
	// complete hard-swap outcome (playback_handler.cpp:1517-1526 drives both
	// paths too). The steal overwrites the summary pointers without
	// destructing, so the current (legacy) collections are disposed first.
	// NOTE on the Phase-D validation above: this adoption deliberately does
	// NOT touch the backup bookkeeping (globalEffectable backup entries
	// cannot exist today, so the D4sd freeze remains a valid tripwire, not a
	// coupled failure).
	song->paramManager.destructAndForgetParamCollections();
	song->paramManager.stealParamCollectionsFrom(&source->paramManager, true);
	song->model = source->model;
	song->reverbRoomSize = source->reverbRoomSize;
	song->reverbHPF = source->reverbHPF;
	song->reverbLPF = source->reverbLPF;
	song->reverbDamp = source->reverbDamp;
	song->reverbWidth = source->reverbWidth;
	song->reverbPan = source->reverbPan;
	song->reverbSidechainVolume = source->reverbSidechainVolume;
	song->reverbSidechainShape = source->reverbSidechainShape;
	song->reverbSidechainAttack = source->reverbSidechainAttack;
	song->reverbSidechainRelease = source->reverbSidechainRelease;
	song->reverbSidechainSync = source->reverbSidechainSync;
	song->globalEffectable.compressor = source->globalEffectable.compressor;
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	AudioEngine::getReverbParamsFromSong(song);

	// Phase D: the source is fully detached and empty - destroy it. ~Song
	// iterates the (empty) lists only.
	crossloadRuntime.sourceSong = nullptr;
	delete source;

	// DESIGN 3.4 step 5: PGMs for the activated new MIDI tracks (their PGMs
	// were not sent on activation: MIDIInstrument::setActiveClip only sends
	// on clip-to-clip changes, and their outputs started with a NULL
	// activeClip after the graft).
	song->sendAllMIDIPGMs();

	// DESIGN 3.4 steps 6-7: drop the crossload state; save unlocks
	// automatically once the machine is back in NONE.
	crossloadRuntime.lockTable.clear();
	crossloadRuntime.finishArmed = false;
	crossloadRuntime.finishPreserveTempo = false;
	if (!crossloadRuntime.machine.transition(CrossloadState::NONE)) {
		FREEZE_WITH_ERROR("D4tr"); // COMPLETING -> NONE is legal; failure is a state machine bug.
	}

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

	// HW-14: no Undo across the transition boundary. During the tail a revert
	// could re-add a legacy Output (ConsequenceOutputExistence::revert →
	// addOutput) that the teardown then frees while the log still references it -
	// the same use-after-free as in teardownLegacyTracks, which clears the log
	// again for anything recorded during the tail.
	actionLogger.deleteAllLogs();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, song);

	// 1. Stop legacy events (DESIGN 3.4 step 1). Controlled MIDI/Gate
	// note-offs first (the D3b-ii-b deferral: post-arp notes strand otherwise).
	// The active clips are deliberately KEPT attached: detaching would clear
	// inValidState and Song::renderAudio would skip the outputs entirely,
	// killing the audible tails instantly (defeating DESIGN 3.4's "max 2 s
	// ring-out"). With the clips still attached, the COMPLETING policy blocks
	// every legacy note-on (evaluateCrossloadTrack) while note-offs still get
	// through, and the render path keeps mixing the tails until the forced
	// stop at the deadline. Looping AudioClips ring on until then - still
	// within the 2 s bound. Activated new tracks keep playing (D0 decision 1).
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

	// DESIGN 3.4 steps 4-7: adopt the staged global state, destroy the
	// source, send PGMs and end the crossload (COMPLETING -> NONE).
	adoptGlobalStateAndComplete(currentSong);

	// HW-1 telemetry (temporary): internal RAM after the complete finish
	// teardown — answers accumulation vs. peak across transition cycles.
	GeneralMemoryAllocator::get().logFreeSpaceDebug("finish-teardown");
}
