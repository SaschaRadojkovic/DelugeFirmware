#pragma once

#include <cstdint>

/// HW-12 (DESIGN-dj-mode.md 7.6, Nutzer-Entscheidung 2026-11-17): the
/// finish via long-press SAVE must never silently run into an
/// internal-RAM wall. The failure signature (archived sysex log
/// 2026-11-17): internal free at load time dropped to ~2 KiB, the finish
/// teardown then could not allocate new-head clusters for the grafted
/// tracks (memory_region "-> FULL internal" + upstream
/// "setupNewPlayHead failed. Sticking with old"), which is audible as
/// crackle ("zzzt") during the tails. The finish is NOT rejected (user
/// decision): at a shortage the trigger only warns, so the user can
/// deactivate/delete old tracks and press again.
///
/// Heuristic thresholds, derived from the archived device session (all
/// healthy transitions had int_free >= ~450 KiB and stealable_free
/// >= ~10 MiB at preflight; the broken one had 2 KiB / 51 KiB): warn
/// when BOTH regions are clearly below any healthy session at finish
/// time. This is a shortage heuristic, not a precise requirement model.
namespace crossload {

/// Internal-RAM free bytes below which a finish can plausibly hit the
/// cluster-allocation wall (teardown + post-finish sample streaming
/// still need internal blocks).
constexpr uint32_t kFinishWarnIntFreeBytes = 512u * 1024u;

/// Stealable-region free bytes below which there is also no realistic
/// fallback for the finish's allocations.
constexpr uint32_t kFinishWarnStealableFreeBytes = 4u * 1024u * 1024u;

/// True if a long-press-SAVE finish should warn instead of arm, given
/// the current free bytes in the internal and stealable regions.
/// Warns only while BOTH are low (healthy sessions always have enough
/// in at least one). Pure function - no allocator access.
bool shouldWarnBeforeFinish(uint32_t intFreeBytes, uint32_t stealableFreeBytes);

} // namespace crossload
