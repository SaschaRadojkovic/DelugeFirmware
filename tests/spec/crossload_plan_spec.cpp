#include "model/song/crossload_plan.h"

#include <algorithm>
#include <vector>

#include "cppspec.hpp"

namespace {

using D = CrossloadSongDescriptor;
using L = CrossloadSessionLayout;
using R = CrossloadRejectReason;
using M = CrossloadSectionMapping;

D compatibleCurrent() {
	D d;
	d.sessionMode = true;
	d.insideWorldTickMagnitude = 4;
	d.sessionLayout = L::GRID;
	d.occupiedSectionIds = {0, 1, 2, 3};
	d.freeSectionIds = {4, 5, 6, 7, 8, 9, 10, 11};
	d.freeLargestBlockBytes = 1024;
	return d;
}

D compatiblePreloaded() {
	D d;
	d.insideWorldTickMagnitude = 4;
	d.sessionLayout = L::GRID;
	d.occupiedSectionIds = {0, 2, 5};
	d.freeSectionIds = {1, 3, 4, 6, 7, 8, 9, 10, 11};
	d.requiredReserveBytes = 512;
	return d;
}

} // namespace

// clang-format off
describe crossload_plan("CrossloadPlan", $ {
	it("accepts compatible songs and maps sections onto the smallest free IDs", _ {
		CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), compatiblePreloaded());
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
	});

	it("returns the identical table on repeated calls", _ {
		CrossloadPlan first = buildCrossloadPlan(compatibleCurrent(), compatiblePreloaded());
		CrossloadPlan second = buildCrossloadPlan(compatibleCurrent(), compatiblePreloaded());
		expect(first.accepted).to_equal(true);
		expect(first.sectionMapping).to_equal(second.sectionMapping);
	});

	it("does not depend on the input order of the ID lists", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {11, 4, 9, 6, 5, 7, 10, 8};
		D preloaded = compatiblePreloaded();
		preloaded.occupiedSectionIds = {5, 0, 2};
		CrossloadPlan shuffled = buildCrossloadPlan(current, preloaded);
		CrossloadPlan ordered = buildCrossloadPlan(compatibleCurrent(), compatiblePreloaded());
		expect(shuffled.accepted).to_equal(true);
		expect(shuffled.sectionMapping).to_equal(ordered.sectionMapping);
	});

	it("maps onto free IDs with gaps, smallest onto smallest", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {9, 3, 7};
		D preloaded = compatiblePreloaded();
		preloaded.occupiedSectionIds = {4, 0, 2};
		CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 3}, {2, 7}, {4, 9}});
	});

	it("keeps every source ID exactly once and no target twice", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {11, 2, 9, 0, 7, 3, 5, 1, 8, 6, 10, 4};
		D preloaded = compatiblePreloaded();
		preloaded.occupiedSectionIds = {9, 0, 4, 1, 7, 2, 6, 3, 5, 8, 10, 11};
		CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping.size()).to_equal(12);
		std::vector<int> sources;
		std::vector<int> targets;
		for (const M& entry : plan.sectionMapping) {
			sources.push_back(entry.sourceId);
			targets.push_back(entry.targetId);
		}
		std::sort(sources.begin(), sources.end());
		std::sort(targets.begin(), targets.end());
		expect(sources).to_equal(std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11});
		expect(std::adjacent_find(targets.begin(), targets.end()) == targets.end()).to_equal(true);
	});

	it("accepts with exactly enough free section IDs", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {4, 5, 6};
		CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
	});

	it("rejects when one free section ID is missing", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {4, 5};
		CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
		expect(plan.accepted).to_equal(false);
		expect(plan.rejectReason).to_equal(R::SECTION_SPACE_EXHAUSTED);
		expect(plan.sectionMapping).to_equal(std::vector<M>{});
	});

	it("rejects when the current song has no free section IDs", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {};
		CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
		expect(plan.accepted).to_equal(false);
		expect(plan.rejectReason).to_equal(R::SECTION_SPACE_EXHAUSTED);
		expect(plan.sectionMapping).to_equal(std::vector<M>{});
	});

	it("accepts an empty source side with an empty mapping", _ {
		D preloaded = compatiblePreloaded();
		preloaded.occupiedSectionIds = {};
		CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping).to_equal(std::vector<M>{});
	});

	it("accepts when the RAM reserve exactly fits the largest free block", _ {
		D preloaded = compatiblePreloaded();
		preloaded.requiredReserveBytes = 1024;
		CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
		expect(plan.accepted).to_equal(true);
	});

	it("accepts songs that both use the rows layout", _ {
		D current = compatibleCurrent();
		current.sessionLayout = L::ROWS;
		D preloaded = compatiblePreloaded();
		preloaded.sessionLayout = L::ROWS;
		CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
		expect(plan.accepted).to_equal(true);
		expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
	});

	it("leaves both input descriptors unchanged", _ {
		D current = compatibleCurrent();
		current.freeSectionIds = {4, 4, 5, 6};
		D preloaded = compatiblePreloaded();
		preloaded.occupiedSectionIds = {5, 0, 0, 2};
		D savedCurrent = current;
		D savedPreloaded = preloaded;
		buildCrossloadPlan(current, preloaded);
		expect(current.sessionMode).to_equal(savedCurrent.sessionMode);
		expect(current.arrangementPlaybackActive).to_equal(savedCurrent.arrangementPlaybackActive);
		expect(current.arrangementRecordingActive).to_equal(savedCurrent.arrangementRecordingActive);
		expect(current.recordingActive).to_equal(savedCurrent.recordingActive);
		expect(current.overdubActive).to_equal(savedCurrent.overdubActive);
		expect(current.insideWorldTickMagnitude).to_equal(savedCurrent.insideWorldTickMagnitude);
		expect(current.sessionLayout).to_equal(savedCurrent.sessionLayout);
		expect(current.occupiedSectionIds).to_equal(savedCurrent.occupiedSectionIds);
		expect(current.freeSectionIds).to_equal(savedCurrent.freeSectionIds);
		expect(current.freeLargestBlockBytes).to_equal(savedCurrent.freeLargestBlockBytes);
		expect(preloaded.sessionMode).to_equal(savedPreloaded.sessionMode);
		expect(preloaded.arrangementPlaybackActive).to_equal(savedPreloaded.arrangementPlaybackActive);
		expect(preloaded.arrangementRecordingActive).to_equal(savedPreloaded.arrangementRecordingActive);
		expect(preloaded.recordingActive).to_equal(savedPreloaded.recordingActive);
		expect(preloaded.overdubActive).to_equal(savedPreloaded.overdubActive);
		expect(preloaded.insideWorldTickMagnitude).to_equal(savedPreloaded.insideWorldTickMagnitude);
		expect(preloaded.sessionLayout).to_equal(savedPreloaded.sessionLayout);
		expect(preloaded.occupiedSectionIds).to_equal(savedPreloaded.occupiedSectionIds);
		expect(preloaded.freeSectionIds).to_equal(savedPreloaded.freeSectionIds);
		expect(preloaded.requiredReserveBytes).to_equal(savedPreloaded.requiredReserveBytes);
	});

	context("reject reasons", _ {
		it("rejects a current song that is not in session mode", _ {
			D current = compatibleCurrent();
			current.sessionMode = false;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::NOT_SESSION_MODE);
			expect(plan.sectionMapping).to_equal(std::vector<M>{});
		});

		it("rejects running arrangement playback", _ {
			D current = compatibleCurrent();
			current.arrangementPlaybackActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::ARRANGEMENT_PLAYBACK_ACTIVE);
		});

		it("rejects running arrangement recording", _ {
			D current = compatibleCurrent();
			current.arrangementRecordingActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::ARRANGEMENT_PLAYBACK_ACTIVE);
		});

		it("rejects a running track recording in the current song", _ {
			D current = compatibleCurrent();
			current.recordingActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::RECORDING_OR_OVERDUB_ACTIVE);
		});

		it("rejects a running overdub in the current song", _ {
			D current = compatibleCurrent();
			current.overdubActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::RECORDING_OR_OVERDUB_ACTIVE);
		});

		it("rejects a running recording in the preloaded song", _ {
			D preloaded = compatiblePreloaded();
			preloaded.recordingActive = true;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::RECORDING_OR_OVERDUB_ACTIVE);
		});

		it("rejects a running overdub in the preloaded song", _ {
			D preloaded = compatiblePreloaded();
			preloaded.overdubActive = true;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::RECORDING_OR_OVERDUB_ACTIVE);
		});

		it("rejects a different tick magnitude", _ {
			D preloaded = compatiblePreloaded();
			preloaded.insideWorldTickMagnitude = 16;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::TICK_MAGNITUDE_MISMATCH);
		});

		it("rejects a different session layout kind", _ {
			D preloaded = compatiblePreloaded();
			preloaded.sessionLayout = L::ROWS;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::SESSION_LAYOUT_MISMATCH);
		});

		it("rejects when the RAM reserve exceeds the largest free block", _ {
			D preloaded = compatiblePreloaded();
			preloaded.requiredReserveBytes = 1025;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::INSUFFICIENT_RAM);
		});
	});

	context("duplicate section IDs", _ {
		it("ignores duplicate source IDs", _ {
			D preloaded = compatiblePreloaded();
			preloaded.occupiedSectionIds = {5, 0, 0, 2};
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(true);
			expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
		});

		it("ignores duplicate target IDs", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {4, 4, 5, 5, 6, 7, 8, 9, 10, 11};
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(true);
			expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
		});

		it("counts duplicate target IDs only once when checking the space", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {4, 4, 5, 5, 6, 6};
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(true);
			expect(plan.sectionMapping).to_equal(std::vector<M>{{0, 4}, {2, 5}, {5, 6}});
		});

		it("rejects when duplicates leave too few unique targets", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {4, 4, 5, 5};
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::SECTION_SPACE_EXHAUSTED);
		});

		it("rejects when duplicate sources exceed the unique targets", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {4, 4, 5};
			D preloaded = compatiblePreloaded();
			preloaded.occupiedSectionIds = {0, 0, 2, 5, 5};
			CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::SECTION_SPACE_EXHAUSTED);
		});
	});

	context("check priority", _ {
		it("reports session mode before arrangement playback", _ {
			D current = compatibleCurrent();
			current.sessionMode = false;
			current.arrangementPlaybackActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::NOT_SESSION_MODE);
		});

		it("reports arrangement playback before recording", _ {
			D current = compatibleCurrent();
			current.arrangementPlaybackActive = true;
			current.recordingActive = true;
			CrossloadPlan plan = buildCrossloadPlan(current, compatiblePreloaded());
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::ARRANGEMENT_PLAYBACK_ACTIVE);
		});

		it("reports recording before tick magnitude", _ {
			D current = compatibleCurrent();
			current.recordingActive = true;
			D preloaded = compatiblePreloaded();
			preloaded.insideWorldTickMagnitude = 16;
			CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::RECORDING_OR_OVERDUB_ACTIVE);
		});

		it("reports tick magnitude before session layout", _ {
			D preloaded = compatiblePreloaded();
			preloaded.insideWorldTickMagnitude = 16;
			preloaded.sessionLayout = L::ROWS;
			CrossloadPlan plan = buildCrossloadPlan(compatibleCurrent(), preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::TICK_MAGNITUDE_MISMATCH);
		});

		it("reports session layout before section space", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {};
			D preloaded = compatiblePreloaded();
			preloaded.sessionLayout = L::ROWS;
			CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::SESSION_LAYOUT_MISMATCH);
		});

		it("reports section space before RAM reserve", _ {
			D current = compatibleCurrent();
			current.freeSectionIds = {4, 5};
			D preloaded = compatiblePreloaded();
			preloaded.requiredReserveBytes = 1025;
			CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::SECTION_SPACE_EXHAUSTED);
		});

		it("reports only the earliest failing check when several factors conflict", _ {
			D current = compatibleCurrent();
			current.sessionMode = false;
			D preloaded = compatiblePreloaded();
			preloaded.insideWorldTickMagnitude = 16;
			CrossloadPlan plan = buildCrossloadPlan(current, preloaded);
			expect(plan.accepted).to_equal(false);
			expect(plan.rejectReason).to_equal(R::NOT_SESSION_MODE);
		});
	});
});

CPPSPEC_SPEC(crossload_plan)
