#pragma once

#include <cstdint>

/// HW-12 (DESIGN-song-transition-mode.md 7.6, Nutzer-Entscheidung 2026-11-17): the
/// finish via long-press SAVE must never silently run into an
/// internal-RAM wall. The failure signature (archived sysex log
/// 2026-11-17): internal free at load time dropped to ~2 KiB, the finish
/// teardown then could not allocate new heads for the grafted tracks
/// (memory_region "-> FULL internal" + upstream
/// "setupNewPlayHead failed. Sticking with old"), which is audible as
/// crackle ("zzzt") during the tails. The finish is NOT rejected (user
/// decision): at a shortage the trigger only warns, so the user can
/// deactivate/delete old tracks and press again.
///
/// Only the INTERNAL region decides. Evidence from the archived device
/// session, per transition (internal / stealable free at preflight, finish
/// failures). The song names are anonymised (A-H); the mapping stays in the
/// author's working copy.
///   A->B   505 KiB / 64 MB -> 0
///   A->B   502 KiB / 46 MB -> 0
///   B->C   594 KiB / 46 MB -> 0
///   B->C   523 KiB / 44 MB -> 0
///   C->D   259 KiB / 44 MB -> 0
///   E->F   2.3 KiB / 20 MB -> 63   <- the "zzzt"
///   F->G   456 KiB / 10,7 MB -> 0
///   G->H   524 KiB / 47 KB -> 0
/// A large stealable region did NOT prevent the failure (20 MiB were free
/// and still unusable, because the playing songs hold it), and a nearly
/// empty stealable region did not cause one (47 KiB, clean finish). So a
/// combined "both low" rule would have missed the observed failure - it is
/// deliberately not used.
///
/// The internal threshold is a shortage heuristic, not a requirement model:
/// the broken transition sat at 2.3 KiB, the smallest healthy one at
/// 259 KiB, so 64 KiB separates them with a 4x margin.
namespace crossload {

/// Internal-RAM free bytes below which a finish can plausibly hit the
/// allocation wall (teardown + post-finish streaming still need internal
/// blocks).
constexpr uint32_t kFinishWarnIntFreeBytes = 64u * 1024u;

/// True if a long-press-SAVE finish should warn instead of arm, given the
/// current free bytes in the internal region. Pure function.
bool shouldWarnBeforeFinish(uint32_t intFreeBytes);

} // namespace crossload
