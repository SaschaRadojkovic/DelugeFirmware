#pragma once

/// Runtime state of one Song Transition Mode crossload.
/// The semantics are frozen in DESIGN-song-transition-mode.md (D0). This state machine is
/// deliberately independent of hardware, UI and production transfers: it only
/// tracks which phase a crossload is in and which phase changes are legal.
enum class CrossloadState {
	/// No crossload in progress.
	NONE,
	/// Read-only preflight and quiesce in progress (phases A/B). No mutation has happened yet.
	PREPARING,
	/// The graft has been committed. Legacy and new tracks coexist in one Song.
	OVERLAP,
	/// Manual finish in progress at a quantization boundary.
	COMPLETING,
	/// Preflight or quiesce failed. No mutation happened, so the hard swap remains available.
	FAILED,
};

class CrossloadStateMachine {
public:
	/// The machine always starts in CrossloadState::NONE.
	CrossloadStateMachine() = default;

	/**
	 * @brief Attempt to transition to the target state.
	 *
	 * @return true if the transition is legal and was applied, false if it was rejected.
	 *         A rejected transition leaves the current state unchanged.
	 *
	 * Legal transitions:
	 *   - NONE -> PREPARING: preflight starts
	 *   - PREPARING -> OVERLAP: no-fail commit succeeded
	 *   - PREPARING -> FAILED: preflight/quiesce error (no mutation happened)
	 *   - OVERLAP -> COMPLETING: manual "Transition finish"
	 *   - COMPLETING -> NONE: finish complete, crossload flags cleared
	 *
	 * Everything else is rejected, in particular:
	 *   - a transition to the current state
	 *   - OVERLAP or COMPLETING -> FAILED: a failure after the commit has started is a
	 *     program error, not a representable state (DESIGN-song-transition-mode.md 4.4)
	 *   - OVERLAP -> NONE: finishing must go through COMPLETING
	 *   - any transition out of COMPLETING other than to NONE: no rollback
	 *   - any transition out of FAILED: FAILED is terminal (DESIGN-song-transition-mode.md 3.3)
	 */
	bool transition(CrossloadState target);

	/// The current state.
	CrossloadState state() const { return state_; }

private:
	CrossloadState state_ = CrossloadState::NONE;
};
