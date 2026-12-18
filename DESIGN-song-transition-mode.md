# Song Transition Mode — technically robust implementation plan

**Goal:** during a live performance a new project is prepared without
immediately cutting off the still-playing tracks of the old project. The new
project is transferred into the single active `Song`, initially fully
locked/silent, and activated track by track. After the legacy tracks end, the
transition is finished in a controlled way.

**Base:** written against the Deluge Community Firmware 1.3.0 beta line; this
branch is based on the `v1.3.0` tag.

**Status:** implemented on this branch. The document below is the plan as it
was executed; deviations and follow-ups are tracked as issues in this repo.

---

## 1. V1 scope

### Must work

- session mode only
- one `currentSong`; no parallel rendering of two songs
- existing preloading via `preLoadedSong`
- after the graft, only actually needed old tracks remain as legacy
- all new tracks start launch-locked and fully silent
- audio, MIDI and gate output of new tracks stays off until activation
- new tracks can be enabled individually and started quantized
- completion only manually via "transition finish"; no auto-finish in V1
- controlled hard swap when the preflight cannot safely allow the graft
- saving during `OVERLAP` is locked in V1

### Not part of V1

- arrangement playback during the transition; the new song's stored
  arrangement data must nevertheless be preserved unchanged
- two independent tempi/clocks at the same time
- saving a half-finished hybrid song
- undo across the graft boundary
- seamless migration of arbitrarily incompatible tick magnitudes or song layouts
- automatic merging of all section, macro and global-FX semantics

### Go/No-Go

Before any UI work, an ownership/state-machine spike must prove that objects
can be transferred out of `preLoadedSong` into `currentSong` without
double-free, dangling pointers or real-time interruption, and that the source
container can then be safely destroyed.

---

## 2. Verified current state

- While playing, the new project is loaded into a separate `preLoadedSong`
  (`src/deluge/gui/ui/load/load_song_ui.cpp:393-410`).
- Existing samples are reused, crucial samples are prioritized, then further
  samples are loaded
  (`load_song_ui.cpp:441-503`, `Song::loadCrucialSamplesOnly()` in
  `src/deluge/model/song/song.cpp:2414`).
- The swap is prepared quantized via `Session::armForSongSwap()`
  (`src/deluge/playback/mode/session.cpp:1564`).
- Today's swap is a full container change:
  `currentSong = preLoadedSong; preLoadedSong = nullptr`
  (`src/deluge/playback/playback_handler.cpp:1498-1500`).
- Before/after it, important global states are cleared or set anew:
  - MIDI/gate stop: `playback_handler.cpp:1491`
  - end all voices: `playback_handler.cpp:1496`
  - clear MIDI-follow clip pointers: `playback_handler.cpp:1497`
  - take over the new song's MIDI programs and reverb:
    `playback_handler.cpp:1503-1504`
- `Song` owns several interdependent structures:
  - `sessionClips`, `arrangementOnlyClips`
  - `firstOutput`, `firstHibernatingInstrument`
  - `backedUpParamManagers`
  (`src/deluge/model/song/song.h:190-197`).
- The `Song` destructor destroys clips, backup param managers, outputs and
  hibernated instruments (`src/deluge/model/song/song.cpp:205-234`).
- Audio is mixed via the output list in `Song::renderAudio()`
  (`song.cpp:2475-2502`). MIDI/gate lifecycles, however, are not fully inside
  this audio mix path.

**Conclusion:** the existing preload/swap basis is valuable. Grafting, though,
is an ownership transaction across several subsystems, not just chaining two
lists.

---

## 3. Binding V1 semantics

### 3.1 One song and one time basis

During `OVERLAP` the existing `currentSong` remains the active container. The
following global states stay those of the old song until completion:

- tempo and `insideWorldTickMagnitude`
- swing
- key/scale
- global FX, reverb and master parameters
- session clock and quantization

New clips, once activated, run in this old time basis. V1 does not run two
tempi at the same time.

### 3.2 Compatibility rule

The preflight compares at least:

- session vs. arrangement mode
- `insideWorldTickMagnitude`
- session layout
- available section IDs
- running recording/overdub states
- RAM reserve for plan, lists and needed samples

For V1:

- running arrangement playback or active arrangement recording → no graft,
  hard swap or an understandable rejection
- the new song's stored arrangement clips/instances are transferred but stay
  inactive during `OVERLAP` and are available only after finish
- different `insideWorldTickMagnitude` → no graft as long as no separately
  tested normalization exists
- section conflicts are resolved before the commit via a deterministic mapping
  table onto free IDs; if there is not enough room, no graft
- different tempi are allowed because during `OVERLAP` the old tempo applies.
  At completion the new tempo is only taken over at a defined quantization
  boundary; "keep tempo" uses the existing preserve-tempo decision

This conservative rule is better than a silent, musically wrong conversion.

### 3.3 Track states

```cpp
CrossloadState: NONE -> PREPARING -> OVERLAP -> COMPLETING -> NONE
                              \-> FAILED
```

A transferred new output has at least one runtime state that bundles these
effects:

- `launchBlocked`: session launch and tick start are locked
- `audioMuted`: output is not rendered into the audio mix
- `nonAudioMuted`: MIDI/gate note-on and corresponding arp/tick output are
  locked; largely moot anyway since no new note may start before activation
- `isLegacyCrossload`: marks only retained old outputs

Whether these bits live directly in `Output` or are managed via a central
`CrossloadState` table is decided by the ownership spike. What matters is one
single policy function instead of diverging checks.

**Activating a new track:** lifts the locks atomically and schedules the clip
via the existing session quantization path. "Just don't mix the audio" is not
enough.

### 3.4 Completion

Completion happens exclusively explicitly via "transition finish". V1 has no
auto-finish.

Further binding rules:

- New tracks explicitly activated during `OVERLAP` keep their current
  live/activation state at completion; they are not reset to the new song's
  saved state.
- After a manual finish, legacy audio tails may ring out for at most 2 seconds
  without new legacy events and are then force-stopped. The legacy render
  objects needed for this stay alive until tail end or forced stop and are not
  freed earlier. MIDI/gate cleanup stays controlled.
- There is no product-side OVERLAP timeout. Long overlaps are tested later on
  hardware/stability. SAVE stays locked. Optionally deleting unused tracks
  before the load, or letting the tails ring out before finish, are not
  prerequisites.

At a quantization boundary:

1. Stop legacy MIDI/gate cleanly.
2. End legacy voices/tails: at most 2 seconds of ring-out without new legacy
   events, then forced stop; the needed legacy render objects stay alive until
   then. V1 guarantees no infinite FX tails.
3. Delete legacy clips, outputs and their backup param managers.
4. Take over the staged global state of the new song: tempo per preserve rule,
   swing, key, global FX/reverb, name and `dirPath`.
5. Validate MIDI-follow/UI/recorder references and send the new MIDI PGs.
6. Remove crossload flags and set state to `NONE`.
7. Only now allow saving again.

---

## 4. Ownership model

### 4.1 Invariants

During and after the graft the following must always hold:

1. Every `Clip` and `Output` object has exactly one `Song` container.
2. Every clip refers to an output that lives in the same target song.
3. `activeClip` and all `clipInstances` only point at live clips.
4. Hibernation lists and `backedUpParamManagers` contain no objects the source
   song will still destroy.
5. After a successful transfer, all moved structures are empty or explicitly
   detached in `preLoadedSong` before its destructor runs.
6. UI, MIDI follow, recorder, action logger and playback scheduler hold no
   pointers to deleted objects.
7. After the commit, no normal error path may need heap allocation.

### 4.2 No direct `memcpy`/list splice without an adapter

Each owning structure needs explicit transfer operations:

- extract/insert session clips
- fully transfer the new song's arrangement clips and output `clipInstances`,
  but keep them away from playback and UI activation during `OVERLAP`
- detach outputs from the source list and insert into the target list
- set output `activeClip` and `inValidState` to a locked session state or a
  defined inactive state; no arrangement clip may become active accidentally
  through the graft
- transfer hibernating instruments or handle them by an explicit, lossless rule
- transfer backup param managers together with their mod controllables/clips
- after transfer, verify all clip instances point at live clips
- re-validate recording/monitoring references

The transfer operation must empty the source side so that the existing
`Song::~Song()` does not free the moved objects.

### 4.3 Transaction

#### Phase A — read-only preflight

Produces a `CrossloadPlan` without mutation:

- legacy outputs to keep/delete
- new outputs/clips and needed reserve
- section mapping
- hibernation/backup-param-manager plan
- global states to be staged until completion
- list of all references that must be invalidated or re-routed

All allocations that could possibly fail happen here.

#### Phase B — quiesce

At a session quantization boundary:

- accept no new launch/record action
- clear the action logger consistent with existing swap behavior
- controlled detach of affected recorder/UI pointers
- audio/playback code sees either the state before or after the commit, never
  half-moved lists

The concrete critical section must stay short; destruction and SD work must not
run uncontrolled in the audio hot path.

#### Phase C — no-fail commit

- detach unneeded old objects per the pre-verified plan
- transfer the new ownership structures
- initialize new outputs in locked/muted state
- take over staged new global state into `CrossloadState`
- detach `preLoadedSong` from all transferred objects
- set state to `OVERLAP`

After phase C begins, no error due to missing memory may occur.

#### Phase D — destroy source and validate

- destroy the source song only after invariant checks
- debug build counts clips/outputs before and after transfer
- pointer/ownership checks before returning to the normal UI state

### 4.4 Fallback

- Error in phase A/B: no mutation; today's hard swap remains available.
- An error after the no-fail commit has begun is a program error and must not
  be papered over with a second, half-defined swap. The debug build stops with
  a diagnostic invariant; release uses only operations fully verified before.

### 4.5 Ownership/reference inventory (D2)

This inventory is the basis for the detach/adopt operations (4.2) and the
narrow transfer seam `src/deluge/model/song/crossload_transfer.{h,cpp}`
(8/D2). All entries are verified facts of the 1.3.0 beta base; open points are
explicitly marked.

#### Owning song structures

| Structure | Type | Location | Ownership/consequence |
|---|---|---|---|
| `sessionClips` | `ClipArray` (ResizeablePointerArray) | `song.h:190`, `clip_array.h:24-30` | ordered `Clip*`; `Song::~Song` deletes each clip (`song.cpp:208-215`) |
| `arrangementOnlyClips` | `ClipArray` | `song.h:191` | same (`song.cpp:217-223`) |
| `firstOutput` | `Output*`, singly linked via `Output::next` | `song.h:193`, `output.h:94` | output list; `Song::deleteAllOutputs` (`song.cpp:289-304`) |
| `firstHibernatingInstrument` | `Instrument*`, singly linked | `song.h:194-195` | hibernated instruments, all with `inValidState == false` (`song.h:195`, `song.cpp:3594-3600`); destruction via `deleteAllOutputs` (`song.cpp:234`) |
| `backedUpParamManagers` | `OrderedResizeableArrayWithMultiWordKey`, key = `(modControllable, clip)` | `song.h:197`, `song.cpp:3856-3861` | `BackedUpParamManager` values (`song.h:80-84`) with own `ParamManager` payload; `deleteAllBackedUpParamManagers` (`song.cpp:306-316`, `song.cpp:231`) |
| `hibernatingMIDIInstrument` | `MIDIInstrument*` | `song.h:246` | separate slot for a hibernated MIDI instrument, **mutually exclusive** with the hibernation list (see open points); `deleteHibernatingMIDIInstrument` (`song.cpp:236`) |
| `globalEffectable` | `GlobalEffectableForSong` (is a `ModControllableAudio`) | `song.h:188`, `global_effectable.h:27` | **open:** not passed by any verified `backUpParamManager` call site (see backup-param-manager call sites); whether backup entries can refer to it is not evidenced |

#### Clip references

- `Clip::output` — every clip points at its output (`clip.h:163`, `claimOutput` `clip.h:106`).
- `Output::activeClip` — protected (`output.h:235`); set/detached via `setActiveClip`/`detachActiveClip` (`output.cpp:70-89`); `renderAudio` only renders outputs with `inValidState` (`song.cpp:2492`).
- `Output::clipInstances` — `ClipInstanceVector` (`output.h:88`); `ClipInstance::clip` (`clip_instance.h:36`); `Song::outputClipInstanceListIsCurrentlyInvalid` marks the lists invalid during `replaceInstrument` (`song.h:248`).
- `Song::syncScalingClip` (`song.h:283`), `Song::currentClip`/`previousClip` (`song.h:470-471`), `Song::sessionMacros[8]` with `SessionMacro {kind, clip, output, section}` (`song.h:96-103`, `song.h:259`) — song-internal clip/output references.

#### Output references

- `Output::recorder` (`SampleRecorder*`, `output.h:236`) and `Output::outputRecordingThisOutput` (`output.h:234`); `Song::clearRecordingFromReferencesTo` (`song.cpp:3556-3562`); `deleteAllOutputs` clears recording references before every free (`song.cpp:298`); `Song::deleteOutput` additionally clears `sessionMacros` and the output's backup entries (`song.cpp:3564-3577`).
- `SampleRecorder::removeFromOutput()` (`sample_recorder.h:66-74`).

#### External references (outside Song)

| Reference | Location | Behavior in today's swap |
|---|---|---|
| MIDI follow: `clipForLastNoteReceived[128]` | `midi_follow.cpp:712` | `MidiFollow::clearStoredClips()` (`midi_follow.cpp:716-720`) is called in `doSongSwap` (`playback_handler.cpp:1497`); `MidiFollow::removeClip()` (`midi_follow.cpp:725-729`) on clip deletion |
| Action logger: `Action* firstAction[2]`, actions hold clip/output chains | `action_logger.h:60` | today's swap discards the history (section 6) |
| Playback scheduler: `Session::launchEventAtSwungTickCount`, `numRepeatsTilLaunch`, `currentArmedLaunchLengthForOneRepeat` | `session.h:102-104` | `scheduleLaunchTiming` (`session.h:43`, `session.cpp:759`), `scheduleFillEvent(Clip*, ...)` (`session.h:45`); the swap is prepared quantized via `Session::armForSongSwap` (`session.cpp:1564-1590`) and re-initialized via `endPlayback`/`setupPlayback` |
| UI: `LoadSongUI::deletedPartsOfOldSong` | `load_song_ui.h:39` | set in `doSongSwap` (`playback_handler.cpp:1501`) |
| UI views hold `Clip*`/`Output*` | `arranger_view.h:90,101`, `view.h:114` (`instrumentPressedForMIDILearn`), `context_menu/clip_settings/clip_settings.h:35`, `ui/rename/rename_clip_ui.h:27`, `ui/rename/rename_output_ui.h:29`, `ui/load/load_instrument_preset_ui.h:96-97`, `ui/browser/slot_browser.h:46` | UI is torn down/rebuilt after the swap (D3 quiesce) |
| Globals `currentSong`/`preLoadedSong` | `song.h:484-485` | swap at `playback_handler.cpp:1498-1500` |

#### Backup-param-manager call sites (verified)

All active production call sites of `Song::backUpParamManager` (definition
`song.cpp:3848`, declaration `song.h:302`), inventorised via a full search of
`src/deluge`:

| Category (inherits `ModControllableAudio`) | Call sites (path:line) |
|---|---|
| `Sound` (`sound.h:71`) | `sound.cpp:3252` (`this`) |
| `SoundDrum` (`sound_drum.h:28`, `final : Sound, Drum`) | `instrument_clip_view.cpp:5513`, `slicer.cpp:708`, `sample_browser.cpp:1986`, `instrument_clip.cpp:2126`, `note_row.cpp:3727` |
| `Kit` (`kit.h:34`, `final : Instrument, GlobalEffectableForClip`) | `kit.cpp:337` (`this`), `storage_manager.cpp:385` (cast) |
| `AudioOutput` (`audio_output.h:37`, `final : Output, GlobalEffectableForClip`) | `audio_output.cpp:370` (`this`) |
| `Output` via `toModControllable()` (`output.h:130` returns `nullptr` by default, `audio_output.h:59` returns `this`) | `instrument_clip.cpp:2229`, `audio_clip.cpp:935`, `audio_clip.cpp:951`, `song.cpp:2196`, `song.cpp:5167`, `instrument_clip_minder.cpp:235` |

Note: `note_row.cpp:3709` sits in a commented-out block (`setDrumToNull`) and
is not an active call site.

**Open:** the song's `globalEffectable` (`song.h:188`) is passed to
`backUpParamManager` by no verified call site; the earlier assumption that
backup entries could refer to it is therefore not evidenced. The D3 wiring
must re-validate the `modControllable` references of the transferred entries
regardless.

#### Cross-references (who points at whom)

- Song → clip: clip arrays (`song.h:190-191`), `syncScalingClip`/`currentClip`/`previousClip` (`song.h:283,470-471`), `sessionMacros` (`song.h:259`).
- Song → output: `firstOutput` (`song.h:193`), `firstHibernatingInstrument` (`song.h:194-195`), `hibernatingMIDIInstrument` (`song.h:246`), `sessionMacros` (`song.h:259`).
- Clip → output: `clip.h:163`.
- Output → clip: `activeClip` (`output.h:235`), `clipInstances` (`output.h:88` → `clip_instance.h:36`).
- BackedUpParamManager → ModControllableAudio + clip: `song.h:80-84`; verified categories of the `modControllable` reference (see backup-param-manager call sites): `Sound`, `SoundDrum`, `Kit`, `AudioOutput` and `Output` via `toModControllable()` — not necessarily an output. A reference to the song's `globalEffectable` is evidenced by no call site (open).
- Instrument (output) → hibernation list: `next` + `inValidState == false` (`song.cpp:3594-3600`).
- AudioOutput → recorder: `output.h:236`, `output.h:234`.
- External → clip/output: MIDI follow (`midi_follow.cpp:712`), action logger (`action_logger.h:60`), session scheduler (`session.h:102-104`), UI views (see above).

#### Transfer seam (8/D2)

Since the production `Song` is not built by the host test tree (section 9),
the detach/adopt operations live in a narrow seam
`src/deluge/model/song/crossload_transfer.{h,cpp}` with minimal node types
that mirror the ownership shape of the production structures exactly (each
type documents the production type it mirrors). The prepare step (phase A)
reserves all snapshots and target/rollback capacities and rejects an already
occupied target MIDI slot (`TARGET_MIDI_SLOT_OCCUPIED`) before anything is
reserved or mutated (4.4). The commit (phase C) is allocation-free: it only
writes into the prepared buffers and pre-reserved capacities, attaches output
lists via pre-reserved tail pointers and, on abort, rolls back every stage
already applied so both songs remain exactly in their initial state. The seam
empties the source side and adopts outputs into the defined inactive state
(`activeClip == nullptr`, `inValidState == false`). The production wiring that
drives the real song structures through the seam is D3.

#### Open points

- `Output::recorder`: not modelled in the seam. The preflight already rejects
  active recordings (`crossload_plan.h`); D3 must nevertheless quiesce
  recording before the transfer (phase B).
- `Song::syncScalingClip`/`currentClip`/`previousClip`/`sessionMacros` and
  `outputClipInstanceListIsCurrentlyInvalid`: song-internal references; D3 must
  reset/empty them at commit (not modelled in the seam).
- `hibernatingMIDIInstrument` (`song.h:246`): separate slot for a hibernated
  MIDI instrument, **mutually exclusive** with the hibernation list:
  `Song::moveInstrumentToHibernationList` (`song.cpp:3579-3592`) branches on
  `OutputType::MIDI_OUT` to `setHibernatingMIDIInstrument` (`song.cpp:3587`),
  otherwise to `addInstrumentToHibernationList` (`song.cpp:3590`). The object
  is therefore NOT additionally in the hibernation list. The seam transfers
  the slot as its own commit stage with its own counting, invariant check and
  destruction; if the target slot is already occupied, prepare rejects
  (`TARGET_MIDI_SLOT_OCCUPIED`). The D3 wiring must empty the slot or re-point
  it at commit.
- `BackedUpParamManager::modControllable`: opaque in the seam
  (`ModControllableAudio*` is a `Sound`, `SoundDrum`, `Kit`, `AudioOutput` or
  `Output` via `toModControllable()` — see backup-param-manager call sites;
  not a song-list object). Whether entries can point at the source song's
  `globalEffectable` is not evidenced (open); D3 must re-validate the
  `modControllable` references of the transferred entries. The seam only
  checks the entry's `clip` pointer.
- `ParamManager` payload transfer: the seam models the payload as a pointer;
  the real move (`stealParamCollectionsFrom`, `param_manager.h`) is D3 wiring.
- `Song::paramManager` (timeline-counter basis, `timeline_counter.h:51`):
  not part of the transfer — during `OVERLAP` the old song's global state
  remains in effect (3.1).
- Audio-engine voices are not a song structure; today's swap kills them
  (`playback_handler.cpp:1496`) — D3.

---

## 5. Memory strategy

The old assumption "RAM peak is automatically equal or better" is a hypothesis
to be measured.

To consider:

- the existing loader already holds old and new song in parallel temporarily
- the graft additionally needs plan/mapping/list reserve
- legacy voices and their samples stay alive longer
- new samples may be fully loaded at the same time
- hibernation and backup-param-manager structures must be merged
- fragmentation can block an allocation despite enough total memory

V1 therefore requires:

- a conservative minimum reserve before phase B
- all transfer/mapping allocations in the preflight
- telemetry for largest free block and total memory before/after graft
- hard swap before any old track is deleted, if the reserve is missing

---

## 6. Saving, loading and undo

### V1 decision

- `PREPARING`, `OVERLAP` and `COMPLETING`: saving locked, with a clear message
- runtime flags are not serialized
- after successful completion the new song is a normal song and may be saved
- the new project's name and `dirPath` only officially take effect at
  completion; during `OVERLAP` they sit in the staged state
- undo history is cleared at commit, matching the hard project boundary of the
  existing swap

This prevents a song file that contains legacy and new tracks but lost the
runtime flags needed to interpret it.

---

## 7. UI workflow V1

1. The setting is opt-in.
2. LOAD during session playback loads into `preLoadedSong` as before.
3. The preflight rejects on incompatibility/fallback and shows the concrete
   reason (on tick-magnitude mismatch with both values, e.g. "2 ≠ 3").
   The dialog is confirmed with SELECT, then the normal hard swap runs.
   No cancelling: after load start, old parts are already culled/unloaded
   (architecturally no clean way back — verified on hardware 2026-10-07).
   Stop + normal LOAD always remains the free path.
   (History note: this reject dialog was implemented (528ffa7) and later
   removed by decision (1163b61): rejections now fall back to the normal hard
   swap silently, as described in SONG-TRANSITION-MODE.md; the KREIS folder
   sort makes the dialog obsolete.)
4. After graft:
   - legacy tracks clearly marked
   - new locked tracks dimmed with mute/lock state
   - popup "Transition ready"
5. Selecting/activating a new track lifts its policy lock and schedules its
   start quantized.
6. `Transition finish` is always available; V1 has no auto-finish.
7. Completion confirms "New song active".
8. SAVE during overlap explains that the finish must happen first.
9. 7-segment devices show state-dependent four-character codes: `PrEP`,
   `ovEr`, `FInI`, `FAIL`. Glyph readability must be validated before the
   UI implementation.

UI colors alone are never the source of state; they only visualize the central
crossload policy.

---

## 8. Milestones

### D0 — semantics and invariants freeze (done)

**Status:** done. At the time of writing, D1/D2 and any implementation had not
started.

**Deliverables**
- final V1 rules for active legacy tracks, track activation, finish,
  preserve-tempo and fallback
- complete reference/ownership list
- documented conditions under which grafting is rejected

**Exit**
- no open decision about what happens on tempo/magnitude/section conflict
- save and undo rule confirmed

**Stop**
- no transfer implementation while these rules are open

### D1 — testable `CrossloadPlan` and state machine

**Deliverables**
- planning and state logic separated from hardware/UI
- section mapping, compatibility checks and state transitions
- no production transfers in the first step

**Tests/evidence**
- host unit tests for successful and rejected plans
- property/boundary tests for section mapping and state changes
- never the heavily simplified test `Song` as proof of ownership

**Exit**
- every preflight reason is deterministic and testable

### D2 — ownership transfer spike

**Deliverables**
- explicit detach/adopt operations for clips, outputs, hibernation and backup
  param managers
- debug invariants and counters
- artificial abort before commit proves an unchanged initial state

**Tests/evidence**
- small production-near integration fixtures or an extracted ownership adapter
- sanitizer host tests as far as the firmware types can be made host-buildable
- firmware/QEMU testing only as an addition; QEMU does not prove audio continuity

**Exit**
- source song can be destroyed after transfer without double-free
- target song can then be fully destroyed
- no lost/duplicated clip or output

**Stop/fallback**
- if the production `Song` cannot sensibly be isolated for testing, first
  create a narrow transfer seam; do not improvise directly in `doSongSwap()`

### D3 — session integration and full mute

**Deliverables**
- graft at a quantized boundary
- audio, MIDI and gate locks via one central policy
- track activation via the existing launch path
- recorder/MIDI-follow/UI/action-logger cleanup

**Tests/evidence**
- new audio/MIDI/gate tracks produce no output whatsoever before activation
- legacy tracks keep running without a restart
- repeated activation is idempotent
- hard swap stays intact on a rejected preflight

**Exit**
- complete flow via debug trigger on hardware
- no audible gap outside the agreed quantization boundary

### D4 — completion and global states

**Deliverables**
- manual finish (V1 has no auto-finish)
- controlled takeover of tempo, swing, key, global FX/reverb, name/path
- legacy cleanup including MIDI/gate
- legacy tail rule: after manual finish no new legacy events; natural tail end
  or forced stop after at most 2 seconds; needed legacy render objects stay
  alive until natural tail end or forced stop
- SAVE lock during overlap

**Tests/evidence**
- finish with/without preserve-tempo
- finish with MIDI/gate legacy tracks
- finish with ringing-out legacy audio tails: no new legacy event; the three
  points are verified separately:
  - natural tail end before the 2-second deadline
  - forced stop at the 2-second deadline if the tail has not ended
  - needed legacy render objects stay alive until the respective natural or
    forced endpoint and are freed only afterwards
- no save during overlap; normal save/reload afterwards

**Exit**
- after finish, the data model is indistinguishable from a normally loaded new
  song, apart from deliberately kept activations, and only after tail cleanup
  has fully completed

### D5 — UI and hardening

**Deliverables**
- setting, colors, locks, popups and finish action
- RAM preflight, error texts and recovery
- stress/long-running tests

**Hardware exit**
- at least 1 hour of performance simulation per test scenario
- repeated transitions with audio, synth, MIDI and gate
- large songs near the RAM limit fall back cleanly to hard swap before mutation
- no crash on SD error or aborted load before the commit

---

## 9. Test strategy

### Existing limits

- `tests/unit/mocks/song_mock.h` is only a heavily simplified song with two
  clip arrays.
- `tests/unit/CMakeLists.txt` does not build the production `Song`.
- `tests/32bit_unit_tests` primarily covers memory/containers and per
  `tests/CMakeLists.txt` is only wired in on UNIX without macOS.

So "an isolated x86 test with the real song" does not already exist. The
testable seam is part of D1/D2.

### Automatable

- state machine and invalid transitions
- compatibility/preflight matrix
- section mapping
- transfer plan counters and ownership invariants
- save gate
- central mute policy for audio/MIDI/gate
- an error before commit leaves identical lists/counters

### Firmware/hardware

- quantized audio continuity
- MIDI/gate note-off and no unauthorized note-ons
- voice/FX tails per the V1 rule
- RAM fragmentation and largest free block
- UI references and pad/encoder workflow
- long-term stability and repeated transitions

No host test replaces performance and audio-interruption measurement on the
Deluge.

---

## 10. Risks

| Risk / trigger | Effect | Mitigation / decision |
|---|---|---|
| source song destroys moved objects | double-free/crash | detach/adopt API, source invariants before destructor, D2 gate |
| `activeClip`/clipInstances/backups point at deleted objects | later crash or wrong sound | complete transfer plan and debug pointer checks |
| audio mute ignores MIDI/gate | new tracks send unexpected notes | central policy at launch, tick and note output |
| different tick magnitude | wrong lengths/quantization | V1 preflight rejects until normalization is separately proven |
| section ID collision | simultaneous launch of wrong tracks | mapping onto free IDs in preflight; otherwise fallback |
| saving during overlap | unreconstructable hybrid file | V1 locks SAVE until finish |
| RAM runs out only during commit | half-mutated song | all allocations/reserve in phase A; commit is no-fail |
| old global references remain | use-after-free in UI/MIDI/recorder | reference inventory plus quiesce/validation step |
| legacy tails don't end or render objects freed too early | audible cut-off or crash | 2 s rule with forced stop; render objects stay alive until tail end/stop |
| very long overlap without finish | unclear RAM/stability behavior | no product timeout in V1; long-term stability tested later on hardware |
| schedule underestimates hibernation/backups | unstable shortcut | D2 as a real gate, UI only after it |

---

## 11. Decisions and open points

### Decided

1. Grafting instead of dual-song rendering.
2. V1 session mode only.
3. New tracks are fully locked/silent, not just quietly mixed.
4. During overlap, the old song's time basis and global state apply.
5. Different tick magnitude leads to fallback in V1.
6. Saving during overlap is locked.
7. A full preflight before mutation; the commit is no-fail.
8. Song Transition Mode is recommended ahead of USB audio.
9. New tracks explicitly activated during overlap keep their current
   live/activation state at finish; no reset to the saved state.
10. Legacy audio tails ring out for at most 2 seconds after a manual finish
    without new legacy events and are then force-stopped; the needed legacy
    render objects stay alive until tail end or forced stop. MIDI/gate cleanup
    stays controlled.
11. V1 only has manual finish; no auto-finish.
12. 7-segment displays use state-dependent four-character codes `PrEP`,
    `ovEr`, `FInI`, `FAIL`; glyph readability is validated before the UI
    implementation.
13. No product-side OVERLAP timeout; long overlaps are tested later on
    hardware/stability. SAVE stays locked. Optional deletion of unused tracks
    before the load and letting tails ring out before finish are not
    prerequisites.

### To decide before D1

No open points; the former D0 product decisions are covered under "Decided".

---

## 12. Effort

Without the D2 ownership spike an exact estimate is not trustworthy.

- **D0-D2:** roughly 2-4 weeks
- **D3-D4:** roughly 3-6 weeks after D2 passes
- **D5/hardening:** roughly 2-4 weeks
- **Total V1:** roughly 7-14 weeks, depending on ownership and hardware findings

A smaller first version with manual finish, strict preflight and less comfort
is preferable to a broad grafting path that cannot be safely destroyed.
