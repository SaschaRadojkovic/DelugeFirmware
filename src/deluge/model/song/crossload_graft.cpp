#include "model/song/crossload_graft.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "io/debug/print.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/song/crossload_lock_policy.h"
#include "model/song/crossload_preflight.h"
#include "model/song/crossload_runtime.h"
#include "model/song/song.h"
#include "util/container/array/resizeable_pointer_array.h"

#include <new>

namespace {

/// Phase A product: everything Phase C needs, reserved and validated
/// (DESIGN-song-transition-mode.md 4.3). No mutation has happened when `ok` is false.
struct CrossloadGraftPreparation {
	bool ok = false;
	Output* currentOutputTail = nullptr;
	int32_t numSourceSessionClips = 0;
	int32_t numSourceArrangementClips = 0;
	int32_t numSourceBackups = 0;
};

int32_t countOutputChain(Output* output) {
	int32_t count = 0;
	for (; output; output = output->next) {
		count++;
	}
	return count;
}

Output* tailOfOutputChain(Output* output) {
	if (!output) {
		return nullptr;
	}
	while (output->next) {
		output = output->next;
	}
	return output;
}

/// Populate the lock table for the merged song (DESIGN 3.3): every preserved
/// legacy output unlocked and marked, every transferred new output fully
/// locked. Keys are `Output*` subobject addresses (see CrossloadTrackKey).
/// May allocate (vector growth) — Phase A only.
bool populateLockTable(Song* current, Song* source) {
	crossloadRuntime.lockTable.clear();
	crossloadRuntime.lockTable.reserve(countOutputChain(current->firstOutput) + countOutputChain(source->firstOutput));
	for (Output* output = current->firstOutput; output; output = output->next) {
		if (!crossloadRuntime.lockTable.registerTrack(output, CrossloadTrackLocks::legacyTrack())) {
			return false;
		}
	}
	for (Output* output = source->firstOutput; output; output = output->next) {
		if (!crossloadRuntime.lockTable.registerTrack(output, CrossloadTrackLocks::lockedNewTrack())) {
			return false;
		}
	}
	return true;
}

CrossloadGraftPreparation prepareCrossloadGraft(Song* current, Song* source, const CrossloadPlan& plan) {
	(void)plan;
	CrossloadGraftPreparation prep;

	// The single hibernating MIDI instrument slot cannot hold both songs
	// (seam reject TARGET_MIDI_SLOT_OCCUPIED, DESIGN 4.5).
	if (source->hibernatingMIDIInstrument && current->hibernatingMIDIInstrument) {
		return prep;
	}

	int32_t numSourceSessionClips = source->sessionClips.getNumElements();
	int32_t numSourceArrangementClips = source->arrangementOnlyClips.getNumElements();

	// Reserve every target capacity here so the commit cannot allocate
	// (DESIGN 4.3 Phase A / Phase C no-fail).
	if (!current->sessionClips.ensureEnoughSpaceAllocated(numSourceSessionClips)) {
		return prep;
	}
	if (!current->arrangementOnlyClips.ensureEnoughSpaceAllocated(numSourceArrangementClips)) {
		return prep;
	}
	// Backup entries can only shrink (global-effectable entries stay with the
	// source), so reserving all of them is conservative.
	int32_t numSourceBackups = source->backedUpParamManagers.getNumElements();
	if (!current->backedUpParamManagers.ensureEnoughSpaceAllocated(numSourceBackups)) {
		return prep;
	}
	if (!populateLockTable(current, source)) {
		return prep;
	}

	prep.currentOutputTail = tailOfOutputChain(current->firstOutput);
	prep.numSourceSessionClips = numSourceSessionClips;
	prep.numSourceArrangementClips = numSourceArrangementClips;
	prep.numSourceBackups = numSourceBackups;
	prep.ok = true;
	return prep;
}

int32_t mappedSection(const CrossloadPlan& plan, int32_t sourceSection) {
	for (const CrossloadSectionMapping& mapping : plan.sectionMapping) {
		if (mapping.sourceId == sourceSection) {
			return mapping.targetId;
		}
	}
	return sourceSection; // every occupied source section is mapped; keep as-is otherwise
}

/// Phase C (DESIGN 4.3): straight-line, allocation-free — every target
/// capacity was reserved in prepare. Stages follow the seam's proven order.
void commitCrossloadGraft(Song* current, Song* source, const CrossloadPlan& plan,
                          const CrossloadGraftPreparation& prep) {

	// Stage 1: session clips, with the plan's section remap (DESIGN 4.3
	// Phase A). Objects move intact, so clip->output pointers stay valid.
	// insertPointerAtIndex cannot allocate here: prepare reserved exactly
	// these inserts via ensureEnoughSpaceAllocated (its Error return is
	// therefore unreachable in this no-fail commit).
	for (int32_t i = 0; i < source->sessionClips.getNumElements();) {
		Clip* clip = source->sessionClips.getClipAtIndex(i);
		clip->section = mappedSection(plan, clip->section);
		source->sessionClips.deleteAtIndex(i, 1, false);
		current->sessionClips.insertPointerAtIndex(clip, current->sessionClips.getNumElements());
	}

	// Stage 2: arrangement-only clips. They never launch in a V1 session
	// transition, so no section remap.
	for (int32_t i = 0; i < source->arrangementOnlyClips.getNumElements();) {
		Clip* clip = source->arrangementOnlyClips.getClipAtIndex(i);
		source->arrangementOnlyClips.deleteAtIndex(i, 1, false);
		current->arrangementOnlyClips.insertPointerAtIndex(clip, current->arrangementOnlyClips.getNumElements());
	}

	// Stage 3: outputs, adopted into the state a song load would have
	// produced (HW-2 fix): every new output with session clips gets an
	// activeClip - its saved-active clip first (mirroring
	// Song::sortOutWhichClipsAreActiveWithoutSendingPGMs), else its first
	// session clip. Outputs without session clips stay detached
	// (setActiveClip(nullptr)) exactly as before. Rationale: an output with
	// neither activeClip nor backed-up param manager violates the upstream
	// Output::getParamManager invariant (E170) the moment anyone touches it
	// after the crossload - including plain post-finish mute toggles. Silence
	// of locked tracks is NOT affected: the policy gates (evaluateCrossload
	// Track) block render and events for locked tracks regardless of
	// activeClip. PgmChangeSend::NEVER keeps the graft free of MIDI traffic.
	// Outputs without any session clip (arrangement-clip-only or bare) keep
	// their transferred backup entry (Stage 6) when the source guaranteed
	// the save invariant; a residual E170 there is pathological-file
	// territory and stays documented as HW-2 residual.
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, current);
	Output* tail = prep.currentOutputTail;
	while (source->firstOutput) {
		Output* output = source->firstOutput;
		source->firstOutput = output->next;
		output->next = nullptr;
		if (tail) {
			tail->next = output;
		}
		else {
			current->firstOutput = output;
		}
		tail = output;

		// Saved-active clip of this output first (upstream "first dibs"),
		// then any session clip. Losers are deactivated, mirroring the
		// upstream normalization.
		Clip* chosen = nullptr;
		for (int32_t c = 0; c < current->sessionClips.getNumElements(); c++) {
			Clip* clip = current->sessionClips.getClipAtIndex(c);
			if (clip->output == output && current->isClipActive(clip)) {
				chosen = clip;
				break;
			}
		}
		if (!chosen) {
			for (int32_t c = 0; c < current->sessionClips.getNumElements(); c++) {
				Clip* clip = current->sessionClips.getClipAtIndex(c);
				if (clip->output == output) {
					chosen = clip;
					break;
				}
			}
		}
		if (chosen) {
			for (int32_t c = 0; c < current->sessionClips.getNumElements(); c++) {
				Clip* clip = current->sessionClips.getClipAtIndex(c);
				if (clip->output == output && clip != chosen) {
					if (current->getAnyClipsSoloing()) {
						clip->soloingInSessionMode = false;
					}
					else {
						clip->activeIfNoSolo = false;
					}
				}
			}
			output->setActiveClip(modelStack->addTimelineCounter(chosen), PgmChangeSend::NEVER);
		}
		else {
			output->setActiveClip(nullptr, PgmChangeSend::NEVER);
		}

		// HW-9 + HW-10 (Transition Mode): a transferred track carries its saved
		// session-mode flags from the source song - activeIfNoSolo, and for
		// files saved while soloing also soloingInSessionMode. Those flags say
		// "playing" while the lock policy keeps the track silent, so the grid
		// painted a green LED, the first press toggled a clip that had never
		// been started (and armed a stop for it, session.cpp:1180), and the
		// running light swept from the stale loaded position - per Clip
		// forwards or backwards (session_view.cpp:2256 gates on
		// Song::isClipActive). Normalize the play flags to what the policy
		// actually enforces: locked means not playing. Plain bool writes only,
		// so this stays inside the no-fail commit (DESIGN 4.3 Phase C).
		// The activeClip chosen above is untouched - the E170 invariant (HW-2)
		// needs output->activeClip, not session activeness. Without clearing
		// soloingInSessionMode a solo-saved new track would also solo away the
		// legacy song (Song::isClipActive, song.cpp:4275-4277). The activation
		// press clears the locks and the normal launch path sets both flags and
		// setPos(0) again (session.cpp:620-626).
		for (int32_t c = 0; c < current->sessionClips.getNumElements(); c++) {
			Clip* clip = current->sessionClips.getClipAtIndex(c);
			if (clip->output == output) {
				clip->activeIfNoSolo = false;
				clip->soloingInSessionMode = false;
			}
		}
	}

	// Stage 4: hibernation list. Hibernating instruments are silent by
	// definition (DESIGN 4.5: inValidState false on this list).
	Output* hibernationTail = tailOfOutputChain(current->firstHibernatingInstrument);
	while (source->firstHibernatingInstrument) {
		Instrument* instrument = source->firstHibernatingInstrument;
		// The hibernation list holds only Instruments, so the inherited
		// Output::next pointer is safe to downcast here.
		source->firstHibernatingInstrument = static_cast<Instrument*>(instrument->next);
		instrument->next = nullptr;
		if (hibernationTail) {
			hibernationTail->next = instrument;
		}
		else {
			current->firstHibernatingInstrument = instrument;
		}
		hibernationTail = instrument;
	}

	// Stage 5: hibernating MIDI instrument slot. The target slot is empty
	// (validated in prepare); move the slot directly — the source keeps
	// nothing.
	if (source->hibernatingMIDIInstrument) {
		current->hibernatingMIDIInstrument = source->hibernatingMIDIInstrument;
		source->hibernatingMIDIInstrument = nullptr;
	}

	// Song-internal references of the merged song (DESIGN 4.5 open points):
	// the invalidation flag is stale after the transfer.
	current->outputClipInstanceListIsCurrentlyInvalid = false;

	// Stage 6: backed-up param managers (seam stage 6, DESIGN 4.5). The
	// payload move is the real `stealParamCollectionsFrom` — the transfer
	// the seam modelled as a pointer move. Entries on the source song's
	// global effectable — if any ever exist (none today: song-global params
	// run through Song::paramManager) — belong to its governing global state
	// (DESIGN 3.1) and stay with the source until D4; the guard is defensive.
	// Iterating backwards while deleting from the source keeps the indices
	// stable; the raw-memory delete matches the existing stealInto path
	// (song.cpp:3845-3851).
	for (int32_t i = source->backedUpParamManagers.getNumElements() - 1; i >= 0; i--) {
		BackedUpParamManager* sourceEntry =
		    (BackedUpParamManager*)source->backedUpParamManagers.getElementAddress(i);
		if (sourceEntry->modControllable == &source->globalEffectable) {
			continue;
		}

		uint32_t keyWords[2];
		keyWords[0] = (uint32_t)sourceEntry->modControllable;
		keyWords[1] = (uint32_t)sourceEntry->clip;
		int32_t indexToInsertAt;
		int32_t existing = current->backedUpParamManagers.searchMultiWordExact(keyWords, &indexToInsertAt);
		if (existing == -1) {
			// Reserved in Phase A; the Error is unreachable in this no-fail
			// commit. insertAtIndex only shifts raw memory — construct the
			// fresh slot before stealing into it (mirrors backUpParamManager,
			// song.cpp:3903).
			current->backedUpParamManagers.insertAtIndex(indexToInsertAt);
			new (current->backedUpParamManagers.getElementAddress(indexToInsertAt)) BackedUpParamManager();
		}
		BackedUpParamManager* targetEntry = (BackedUpParamManager*)current->backedUpParamManagers.getElementAddress(
		    existing != -1 ? existing : indexToInsertAt);
		if (existing != -1) {
			// Cannot happen today (the source's modControllables/clips are new
			// to the target), but mirror backUpParamManager's replace path.
			targetEntry->paramManager.destructAndForgetParamCollections();
		}
		targetEntry->modControllable = sourceEntry->modControllable;
		targetEntry->clip = sourceEntry->clip;
		targetEntry->paramManager.stealParamCollectionsFrom(&sourceEntry->paramManager, true);
		source->backedUpParamManagers.deleteAtIndex(i, 1, false);
	}

	// Deliberately NOT done here (DESIGN 3.1: the legacy song's global state
	// governs during OVERLAP; adoption is the finish step, D4):
	//  - no killAllVoices / stopAllMIDIAndGateNotesPlaying (legacy keeps
	//    playing — that is the point of the transition),
	//  - no sendAllMIDIPGMs / reverb param update (new tracks are locked;
	//    PGMs go out at finish),
	//  - no ActionLogger reset (the current song's history stays valid).
}

} // namespace

bool attemptCrossloadGraft(Song* currentSong, Song* preLoadedSong) {
	// The runtime below (lock table clear + partial populate in prepare) may
	// only be touched from a fresh NONE state; any other state falls back to
	// the hard swap, which resets the runtime wholesale.
	if (crossloadRuntime.machine.state() != CrossloadState::NONE) {
		D_PRINTLN("xla-graft: fallback (machine=%d)", (int)crossloadRuntime.machine.state());
		return false;
	}
	if (!crossloadTransitionModeEnabled()) {
		D_PRINTLN("xla-graft: fallback (feature off)");
		return false;
	}

	// Re-preflight at the boundary: conditions may have changed since LOAD
	// (e. g. a recording was armed). On rejection the caller falls back to
	// the hard swap (DESIGN 4.4).
	CrossloadPlan plan = runCrossloadPreflight(currentSong, preLoadedSong, true, false);
	if (!plan.accepted) {
		D_PRINTLN("xla-graft: fallback (boundary re-preflight reason=%d)", (int)plan.rejectReason);
		return false;
	}

	CrossloadGraftPreparation prep = prepareCrossloadGraft(currentSong, preLoadedSong, plan);
	if (!prep.ok) {
		D_PRINTLN("xla-graft: fallback (phase A reservation failed)");
		return false;
	}

	// From here on the graft is committed no-fail; PREPARING marks the
	// quiesce point (DESIGN 4.3 Phase B). A machine not in NONE means a
	// crossload is already running or was abandoned: hard-swap fallback.
	if (!crossloadRuntime.machine.transition(CrossloadState::PREPARING)) {
		return false;
	}

	commitCrossloadGraft(currentSong, preLoadedSong, plan, prep);
	// PREPARING -> OVERLAP is always legal; a rejection here would be an
	// invariant break (the commit already ran).
	crossloadRuntime.machine.transition(CrossloadState::OVERLAP);
	crossloadRuntime.sourceSong = preLoadedSong;

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_TRANSITION_READY));
	return true;
}
