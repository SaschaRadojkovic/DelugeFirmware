#include "model/song/crossload_transfer.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

#include "cppspec.hpp"

// Global allocation hooks (global scope, required for operator new
// overloads): count every heap allocation of this test binary so a test can
// prove that the no-fail commit performs none after commit start
// (DESIGN-song-transition-mode.md 4.3 Phase C, invariant 4.1.7). malloc satisfies the
// alignment requirement of operator new on this platform.
std::atomic<long> g_heapAllocCount{0};

void* operator new(std::size_t size) {
	g_heapAllocCount.fetch_add(1, std::memory_order_relaxed);
	return std::malloc(size);
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
	g_heapAllocCount.fetch_add(1, std::memory_order_relaxed);
	return std::malloc(size);
}
void* operator new[](std::size_t size) {
	g_heapAllocCount.fetch_add(1, std::memory_order_relaxed);
	return std::malloc(size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
	g_heapAllocCount.fetch_add(1, std::memory_order_relaxed);
	return std::malloc(size);
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t, const std::nothrow_t&) noexcept { std::free(ptr); }

namespace {

using V = CrossloadOwnershipViolation;

/// Tracking allocator that detects double-frees of the transferred nodes and
/// records every destroyed node (so "exactly once" is checkable).
struct TrackingAllocator {
	std::vector<void*> live;
	std::vector<void*> destroyed;
	int doubleFrees = 0;

	template <typename T, typename... Args>
	T* create(Args&&... args) {
		void* raw = ::operator new(sizeof(T));
		live.push_back(raw);
		return new (raw) T(std::forward<Args>(args)...);
	}

	/// Runs the real T destructor exactly once, then deallocates. Returns
	/// false and counts it when the pointer was not live, i.e. a
	/// double-free.
	template <typename T>
	bool destroy(T* object) {
		void* raw = object;
		auto entry = std::find(live.begin(), live.end(), raw);
		if (entry == live.end()) {
			++doubleFrees;
			return false;
		}
		live.erase(entry);
		object->~T();
		destroyed.push_back(raw);
		::operator delete(raw);
		return true;
	}

	int liveCount() const { return (int)live.size(); }
};

/// Owned payload of a backup param manager entry. Heap-allocated and owned
/// exclusively through `CrossloadOwnedParamPayload`; the tracking destructor
/// hook really destroys and deallocates it. The tracking metadata (the
/// record) lives in the global registry and outlives the payload ownership,
/// so "destroyed exactly once" stays checkable after destruction.
struct TrackingPayload {
	int id;
};

struct TrackingPayloadRecord {
	void* raw = nullptr;
	bool destroyed = false;
};

std::vector<TrackingPayloadRecord> g_payloadRecords;
int g_payloadDoubleFrees = 0;

TrackingPayload* createTrackingPayload() {
	TrackingPayload* payload =
	    static_cast<TrackingPayload*>(::operator new(sizeof(TrackingPayload)));
	new (payload) TrackingPayload{(int)g_payloadRecords.size()};
	g_payloadRecords.push_back(TrackingPayloadRecord{payload, false});
	return payload;
}

void destroyPayload(void* raw) {
	for (auto& record : g_payloadRecords) {
		if (record.raw == raw) {
			if (record.destroyed) {
				++g_payloadDoubleFrees;
			}
			record.destroyed = true;
			break;
		}
	}
	auto* payload = static_cast<TrackingPayload*>(raw);
	payload->~TrackingPayload();
	::operator delete(raw);
}

void resetPayloadTracking() {
	g_payloadRecords.clear();
	g_payloadDoubleFrees = 0;
}

bool allPayloadsDestroyedExactlyOnce() {
	for (const TrackingPayloadRecord& record : g_payloadRecords) {
		if (!record.destroyed) {
			return false;
		}
	}
	return g_payloadDoubleFrees == 0;
}

/// Installs the payload destructor hook for the whole test binary: every
/// payload created via createTrackingPayload() is destroyed through the
/// production path (the `CrossloadOwnedParamPayload` destructor) exactly
/// once; ASan verifies that none leaks.
struct PayloadHookInstaller {
	PayloadHookInstaller() { crossloadPayloadDestructor = &destroyPayload; }
};
PayloadHookInstaller g_payloadHookInstaller;

V g_trippedViolation = V::NONE;
int g_tripCount = 0;

void tripped(V violation) {
	g_trippedViolation = violation;
	++g_tripCount;
}

/// One song with its nodes; destruction mirrors the order of Song::~Song
/// (src/deluge/model/song/song.cpp:205-237): clips, backup param managers
/// (and their payloads), outputs, hibernation list, hibernating MIDI slot.
struct TestSong {
	// Raw pointers only; the ownership structures are the owners. Declared
	// before ownership so that, if a test forgets destroySong, the backup
	// entries (and with them the payload destructors) still run while the
	// payloads are alive.
	std::vector<CrossloadClip*> clips;
	std::vector<CrossloadOutput*> outputs;
	CrossloadSongOwnership ownership;
};

void destroySong(TestSong& song, TrackingAllocator& tracker) {
	for (const CrossloadClipArray* array : {&song.ownership.sessionClips, &song.ownership.arrangementOnlyClips}) {
		for (CrossloadClip* clip : array->clips) {
			tracker.destroy<CrossloadClip>(clip);
		}
	}
	// Runs each entry's (and payload's) destructor exactly once, before the
	// outputs are destroyed (production order, song.cpp:229 vs 231-233).
	song.ownership.backedUpParamManagers.clear();
	CrossloadOutput* output = song.ownership.firstOutput;
	while (output) {
		CrossloadOutput* next = output->next;
		tracker.destroy<CrossloadOutput>(output);
		output = next;
	}
	CrossloadOutput* instrument = song.ownership.firstHibernatingInstrument;
	while (instrument) {
		CrossloadOutput* next = instrument->next;
		tracker.destroy<CrossloadOutput>(instrument);
		instrument = next;
	}
	if (song.ownership.hibernatingMIDIInstrument) {
		tracker.destroy<CrossloadOutput>(song.ownership.hibernatingMIDIInstrument);
	}
}

/// A production-near source song: 3 session clips, 2 arrangement clips,
/// 2 main outputs, 2 hibernating instruments, 1 hibernating MIDI instrument,
/// 2 backup entries with owned payloads.
TestSong makeLegacySong(TrackingAllocator& tracker) {
	TestSong song;

	CrossloadClip* sessionClip0 = tracker.create<CrossloadClip>();
	CrossloadClip* sessionClip1 = tracker.create<CrossloadClip>();
	CrossloadClip* sessionClip2 = tracker.create<CrossloadClip>();
	CrossloadClip* arrangementClip0 = tracker.create<CrossloadClip>();
	CrossloadClip* arrangementClip1 = tracker.create<CrossloadClip>();
	song.clips = {sessionClip0, sessionClip1, sessionClip2, arrangementClip0, arrangementClip1};
	song.ownership.sessionClips.add(sessionClip0);
	song.ownership.sessionClips.add(sessionClip1);
	song.ownership.sessionClips.add(sessionClip2);
	song.ownership.arrangementOnlyClips.add(arrangementClip0);
	song.ownership.arrangementOnlyClips.add(arrangementClip1);

	CrossloadOutput* output0 = tracker.create<CrossloadOutput>();
	CrossloadOutput* output1 = tracker.create<CrossloadOutput>();
	CrossloadOutput* hibernating0 = tracker.create<CrossloadOutput>();
	CrossloadOutput* hibernating1 = tracker.create<CrossloadOutput>();
	CrossloadOutput* midi = tracker.create<CrossloadOutput>();
	song.outputs = {output0, output1, hibernating0, hibernating1, midi};
	output0->next = output1;
	hibernating0->next = hibernating1;
	song.ownership.firstOutput = output0;
	song.ownership.firstHibernatingInstrument = hibernating0;
	song.ownership.hibernatingMIDIInstrument = midi;

	sessionClip0->output = output0;
	sessionClip0->container = &song.ownership;
	sessionClip1->output = output0;
	sessionClip1->container = &song.ownership;
	sessionClip2->output = output1;
	sessionClip2->container = &song.ownership;
	arrangementClip0->output = output0;
	arrangementClip0->container = &song.ownership;
	arrangementClip1->output = midi;
	arrangementClip1->container = &song.ownership;

	output0->activeClip = sessionClip0;
	output0->inValidState = true;
	output0->clipInstances = {{sessionClip0}, {arrangementClip0}};
	output0->container = &song.ownership;
	output1->activeClip = sessionClip2;
	output1->inValidState = true;
	output1->container = &song.ownership;
	hibernating0->inValidState = false;
	hibernating0->container = &song.ownership;
	hibernating1->inValidState = false;
	hibernating1->container = &song.ownership;
	midi->inValidState = false;
	midi->container = &song.ownership;

	CrossloadBackedUpParamManager backup0;
	backup0.modControllable = output0;
	backup0.clip = sessionClip1;
	backup0.paramPayload = CrossloadOwnedParamPayload(createTrackingPayload());
	backup0.container = &song.ownership;
	CrossloadBackedUpParamManager backup1;
	backup1.modControllable = hibernating0;
	backup1.clip = nullptr;
	backup1.paramPayload = CrossloadOwnedParamPayload(createTrackingPayload());
	backup1.container = &song.ownership;
	song.ownership.backedUpParamManagers.push_back(std::move(backup0));
	song.ownership.backedUpParamManagers.push_back(std::move(backup1));

	return song;
}

/// A minimal valid song: one session clip on one output.
TestSong makeMinimalSong(TrackingAllocator& tracker) {
	TestSong song;
	CrossloadClip* clip = tracker.create<CrossloadClip>();
	CrossloadOutput* output = tracker.create<CrossloadOutput>();
	song.clips = {clip};
	song.outputs = {output};
	song.ownership.sessionClips.add(clip);
	song.ownership.firstOutput = output;
	clip->output = output;
	clip->container = &song.ownership;
	output->activeClip = clip;
	output->inValidState = true;
	output->container = &song.ownership;
	return song;
}

/// A production-near already-populated target song covering every compatible
/// structure (the real graft targets a live currentSong, not an empty one):
/// a session clip, an arrangement clip, an output with an active clip and
/// non-empty clip instances, a hibernation list, and a backup entry with its
/// own owned payload and valid unowned keys. The hibernating MIDI slot is
/// deliberately left empty; an occupied slot is a separate Phase-A rejection
/// (tested in "phase a rejection").
TestSong makePopulatedTarget(TrackingAllocator& tracker) {
	TestSong song;

	CrossloadClip* sessionClip = tracker.create<CrossloadClip>();
	CrossloadClip* arrangementClip = tracker.create<CrossloadClip>();
	song.clips = {sessionClip, arrangementClip};
	song.ownership.sessionClips.add(sessionClip);
	song.ownership.arrangementOnlyClips.add(arrangementClip);

	CrossloadOutput* output = tracker.create<CrossloadOutput>();
	CrossloadOutput* hibernating = tracker.create<CrossloadOutput>();
	song.outputs = {output, hibernating};
	song.ownership.firstOutput = output;
	song.ownership.firstHibernatingInstrument = hibernating;

	sessionClip->output = output;
	sessionClip->container = &song.ownership;
	arrangementClip->output = output;
	arrangementClip->container = &song.ownership;

	output->activeClip = sessionClip;
	output->inValidState = true;
	output->clipInstances = {{arrangementClip}};
	output->container = &song.ownership;
	hibernating->inValidState = false;
	hibernating->container = &song.ownership;

	CrossloadBackedUpParamManager backup;
	backup.modControllable = output; // unowned key
	backup.clip = sessionClip;       // valid key, alive in this song
	backup.paramPayload = CrossloadOwnedParamPayload(createTrackingPayload());
	backup.container = &song.ownership;
	song.ownership.backedUpParamManagers.push_back(std::move(backup));

	return song;
}

struct OutputNodeState {
	CrossloadOutput* node = nullptr;
	// The node's own `next` pointer is captured too, so a rollback that left
	// a half-mutated list (dangling or stale `next`) is detected even when
	// the node is no longer reachable from the list head.
	CrossloadOutput* next = nullptr;
	CrossloadClip* activeClip = nullptr;
	bool inValidState = false;
	std::vector<CrossloadClip*> instanceClips;
	CrossloadSongOwnership* container = nullptr;
};

/// Full structural state of one song, for proving an aborted commit leaves
/// the initial state unchanged (DESIGN-song-transition-mode.md 8/D2).
struct SongState {
	std::vector<CrossloadClip*> sessionClips;
	std::vector<CrossloadClip*> arrangementClips;
	std::vector<CrossloadSongOwnership*> sessionClipContainers;
	std::vector<CrossloadSongOwnership*> arrangementClipContainers;
	std::vector<OutputNodeState> mainOutputs;
	std::vector<OutputNodeState> hibernating;
	OutputNodeState midi;
	bool hasMidi = false;
	std::vector<void*> backupModControllables;
	std::vector<CrossloadClip*> backupClips;
	std::vector<void*> backupPayloads;
	std::vector<CrossloadSongOwnership*> backupContainers;
};

struct PairState {
	SongState source;
	SongState target;
};

OutputNodeState captureNode(CrossloadOutput* output) {
	OutputNodeState state;
	state.node = output;
	state.next = output->next;
	state.activeClip = output->activeClip;
	state.inValidState = output->inValidState;
	state.container = output->container;
	for (const CrossloadClipInstance& instance : output->clipInstances) {
		state.instanceClips.push_back(instance.clip);
	}
	return state;
}

/// Proves that no heap allocation happened in its scope (the no-fail commit
/// must perform none, DESIGN-song-transition-mode.md 4.3 Phase C).
struct AllocationGuard {
	long baseline = g_heapAllocCount.load(std::memory_order_relaxed);
	bool anyAllocation() const { return g_heapAllocCount.load(std::memory_order_relaxed) != baseline; }
};

SongState captureState(CrossloadSongOwnership& song) {
	SongState state;
	for (CrossloadClip* clip : song.sessionClips.clips) {
		state.sessionClips.push_back(clip);
		state.sessionClipContainers.push_back(clip->container);
	}
	for (CrossloadClip* clip : song.arrangementOnlyClips.clips) {
		state.arrangementClips.push_back(clip);
		state.arrangementClipContainers.push_back(clip->container);
	}
	for (CrossloadOutput* output = song.firstOutput; output; output = output->next) {
		state.mainOutputs.push_back(captureNode(output));
	}
	for (CrossloadOutput* instrument = song.firstHibernatingInstrument; instrument; instrument = instrument->next) {
		state.hibernating.push_back(captureNode(instrument));
	}
	if (song.hibernatingMIDIInstrument) {
		state.midi = captureNode(song.hibernatingMIDIInstrument);
		state.hasMidi = true;
	}
	for (const CrossloadBackedUpParamManager& entry : song.backedUpParamManagers) {
		state.backupModControllables.push_back(entry.modControllable);
		state.backupClips.push_back(entry.clip);
		state.backupPayloads.push_back(entry.paramPayload.payload);
		state.backupContainers.push_back(entry.container);
	}
	return state;
}

PairState capturePair(CrossloadSongOwnership& source, CrossloadSongOwnership& target) {
	return PairState{captureState(source), captureState(target)};
}

bool operator==(const OutputNodeState& a, const OutputNodeState& b) {
	return a.node == b.node && a.next == b.next && a.activeClip == b.activeClip &&
	       a.inValidState == b.inValidState && a.instanceClips == b.instanceClips &&
	       a.container == b.container;
}

bool operator==(const SongState& a, const SongState& b) {
	return a.sessionClips == b.sessionClips && a.arrangementClips == b.arrangementClips &&
	       a.sessionClipContainers == b.sessionClipContainers &&
	       a.arrangementClipContainers == b.arrangementClipContainers && a.mainOutputs == b.mainOutputs &&
	       a.hibernating == b.hibernating && a.midi == b.midi && a.hasMidi == b.hasMidi &&
	       a.backupModControllables == b.backupModControllables && a.backupClips == b.backupClips &&
	       a.backupPayloads == b.backupPayloads && a.backupContainers == b.backupContainers;
}

bool operator==(const PairState& a, const PairState& b) {
	return a.source == b.source && a.target == b.target;
}

} // namespace

// clang-format off
describe crossload_transfer("CrossloadTransfer", $ {

	context("transfer", $ {
		before_each([] {
			resetPayloadTracking();
		});

		it("moves all structures and leaves the source empty", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target;

			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferTransaction& transaction = prepared.transaction;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);

			CrossloadTransferCounts sourceAfter = countCrossloadOwnership(source.ownership);
			expect(sourceAfter.sessionClips).to_equal(0);
			expect(sourceAfter.arrangementClips).to_equal(0);
			expect(sourceAfter.outputs).to_equal(0);
			expect(sourceAfter.hibernatingInstruments).to_equal(0);
			expect(sourceAfter.hibernatingMIDIInstruments).to_equal(0);
			expect(sourceAfter.backedUpParamManagers).to_equal(0);

			CrossloadTransferCounts targetCounts = countCrossloadOwnership(target.ownership);
			expect(targetCounts.sessionClips).to_equal(3);
			expect(targetCounts.arrangementClips).to_equal(2);
			expect(targetCounts.outputs).to_equal(2);
			expect(targetCounts.hibernatingInstruments).to_equal(2);
			expect(targetCounts.hibernatingMIDIInstruments).to_equal(1);
			expect(targetCounts.backedUpParamManagers).to_equal(2);
			expect(targetCounts.clipInstances).to_equal(2);

			expect(checkCrossloadOwnership(source.ownership, target.ownership, true)).to_equal(V::NONE);
		});

		it("adopts outputs into the defined inactive state", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target;
			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferTransaction& transaction = prepared.transaction;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);

			for (const CrossloadOutput* output = target.ownership.firstOutput; output; output = output->next) {
				expect(output->activeClip).to_equal(nullptr);
				expect(output->inValidState).to_equal(false);
			}
			for (const CrossloadOutput* instrument = target.ownership.firstHibernatingInstrument; instrument;
			     instrument = instrument->next) {
				expect(instrument->activeClip).to_equal(nullptr);
				expect(instrument->inValidState).to_equal(false);
			}
			const CrossloadOutput* midi = target.ownership.hibernatingMIDIInstrument;
			expect(midi == source.outputs[4]).to_equal(true);
			expect(midi->activeClip).to_equal(nullptr);
			expect(midi->inValidState).to_equal(false);
		});

		it("counts no lost or duplicated clips or outputs", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target;
			CrossloadTransferCounts before = countCrossloadOwnership(source.ownership);
			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferTransaction& transaction = prepared.transaction;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);
			CrossloadTransferCounts sourceAfter = countCrossloadOwnership(source.ownership);
			CrossloadTransferCounts targetAfter = countCrossloadOwnership(target.ownership);

			expect(sourceAfter.sessionClips + targetAfter.sessionClips).to_equal(before.sessionClips);
			expect(sourceAfter.arrangementClips + targetAfter.arrangementClips).to_equal(before.arrangementClips);
			expect(sourceAfter.outputs + targetAfter.outputs).to_equal(before.outputs);
			expect(sourceAfter.hibernatingInstruments + targetAfter.hibernatingInstruments).to_equal(
			    before.hibernatingInstruments);
			expect(sourceAfter.hibernatingMIDIInstruments + targetAfter.hibernatingMIDIInstruments).to_equal(
			    before.hibernatingMIDIInstruments);
			expect(sourceAfter.backedUpParamManagers + targetAfter.backedUpParamManagers).to_equal(
			    before.backedUpParamManagers);
			expect(sourceAfter.clipInstances + targetAfter.clipInstances).to_equal(before.clipInstances);
		});

		it("adopts into a fully populated target keeping existing structures semantically unmodified", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target = makePopulatedTarget(tracker);

			CrossloadClip* existingSessionClip = target.ownership.sessionClips.at(0);
			CrossloadClip* existingArrangementClip = target.ownership.arrangementOnlyClips.at(0);
			CrossloadOutput* existingOutput = target.ownership.firstOutput;
			CrossloadOutput* existingHibernating = target.ownership.firstHibernatingInstrument;
			const OutputNodeState existingOutputBefore = captureNode(existingOutput);
			const OutputNodeState existingHibernatingBefore = captureNode(existingHibernating);
			const void* existingPayload = target.ownership.backedUpParamManagers[0].paramPayload.payload;
			const void* existingBackupKey = target.ownership.backedUpParamManagers[0].modControllable;
			const CrossloadClip* existingBackupClip = target.ownership.backedUpParamManagers[0].clip;

			const CrossloadTransferCounts sourceBefore = countCrossloadOwnership(source.ownership);
			const CrossloadTransferCounts targetBefore = countCrossloadOwnership(target.ownership);

			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferTransaction& transaction = prepared.transaction;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);

			// Existing target clips: still first, still owned by the target.
			expect(target.ownership.sessionClips.at(0)).to_equal(existingSessionClip);
			expect(existingSessionClip->container).to_equal(&target.ownership);
			expect(target.ownership.arrangementOnlyClips.at(0)).to_equal(existingArrangementClip);
			expect(existingArrangementClip->container).to_equal(&target.ownership);

			// Existing target output: semantically unmodified (only its list
			// linkage changes, because the adopted chain is appended behind
			// it) and stays ahead of the adopted ones (deterministic order).
			expect(existingOutput->activeClip).to_equal(existingOutputBefore.activeClip);
			expect(existingOutput->inValidState).to_equal(existingOutputBefore.inValidState);
			expect(existingOutput->container).to_equal(existingOutputBefore.container);
			expect(existingOutput->clipInstances.size()).to_equal(existingOutputBefore.instanceClips.size());
			for (std::size_t i = 0; i < existingOutput->clipInstances.size(); ++i) {
				expect(existingOutput->clipInstances[i].clip).to_equal(existingOutputBefore.instanceClips[i]);
			}
			expect(existingHibernating->activeClip).to_equal(existingHibernatingBefore.activeClip);
			expect(existingHibernating->inValidState).to_equal(existingHibernatingBefore.inValidState);
			expect(existingHibernating->container).to_equal(existingHibernatingBefore.container);

			// Existing target backup entry: still first, key and owned payload
			// intact.
			expect(target.ownership.backedUpParamManagers.size()).to_equal(3);
			expect(target.ownership.backedUpParamManagers[0].modControllable).to_equal(existingBackupKey);
			expect(target.ownership.backedUpParamManagers[0].clip).to_equal(existingBackupClip);
			expect(target.ownership.backedUpParamManagers[0].paramPayload.payload).to_equal(existingPayload);
			expect(target.ownership.backedUpParamManagers[0].container).to_equal(&target.ownership);

			// Adopted objects are behind the existing ones, in the
			// deterministic source order.
			expect(target.ownership.sessionClips.size()).to_equal(4);
			expect(target.ownership.sessionClips.at(1)).to_equal(source.clips[0]);
			expect(target.ownership.sessionClips.at(3)).to_equal(source.clips[2]);
			expect(target.ownership.arrangementOnlyClips.size()).to_equal(3);
			expect(target.ownership.arrangementOnlyClips.at(1)).to_equal(source.clips[3]);
			expect(target.ownership.firstOutput->next).to_equal(source.outputs[0]);
			expect(target.ownership.firstOutput->next->next).to_equal(source.outputs[1]);
			expect(target.ownership.firstHibernatingInstrument->next).to_equal(source.outputs[2]);
			expect(target.ownership.firstHibernatingInstrument->next->next).to_equal(source.outputs[3]);
			expect(target.ownership.hibernatingMIDIInstrument).to_equal(source.outputs[4]);

			// Nothing lost, nothing duplicated (source + target totals).
			CrossloadTransferCounts sourceAfter = countCrossloadOwnership(source.ownership);
			CrossloadTransferCounts targetAfter = countCrossloadOwnership(target.ownership);
			expect(sourceAfter.sessionClips + targetAfter.sessionClips)
			    .to_equal(sourceBefore.sessionClips + targetBefore.sessionClips);
			expect(sourceAfter.arrangementClips + targetAfter.arrangementClips)
			    .to_equal(sourceBefore.arrangementClips + targetBefore.arrangementClips);
			expect(sourceAfter.outputs + targetAfter.outputs)
			    .to_equal(sourceBefore.outputs + targetBefore.outputs);
			expect(sourceAfter.hibernatingInstruments + targetAfter.hibernatingInstruments)
			    .to_equal(sourceBefore.hibernatingInstruments + targetBefore.hibernatingInstruments);
			expect(sourceAfter.hibernatingMIDIInstruments + targetAfter.hibernatingMIDIInstruments)
			    .to_equal(sourceBefore.hibernatingMIDIInstruments + targetBefore.hibernatingMIDIInstruments);
			expect(sourceAfter.backedUpParamManagers + targetAfter.backedUpParamManagers)
			    .to_equal(sourceBefore.backedUpParamManagers + targetBefore.backedUpParamManagers);
			expect(sourceAfter.clipInstances + targetAfter.clipInstances)
			    .to_equal(sourceBefore.clipInstances + targetBefore.clipInstances);
			expect(checkCrossloadOwnership(source.ownership, target.ownership, true)).to_equal(V::NONE);
		});

		it("destroys both songs without double-free when the target was already populated", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target = makePopulatedTarget(tracker);
			expect(tracker.liveCount()).to_equal(14); // 10 source nodes + 4 target nodes

			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);

			destroySong(source, tracker);
			destroySong(target, tracker);

			expect(tracker.liveCount()).to_equal(0);
			expect(tracker.doubleFrees).to_equal(0);
			std::vector<void*> destroyed = tracker.destroyed;
			std::sort(destroyed.begin(), destroyed.end());
			expect(destroyed.size()).to_equal(14);
			expect(std::adjacent_find(destroyed.begin(), destroyed.end()) == destroyed.end()).to_equal(true);
			// 3 owned payloads (2 source + 1 target), each really destroyed and
			// deallocated exactly once through the production hook.
			expect(g_payloadRecords.size()).to_equal(3);
			expect(allPayloadsDestroyedExactlyOnce()).to_equal(true);
		});

		it("destroys both songs without double-free, each node and payload exactly once", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target;
			expect(tracker.liveCount()).to_equal(10);

			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);
			CrossloadTransferTransaction& transaction = prepared.transaction;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(transaction, ctx, source.ownership, target.ownership);
			expect(result.ok).to_equal(true);

			destroySong(source, tracker); // Source must own nothing after the transfer.
			destroySong(target, tracker); // Target owns every node exactly once.

			expect(tracker.liveCount()).to_equal(0);
			expect(tracker.doubleFrees).to_equal(0);
			// Every allocated node was destroyed exactly once: the destroyed
			// set has 10 unique entries and no node is still live.
			std::vector<void*> destroyed = tracker.destroyed;
			std::sort(destroyed.begin(), destroyed.end());
			expect(destroyed.size()).to_equal(10);
			expect(std::adjacent_find(destroyed.begin(), destroyed.end()) == destroyed.end()).to_equal(true);
			// Both owned payloads really destroyed and deallocated exactly once
			// through the production hook.
			expect(g_payloadRecords.size()).to_equal(2);
			expect(allPayloadsDestroyedExactlyOnce()).to_equal(true);
		});
	});

	context("owned payload semantics", $ {
		before_each([] {
			resetPayloadTracking();
		});

		it("move-assignment between two non-empty payloads destroys the old target payload immediately and each exactly once", _ {
			TrackingPayload* first = createTrackingPayload();
			TrackingPayload* second = createTrackingPayload();
			{
				CrossloadOwnedParamPayload target(first);
				CrossloadOwnedParamPayload source(second);
				target = std::move(source);

				// The old target payload is released immediately, through the
				// same production hook; the adopted payload is still owned.
				expect(g_payloadRecords[0].destroyed).to_equal(true);
				expect(g_payloadRecords[1].destroyed).to_equal(false);
				expect(source.payload).to_equal(nullptr);
				expect(target.payload).to_equal(second);
			}
			// Scope exit: the adopted payload is destroyed exactly once by the
			// target's destructor; the moved-from source is empty.
			expect(g_payloadRecords[1].destroyed).to_equal(true);
			expect(allPayloadsDestroyedExactlyOnce()).to_equal(true);
		});

		it("self move-assignment keeps the payload owned and destroys it exactly once", _ {
			TrackingPayload* payload = createTrackingPayload();
			{
				CrossloadOwnedParamPayload owned(payload);
				owned = std::move(owned);
				expect(owned.payload).to_equal(payload);
				expect(g_payloadRecords[0].destroyed).to_equal(false);
			}
			expect(g_payloadRecords[0].destroyed).to_equal(true);
			expect(allPayloadsDestroyedExactlyOnce()).to_equal(true);
		});
	});

	context("abort before commit", $ {
		before_each([] {
			resetPayloadTracking();
		});

		it("aborts at every commit stage leave both songs structurally unchanged", _ {
			for (int stage = 0; stage < (int)CrossloadTransferStage::NUM_STAGES; ++stage) {
				TrackingAllocator tracker;
				TestSong source = makeLegacySong(tracker);
				TestSong target;
				PairState before = capturePair(source.ownership, target.ownership);

				CrossloadTransferPreparation prepared =
				    prepareCrossloadTransfer(source.ownership, target.ownership);
				expect(prepared.ok).to_equal(true);
				CrossloadTransferContext ctx;
				ctx.failAtStage = stage;
				CrossloadTransferResult result =
				    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);

				expect(result.ok).to_equal(false);
				expect((int)result.abortedAtStage).to_equal(stage);
				expect(capturePair(source.ownership, target.ownership)).to_equal(before);
			}
		});

		it("aborts at every commit stage on a fully populated target leave both songs structurally unchanged", _ {
			for (int stage = 0; stage < (int)CrossloadTransferStage::NUM_STAGES; ++stage) {
				TrackingAllocator tracker;
				TestSong source = makeLegacySong(tracker);
				TestSong target = makePopulatedTarget(tracker);
				PairState before = capturePair(source.ownership, target.ownership);

				CrossloadTransferPreparation prepared =
				    prepareCrossloadTransfer(source.ownership, target.ownership);
				expect(prepared.ok).to_equal(true);

				// Armed after prepare (the only allocation phase): the commit
				// and the full rollback must perform zero heap allocations.
				AllocationGuard guard;
				CrossloadTransferContext ctx;
				ctx.failAtStage = stage;
				CrossloadTransferResult result =
				    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);
				const bool allocationFree = !guard.anyAllocation();

				expect(result.ok).to_equal(false);
				expect((int)result.abortedAtStage).to_equal(stage);
				expect(capturePair(source.ownership, target.ownership)).to_equal(before);
				expect(allocationFree).to_equal(true);
			}
		});
	});

	context("no-fail commit", $ {
		before_each([] {
			resetPayloadTracking();
		});

		it("performs no heap allocation after commit start on success", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target;
			CrossloadTransferPreparation prepared = prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);

			// The guard is armed after prepare (the only allocation phase);
			// the commit and any rollback must perform zero heap allocations.
			// The counter is read before any expect call, because the test
			// harness itself may allocate while reporting expectations.
			AllocationGuard guard;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);
			const bool allocationFree = !guard.anyAllocation();
			expect(result.ok).to_equal(true);
			expect(allocationFree).to_equal(true);
		});

		it("performs no heap allocation on every injected failure stage, including the rollback", _ {
			for (int stage = 0; stage < (int)CrossloadTransferStage::NUM_STAGES; ++stage) {
				TrackingAllocator tracker;
				TestSong source = makeLegacySong(tracker);
				TestSong target;
				CrossloadTransferPreparation prepared =
				    prepareCrossloadTransfer(source.ownership, target.ownership);
				expect(prepared.ok).to_equal(true);

				AllocationGuard guard;
				CrossloadTransferContext ctx;
				ctx.failAtStage = stage;
				CrossloadTransferResult result =
				    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);
				const bool allocationFree = !guard.anyAllocation();
				expect(result.ok).to_equal(false);
				expect(allocationFree).to_equal(true);
			}
		});

		it("performs no heap allocation on a fully populated target", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target = makePopulatedTarget(tracker);
			CrossloadTransferPreparation prepared =
			    prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(true);

			AllocationGuard guard;
			CrossloadTransferContext ctx;
			CrossloadTransferResult result =
			    commitCrossloadTransfer(prepared.transaction, ctx, source.ownership, target.ownership);
			const bool allocationFree = !guard.anyAllocation();
			expect(result.ok).to_equal(true);
			expect(allocationFree).to_equal(true);
		});
	});

	context("phase a rejection", $ {
		before_each([] {
			resetPayloadTracking();
		});

		it("rejects when both songs have a hibernating MIDI instrument and mutates nothing", _ {
			TrackingAllocator tracker;
			TestSong source = makeLegacySong(tracker);
			TestSong target = makeMinimalSong(tracker);
			// Give the target its own hibernating MIDI instrument (valid slot
			// state: out of the main list, inValidState == false).
			target.ownership.firstOutput = nullptr;
			target.ownership.hibernatingMIDIInstrument = target.outputs[0];
			target.outputs[0]->container = &target.ownership;
			target.outputs[0]->inValidState = false;
			PairState before = capturePair(source.ownership, target.ownership);

			CrossloadTransferPreparation prepared =
			    prepareCrossloadTransfer(source.ownership, target.ownership);
			expect(prepared.ok).to_equal(false);
			expect(prepared.reason).to_equal(CrossloadTransferPreparationReason::TARGET_MIDI_SLOT_OCCUPIED);
			expect(capturePair(source.ownership, target.ownership)).to_equal(before);
		});
	});

	context("invariants", $ {
		it("reports CLIP_IN_WRONG_SONG when a clip's container mismatches", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.sessionClips.at(0)->container = &target.ownership;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_IN_WRONG_SONG);
		});

		it("reports CLIP_OUTPUT_IN_OTHER_SONG when a clip points at the other song's output", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target = makeMinimalSong(tracker);
			source.ownership.sessionClips.at(0)->output = target.ownership.firstOutput;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_OUTPUT_IN_OTHER_SONG);
		});

		it("reports CLIP_WITHOUT_LIVING_OUTPUT when a clip has no output", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.sessionClips.at(0)->output = nullptr;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_WITHOUT_LIVING_OUTPUT);
		});

		it("reports CLIP_LISTED_TWICE for a duplicate within one array", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.sessionClips.add(source.ownership.sessionClips.at(0));

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_LISTED_TWICE);
		});

		it("reports CLIP_LISTED_TWICE for the same clip in session and arrangement", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.arrangementOnlyClips.add(source.ownership.sessionClips.at(0));

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_LISTED_TWICE);
		});

		it("reports CLIP_LISTED_TWICE for the same clip in both songs", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target = makeMinimalSong(tracker);
			target.ownership.sessionClips.add(source.ownership.sessionClips.at(0));

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_LISTED_TWICE);
		});

		it("reports ACTIVE_CLIP_DEAD when the active clip is not in the same song", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			CrossloadClip deadClip;
			source.ownership.firstOutput->activeClip = &deadClip;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::ACTIVE_CLIP_DEAD);
		});

		it("reports CLIP_INSTANCE_DEAD when an instance points at a dead clip", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			CrossloadClip deadClip;
			source.ownership.firstOutput->clipInstances.push_back({&deadClip});

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::CLIP_INSTANCE_DEAD);
		});

		it("reports HIBERNATING_OUTPUT_VALID when a hibernation node is valid", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.firstHibernatingInstrument = source.outputs[0];
			source.ownership.firstOutput = nullptr;
			source.ownership.firstHibernatingInstrument->inValidState = true;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::HIBERNATING_OUTPUT_VALID);
		});

		it("reports BACKUP_CLIP_DEAD when a backup clip is dead", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			CrossloadClip deadClip;
			CrossloadBackedUpParamManager backup;
			backup.modControllable = source.outputs[0];
			backup.clip = &deadClip;
			backup.container = &source.ownership;
			source.ownership.backedUpParamManagers.push_back(std::move(backup));

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::BACKUP_CLIP_DEAD);
		});

		it("reports OUTPUT_IN_TWO_LISTS when an output is in both lists", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.firstHibernatingInstrument = source.outputs[0];

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::OUTPUT_IN_TWO_LISTS);
		});

		it("reports MIDI_INSTRUMENT_HIBERNATED_TWICE when an output is in list and slot", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.hibernatingMIDIInstrument = source.outputs[0];

			expect(checkCrossloadOwnership(source.ownership, target.ownership, false))
			    .to_equal(V::MIDI_INSTRUMENT_HIBERNATED_TWICE);
		});

		it("reports SOURCE_NOT_DETACHED when the source still owns objects", _ {
			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;

			expect(checkCrossloadOwnership(source.ownership, target.ownership, true))
			    .to_equal(V::SOURCE_NOT_DETACHED);
		});

		it("trips the debug handler on a violation and not on a valid state", _ {
			crossloadInvariantTripHandler = &tripped;
			g_tripCount = 0;
			g_trippedViolation = V::NONE;

			TrackingAllocator tracker;
			TestSong source = makeMinimalSong(tracker);
			TestSong target;
			source.ownership.hibernatingMIDIInstrument = source.outputs[0];
			source.ownership.firstOutput = nullptr;
			source.ownership.hibernatingMIDIInstrument->inValidState = false; // valid MIDI-slot state
			validateCrossloadOwnership(source.ownership, target.ownership, false);
			expect(g_tripCount).to_equal(0);

			source.ownership.sessionClips.at(0)->output = nullptr;
			validateCrossloadOwnership(source.ownership, target.ownership, false);
			expect(g_tripCount).to_equal(1);
			expect(g_trippedViolation).to_equal(V::CLIP_WITHOUT_LIVING_OUTPUT);

			crossloadInvariantTripHandler = nullptr;
		});
	});

});

CPPSPEC_SPEC(crossload_transfer)
