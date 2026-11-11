#include "model/song/crossload_finish_ram.h"

#include "cppspec.hpp"

// clang-format off
describe crossload_finish_ram("CrossloadFinishRam (HW-12 warn-before-finish)", $ {

	it("does not warn on a healthy session (device-observed values)", _ {
		// Healthiest archived transitions: int_free 450 KiB..790 KiB,
		// stealable_free 10 MiB..64 MiB -> zero finish failures.
		expect(crossload::shouldWarnBeforeFinish(455796, 10690272)).to_equal(false);
		expect(crossload::shouldWarnBeforeFinish(531816, 51432)).to_equal(false); // stealable low, internal healthy
		expect(crossload::shouldWarnBeforeFinish(793280, 45990752)).to_equal(false);
	});

	it("warns only when BOTH regions are low", _ {
		// The "zzzt" transition had int_free=2332 at preflight (stealable was
		// still 11 MiB then and only decayed to 51 KiB later in the session).
		expect(crossload::shouldWarnBeforeFinish(2332, 11417056)).to_equal(false); // internal alone low -> can steal
		expect(crossload::shouldWarnBeforeFinish(2332, 51432)).to_equal(true);
		expect(crossload::shouldWarnBeforeFinish(0, 0)).to_equal(true);
	});

	it("warns just below both thresholds and stays silent at or above them", _ {
		expect(crossload::shouldWarnBeforeFinish(crossload::kFinishWarnIntFreeBytes - 1,
		                                         crossload::kFinishWarnStealableFreeBytes - 1)).to_equal(true);
		expect(crossload::shouldWarnBeforeFinish(crossload::kFinishWarnIntFreeBytes,
		                                         crossload::kFinishWarnStealableFreeBytes - 1)).to_equal(false);
		expect(crossload::shouldWarnBeforeFinish(crossload::kFinishWarnIntFreeBytes - 1,
		                                         crossload::kFinishWarnStealableFreeBytes)).to_equal(false);
	});
});

CPPSPEC_SPEC(crossload_finish_ram)
