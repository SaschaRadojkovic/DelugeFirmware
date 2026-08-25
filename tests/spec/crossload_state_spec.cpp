#include "model/song/crossload_state.h"

#include "cppspec.hpp"

// clang-format off
describe crossload_state("CrossloadStateMachine", $ {
	using S = CrossloadState;

	it("starts in NONE", _ {
		CrossloadStateMachine machine;
		expect(machine.state()).to_equal(S::NONE);
	});

	context("from NONE", _ {
		it("rejects a transition to NONE", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::NONE)).to_equal(false);
			expect(machine.state()).to_equal(S::NONE);
		});
		it("accepts a transition to PREPARING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.state()).to_equal(S::PREPARING);
		});
		it("rejects a transition to OVERLAP", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::OVERLAP)).to_equal(false);
			expect(machine.state()).to_equal(S::NONE);
		});
		it("rejects a transition to COMPLETING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::COMPLETING)).to_equal(false);
			expect(machine.state()).to_equal(S::NONE);
		});
		it("rejects a transition to FAILED", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::FAILED)).to_equal(false);
			expect(machine.state()).to_equal(S::NONE);
		});
	});

	context("from PREPARING", _ {
		it("rejects a transition to NONE", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(false);
			expect(machine.state()).to_equal(S::PREPARING);
		});
		it("rejects a transition to PREPARING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::PREPARING)).to_equal(false);
			expect(machine.state()).to_equal(S::PREPARING);
		});
		it("accepts a transition to OVERLAP", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.state()).to_equal(S::OVERLAP);
		});
		it("rejects a transition to COMPLETING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(false);
			expect(machine.state()).to_equal(S::PREPARING);
		});
		it("accepts a transition to FAILED", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.state()).to_equal(S::FAILED);
		});
	});

	context("from OVERLAP", _ {
		it("rejects a transition to NONE", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(false);
			expect(machine.state()).to_equal(S::OVERLAP);
		});
		it("rejects a transition to PREPARING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::PREPARING)).to_equal(false);
			expect(machine.state()).to_equal(S::OVERLAP);
		});
		it("rejects a transition to OVERLAP", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(false);
			expect(machine.state()).to_equal(S::OVERLAP);
		});
		it("accepts a transition to COMPLETING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.state()).to_equal(S::COMPLETING);
		});
		it("rejects a transition to FAILED", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(false);
			expect(machine.state()).to_equal(S::OVERLAP);
		});
	});

	context("from COMPLETING", _ {
		it("accepts a transition to NONE", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(true);
			expect(machine.state()).to_equal(S::NONE);
		});
		it("rejects a transition to PREPARING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::PREPARING)).to_equal(false);
			expect(machine.state()).to_equal(S::COMPLETING);
		});
		it("rejects a transition to OVERLAP", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(false);
			expect(machine.state()).to_equal(S::COMPLETING);
		});
		it("rejects a transition to COMPLETING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(false);
			expect(machine.state()).to_equal(S::COMPLETING);
		});
		it("rejects a transition to FAILED", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(false);
			expect(machine.state()).to_equal(S::COMPLETING);
		});
	});

	context("from FAILED", _ {
		it("rejects a transition to NONE", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
		it("rejects a transition to PREPARING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::PREPARING)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
		it("rejects a transition to OVERLAP", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
		it("rejects a transition to COMPLETING", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
		it("rejects a transition to FAILED", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
	});

	context("sequences", _ {
		it("runs the full happy path and can start again", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::OVERLAP)).to_equal(true);
			expect(machine.transition(S::COMPLETING)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(true);
			// a new transition can be attempted after finishing
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.state()).to_equal(S::PREPARING);
		});

		it("stays in FAILED after the failure path", _ {
			CrossloadStateMachine machine;
			expect(machine.transition(S::PREPARING)).to_equal(true);
			expect(machine.transition(S::FAILED)).to_equal(true);
			expect(machine.transition(S::NONE)).to_equal(false);
			expect(machine.state()).to_equal(S::FAILED);
		});
	});
});

CPPSPEC_SPEC(crossload_state)
