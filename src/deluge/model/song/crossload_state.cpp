#include "model/song/crossload_state.h"

bool CrossloadStateMachine::transition(CrossloadState target) {
	bool legal = false;
	switch (state_) {
		case CrossloadState::NONE:
			legal = target == CrossloadState::PREPARING;
			break;
		case CrossloadState::PREPARING:
			legal = target == CrossloadState::OVERLAP || target == CrossloadState::FAILED;
			break;
		case CrossloadState::OVERLAP:
			legal = target == CrossloadState::COMPLETING;
			break;
		case CrossloadState::COMPLETING:
			legal = target == CrossloadState::NONE;
			break;
		case CrossloadState::FAILED:
			// FAILED is terminal: no transition out of it (DESIGN-song-transition-mode.md 3.3).
			break;
	}
	if (legal) {
		state_ = target;
	}
	return legal;
}
