#include "model/song/crossload_transfer.h"

#include <algorithm>
#include <utility>

CrossloadInvariantTripHandler crossloadInvariantTripHandler = nullptr;
CrossloadPayloadDestructor crossloadPayloadDestructor = nullptr;

bool CrossloadClipArray::contains(const CrossloadClip* clip) const {
	return std::find(clips.begin(), clips.end(), clip) != clips.end();
}

namespace {

/// Whether the clip lives in one of the song's clip arrays.
bool clipAliveIn(const CrossloadClip& clip, const CrossloadSongOwnership& song) {
	return song.sessionClips.contains(&clip) || song.arrangementOnlyClips.contains(&clip);
}

/// Whether the output lives in one of the song's output structures (main list,
/// hibernation list, or hibernating MIDI slot).
bool outputAliveIn(const CrossloadOutput& output, const CrossloadSongOwnership& song) {
	if (&output == song.hibernatingMIDIInstrument) {
		return true;
	}
	for (const CrossloadOutput* o = song.firstOutput; o; o = o->next) {
		if (o == &output) {
			return true;
		}
	}
	for (const CrossloadOutput* o = song.firstHibernatingInstrument; o; o = o->next) {
		if (o == &output) {
			return true;
		}
	}
	return false;
}

bool outputInList(const CrossloadOutput* output, const CrossloadOutput* head) {
	for (const CrossloadOutput* o = head; o; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

int countOutputList(const CrossloadOutput* head) {
	int count = 0;
	for (const CrossloadOutput* o = head; o; o = o->next) {
		++count;
	}
	return count;
}

bool songOwnsNothing(const CrossloadSongOwnership& song) {
	return song.sessionClips.size() == 0 && song.arrangementOnlyClips.size() == 0 &&
	       song.firstOutput == nullptr && song.firstHibernatingInstrument == nullptr &&
	       song.hibernatingMIDIInstrument == nullptr && song.backedUpParamManagers.empty();
}

/// Adopt the node into the target song in the defined inactive state (4.2),
/// mirroring Output::detachActiveClip (src/deluge/model/output.cpp:84-89),
/// and compact its clip instances in place (no allocation).
void adoptOutputNode(CrossloadOutput* output, const CrossloadSongOwnership& target) {
	output->activeClip = nullptr;
	output->inValidState = false;
	int kept = 0;
	for (const CrossloadClipInstance& instance : output->clipInstances) {
		if (instance.clip && clipAliveIn(*instance.clip, target)) {
			output->clipInstances[kept++] = instance;
		}
	}
	output->clipInstances.resize(kept);
}

/// Restore the prepared clip instances within the pre-reserved capacity:
/// `CrossloadClipInstance` is trivially copyable, so `resize` to a size at
/// or below the capacity never allocates (the capacity was guaranteed in
/// prepare), and the elements are written back one by one. No vector
/// copy/move assignment (DESIGN-song-transition-mode.md 4.3 Phase C).
void restoreClipInstances(std::vector<CrossloadClipInstance>& live,
                          const std::vector<CrossloadClipInstance>& prepared) {
	live.resize(prepared.size());
	for (std::size_t i = 0; i < prepared.size(); ++i) {
		live[i] = prepared[i];
	}
}

/// Restore one linked list from the prepared buffer (original order).
/// All writes stay within the pre-reserved capacities (no allocation).
void restoreOutputList(CrossloadOutput** head, const CrossloadFixedBuffer<CrossloadOutput*>& buffer,
                       std::size_t size) {
	*head = nullptr;
	CrossloadOutput** tail = head;
	for (std::size_t i = 0; i < size; ++i) {
		CrossloadOutput* node = buffer.at(i);
		*tail = node;
		tail = &node->next;
	}
	*tail = nullptr;
}

// ---------------------------------------------------------------------------
// Phase A: prepare (all allocations of the transfer happen here)
// ---------------------------------------------------------------------------

void prepareClipStage(CrossloadClipArray& source, CrossloadClipArray& target,
                      CrossloadFixedBuffer<CrossloadClip*>* sourceBuffer,
                      CrossloadFixedBuffer<CrossloadClip*>* targetBuffer,
                      std::size_t& targetOriginalSize) {
	sourceBuffer->reserve(source.clips.size());
	for (CrossloadClip* clip : source.clips) {
		sourceBuffer->append(clip);
	}
	targetBuffer->reserve(target.clips.size() + source.clips.size());
	for (CrossloadClip* clip : target.clips) {
		targetBuffer->append(clip);
	}
	targetOriginalSize = targetBuffer->size();
	// The commit appends the adopted clips to the live target array; reserve
	// it now so the append never reallocates (Phase C is allocation-free).
	target.clips.reserve(target.clips.size() + source.clips.size());
}

void prepareOutputListStage(CrossloadOutput* sourceHead, CrossloadOutput* targetHead,
                            CrossloadOutput** targetHeadMember,
                            CrossloadFixedBuffer<CrossloadOutput*>* sourceBuffer,
                            CrossloadFixedBuffer<CrossloadOutput*>* targetBuffer,
                            CrossloadFixedBuffer<CrossloadTransferTransaction::OutputNodeState>* nodeStates,
                            std::size_t& targetOriginalSize, CrossloadOutput**& targetTail) {
	const int sourceCount = countOutputList(sourceHead);
	const int targetCount = countOutputList(targetHead);
	sourceBuffer->reserve(sourceCount);
	for (CrossloadOutput* output = sourceHead; output; output = output->next) {
		sourceBuffer->append(output);
	}
	targetBuffer->reserve(targetCount + sourceCount);
	for (CrossloadOutput* output = targetHead; output; output = output->next) {
		targetBuffer->append(output);
	}
	targetOriginalSize = targetBuffer->size();
	// Reserve the append tail now (Phase A): the `next` field of the last
	// original target node, or the list head member itself when the list is
	// empty. The commit writes through it without walking the live list.
	targetTail = targetHeadMember;
	while (*targetTail) {
		targetTail = &(*targetTail)->next;
	}
	nodeStates->reserve(sourceCount);
	for (std::size_t i = 0; i < sourceBuffer->size(); ++i) {
		CrossloadOutput* output = sourceBuffer->at(i);
		// Guarantee the rollback capacity for the prepared instance size
		// (reserve at or below the current capacity is a guaranteed no-op,
		// so this documents the allocation-free rollback without
		// allocating here; DESIGN-song-transition-mode.md 4.3 Phase C).
		output->clipInstances.reserve(output->clipInstances.size());
		nodeStates->append({output, output->next, output->activeClip, output->inValidState, output->container,
		                   output->clipInstances});
	}
}

// ---------------------------------------------------------------------------
// Phase C: no-fail commit (no heap allocation; only writes into the prepared
// buffers and the pre-reserved capacities of the live structures)
// ---------------------------------------------------------------------------

/// Apply (commitCount) clips of one clip array; commitCount == the full source
/// size completes the stage, anything less leaves the arrays untouched for the
/// rollback.
void applyClipStage(const CrossloadFixedBuffer<CrossloadClip*>& sourceBuffer,
                    const CrossloadFixedBuffer<CrossloadClip*>& targetBuffer,
                    std::size_t targetOriginalSize, CrossloadClipArray& sourceArray,
                    CrossloadClipArray& targetArray, CrossloadSongOwnership& source,
                    CrossloadSongOwnership& target, int commitCount) {
	for (int i = 0; i < commitCount; ++i) {
		CrossloadClip* clip = sourceBuffer.at(i);
		clip->container = &target;
		targetArray.clips.push_back(clip); // capacity pre-reserved in prepare
	}
	if (commitCount == (int)sourceBuffer.size()) {
		sourceArray.clips.clear();
	}
}

void restoreClipStage(const CrossloadFixedBuffer<CrossloadClip*>& sourceBuffer,
                      const CrossloadFixedBuffer<CrossloadClip*>& targetBuffer,
                      std::size_t targetOriginalSize, CrossloadClipArray& sourceArray,
                      CrossloadClipArray& targetArray, CrossloadSongOwnership& source,
                      CrossloadSongOwnership& target, int commitCount) {
	for (int i = 0; i < commitCount; ++i) {
		sourceBuffer.at(i)->container = &source;
	}
	// Restore both arrays to their original clips within the pre-reserved
	// capacities (the source array was cleared on the fully-committed path);
	// resize first so every write is within the vector's current size.
	auto& sourceClips = sourceArray.clips;
	sourceClips.resize(sourceBuffer.size());
	for (std::size_t i = 0; i < sourceBuffer.size(); ++i) {
		sourceClips[i] = sourceBuffer.at(i);
	}
	auto& targetClips = targetArray.clips;
	targetClips.resize(targetOriginalSize);
	for (std::size_t i = 0; i < targetOriginalSize; ++i) {
		targetClips[i] = targetBuffer.at(i);
	}
}

/// Apply (commitCount) nodes of one output list (main or hibernation).
/// Appends through the pre-reserved tail pointer (no list walk, no
/// allocation).
void applyOutputListStage(const CrossloadFixedBuffer<CrossloadOutput*>& sourceBuffer,
                          CrossloadOutput** sourceHead, CrossloadOutput** targetTail,
                          CrossloadSongOwnership& target, int commitCount) {
	for (int i = 0; i < commitCount; ++i) {
		CrossloadOutput* output = sourceBuffer.at(i);
		output->container = &target;
		adoptOutputNode(output, target);
		*targetTail = output;
		targetTail = &output->next;
		output->next = nullptr;
	}
	if (commitCount == (int)sourceBuffer.size()) {
		*sourceHead = nullptr;
	}
}

void restoreOutputListStage(const CrossloadFixedBuffer<CrossloadOutput*>& sourceBuffer,
                            const CrossloadFixedBuffer<CrossloadOutput*>& targetBuffer,
                            std::size_t targetOriginalSize,
                            const CrossloadFixedBuffer<CrossloadTransferTransaction::OutputNodeState>& nodeStates,
                            CrossloadOutput** sourceHead, CrossloadOutput** targetHead, int commitCount) {
	for (int i = 0; i < commitCount; ++i) {
		const CrossloadTransferTransaction::OutputNodeState& state = nodeStates.at(i);
		state.node->next = state.next;
		state.node->activeClip = state.activeClip;
		state.node->inValidState = state.inValidState;
		state.node->container = state.container;
		restoreClipInstances(state.node->clipInstances, state.clipInstances);
	}
	restoreOutputList(sourceHead, sourceBuffer, sourceBuffer.size());
	restoreOutputList(targetHead, targetBuffer, targetOriginalSize);
}

/// Apply the hibernating MIDI slot (a single node).
void applyMidiStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                    CrossloadSongOwnership& target, int commitCount) {
	if (commitCount == 0) {
		return;
	}
	CrossloadOutput* midi = transaction.sourceMidi;
	midi->container = &target;
	adoptOutputNode(midi, target);
	source.hibernatingMIDIInstrument = nullptr;
	target.hibernatingMIDIInstrument = midi;
}

void restoreMidiStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                      CrossloadSongOwnership& target, int commitCount) {
	if (commitCount == 0) {
		return;
	}
	const CrossloadTransferTransaction::OutputNodeState& state = transaction.midiNodeState;
	state.node->next = state.next;
	state.node->activeClip = state.activeClip;
	state.node->inValidState = state.inValidState;
	state.node->container = state.container;
	restoreClipInstances(state.node->clipInstances, state.clipInstances);
	source.hibernatingMIDIInstrument = transaction.sourceMidi;
	target.hibernatingMIDIInstrument = transaction.targetMidi;
}

/// Apply (commitCount) backup entries; the entries are move-only, so they are
/// moved in place within the pre-reserved capacities (no allocation).
void applyBackupStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                      CrossloadSongOwnership& target, int commitCount) {
	auto& sourceEntries = source.backedUpParamManagers;
	auto& targetEntries = target.backedUpParamManagers;
	for (int i = 0; i < commitCount; ++i) {
		CrossloadBackedUpParamManager& entry = sourceEntries[i];
		entry.container = &target;
		// The entry follows its clip: if the clip was not adopted into the
		// target song, clear it (4.2); this mirrors the production rule that
		// a deleted clip leaves its backup entry with clip == nullptr
		// (src/deluge/model/song/song.cpp:3900-3960).
		if (entry.clip && !clipAliveIn(*entry.clip, target)) {
			entry.clip = nullptr;
		}
		targetEntries.push_back(std::move(sourceEntries[i])); // capacity pre-reserved in prepare
	}
	if (commitCount == (int)transaction.sourceBackupKeys.size()) {
		sourceEntries.clear(); // destroys the moved-from entries (no-op payloads)
	}
}

void restoreBackupStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                        CrossloadSongOwnership& target, int commitCount) {
	auto& sourceEntries = source.backedUpParamManagers;
	auto& targetEntries = target.backedUpParamManagers;
	// Reconstruct the moved-from slots within the pre-reserved capacity (the
	// source vector was cleared on the fully-committed path); the default
	// entries hold empty payloads, so no payload is destroyed here.
	sourceEntries.resize(transaction.sourceBackupKeys.size());
	for (int i = commitCount - 1; i >= 0; --i) {
		sourceEntries[i] = std::move(targetEntries[transaction.targetBackupOriginalSize + i]);
		sourceEntries[i].clip = transaction.sourceBackupKeys.at(i).clip;
		sourceEntries[i].container = transaction.sourceBackupKeys.at(i).container;
	}
	targetEntries.resize(transaction.targetBackupOriginalSize); // destroys the moved-from entries
}

int fullStageCount(const CrossloadTransferTransaction& transaction, int stage) {
	switch (stage) {
	case 0:
		return (int)transaction.sourceSessionClips.size();
	case 1:
		return (int)transaction.sourceArrangementClips.size();
	case 2:
		return (int)transaction.sourceOutputs.size();
	case 3:
		return (int)transaction.sourceHibernating.size();
	case 4:
		return transaction.hasMidiNode ? 1 : 0;
	default:
		return (int)transaction.sourceBackupKeys.size();
	}
}

void applyStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                CrossloadSongOwnership& target, int stage, int commitCount) {
	switch (stage) {
	case 0:
		applyClipStage(transaction.sourceSessionClips, transaction.targetSessionClips,
		               transaction.targetSessionOriginalSize, source.sessionClips, target.sessionClips, source,
		               target, commitCount);
		break;
	case 1:
		applyClipStage(transaction.sourceArrangementClips, transaction.targetArrangementClips,
		               transaction.targetArrangementOriginalSize, source.arrangementOnlyClips,
		               target.arrangementOnlyClips, source, target, commitCount);
		break;
	case 2:
		applyOutputListStage(transaction.sourceOutputs, &source.firstOutput, transaction.targetOutputTail,
		                     target, commitCount);
		break;
	case 3:
		applyOutputListStage(transaction.sourceHibernating, &source.firstHibernatingInstrument,
		                     transaction.targetHibernationTail, target, commitCount);
		break;
	case 4:
		applyMidiStage(transaction, source, target, commitCount);
		break;
	default:
		applyBackupStage(transaction, source, target, commitCount);
		break;
	}
}

void restoreStage(const CrossloadTransferTransaction& transaction, CrossloadSongOwnership& source,
                  CrossloadSongOwnership& target, int stage, int commitCount) {
	switch (stage) {
	case 0:
		restoreClipStage(transaction.sourceSessionClips, transaction.targetSessionClips,
		                 transaction.targetSessionOriginalSize, source.sessionClips, target.sessionClips, source,
		                 target, commitCount);
		break;
	case 1:
		restoreClipStage(transaction.sourceArrangementClips, transaction.targetArrangementClips,
		                 transaction.targetArrangementOriginalSize, source.arrangementOnlyClips,
		                 target.arrangementOnlyClips, source, target, commitCount);
		break;
	case 2:
		restoreOutputListStage(transaction.sourceOutputs, transaction.targetOutputs,
		                       transaction.targetOutputsOriginalSize, transaction.outputNodeStates,
		                       &source.firstOutput, &target.firstOutput, commitCount);
		break;
	case 3:
		restoreOutputListStage(transaction.sourceHibernating, transaction.targetHibernating,
		                       transaction.targetHibernatingOriginalSize, transaction.hibernationNodeStates,
		                       &source.firstHibernatingInstrument, &target.firstHibernatingInstrument,
		                       commitCount);
		break;
	case 4:
		restoreMidiStage(transaction, source, target, commitCount);
		break;
	default:
		restoreBackupStage(transaction, source, target, commitCount);
		break;
	}
}

} // namespace

CrossloadTransferPreparation prepareCrossloadTransfer(CrossloadSongOwnership& source,
                                                      CrossloadSongOwnership& target) {
	// Phase A rejection (4.4): the single hibernating MIDI slot cannot hold
	// instruments of both songs; refuse before any reservation or mutation.
	if (source.hibernatingMIDIInstrument && target.hibernatingMIDIInstrument) {
		return CrossloadTransferPreparation{false, CrossloadTransferPreparationReason::TARGET_MIDI_SLOT_OCCUPIED,
		                                    {}};
	}
	CrossloadTransferTransaction transaction;
	prepareClipStage(source.sessionClips, target.sessionClips, &transaction.sourceSessionClips,
	                 &transaction.targetSessionClips, transaction.targetSessionOriginalSize);
	prepareClipStage(source.arrangementOnlyClips, target.arrangementOnlyClips,
	                 &transaction.sourceArrangementClips, &transaction.targetArrangementClips,
	                 transaction.targetArrangementOriginalSize);
	prepareOutputListStage(source.firstOutput, target.firstOutput, &target.firstOutput,
	                       &transaction.sourceOutputs, &transaction.targetOutputs,
	                       &transaction.outputNodeStates, transaction.targetOutputsOriginalSize,
	                       transaction.targetOutputTail);
	prepareOutputListStage(source.firstHibernatingInstrument, target.firstHibernatingInstrument,
	                       &target.firstHibernatingInstrument, &transaction.sourceHibernating,
	                       &transaction.targetHibernating, &transaction.hibernationNodeStates,
	                       transaction.targetHibernatingOriginalSize, transaction.targetHibernationTail);
	transaction.sourceMidi = source.hibernatingMIDIInstrument;
	transaction.targetMidi = target.hibernatingMIDIInstrument;
	if (transaction.sourceMidi) {
		// Same rollback capacity guarantee as for the list nodes (Phase C).
		transaction.sourceMidi->clipInstances.reserve(transaction.sourceMidi->clipInstances.size());
		transaction.midiNodeState = {transaction.sourceMidi, transaction.sourceMidi->next,
		                             transaction.sourceMidi->activeClip, transaction.sourceMidi->inValidState,
		                             transaction.sourceMidi->container, transaction.sourceMidi->clipInstances};
		transaction.hasMidiNode = true;
	}
	transaction.sourceBackupKeys.reserve(source.backedUpParamManagers.size());
	for (const CrossloadBackedUpParamManager& entry : source.backedUpParamManagers) {
		transaction.sourceBackupKeys.append({entry.clip, entry.container});
	}
	// The target's backup vector must hold its own entries plus all adopted
	// entries; reserve now so the commit never reallocates.
	target.backedUpParamManagers.reserve(target.backedUpParamManagers.size() +
	                                     source.backedUpParamManagers.size());
	transaction.targetBackupOriginalSize = target.backedUpParamManagers.size();
	return CrossloadTransferPreparation{true, CrossloadTransferPreparationReason::NONE, std::move(transaction)};
}

CrossloadTransferCounts countCrossloadOwnership(const CrossloadSongOwnership& song) {
	CrossloadTransferCounts counts;
	counts.sessionClips = song.sessionClips.size();
	counts.arrangementClips = song.arrangementOnlyClips.size();
	counts.outputs = countOutputList(song.firstOutput);
	counts.hibernatingInstruments = countOutputList(song.firstHibernatingInstrument);
	counts.hibernatingMIDIInstruments = song.hibernatingMIDIInstrument ? 1 : 0;
	counts.backedUpParamManagers = (int)song.backedUpParamManagers.size();
	for (const CrossloadOutput* output = song.firstOutput; output; output = output->next) {
		counts.clipInstances += (int)output->clipInstances.size();
	}
	for (const CrossloadOutput* instrument = song.firstHibernatingInstrument; instrument;
	     instrument = instrument->next) {
		counts.clipInstances += (int)instrument->clipInstances.size();
	}
	if (song.hibernatingMIDIInstrument) {
		counts.clipInstances += (int)song.hibernatingMIDIInstrument->clipInstances.size();
	}
	return counts;
}

CrossloadOwnershipViolation checkCrossloadOwnership(const CrossloadSongOwnership& source,
                                                   const CrossloadSongOwnership& target,
                                                   bool sourceMustBeDetached) {
	const CrossloadSongOwnership* songs[2] = {&source, &target};

	// 1. clip duplicates across both songs (4.1.1); checked first so the
	// cross-song case gets its own code instead of the container mismatch of
	// the second listing.
	for (const CrossloadSongOwnership* song : songs) {
		const CrossloadSongOwnership* otherSong = (song == &source) ? &target : &source;
		for (const CrossloadClipArray* array : {&song->sessionClips, &song->arrangementOnlyClips}) {
			for (const CrossloadClip* clip : array->clips) {
				if (otherSong->sessionClips.contains(clip) || otherSong->arrangementOnlyClips.contains(clip)) {
					return CrossloadOwnershipViolation::CLIP_LISTED_TWICE;
				}
			}
		}
	}

	// 2. clips: container, output liveness, duplicates within one array.
	for (const CrossloadSongOwnership* song : songs) {
		const CrossloadSongOwnership* otherSong = (song == &source) ? &target : &source;
		const CrossloadClipArray* arrays[2] = {&song->sessionClips, &song->arrangementOnlyClips};
		for (const CrossloadClipArray* array : arrays) {
			for (std::size_t i = 0; i < array->clips.size(); ++i) {
				const CrossloadClip* clip = array->clips[i];
				if (clip->container != song) {
					return CrossloadOwnershipViolation::CLIP_IN_WRONG_SONG;
				}
				if (!clip->output) {
					return CrossloadOwnershipViolation::CLIP_WITHOUT_LIVING_OUTPUT;
				}
				if (!outputAliveIn(*clip->output, *song)) {
					if (outputAliveIn(*clip->output, *otherSong)) {
						return CrossloadOwnershipViolation::CLIP_OUTPUT_IN_OTHER_SONG;
					}
					return CrossloadOwnershipViolation::CLIP_WITHOUT_LIVING_OUTPUT;
				}
				for (std::size_t j = i + 1; j < array->clips.size(); ++j) {
					if (array->clips[j] == clip) {
						return CrossloadOwnershipViolation::CLIP_LISTED_TWICE;
					}
				}
			}
		}
	}

	// 3. clip duplicates within one song's two arrays.
	for (const CrossloadSongOwnership* song : songs) {
		for (std::size_t i = 0; i < song->sessionClips.clips.size(); ++i) {
			for (std::size_t j = 0; j < song->arrangementOnlyClips.clips.size(); ++j) {
				if (song->sessionClips.clips[i] == song->arrangementOnlyClips.clips[j]) {
					return CrossloadOwnershipViolation::CLIP_LISTED_TWICE;
				}
			}
		}
	}

	// 4. main list outputs.
	for (const CrossloadSongOwnership* song : songs) {
		for (const CrossloadOutput* output = song->firstOutput; output; output = output->next) {
			if (output->container != song) {
				return CrossloadOwnershipViolation::OUTPUT_IN_WRONG_SONG;
			}
			if (outputInList(output, song->firstHibernatingInstrument)) {
				return CrossloadOwnershipViolation::OUTPUT_IN_TWO_LISTS;
			}
			if (output == song->hibernatingMIDIInstrument) {
				return CrossloadOwnershipViolation::MIDI_INSTRUMENT_HIBERNATED_TWICE;
			}
			if (output->activeClip && !clipAliveIn(*output->activeClip, *song)) {
				return CrossloadOwnershipViolation::ACTIVE_CLIP_DEAD;
			}
			for (const CrossloadClipInstance& instance : output->clipInstances) {
				if (instance.clip && !clipAliveIn(*instance.clip, *song)) {
					return CrossloadOwnershipViolation::CLIP_INSTANCE_DEAD;
				}
			}
		}
	}

	// 5. hibernation list outputs.
	for (const CrossloadSongOwnership* song : songs) {
		for (const CrossloadOutput* instrument = song->firstHibernatingInstrument; instrument;
		     instrument = instrument->next) {
			if (instrument->container != song) {
				return CrossloadOwnershipViolation::OUTPUT_IN_WRONG_SONG;
			}
			if (instrument == song->hibernatingMIDIInstrument) {
				return CrossloadOwnershipViolation::MIDI_INSTRUMENT_HIBERNATED_TWICE;
			}
			if (instrument->inValidState) {
				return CrossloadOwnershipViolation::HIBERNATING_OUTPUT_VALID;
			}
			if (instrument->activeClip && !clipAliveIn(*instrument->activeClip, *song)) {
				return CrossloadOwnershipViolation::ACTIVE_CLIP_DEAD;
			}
			for (const CrossloadClipInstance& instance : instrument->clipInstances) {
				if (instance.clip && !clipAliveIn(*instance.clip, *song)) {
					return CrossloadOwnershipViolation::CLIP_INSTANCE_DEAD;
				}
			}
		}
	}

	// 6. hibernating MIDI slot.
	for (const CrossloadSongOwnership* song : songs) {
		const CrossloadOutput* midi = song->hibernatingMIDIInstrument;
		if (midi) {
			if (midi->container != song) {
				return CrossloadOwnershipViolation::OUTPUT_IN_WRONG_SONG;
			}
			if (midi->inValidState) {
				return CrossloadOwnershipViolation::HIBERNATING_OUTPUT_VALID;
			}
			if (midi->activeClip && !clipAliveIn(*midi->activeClip, *song)) {
				return CrossloadOwnershipViolation::ACTIVE_CLIP_DEAD;
			}
			for (const CrossloadClipInstance& instance : midi->clipInstances) {
				if (instance.clip && !clipAliveIn(*instance.clip, *song)) {
					return CrossloadOwnershipViolation::CLIP_INSTANCE_DEAD;
				}
			}
		}
	}

	// 7. backup param manager entries.
	for (const CrossloadSongOwnership* song : songs) {
		for (const CrossloadBackedUpParamManager& entry : song->backedUpParamManagers) {
			if (entry.container != song) {
				return CrossloadOwnershipViolation::BACKUP_IN_WRONG_SONG;
			}
			if (entry.clip && !clipAliveIn(*entry.clip, *song)) {
				return CrossloadOwnershipViolation::BACKUP_CLIP_DEAD;
			}
		}
	}

	// 8. the source song is fully detached.
	if (sourceMustBeDetached && !songOwnsNothing(source)) {
		return CrossloadOwnershipViolation::SOURCE_NOT_DETACHED;
	}

	return CrossloadOwnershipViolation::NONE;
}

void tripCrossloadInvariant(CrossloadOwnershipViolation violation) {
#ifndef NDEBUG
	if (crossloadInvariantTripHandler) {
		crossloadInvariantTripHandler(violation);
	}
#endif
}

void validateCrossloadOwnership(const CrossloadSongOwnership& source,
                                const CrossloadSongOwnership& target,
                                bool sourceMustBeDetached) {
	const CrossloadOwnershipViolation violation = checkCrossloadOwnership(source, target, sourceMustBeDetached);
	if (violation != CrossloadOwnershipViolation::NONE) {
		tripCrossloadInvariant(violation);
	}
}

CrossloadTransferResult commitCrossloadTransfer(CrossloadTransferTransaction& transaction,
                                               CrossloadTransferContext& ctx,
                                               CrossloadSongOwnership& source,
                                               CrossloadSongOwnership& target) {
	const int numStages = (int)CrossloadTransferStage::NUM_STAGES;
	for (int stage = 0; stage < numStages; ++stage) {
		const bool abort = (ctx.failAtStage == stage);
		const int fullCount = fullStageCount(transaction, stage);
		const int commitCount = abort ? fullCount / 2 : fullCount;
		applyStage(transaction, source, target, stage, commitCount);
		if (abort) {
			// Roll back every already-applied stage, in reverse order, so both
			// songs are left exactly as they were (DESIGN-song-transition-mode.md 8/D2, 4.4).
			for (int rolledBack = stage; rolledBack >= 0; --rolledBack) {
				restoreStage(transaction, source, target, rolledBack,
				            rolledBack == stage ? commitCount : fullStageCount(transaction, rolledBack));
			}
			return CrossloadTransferResult{false, (CrossloadTransferStage)stage};
		}
	}
	return CrossloadTransferResult{};
}

