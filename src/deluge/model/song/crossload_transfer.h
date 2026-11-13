#pragma once

#include <cassert>
#include <cstddef>
#include <vector>

/// Narrow ownership transfer seam for Song Transition Mode
/// (DESIGN-song-transition-mode.md 8/D2).
///
/// The production `Song` is not built by the host test tree
/// (DESIGN-song-transition-mode.md 9), so this seam defines minimal node types that mirror
/// the ownership shape of the production Song structures exactly; each type
/// documents the production type it mirrors. The explicit detach/adopt
/// operations (DESIGN-song-transition-mode.md 4.2) and the ownership invariants (4.1) are
/// implemented against these mirrors and host-testable. The production
/// wiring that drives the real Song structures through this seam is a later
/// milestone (D3) and is documented in DESIGN-song-transition-mode.md 4.5.
///
/// Phase model (DESIGN-song-transition-mode.md 4.3):
///  - prepare (Phase A): every snapshot and every target/rollback capacity is
///    reserved before any mutation;
///  - commit (Phase C): no-fail; it performs no heap allocation, only writes
///    into the prepared buffers and the pre-reserved capacities of the live
///    structures, and rolls back every already-applied stage on an abort;
///  - validate (Phase D): checkCrossloadOwnership is allocation-free.

struct CrossloadOutput;
struct CrossloadSongOwnership;

/// One clip node. Mirrors the ownership-relevant state of production `Clip`
/// (src/deluge/model/clip/clip.h:163 `Output* output`).
struct CrossloadClip {
	/// The output this clip belongs to; must live in the same song (4.1.2).
	CrossloadOutput* output = nullptr;
	/// The song container that owns this clip; exactly one (4.1.1).
	CrossloadSongOwnership* container = nullptr;
};

/// One arrangement clip instance. Mirrors production `ClipInstance`
/// (src/deluge/model/clip/clip_instance.h:36 `Clip* clip`).
///
/// Trivially copyable: the rollback restores the instance vector with
/// `resize` within the pre-reserved capacity plus element-wise writes (no
/// vector copy/move assignment, no heap allocation — DESIGN-song-transition-mode.md 4.3
/// Phase C; the capacity is guaranteed in prepare).
struct CrossloadClipInstance {
	/// The clip this instance plays; must live in the same song (4.1.3).
	CrossloadClip* clip = nullptr;
};

/// One output node. Mirrors the ownership-relevant state of production
/// `Output` (src/deluge/model/output.h:88 `clipInstances`, 94 `next`,
/// 100 `inValidState`, 235 `activeClip`). Hibernating instruments are
/// outputs in production (`Instrument : public Output`,
/// src/deluge/model/instrument/instrument.h:45), so the hibernation list and
/// the hibernating MIDI slot use the same node type.
struct CrossloadOutput {
	/// Next output in the owning song's list (main or hibernation).
	CrossloadOutput* next = nullptr;
	/// Arrangement instances of this output; each instance's clip must live
	/// in the same song (4.1.3).
	std::vector<CrossloadClipInstance> clipInstances;
	/// The clip this output currently renders (4.1.3); nullptr in the
	/// defined inactive state the transfer adopts outputs into (4.2).
	CrossloadClip* activeClip = nullptr;
	/// true if the output renders in the audio mix
	/// (src/deluge/model/song/song.cpp:2492).
	bool inValidState = false;
	/// The song container that owns this output; exactly one (4.1.1).
	CrossloadSongOwnership* container = nullptr;
};

/// Destructor hook for owned backup payloads (4.1.4). Pointed at the real
/// ParamManager destruction in production, at a tracking destructor in host
/// tests. Called exactly once per non-empty payload, by `release()`.
using CrossloadPayloadDestructor = void (*)(void* payload);
extern CrossloadPayloadDestructor crossloadPayloadDestructor;

/// Owned, move-only payload of a backup param manager entry. Mirrors the
/// owned `ParamManager` value object of production `BackedUpParamManager`
/// (src/deluge/model/song/song.h:80-84). The destructor really destroys the
/// payload through the hook; moving it leaves the source empty. The
/// destructor and the move assignment share the `release()` path, so a
/// payload is destroyed exactly once — including when move-assigning over a
/// non-empty target (the existing payload is released first) and on
/// self-move (no-op). The real payload move (`stealParamCollectionsFrom`,
/// param_manager.h) is production wiring (D3).
struct CrossloadOwnedParamPayload {
	CrossloadOwnedParamPayload() = default;
	explicit CrossloadOwnedParamPayload(void* newPayload) : payload(newPayload) {}
	CrossloadOwnedParamPayload(const CrossloadOwnedParamPayload&) = delete;
	CrossloadOwnedParamPayload& operator=(const CrossloadOwnedParamPayload&) = delete;
	CrossloadOwnedParamPayload(CrossloadOwnedParamPayload&& other) noexcept : payload(other.payload) {
		other.payload = nullptr;
	}
	CrossloadOwnedParamPayload& operator=(CrossloadOwnedParamPayload&& other) noexcept {
		if (this == &other) {
			return *this;
		}
		release();
		payload = other.payload;
		other.payload = nullptr;
		return *this;
	}
	~CrossloadOwnedParamPayload() { release(); }

	/// Destroy the currently owned payload through the hook (exactly once)
	/// and clear the pointer. Shared by the destructor and the move
	/// assignment, so a payload is never destroyed twice.
	void release() noexcept {
		if (payload) {
			if (crossloadPayloadDestructor) {
				crossloadPayloadDestructor(payload);
			}
			payload = nullptr;
		}
	}

	/// The owned payload; nullptr when empty or already moved from.
	void* payload = nullptr;
};

/// One backup param manager entry. Mirrors production `BackedUpParamManager`
/// (src/deluge/model/song/song.h:80-84), keyed by (modControllable, clip)
/// (src/deluge/model/song/song.cpp:3856-3861).
struct CrossloadBackedUpParamManager {
	/// Key reference, unowned. Production: `ModControllableAudio*`, which is a
	/// `Sound` (src/deluge/processing/sound/sound.h:71) or a `GlobalEffectable`
	/// (src/deluge/model/global_effectable/global_effectable.h:27), not
	/// necessarily an output. Opaque in this seam; its liveness is not
	/// checkable here and must be re-validated by the D3 wiring
	/// (DESIGN-song-transition-mode.md 4.5, offene Punkte).
	void* modControllable = nullptr;
	/// Key reference, unowned. The clip this backup belongs to; nullable;
	/// must live in the same song (4.1.4).
	CrossloadClip* clip = nullptr;
	/// The owned ParamManager payload (4.1.4); destroyed with the entry.
	CrossloadOwnedParamPayload paramPayload;
	/// The song container that owns this entry; exactly one (4.1.4).
	CrossloadSongOwnership* container = nullptr;
};

/// Ordered array of clip pointers. Mirrors production `ClipArray`
/// (src/deluge/model/clip/clip_array.h:24-30).
class CrossloadClipArray {
public:
	void add(CrossloadClip* clip) { clips.push_back(clip); }
	void clear() { clips.clear(); }
	int size() const { return (int)clips.size(); }
	CrossloadClip* at(int index) const { return clips[index]; }
	bool contains(const CrossloadClip* clip) const;

	std::vector<CrossloadClip*> clips;
};

/// The owning structures of one song. Mirrors src/deluge/model/song/song.h
/// 190-197 (`sessionClips`, `arrangementOnlyClips`, `firstOutput`,
/// `firstHibernatingInstrument`, `backedUpParamManagers`) and 246
/// (`hibernatingMIDIInstrument`).
struct CrossloadSongOwnership {
	CrossloadClipArray sessionClips;
	CrossloadClipArray arrangementOnlyClips;
	/// Main output list, singly linked via `CrossloadOutput::next`.
	CrossloadOutput* firstOutput = nullptr;
	/// Hibernating instrument list, singly linked via `CrossloadOutput::next`;
	/// every node has `inValidState == false` (4.1.4). Mutually exclusive with
	/// the hibernating MIDI slot (src/deluge/model/song/song.cpp:3586-3590).
	CrossloadOutput* firstHibernatingInstrument = nullptr;
	/// Hibernated MIDI instrument; a separate slot, not in the hibernation
	/// list (src/deluge/model/song/song.h:246,
	/// src/deluge/model/song/song.cpp:3586-3590); `inValidState == false`
	/// (4.1.4).
	CrossloadOutput* hibernatingMIDIInstrument = nullptr;
	std::vector<CrossloadBackedUpParamManager> backedUpParamManagers;
};

/// One ownership invariant violation (DESIGN-song-transition-mode.md 4.1).
/// checkCrossloadOwnership reports the first violation in the fixed order
/// documented there.
enum class CrossloadOwnershipViolation {
	/// No violation.
	NONE,
	/// A clip's container does not match the song that actually lists it (4.1.1).
	CLIP_IN_WRONG_SONG,
	/// A clip's output is null or not alive in either song (4.1.2).
	CLIP_WITHOUT_LIVING_OUTPUT,
	/// A clip's output is alive but in the other song (4.1.2).
	CLIP_OUTPUT_IN_OTHER_SONG,
	/// A clip is listed twice: within one clip array, in the same song's
	/// session and arrangement arrays, or in both songs (4.1.1).
	CLIP_LISTED_TWICE,
	/// An output's container does not match the song that actually lists it (4.1.1).
	OUTPUT_IN_WRONG_SONG,
	/// An output node is reachable from both the main list and the hibernation list (4.1.1).
	OUTPUT_IN_TWO_LISTS,
	/// An output node is in both the hibernation list and the hibernating MIDI slot
	/// (mutually exclusive in production, src/deluge/model/song/song.cpp:3586-3590).
	MIDI_INSTRUMENT_HIBERNATED_TWICE,
	/// An output's activeClip is not alive in the same song (4.1.3).
	ACTIVE_CLIP_DEAD,
	/// An output's clip instance points at a clip not alive in the same song (4.1.3).
	CLIP_INSTANCE_DEAD,
	/// A hibernation node (list or MIDI slot) has inValidState set (4.1.4).
	HIBERNATING_OUTPUT_VALID,
	/// A backup entry's container does not match the song that owns it (4.1.4).
	BACKUP_IN_WRONG_SONG,
	/// A backup entry's clip is not alive in the same song (4.1.4).
	BACKUP_CLIP_DEAD,
	/// The source song still owns objects after a complete transfer (4.1.5).
	SOURCE_NOT_DETACHED,
};

/// Clip/output counters around a transfer (DESIGN-song-transition-mode.md 4.3 Phase D).
struct CrossloadTransferCounts {
	int sessionClips = 0;
	int arrangementClips = 0;
	int outputs = 0;
	int hibernatingInstruments = 0;
	int hibernatingMIDIInstruments = 0;
	int backedUpParamManagers = 0;
	int clipInstances = 0;
};

/// One stage of the no-fail commit, in the fixed commit order.
enum class CrossloadTransferStage {
	SESSION_CLIPS,
	ARRANGEMENT_CLIPS,
	OUTPUTS,
	HIBERNATING_INSTRUMENTS,
	HIBERNATING_MIDI_INSTRUMENT,
	BACKED_UP_PARAM_MANAGERS,
	NUM_STAGES,
};

/// Result of a commit (or of one transfer operation).
struct CrossloadTransferResult {
	/// true if every stage completed; false if the commit aborted and rolled
	/// back every already-applied stage.
	bool ok = true;
	/// The stage that aborted; meaningful only when !ok.
	CrossloadTransferStage abortedAtStage = CrossloadTransferStage::SESSION_CLIPS;
};

/// Failure-injection context proving that an aborted commit leaves the
/// initial state unchanged (DESIGN-song-transition-mode.md 8/D2, 4.4).
struct CrossloadTransferContext {
	/// The stage that should abort mid-way and roll back; -1 disables injection.
	int failAtStage = -1;
};

/// Test hook for the debug invariant trip (DESIGN-song-transition-mode.md 4.3 Phase D).
/// Point this at a nofail handler in production, at a counter in host tests.
using CrossloadInvariantTripHandler = void (*)(CrossloadOwnershipViolation violation);
extern CrossloadInvariantTripHandler crossloadInvariantTripHandler;

/// Fixed-capacity element buffer. Its storage is reserved once (in prepare)
/// and never grows; append beyond the capacity is a programming error. This
/// is what makes the commit phase structurally allocation-free.
template <typename T>
class CrossloadFixedBuffer {
public:
	CrossloadFixedBuffer() = default;

	// resize (not just reserve) so that append can write into the pre-sized
	// storage without any further allocation.
	void reserve(std::size_t capacity) { elements.resize(capacity); }
	T& at(std::size_t index) { return elements[index]; }
	const T& at(std::size_t index) const { return elements[index]; }
	void append(const T& value) {
		// Dropping silently would break the "no lost clip/output" invariant;
		// debug builds must trip instead (DESIGN-song-transition-mode.md 4.4).
		assert(numElements < elements.size());
		if (numElements < elements.size()) {
			elements[numElements++] = value;
		}
	}
	void clear() { numElements = 0; }
	std::size_t size() const { return numElements; }
	std::size_t capacity() const { return elements.size(); }

private:
	std::vector<T> elements;
	std::size_t numElements = 0;
};

/// A prepared transfer transaction over ALL owning structures of the source
/// song (DESIGN-song-transition-mode.md 4.3 Phase A). prepare reserves every snapshot and
/// every target/rollback capacity; commit then applies the transfer without
/// any heap allocation and rolls back every already-applied stage on an
/// abort, leaving both songs exactly as they were.
struct CrossloadTransferTransaction {
	// Original per-node field states, for the rollback of every output-like
	// structure (main list, hibernation list, MIDI slot).
	struct OutputNodeState {
		CrossloadOutput* node;
		CrossloadOutput* next;
		CrossloadClip* activeClip;
		bool inValidState;
		CrossloadSongOwnership* container;
		std::vector<CrossloadClipInstance> clipInstances;
	};

	// Session / arrangement clips (original orders; the target buffer holds
	// the original target clips first, the adopted clips are appended after
	// them during the commit).
	CrossloadFixedBuffer<CrossloadClip*> sourceSessionClips;
	CrossloadFixedBuffer<CrossloadClip*> targetSessionClips;
	std::size_t targetSessionOriginalSize = 0;
	CrossloadFixedBuffer<CrossloadClip*> sourceArrangementClips;
	CrossloadFixedBuffer<CrossloadClip*> targetArrangementClips;
	std::size_t targetArrangementOriginalSize = 0;

	// Main output list.
	CrossloadFixedBuffer<CrossloadOutput*> sourceOutputs;
	CrossloadFixedBuffer<CrossloadOutput*> targetOutputs;
	std::size_t targetOutputsOriginalSize = 0;
	CrossloadFixedBuffer<OutputNodeState> outputNodeStates;
	/// Pre-reserved tail of the target main list: the `next` field of the last
	/// original target node, or the list head itself when the list is empty.
	/// The commit appends through this pointer without walking the list.
	CrossloadOutput** targetOutputTail = nullptr;

	// Hibernation list.
	CrossloadFixedBuffer<CrossloadOutput*> sourceHibernating;
	CrossloadFixedBuffer<CrossloadOutput*> targetHibernating;
	std::size_t targetHibernatingOriginalSize = 0;
	CrossloadFixedBuffer<OutputNodeState> hibernationNodeStates;
	/// Pre-reserved tail of the target hibernation list (same rule as
	/// targetOutputTail).
	CrossloadOutput** targetHibernationTail = nullptr;

	// Hibernating MIDI slot.
	CrossloadOutput* sourceMidi = nullptr;
	CrossloadOutput* targetMidi = nullptr;
	OutputNodeState midiNodeState;
	bool hasMidiNode = false;

	// Backup param manager entries (move-only, so only their original key
	// state is snapshotted; the entries themselves are moved in place).
	struct BackupKeyState {
		CrossloadClip* clip;
		CrossloadSongOwnership* container;
	};
	CrossloadFixedBuffer<BackupKeyState> sourceBackupKeys;
	std::size_t targetBackupOriginalSize = 0;
};

/// Why prepare (Phase A) refused to build a transaction.
enum class CrossloadTransferPreparationReason {
	/// No rejection.
	NONE,
	/// Both songs have a hibernating MIDI instrument; the single target slot
	/// cannot hold both (mutually exclusive in production,
	/// src/deluge/model/song/song.cpp:3586-3590).
	TARGET_MIDI_SLOT_OCCUPIED,
};

/// Result of prepare (Phase A). On rejection nothing is reserved and neither
/// song is mutated; the transaction is only valid when ok is true.
struct CrossloadTransferPreparation {
	bool ok = true;
	CrossloadTransferPreparationReason reason = CrossloadTransferPreparationReason::NONE;
	CrossloadTransferTransaction transaction;
};

/// Count the owning objects of one song (read-only).
CrossloadTransferCounts countCrossloadOwnership(const CrossloadSongOwnership& song);

/// Check all ownership invariants (DESIGN-song-transition-mode.md 4.1) in a fixed order
/// and return the first violation found. Read-only and allocation-free, so it
/// can run inside the no-fail commit (Phase D).
///
/// Fixed check order:
///  1. clip duplicates across both songs (4.1.1);
///  2. clips of both songs: container (4.1.1), output liveness (4.1.2),
///     duplicates within one array (4.1.1);
///  3. clip duplicates within one song's session and arrangement arrays
///     (4.1.1);
///  4. main list outputs of both songs: container (4.1.1), main/hibernation
///     list conflict (4.1.1), list/MIDI-slot conflict (4.1.1), activeClip
///     (4.1.3), clip instances (4.1.3);
///  5. hibernation list outputs of both songs: container (4.1.1),
///     list/MIDI-slot conflict (4.1.1), inValidState (4.1.4), activeClip
///     (4.1.3), clip instances (4.1.3);
///  6. hibernating MIDI slot of both songs: container (4.1.1), inValidState
///     (4.1.4), activeClip (4.1.3), clip instances (4.1.3);
///  7. backup entries of both songs: container (4.1.4), clip liveness (4.1.4);
///  8. source detached (4.1.5) when required.
///
/// `sourceMustBeDetached` additionally requires the source song to own
/// nothing (4.1.5); pass true after a complete transfer, before the source
/// song's destructor runs.
CrossloadOwnershipViolation checkCrossloadOwnership(const CrossloadSongOwnership& source,
                                                   const CrossloadSongOwnership& target,
                                                   bool sourceMustBeDetached);

/// Check and trip the debug invariant handler on a violation.
/// Release builds (NDEBUG) never trip; they rely on the operations having
/// been fully pre-validated (DESIGN-song-transition-mode.md 4.4).
void validateCrossloadOwnership(const CrossloadSongOwnership& source,
                                const CrossloadSongOwnership& target,
                                bool sourceMustBeDetached);

/// Trip the debug invariant handler (no-op in release builds).
void tripCrossloadInvariant(CrossloadOwnershipViolation violation);

/// Prepare the transfer transaction over ALL owning structures (Phase A):
/// every snapshot and every target/rollback capacity is reserved here, before
/// any mutation. All allocations of the transfer happen in this call.
///
/// Rejected before any reservation or mutation (DESIGN-song-transition-mode.md 4.3 Phase
/// A, 4.4) when the target song already has a hibernating MIDI instrument and
/// the source has one too (TARGET_MIDI_SLOT_OCCUPIED): the single slot cannot
/// hold both, and the commit must not drop the target's node.
CrossloadTransferPreparation prepareCrossloadTransfer(CrossloadSongOwnership& source,
                                                      CrossloadSongOwnership& target);

/// No-fail commit (Phase C): applies the prepared transfer in the fixed stage
/// order (session clips, arrangement clips, outputs, hibernation list,
/// hibernating MIDI slot, backup entries). Performs no heap allocation. On an
/// abort (injected via ctx.failAtStage) it rolls back every already-applied
/// stage and leaves both songs exactly as they were.
///
/// Adopted outputs enter the defined inactive state: `activeClip == nullptr`
/// and `inValidState == false` (4.2), mirroring production
/// `Output::detachActiveClip` (src/deluge/model/output.cpp:84-89). Clip
/// instances whose clip was not adopted into the target song are removed in
/// place (4.2); backup entries whose clip was not adopted are cleared to
/// nullptr (4.2). Existing target objects are kept, unmodified, ahead of the
/// adopted objects (deterministic order).
CrossloadTransferResult commitCrossloadTransfer(CrossloadTransferTransaction& transaction,
                                               CrossloadTransferContext& ctx,
                                               CrossloadSongOwnership& source,
                                               CrossloadSongOwnership& target);

