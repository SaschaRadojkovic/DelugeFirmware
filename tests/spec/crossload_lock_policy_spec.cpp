#include "model/song/crossload_lock_policy.h"

#include "cppspec.hpp"

// clang-format off
describe crossload_lock_policy("CrossloadLockPolicy", $ {
	using S = CrossloadState;

	// Mirror identities standing in for production Output* / mirror
	// CrossloadOutput* pointers in the table tests.
	int legacyOutput = 0;
	int newOutput = 0;
	int otherOutput = 0;

	constexpr static CrossloadLockDecision kAllowed{true, true, true};
	constexpr static CrossloadLockDecision kBlocked{false, false, false};
	// COMPLETING, legacy track: ring out, but no launches, no new events.
	constexpr static CrossloadLockDecision kLegacyCompleting{false, true, false};
	// COMPLETING, activated new track: keeps playing, no launches.
	constexpr static CrossloadLockDecision kActivatedCompleting{false, true, true};

	it("defaults to a fully locked new track", _ {
		CrossloadTrackLocks locks;
		expect(locks.launchBlocked).to_equal(true);
		expect(locks.audioMuted).to_equal(true);
		expect(locks.nonAudioMuted).to_equal(true);
		expect(locks.isLegacyCrossload).to_equal(false);
		expect(locks == CrossloadTrackLocks::lockedNewTrack()).to_equal(true);
	});

	it("marks a legacy track as unlocked and marked", _ {
		CrossloadTrackLocks locks = CrossloadTrackLocks::legacyTrack();
		expect(locks.launchBlocked).to_equal(false);
		expect(locks.audioMuted).to_equal(false);
		expect(locks.nonAudioMuted).to_equal(false);
		expect(locks.isLegacyCrossload).to_equal(true);
	});

	context("evaluate in phases without crossload effects (NONE, PREPARING, FAILED)", _ {
		it("allows a locked new track entry", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(evaluateCrossloadTrack(S::NONE, &locks) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::PREPARING, &locks) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::FAILED, &locks) == kAllowed).to_equal(true);
		});
		it("allows a legacy entry", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::legacyTrack();
			expect(evaluateCrossloadTrack(S::NONE, &locks) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::PREPARING, &locks) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::FAILED, &locks) == kAllowed).to_equal(true);
		});
		it("allows an unregistered track", _ {
			expect(evaluateCrossloadTrack(S::NONE, nullptr) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::PREPARING, nullptr) == kAllowed).to_equal(true);
			expect(evaluateCrossloadTrack(S::FAILED, nullptr) == kAllowed).to_equal(true);
		});
	});

	context("evaluate in OVERLAP", _ {
		it("blocks a locked new track fully", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(evaluateCrossloadTrack(S::OVERLAP, &locks) == kBlocked).to_equal(true);
		});
		it("allows a legacy track fully", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::legacyTrack();
			expect(evaluateCrossloadTrack(S::OVERLAP, &locks) == kAllowed).to_equal(true);
		});
		it("allows an activated new track fully", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(true);
			expect(evaluateCrossloadTrack(S::OVERLAP, &locks) == kAllowed).to_equal(true);
		});
		it("blocks an unregistered track (fail-safe)", _ {
			expect(evaluateCrossloadTrack(S::OVERLAP, nullptr) == kBlocked).to_equal(true);
		});
		it("respects partially lifted locks without inventing launches", _ {
			// A wiring state between registration and activation (e.g. only
			// audio lifted) must never look fully activated: launch stays
			// blocked because launchBlocked is still set.
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			locks.audioMuted = false;
			CrossloadLockDecision decision = evaluateCrossloadTrack(S::OVERLAP, &locks);
			expect(decision.launchAllowed).to_equal(false);
			expect(decision.renderToMix).to_equal(true);
			expect(decision.nonAudioOutAllowed).to_equal(false);
		});
	});

	context("evaluate in COMPLETING", _ {
		it("lets a legacy track ring out without new events or launches", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::legacyTrack();
			expect(evaluateCrossloadTrack(S::COMPLETING, &locks) == kLegacyCompleting).to_equal(true);
		});
		it("keeps a locked new track blocked", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(evaluateCrossloadTrack(S::COMPLETING, &locks) == kBlocked).to_equal(true);
		});
		it("keeps an activated new track live but without launches", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(true);
			expect(evaluateCrossloadTrack(S::COMPLETING, &locks) == kActivatedCompleting).to_equal(true);
		});
		it("blocks an unregistered track (fail-safe)", _ {
			expect(evaluateCrossloadTrack(S::COMPLETING, nullptr) == kBlocked).to_equal(true);
		});
	});

	context("activation", _ {
		it("lifts all locks atomically in OVERLAP", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(true);
			expect(locks.launchBlocked).to_equal(false);
			expect(locks.audioMuted).to_equal(false);
			expect(locks.nonAudioMuted).to_equal(false);
			expect(locks.isLegacyCrossload).to_equal(false);
		});
		it("is idempotent", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(true);
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(true);
			expect(locks.launchBlocked).to_equal(false);
			expect(locks.audioMuted).to_equal(false);
			expect(locks.nonAudioMuted).to_equal(false);
			expect(locks.isLegacyCrossload).to_equal(false);
		});
		it("rejects legacy tracks in OVERLAP", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::legacyTrack();
			expect(activateCrossloadTrack(S::OVERLAP, locks)).to_equal(false);
			expect(locks == CrossloadTrackLocks::legacyTrack()).to_equal(true);
		});
		it("rejects every non-OVERLAP phase without changing the bits", _ {
			CrossloadTrackLocks locks = CrossloadTrackLocks::lockedNewTrack();
			expect(activateCrossloadTrack(S::NONE, locks)).to_equal(false);
			expect(activateCrossloadTrack(S::PREPARING, locks)).to_equal(false);
			expect(activateCrossloadTrack(S::COMPLETING, locks)).to_equal(false);
			expect(activateCrossloadTrack(S::FAILED, locks)).to_equal(false);
			expect(locks == CrossloadTrackLocks::lockedNewTrack()).to_equal(true);
		});
	});

	context("save lock", _ {
		it("blocks save in PREPARING, OVERLAP and COMPLETING", _ {
			expect(crossloadSaveBlocked(S::PREPARING)).to_equal(true);
			expect(crossloadSaveBlocked(S::OVERLAP)).to_equal(true);
			expect(crossloadSaveBlocked(S::COMPLETING)).to_equal(true);
		});
		it("allows save in NONE and FAILED", _ {
			expect(crossloadSaveBlocked(S::NONE)).to_equal(false);
			expect(crossloadSaveBlocked(S::FAILED)).to_equal(false);
		});
	});

	context("lock table", _ {
		it("round-trips a registered entry", _ {
			CrossloadLockTable table;
			table.reserve(2);
			expect(table.registerTrack(&legacyOutput, CrossloadTrackLocks::legacyTrack())).to_equal(true);
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			expect(table.size()).to_equal(2u);
			const CrossloadTrackLocks* found = table.lookup(&legacyOutput);
			expect(found != nullptr).to_equal(true);
			expect(*found == CrossloadTrackLocks::legacyTrack()).to_equal(true);
		});
		it("rejects duplicate registration and keeps the original entry", _ {
			CrossloadLockTable table;
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::legacyTrack())).to_equal(false);
			expect(table.size()).to_equal(1u);
			expect(*table.lookup(&newOutput) == CrossloadTrackLocks::lockedNewTrack()).to_equal(true);
		});
		it("rejects a nullptr key", _ {
			CrossloadLockTable table;
			expect(table.registerTrack(nullptr, CrossloadTrackLocks::lockedNewTrack())).to_equal(false);
			expect(table.size()).to_equal(0u);
		});
		it("returns nullptr for a missing key", _ {
			CrossloadLockTable table;
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			expect(table.lookup(&otherOutput) == nullptr).to_equal(true);
		});
		it("activates a registered track through the mutable lookup", _ {
			CrossloadLockTable table;
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			CrossloadTrackLocks* locks = table.lookup(&newOutput);
			expect(locks != nullptr).to_equal(true);
			expect(activateCrossloadTrack(S::OVERLAP, *locks)).to_equal(true);
			expect(table.lookup(&newOutput)->launchBlocked).to_equal(false);
			expect(table.lookup(&newOutput)->audioMuted).to_equal(false);
			expect(table.lookup(&newOutput)->nonAudioMuted).to_equal(false);
		});
		it("rejects legacy entries with stored lock bits", _ {
			CrossloadTrackLocks legacyLocked = CrossloadTrackLocks::legacyTrack();
			legacyLocked.launchBlocked = true;
			CrossloadTrackLocks legacyAudioMuted = CrossloadTrackLocks::legacyTrack();
			legacyAudioMuted.audioMuted = true;
			CrossloadTrackLocks legacyNonAudioMuted = CrossloadTrackLocks::legacyTrack();
			legacyNonAudioMuted.nonAudioMuted = true;
			CrossloadLockTable table;
			expect(table.registerTrack(&legacyOutput, legacyLocked)).to_equal(false);
			expect(table.registerTrack(&legacyOutput, legacyAudioMuted)).to_equal(false);
			expect(table.registerTrack(&legacyOutput, legacyNonAudioMuted)).to_equal(false);
			expect(table.size()).to_equal(0u);
		});
		it("grows beyond the reserved capacity (registration stays pre-commit)", _ {
			CrossloadLockTable table;
			table.reserve(1);
			expect(table.registerTrack(&legacyOutput, CrossloadTrackLocks::legacyTrack())).to_equal(true);
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			expect(table.size()).to_equal(2u);
		});
		it("clears all entries", _ {
			CrossloadLockTable table;
			expect(table.registerTrack(&newOutput, CrossloadTrackLocks::lockedNewTrack())).to_equal(true);
			table.clear();
			expect(table.size()).to_equal(0u);
			expect(table.lookup(&newOutput) == nullptr).to_equal(true);
		});
	});
});

CPPSPEC_SPEC(crossload_lock_policy)
