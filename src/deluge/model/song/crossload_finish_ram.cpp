#include "model/song/crossload_finish_ram.h"

namespace crossload {

bool shouldWarnBeforeFinish(uint32_t intFreeBytes) {
	return intFreeBytes < kFinishWarnIntFreeBytes;
}

} // namespace crossload
