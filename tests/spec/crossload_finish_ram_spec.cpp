#include "model/song/crossload_finish_ram.h"

#include "cppspec.hpp"

// clang-format off
describe crossload_finish_ram("CrossloadFinishRam (HW-12 warn-before-finish)", $ {

	it("does not warn at the internal values of healthy transitions", _ {
		// Every clean transition in the archived device session, lowest first:
		// 259 KiB (transition C->D) up to 594 KiB (B->C).
		expect(crossload::shouldWarnBeforeFinish(259280)).to_equal(false);
		expect(crossload::shouldWarnBeforeFinish(455796)).to_equal(false);
		expect(crossload::shouldWarnBeforeFinish(524400)).to_equal(false);
		expect(crossload::shouldWarnBeforeFinish(594448)).to_equal(false);
	});

	it("warns at the internal value of the crackling transition", _ {
		// The failing transition (E->F): int_free=2332 with 20 MiB
		// still "free" in the stealable region, and 63 new-head failures.
		expect(crossload::shouldWarnBeforeFinish(2332)).to_equal(true);
		expect(crossload::shouldWarnBeforeFinish(0)).to_equal(true);
	});

	it("warns just below the threshold and stays silent at or above it", _ {
		expect(crossload::shouldWarnBeforeFinish(crossload::kFinishWarnIntFreeBytes - 1)).to_equal(true);
		expect(crossload::shouldWarnBeforeFinish(crossload::kFinishWarnIntFreeBytes)).to_equal(false);
	});
});

CPPSPEC_SPEC(crossload_finish_ram)
