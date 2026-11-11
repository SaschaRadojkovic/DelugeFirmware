#include "model/song/crossload_finish_ram.h"

namespace crossload {

bool shouldWarnBeforeFinish(uint32_t intFreeBytes, uint32_t stealableFreeBytes) {
	return intFreeBytes < kFinishWarnIntFreeBytes && stealableFreeBytes < kFinishWarnStealableFreeBytes;
}

} // namespace crossload
