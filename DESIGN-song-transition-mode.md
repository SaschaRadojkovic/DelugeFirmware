# Song Transition Mode — technisch belastbarer Umsetzungsplan

**Ziel:** Während einer Live-Performance wird ein neues Projekt vorbereitet,
ohne die noch laufenden Tracks des alten Projekts sofort abzuschneiden. Das neue
Projekt wird in einen einzigen aktiven `Song` überführt, bleibt zunächst
vollständig gesperrt/stumm und wird Track für Track aktiviert. Nach Ende der
Legacy-Tracks wird die Transition kontrolliert abgeschlossen.

**Basis:** Deluge Community Firmware 1.3.0 Beta, Commit `685b4fb`
(shallow Clone, direkt im Projektordner).

**Status:** Technische Planung. Noch keine Implementierung.

---

## 1. V1-Scope

### Muss funktionieren

- nur Session-Modus
- ein `currentSong`; kein paralleles Rendern zweier Songs
- bestehendes Preloading über `preLoadedSong`
- beim Graft bleiben nur tatsächlich benötigte alte Tracks als Legacy erhalten
- alle neuen Tracks starten launch-gesperrt und vollständig stumm
- Audio-, MIDI- und Gate-Ausgabe neuer Tracks bleibt bis zur Aktivierung aus
- neue Tracks können einzeln aktiviert und quantisiert gestartet werden
- Abschluss ausschließlich manuell über „Transition finish“; kein Auto-Finish in V1
- kontrollierter Hard-Swap, wenn der Preflight den Graft nicht sicher zulässt
- Speichern während `OVERLAP` ist in V1 gesperrt

### Nicht Bestandteil von V1

- Arrangement-Wiedergabe während der Transition; gespeicherte Arrangement-Daten
  des neuen Songs müssen jedoch unverändert erhalten bleiben
- zwei unabhängige Tempi/Clocks gleichzeitig
- Speichern eines halbfertigen Hybrid-Songs
- Undo über die Graft-Grenze
- nahtlose Migration beliebig inkompatibler Tick-Magnitudes oder Songlayouts
- automatische Zusammenführung aller Section-, Macro- und Global-FX-Semantiken

### Go/No-Go

Vor UI-Arbeit muss ein Ownership-/State-Machine-Spike nachweisen, dass Objekte
ohne Double-Free, Dangling Pointer oder Echtzeitunterbrechung aus
`preLoadedSong` in `currentSong` übertragen und der Quellcontainer anschließend
sicher zerstört werden kann.

---

## 2. Verifizierter Ist-Zustand

- Das neue Projekt wird bei laufender Wiedergabe in ein separates
  `preLoadedSong` geladen
  (`src/deluge/gui/ui/load/load_song_ui.cpp:393-410`).
- Vorhandene Samples werden wiederverwendet, wichtige Samples priorisiert und
  anschließend weitere Samples geladen
  (`load_song_ui.cpp:441-503`, `Song::loadCrucialSamplesOnly()` in
  `src/deluge/model/song/song.cpp:2414`).
- Der Swap wird quantisiert über `Session::armForSongSwap()` vorbereitet
  (`src/deluge/playback/mode/session.cpp:1564`).
- Der heutige Swap ist ein vollständiger Containerwechsel:
  `currentSong = preLoadedSong; preLoadedSong = nullptr`
  (`src/deluge/playback/playback_handler.cpp:1498-1500`).
- Davor/danach werden wichtige globale Zustände bereinigt oder neu gesetzt:
  - MIDI/Gate stoppen: `playback_handler.cpp:1491`
  - alle Voices beenden: `playback_handler.cpp:1496`
  - MIDI-Follow-Clipzeiger löschen: `playback_handler.cpp:1497`
  - MIDI-Programme und Reverb des neuen Songs übernehmen:
    `playback_handler.cpp:1503-1504`
- `Song` besitzt mehrere voneinander abhängige Strukturen:
  - `sessionClips`, `arrangementOnlyClips`
  - `firstOutput`, `firstHibernatingInstrument`
  - `backedUpParamManagers`
  (`src/deluge/model/song/song.h:190-197`).
- Der `Song`-Destruktor zerstört Clips, Backup-ParamManager, Outputs und
  hibernierte Instrumente (`src/deluge/model/song/song.cpp:205-234`).
- Audio wird über die Output-Liste in `Song::renderAudio()` gemischt
  (`song.cpp:2475-2502`). MIDI/Gate-Lebenszyklen liegen jedoch nicht vollständig
  in diesem Audio-Mixpfad.

**Folgerung:** Die bestehende Preload-/Swap-Basis ist wertvoll. Grafting ist
aber eine Ownership-Transaktion über mehrere Subsysteme, nicht nur das
Verketten zweier Listen.

---

## 3. Verbindliche V1-Semantik

### 3.1 Ein Song und eine Zeitbasis

Während `OVERLAP` bleibt der bestehende `currentSong` der aktive Container.
Folgende globale Zustände bleiben bis zum Abschluss die des alten Songs:

- Tempo und `insideWorldTickMagnitude`
- Swing
- Key/Scale
- Global-FX, Reverb und Masterparameter
- Session-Clock und Quantisierung

Neue Clips laufen nach ihrer Aktivierung in dieser alten Zeitbasis. V1 führt
keine zwei Tempi gleichzeitig.

### 3.2 Kompatibilitätsregel

Der Preflight vergleicht mindestens:

- Session- vs. Arrangement-Modus
- `insideWorldTickMagnitude`
- Session-Layout
- verfügbare Section-IDs
- laufende Recording-/Overdub-Zustände
- RAM-Reserve für Plan, Listen und benötigte Samples

Für V1 gilt:

- laufende Arrangement-Wiedergabe oder aktives Arrangement-Recording → kein
  Graft, Hard-Swap bzw. verständliche Ablehnung
- gespeicherte Arrangement-Clips/-Instanzen des neuen Songs werden übertragen,
  bleiben während `OVERLAP` aber inaktiv und stehen erst nach Finish wieder zur
  Verfügung
- unterschiedliche `insideWorldTickMagnitude` → kein Graft, solange keine
  separat getestete Normalisierung existiert
- Section-Konflikte werden vor dem Commit über eine deterministische Mapping-
  Tabelle auf freie IDs gelöst; reicht der Raum nicht, kein Graft
- unterschiedliche Tempi sind erlaubt, weil während `OVERLAP` das alte Tempo
  gilt. Beim Abschluss wird das neue Tempo nur an einer definierten
  Quantisierungsgrenze übernommen; „Tempo halten“ verwendet die vorhandene
  Preserve-Tempo-Entscheidung

Diese konservative Regel ist besser als eine stille, musikalisch falsche
Konvertierung.

### 3.3 Trackzustände

```cpp
CrossloadState: NONE -> PREPARING -> OVERLAP -> COMPLETING -> NONE
                              \-> FAILED
```

Ein übertragener neuer Output besitzt mindestens einen Laufzeitzustand, der
folgende Wirkungen bündelt:

- `launchBlocked`: Session-Launch und Tick-Start sind gesperrt
- `audioMuted`: Output wird nicht in den Audio-Mix gerendert
- `nonAudioMuted`: MIDI-/Gate-Note-On und entsprechende Arp-/Tick-Ausgabe sind
  gesperrt; bereits unmöglich, weil vor Aktivierung keine neue Note starten darf
- `isLegacyCrossload`: kennzeichnet nur erhaltene alte Outputs

Ob diese Bits direkt in `Output` liegen oder über eine zentrale
`CrossloadState`-Tabelle verwaltet werden, entscheidet der Ownership-Spike.
Wichtig ist eine einzige Policy-Funktion statt voneinander abweichender Checks.

**Aktivierung eines neuen Tracks:** hebt die Sperren atomar auf und plant den
Clip über den vorhandenen Session-Quantisierungspfad ein. Nur „Audio nicht
mischen“ reicht nicht.

### 3.4 Abschluss

Der Abschluss geschieht ausschließlich explizit über „Transition finish“.
V1 kennt kein Auto-Finish.

Weitere verbindliche Regeln:

- Explizit während `OVERLAP` aktivierte neue Tracks behalten beim Abschluss
  ihren aktuellen Live-/Aktivierungszustand; sie werden nicht auf den
  gespeicherten Zustand des neuen Songs zurückgesetzt.
- Nach manuellem Finish dürfen Legacy-Audio-Tails maximal 2 Sekunden ohne
  neue Legacy-Events ausklingen und werden danach erzwungen gestoppt. Die
  dafür benötigten Legacy-Render-Objekte bleiben bis zum Tail-Ende oder
  erzwungenen Stop lebendig und werden nicht früher freigegeben.
  MIDI-/Gate-Cleanup bleibt kontrolliert.
- Es gibt kein produktseitiges OVERLAP-Timeout. Lange Overlaps werden später
  auf Hardware/Stabilität getestet. SAVE bleibt gesperrt. Das optionale
  Löschen ungenutzter Tracks vor dem Laden oder das Abklingenlassen der Tails
  vor Finish sind keine Voraussetzung.

An einer Quantisierungsgrenze:

1. Legacy-MIDI/Gate sauber stoppen.
2. Legacy-Voices/Tails beenden: maximal 2 Sekunden Ausklingen ohne neue
   Legacy-Events, danach erzwungener Stop; die benötigten
   Legacy-Render-Objekte bleiben bis dahin lebendig. V1 garantiert keine
   unendlichen FX-Tails.
3. Legacy-Clips, Outputs und zugehörige Backup-ParamManager löschen.
4. den gestagten globalen Zustand des neuen Songs übernehmen: Tempo je
   Preserve-Regel, Swing, Key, Global-FX/Reverb, Name und `dirPath`.
5. MIDI-Follow/UI-/Recorder-Referenzen validieren und neue MIDI-PGMs senden.
6. Crossload-Flags entfernen und Zustand auf `NONE` setzen.
7. erst jetzt Speichern wieder erlauben.

---

## 4. Ownership-Modell

### 4.1 Invarianten

Während und nach dem Graft müssen immer gelten:

1. Jedes `Clip`- und `Output`-Objekt besitzt genau ein `Song`-Container.
2. Jeder Clip verweist auf einen Output, der im selben Ziel-Song lebt.
3. `activeClip` und alle `clipInstances` zeigen nur auf lebende Clips.
4. Hibernation-Listen und `backedUpParamManagers` enthalten keine Objekte, die
   der Quell-Song noch zerstören wird.
5. Nach erfolgreichem Transfer sind alle verschobenen Strukturen im
   `preLoadedSong` leer bzw. explizit detached, bevor dessen Destruktor läuft.
6. UI, MIDI Follow, Recorder, ActionLogger und Playback-Scheduler halten keine
   Zeiger auf gelöschte Objekte.
7. Nach dem Commit darf kein normaler Fehlerpfad Heap-Allokation benötigen.

### 4.2 Kein direkter `memcpy`/Listensplice ohne Adapter

Für jede besitzende Struktur werden explizite Transferoperationen benötigt:

- Session-Clips entnehmen/einfügen
- Arrangement-Clips und Output-`clipInstances` des neuen Songs vollständig
  übertragen, während `OVERLAP` jedoch von Playback und UI-Aktivierung fernhalten
- Outputs aus der Quellliste lösen und in die Zielliste einfügen
- Output-`activeClip` und `inValidState` auf einen gesperrten Session-Zustand oder
  einen definierten inaktiven Zustand setzen; kein Arrangement-Clip darf durch
  den Graft unbeabsichtigt aktiv werden
- Hibernating Instruments transferieren oder nach einer expliziten,
  verlustfreien Regel behandeln
- Backup-ParamManager passend zu ihren ModControllables/Clips transferieren
- alle ClipInstances nach dem Transfer auf lebende Clips prüfen
- Aufnahme-/Monitoring-Verweise neu validieren

Die Transferoperation muss die Source-Seite leeren, damit der vorhandene
`Song::~Song()` die verschobenen Objekte nicht freigibt.

### 4.3 Transaktion

#### Phase A — Read-only Preflight

Erzeugt einen `CrossloadPlan` ohne Mutation:

- Legacy-Outputs, die erhalten/gelöscht werden
- neue Outputs/Clips und benötigte Reserve
- Section-Mapping
- Hibernation-/Backup-ParamManager-Plan
- globale Zustände, die bis zum Abschluss gestagt werden
- Liste aller Referenzen, die invalidiert oder umgebogen werden müssen

Alle möglicherweise fehlschlagenden Allokationen geschehen hier.

#### Phase B — Quiesce

An einer Session-Quantisierungsgrenze:

- keine neue Launch-/Record-Aktion annehmen
- ActionLogger entsprechend bestehendem Swap-Verhalten leeren
- betroffene Recorder/UI-Zeiger kontrolliert lösen
- Audio-/Playback-Code sieht entweder den Zustand vor oder nach dem Commit,
  niemals halb verschobene Listen

Die konkrete Critical-Section muss kurz bleiben; Destruktion und SD-Arbeit dürfen
nicht unkontrolliert im Audio-Hot-Path laufen.

#### Phase C — No-fail Commit

- nicht benötigte alte Objekte gemäß vorab geprüftem Plan lösen
- neue Ownership-Strukturen übertragen
- neue Outputs in gesperrtem/stummem Zustand initialisieren
- gestagten neuen globalen Zustand in `CrossloadState` übernehmen
- `preLoadedSong` von allen übertragenen Objekten entkoppeln
- Zustand auf `OVERLAP` setzen

Nach Beginn von Phase C darf kein Fehler durch fehlenden Speicher auftreten.

#### Phase D — Source zerstören und validieren

- Quell-Song nur nach Invariantenprüfung zerstören
- Debug-Build zählt Clips/Outputs vor und nach Transfer
- Zeiger-/Ownership-Prüfungen vor Rückkehr in den normalen UI-Zustand

### 4.4 Fallback

- Fehler in Phase A/B: keine Mutation; heutiger Hard-Swap bleibt verfügbar.
- Fehler nach begonnenem No-fail-Commit ist ein Programmfehler und darf nicht
  mit einem zweiten, halb definierten Swap kaschiert werden. Debug-Build stoppt
  mit diagnostischer Invariante; Release nutzt nur zuvor vollständig geprüfte
  Operationen.

### 4.5 Ownership-/Referenzinventar (D2)

Dieses Inventar ist die Grundlage für die detach/adopt-Operationen (4.2) und
die schmale Transfernaht `src/deluge/model/song/crossload_transfer.{h,cpp}`
(8/D2). Alle Einträge sind verifizierte Fakten der 1.3.0-Beta-Basis (Commit
`685b4fb`); offene Punkte sind ausdrücklich markiert.

#### Besitzende Song-Strukturen

| Struktur | Typ | Ort | Besitz/Folge |
|---|---|---|---|
| `sessionClips` | `ClipArray` (ResizeablePointerArray) | `song.h:190`, `clip_array.h:24-30` | geordnete `Clip*`; `Song::~Song` löscht jeden Clip (`song.cpp:208-215`) |
| `arrangementOnlyClips` | `ClipArray` | `song.h:191` | dito (`song.cpp:217-223`) |
| `firstOutput` | `Output*`, einfach verkettet über `Output::next` | `song.h:193`, `output.h:94` | Output-Liste; `Song::deleteAllOutputs` (`song.cpp:289-304`) |
| `firstHibernatingInstrument` | `Instrument*`, einfach verkettet | `song.h:194-195` | hibernierte Instrumente, alle mit `inValidState == false` (`song.h:195`, `song.cpp:3594-3600`); Destruktion über `deleteAllOutputs` (`song.cpp:234`) |
| `backedUpParamManagers` | `OrderedResizeableArrayWithMultiWordKey`, Schlüssel = `(modControllable, clip)` | `song.h:197`, `song.cpp:3856-3861` | `BackedUpParamManager`-Werte (`song.h:80-84`) mit eigenem `ParamManager`-Payload; `deleteAllBackedUpParamManagers` (`song.cpp:306-316`, `song.cpp:231`) |
| `hibernatingMIDIInstrument` | `MIDIInstrument*` | `song.h:246` | separater Slot für hiberniertes MIDI-Instrument, **mutuell exklusiv** zur Hibernation-Liste (siehe offene Punkte); `deleteHibernatingMIDIInstrument` (`song.cpp:236`) |
| `globalEffectable` | `GlobalEffectableForSong` (ist `ModControllableAudio`) | `song.h:188`, `global_effectable.h:27` | **offen:** wird von keiner verifizierten `backUpParamManager`-Call-Site übergeben (siehe Backup-ParamManager-Call-Sites); ob Backup-Einträge darauf verweisen können, ist nicht belegt |

#### Clip-Referenzen

- `Clip::output` — jeder Clip zeigt auf seinen Output (`clip.h:163`, `claimOutput` `clip.h:106`).
- `Output::activeClip` — protected (`output.h:235`); gesetzt/entkoppelt über `setActiveClip`/`detachActiveClip` (`output.cpp:70-89`); `renderAudio` rendert nur Outputs mit `inValidState` (`song.cpp:2492`).
- `Output::clipInstances` — `ClipInstanceVector` (`output.h:88`); `ClipInstance::clip` (`clip_instance.h:36`); `Song::outputClipInstanceListIsCurrentlyInvalid` markiert die Listen während `replaceInstrument` als ungültig (`song.h:248`).
- `Song::syncScalingClip` (`song.h:283`), `Song::currentClip`/`previousClip` (`song.h:470-471`), `Song::sessionMacros[8]` mit `SessionMacro {kind, clip, output, section}` (`song.h:96-103`, `song.h:259`) — Song-interne Clip-/Output-Referenzen.

#### Output-Referenzen

- `Output::recorder` (`SampleRecorder*`, `output.h:236`) und `Output::outputRecordingThisOutput` (`output.h:234`); `Song::clearRecordingFromReferencesTo` (`song.cpp:3556-3562`); `deleteAllOutputs` räumt Recording-Referenzen vor jeder Freigabe (`song.cpp:298`); `Song::deleteOutput` räumt zusätzlich `sessionMacros` und die Backup-Einträge des Outputs (`song.cpp:3564-3577`).
- `SampleRecorder::removeFromOutput()` (`sample_recorder.h:66-74`).

#### Externe Referenzen (außerhalb von Song)

| Referenz | Ort | Verhalten beim heutigen Swap |
|---|---|---|
| MIDI-Follow: `clipForLastNoteReceived[128]` | `midi_follow.cpp:712` | `MidiFollow::clearStoredClips()` (`midi_follow.cpp:716-720`) wird in `doSongSwap` aufgerufen (`playback_handler.cpp:1497`); `MidiFollow::removeClip()` (`midi_follow.cpp:725-729`) bei Clip-Löschung |
| ActionLogger: `Action* firstAction[2]`, Actions halten Clip-/Output-Folgen | `action_logger.h:60` | heutiger Swap verwirft die Historie (Abschnitt 6) |
| Playback-Scheduler: `Session::launchEventAtSwungTickCount`, `numRepeatsTilLaunch`, `currentArmedLaunchLengthForOneRepeat` | `session.h:102-104` | `scheduleLaunchTiming` (`session.h:43`, `session.cpp:759`), `scheduleFillEvent(Clip*, ...)` (`session.h:45`); der Swap wird quantisiert über `Session::armForSongSwap` vorbereitet (`session.cpp:1564-1590`) und über `endPlayback`/`setupPlayback` neu initialisiert |
| UI: `LoadSongUI::deletedPartsOfOldSong` | `load_song_ui.h:39` | wird in `doSongSwap` gesetzt (`playback_handler.cpp:1501`) |
| UI-Views halten `Clip*`/`Output*` | `arranger_view.h:90,101`, `view.h:114` (`instrumentPressedForMIDILearn`), `context_menu/clip_settings/clip_settings.h:35`, `ui/rename/rename_clip_ui.h:27`, `ui/rename/rename_output_ui.h:29`, `ui/load/load_instrument_preset_ui.h:96-97`, `ui/browser/slot_browser.h:46` | UI wird nach dem Swap abgerissen/neu aufgebaut (D3-Quiesce) |
| Globals `currentSong`/`preLoadedSong` | `song.h:484-485` | Swap bei `playback_handler.cpp:1498-1500` |

#### Backup-ParamManager-Call-Sites (verifiziert)

Alle aktiven Produktions-Call-Sites von `Song::backUpParamManager`
(Definition `song.cpp:3848`, Deklaration `song.h:302`), inventarisiert über
die vollständige Suche in `src/deluge`:

| Kategorie (vererbt `ModControllableAudio`) | Call-Sites (Pfad:Zeile) |
|---|---|
| `Sound` (`sound.h:71`) | `sound.cpp:3252` (`this`) |
| `SoundDrum` (`sound_drum.h:28`, `final : Sound, Drum`) | `instrument_clip_view.cpp:5513`, `slicer.cpp:708`, `sample_browser.cpp:1986`, `instrument_clip.cpp:2126`, `note_row.cpp:3727` |
| `Kit` (`kit.h:34`, `final : Instrument, GlobalEffectableForClip`) | `kit.cpp:337` (`this`), `storage_manager.cpp:385` (Cast) |
| `AudioOutput` (`audio_output.h:37`, `final : Output, GlobalEffectableForClip`) | `audio_output.cpp:370` (`this`) |
| `Output` über `toModControllable()` (`output.h:130` liefert standardmäßig `nullptr`, `audio_output.h:59` liefert `this`) | `instrument_clip.cpp:2229`, `audio_clip.cpp:935`, `audio_clip.cpp:951`, `song.cpp:2196`, `song.cpp:5167`, `instrument_clip_minder.cpp:235` |

Anmerkung: `note_row.cpp:3709` liegt in einem auskommentierten Block
(`setDrumToNull`) und ist keine aktive Call-Site.

**Offen:** Der `globalEffectable` des Songs (`song.h:188`) wird von keiner
verifizierten Call-Site an `backUpParamManager` übergeben; die frühere
Annahme, Backup-Einträge könnten darauf verweisen, ist damit nicht belegt.
Die D3-Verdrahtung muss die `modControllable`-Referenzen der überführten
Einträge unabhängig davon neu validieren.

#### Cross-Referenzen (wer zeigt auf wen)

- Song → Clip: Clip-Arrays (`song.h:190-191`), `syncScalingClip`/`currentClip`/`previousClip` (`song.h:283,470-471`), `sessionMacros` (`song.h:259`).
- Song → Output: `firstOutput` (`song.h:193`), `firstHibernatingInstrument` (`song.h:194-195`), `hibernatingMIDIInstrument` (`song.h:246`), `sessionMacros` (`song.h:259`).
- Clip → Output: `clip.h:163`.
- Output → Clip: `activeClip` (`output.h:235`), `clipInstances` (`output.h:88` → `clip_instance.h:36`).
- BackedUpParamManager → ModControllableAudio + Clip: `song.h:80-84`; verifizierte Kategorien der `modControllable`-Referenz (siehe Backup-ParamManager-Call-Sites): `Sound`, `SoundDrum`, `Kit`, `AudioOutput` und `Output` über `toModControllable()` — nicht zwingend ein Output. Ein Verweis auf das `globalEffectable` des Songs ist von keiner Call-Site belegt (offen).
- Instrument (Output) → Hibernation-Liste: `next` + `inValidState == false` (`song.cpp:3594-3600`).
- AudioOutput → Recorder: `output.h:236`, `output.h:234`.
- Extern → Clip/Output: MIDI-Follow (`midi_follow.cpp:712`), ActionLogger (`action_logger.h:60`), Session-Scheduler (`session.h:102-104`), UI-Views (siehe oben).

#### Transfernaht (8/D2)

Da der produktive `Song` vom Host-Testbaum nicht gebaut wird (Abschnitt 9),
liegen die detach/adopt-Operationen in einer schmalen Naht
`src/deluge/model/song/crossload_transfer.{h,cpp}` mit minimalen Node-Typen,
die den Ownership-Shape der Produktionsstrukturen exakt spiegeln (jeder Typ
dokumentiert den gespiegelten Produktionstyp). Der Prepare-Schritt (Phase A)
reserviert alle Snapshots und Ziel-/Rollback-Kapazitäten und lehnt einen
bereits belegten Ziel-MIDI-Slot ab (`TARGET_MIDI_SLOT_OCCUPIED`), bevor
etwas reserviert oder mutiert wird (4.4). Der Commit (Phase C) ist
allokationsfrei: er schreibt nur in die vorbereiteten Puffer und die
vorreservierten Kapazitäten, hängt Output-Listen über vorreservierte
Tail-Zeiger an und rollt bei Abbruch jede bereits angewendete Stufe
zurück, sodass beide Songs exakt im Ausgangszustand bleiben. Die Naht
leert die Source-Seite und nimmt Outputs in den definierten inaktiven
Zustand auf (`activeClip == nullptr`, `inValidState == false`). Die
Produktionsverdrahtung, die die echten Song-Strukturen durch die Naht
treibt, ist D3.

#### Offene Punkte

- `Output::recorder`: nicht in der Naht modelliert. Der Preflight lehnt
  aktive Recordings bereits ab (`crossload_plan.h`); D3 muss Recording vor dem
  Transfer trotzdem quiescen (Phase B).
- `Song::syncScalingClip`/`currentClip`/`previousClip`/`sessionMacros` und
  `outputClipInstanceListIsCurrentlyInvalid`: Song-interne Referenzen; D3 muss
  sie beim Commit zurücksetzen/leeren (nicht in der Naht modelliert).
- `hibernatingMIDIInstrument` (`song.h:246`): separater Slot für ein
  hiberniertes MIDI-Instrument, **mutuell exklusiv** zur Hibernation-Liste:
  `Song::moveInstrumentToHibernationList` (`song.cpp:3579-3592`) zweigt bei
  `OutputType::MIDI_OUT` auf `setHibernatingMIDIInstrument`
  (`song.cpp:3587`) ab, sonst auf `addInstrumentToHibernationList`
  (`song.cpp:3590`). Das Objekt steht also NICHT zusätzlich in der
  Hibernation-Liste. Die Naht überträgt den Slot als eigene Commit-Stufe
  mit eigener Zählung, Invarianten-Prüfung und Destruktion; ist der
  Ziel-Slot bereits belegt, lehnt Prepare ab
  (`TARGET_MIDI_SLOT_OCCUPIED`). Die D3-Verdrahtung muss den Slot beim
  Commit leeren oder neu zeigen lassen.
- `BackedUpParamManager::modControllable`: in der Naht opak
  (`ModControllableAudio*` ist ein `Sound`, `SoundDrum`, `Kit`, `AudioOutput`
  oder `Output` über `toModControllable()` — siehe
  Backup-ParamManager-Call-Sites; kein Song-Listen-Objekt). Ob Einträge auf
  das `globalEffectable` des Quell-Songs zeigen können, ist nicht belegt
  (offen); D3 muss die `modControllable`-Referenzen der überführten Einträge
  neu validieren. Die Naht prüft nur den `clip`-Zeiger des Eintrags.
- `ParamManager`-Payload-Transfer: die Naht modelliert das Payload als Zeiger;
der echte Move (`stealParamCollectionsFrom`, `param_manager.h`) ist
  D3-Verdrahtung.
- `Song::paramManager` (TimelineCounter-Basis, `timeline_counter.h:51`):
  Teil des Transfers nicht — während `OVERLAP` bleibt der globale Zustand des
  alten Songs gültig (3.1).
- AudioEngine-Voices sind keine Song-Struktur; der heutige Swap tötet sie
  (`playback_handler.cpp:1496`) — D3.

---

## 5. Speicherstrategie

Die alte Annahme „RAM-Peak ist automatisch gleich oder besser“ ist eine zu
messende Hypothese.

Zu berücksichtigen:

- der bestehende Loader hält bereits alten und neuen Song zeitweise parallel
- der Graft benötigt zusätzlich Plan-/Mapping-/Listenreserve
- Legacy-Voices und deren Samples bleiben länger lebendig
- neue Samples können gleichzeitig vollständig geladen werden
- Hibernation- und Backup-ParamManager-Strukturen müssen zusammengeführt werden
- Fragmentierung kann trotz ausreichender Gesamtsumme eine Allokation verhindern

V1 verlangt daher:

- konservative Mindestreserve vor Phase B
- alle Transfer-/Mapping-Allokationen im Preflight
- Telemetrie für freien größten Block und Gesamtspeicher vor/nach Graft
- Hard-Swap bevor irgendein alter Track gelöscht wird, wenn die Reserve fehlt

---

## 6. Speichern, Laden und Undo

### V1-Entscheidung

- `PREPARING`, `OVERLAP` und `COMPLETING`: Speichern gesperrt, mit klarer Meldung
- Runtime-Flags werden nicht serialisiert
- nach erfolgreichem Abschluss ist der neue Song ein normaler Song und darf
  gespeichert werden
- Name und `dirPath` des neuen Projekts werden erst beim Abschluss offiziell
  übernommen; während `OVERLAP` liegen sie im gestagten Zustand
- Undo-Historie wird beim Commit gelöscht, entsprechend der harten
  Projektgrenze des bestehenden Swaps

Damit entsteht kein Songfile, das Legacy- und neue Tracks enthält, aber die zur
Interpretation nötigen Runtime-Flags verloren hat.

---

## 7. UI-Workflow V1

1. Setting `Transition Load Mode` ist opt-in.
2. LOAD während Session-Playback lädt wie bisher in `preLoadedSong`.
3. Preflight lehnt bei Inkompatibilität/Fallback ab und zeigt den konkreten
   Grund (bei Tick-Magnitude-Mismatch mit beiden Werten, z. B. „2 ≠ 3“).
   Der Dialog bestätigt mit SELECT, dann läuft der normalen Hard-Swap.
   Kein Abbrechen: nach Load-Start sind alte Teile bereits gecullt/entladen
   (architekturbedingt kein sauberer Rückweg — 2026-10-07 am Gerät verifiziert).
   Stop + normaler LOAD bleibt jederzeit der wegfreie Pfad.
4. Nach Graft:
   - Legacy-Tracks eindeutig markiert
   - neue gesperrte Tracks gedimmt und mit Mute-/Lock-Zustand
   - Popup „Transition ready“
5. Auswahl/Aktivierung eines neuen Tracks hebt dessen Policy-Sperre auf und
   plant seinen Start quantisiert.
6. `Transition finish` ist immer verfügbar; V1 kennt kein Auto-Finish.
7. Abschluss bestätigt „New song active“.
8. SAVE während Overlap erklärt, dass zuerst abgeschlossen werden muss.
9. 7-Segment-Geräte zeigen zustandsabhängige Vier-Zeichen-Codes: `PrEP`,
   `ovEr`, `FInI`, `FAIL`. Die Glyphen-Lesbarkeit muss vor der
   UI-Implementierung validiert werden.

UI-Farben allein sind keine Zustandsquelle; sie visualisieren ausschließlich die
zentrale Crossload-Policy.

---

## 8. Meilensteine

### D0 — Semantik- und Invarianten-Freeze (abgeschlossen)

**Status:** Abgeschlossen (TODO-6d3849b7). D1/D2 und jede Implementierung
haben noch nicht begonnen.

**Lieferumfang**
- endgültige V1-Regeln für aktive Legacy-Tracks, Track-Aktivierung, Finish,
  Preserve-Tempo und Fallback
- vollständige Referenz-/Ownership-Liste
- dokumentierte Bedingungen, unter denen Grafting abgelehnt wird

**Exit**
- keine offene Entscheidung darüber, was bei Tempo-/Magnitude-/Section-Konflikt
  geschieht
- Save- und Undo-Regel bestätigt

**Stop**
- keine Implementierung des Transfers, solange diese Regeln offen sind

### D1 — Testbarer `CrossloadPlan` und State Machine

**Lieferumfang**
- von Hardware/UI getrennte Planungs- und Zustandslogik
- Section-Mapping, Compatibility-Checks und State-Transitions
- keine Produktionstransfers im ersten Schritt

**Tests/Evidenz**
- Host-Unit-Tests für erfolgreiche und abgelehnte Pläne
- Property-/Grenztests für Section-Mapping und Zustandswechsel
- kein Einsatz des stark vereinfachten Test-`Song` als Beweis für Ownership

**Exit**
- jeder Preflightgrund ist deterministisch und testbar

### D2 — Ownership-Transfer-Spike

**Lieferumfang**
- explizite detach/adopt-Operationen für Clips, Outputs, Hibernation und
  Backup-ParamManager
- Debug-Invarianten und Zähler
- künstlicher Abbruch vor Commit beweist unveränderten Ausgangszustand

**Tests/Evidenz**
- kleine Produktions-nahe Integrations-Fixtures oder extrahierter
  Ownership-Adapter
- Sanitizer-Hosttests, soweit die Firmwaretypen hostfähig gemacht werden können
- Firmware-/QEMU-Test nur als Zusatz; QEMU beweist keine Audiokontinuität

**Exit**
- Quell-Song kann nach Transfer ohne Double-Free zerstört werden
- Ziel-Song kann anschließend vollständig zerstört werden
- kein verlorener/duplizierter Clip oder Output

**Stop/Fallback**
- wenn Produktions-`Song` nicht sinnvoll testbar isoliert werden kann, zuerst
  eine schmale Transfernaht schaffen; nicht direkt in `doSongSwap()` improvisieren

### D3 — Session-Integration und vollständiges Mute

**Lieferumfang**
- Graft an quantisierter Grenze
- Audio-, MIDI- und Gate-Sperren über eine zentrale Policy
- Track-Aktivierung über bestehenden Launchpfad
- Recorder/MIDI-Follow/UI-/ActionLogger-Bereinigung

**Tests/Evidenz**
- neue Audio-/MIDI-/Gate-Tracks erzeugen vor Aktivierung keinerlei Ausgabe
- Legacy-Tracks laufen ohne Neustart weiter
- wiederholte Aktivierung ist idempotent
- Hard-Swap bleibt bei abgelehntem Preflight intakt

**Exit**
- kompletter Ablauf per Debug-Trigger auf Hardware
- keine hörbare Lücke außerhalb der vereinbarten Quantisierungsgrenze

### D4 — Abschluss und globale Zustände

**Lieferumfang**
- manuelles Finish (V1 kennt kein Auto-Finish)
- kontrollierte Übernahme von Tempo, Swing, Key, Global-FX/Reverb, Name/Pfad
- Legacy-Cleanup inklusive MIDI/Gate
- Legacy-Tail-Regel: nach manuellem Finish keine neuen Legacy-Events;
  natürliches Tail-Ende oder erzwungener Stop nach spätestens 2 Sekunden;
  benötigte Legacy-Render-Objekte bleiben bis zum natürlichen Tail-Ende oder
  erzwungenen Stop lebendig
- SAVE-Sperre während Overlap

**Tests/Evidenz**
- Finish mit/ohne Preserve-Tempo
- Finish bei MIDI/Gate-Legacy-Tracks
- Finish mit ausklingenden Legacy-Audio-Tails: kein neuer Legacy-Event; die
  drei Punkte werden getrennt verifiziert:
  - natürliches Tail-Ende vor Ablauf der 2-Sekunden-Frist
  - erzwungener Stop bei der 2-Sekunden-Frist, wenn der Tail nicht geendet ist
  - benötigte Legacy-Render-Objekte bleiben bis zum jeweiligen natürlichen
    oder erzwungenen Endpunkt lebendig und werden erst danach freigegeben
- kein Save während Overlap; normaler Save/Reload danach

**Exit**
- nach Finish unterscheidet sich das Datenmodell nicht von einem normal
  geladenen neuen Song, abgesehen von bewusst übernommenen Aktivierungen,
  und nur nachdem der Tail-Cleanup vollständig abgeschlossen ist

### D5 — UI und Härtung

**Lieferumfang**
- Setting, Farben, Locks, Popups und Finish-Aktion
- RAM-Preflight, Fehlertexte und Recovery
- Belastungs-/Langzeittests

**Hardware-Exit**
- mindestens 1 Stunde Performance-Simulation pro Testszenario
- wiederholte Transitions mit Audio, Synth, MIDI und Gate
- große Songs nahe der RAM-Grenze fallen vor Mutation sauber auf Hard-Swap zurück
- kein Absturz bei SD-Fehler oder abgebrochenem Laden vor dem Commit

---

## 9. Teststrategie

### Bestehende Grenzen

- `tests/unit/mocks/song_mock.h` ist nur ein stark vereinfachter Song mit
  zwei ClipArrays.
- `tests/unit/CMakeLists.txt` baut nicht den produktiven `Song`.
- `tests/32bit_unit_tests` deckt primär Speicher/Container ab und wird laut
  `tests/CMakeLists.txt` nur auf UNIX ohne macOS eingebunden.

Darum ist „ein isolierter x86-Test mit dem echten Song“ nicht bereits vorhanden.
Die testbare Naht ist Teil von D1/D2.

### Automatisierbar

- State Machine und ungültige Übergänge
- Kompatibilitäts-/Preflightmatrix
- Section-Mapping
- Transferplan-Zähler und Ownership-Invarianten
- Save-Gate
- zentrale Mute-Policy für Audio/MIDI/Gate
- Fehler vor Commit hinterlässt identische Listen/Zähler

### Firmware/Hardware

- quantisierte Audiokontinuität
- MIDI-/Gate-Note-Off und keine unerlaubten Note-Ons
- Voice-/FX-Tails gemäß V1-Regel
- RAM-Fragmentierung und größter freier Block
- UI-Referenzen und Pad-/Encoderworkflow
- Langzeitstabilität und wiederholte Transitions

Kein Hosttest ersetzt die Performance- und Audio-Unterbrechungsmessung auf dem
Deluge.

---

## 10. Risiken

| Risiko / Trigger | Auswirkung | Mitigation / Entscheidung |
|---|---|---|
| Source-Song zerstört verschobene Objekte | Double-Free/Crash | detach/adopt-API, Source-Invarianten vor Destruktor, D2-Gate |
| `activeClip`/clipInstances/Backups zeigen auf gelöschte Objekte | späterer Crash oder falscher Sound | vollständiger Transferplan und Debug-Zeigerprüfung |
| Audio-Mute ignoriert MIDI/Gate | neue Tracks senden unerwartet Noten | zentrale Policy an Launch-, Tick- und Note-Ausgabe |
| unterschiedliche Tick-Magnitude | falsche Längen/Quantisierung | V1-Preflight lehnt ab, bis Normalisierung separat bewiesen ist |
| Section-ID-Kollision | gemeinsamer Launch falscher Tracks | Mapping auf freie IDs im Preflight; sonst Fallback |
| Speichern im Overlap | nicht rekonstruierbares Hybridfile | V1 sperrt SAVE bis Finish |
| RAM reicht erst während Commit nicht | halb mutierter Song | alle Allokationen/Reserve in Phase A; Commit no-fail |
| alte globale Referenzen bleiben | Use-after-free in UI/MIDI/Recorder | Referenzinventar plus Quiesce-/Validation-Schritt |
| Legacy-Tails enden nicht oder Render-Objekte werden zu früh freigegeben | hörbarer Abbruch oder Crash | 2-s-Regel mit erzwungenem Stop; Render-Objekte bleiben bis Tail-Ende/Stop lebendig |
| sehr langer Overlap ohne Abschluss | RAM-/Stabilitätsverhalten unklar | kein Produkt-Timeout in V1; Langzeitstabilität wird später auf Hardware getestet |
| Zeitplan unterschätzt Hibernation/Backups | instabile Abkürzung | D2 als echtes Gate, UI erst danach |

---

## 11. Entscheidungen und offene Punkte

### Festgelegt

1. Grafting statt Dual-Song-Rendering.
2. V1 nur Session-Modus.
3. Neue Tracks sind vollständig gesperrt/stumm, nicht nur leise gemischt.
4. Während Overlap gelten Zeitbasis und Globalzustand des alten Songs.
5. Unterschiedliche Tick-Magnitude führt in V1 zum Fallback.
6. Speichern während Overlap ist gesperrt.
7. Vor Mutation erfolgt ein vollständiger Preflight; der Commit ist no-fail.
8. Song Transition Mode wird vor USB-Audio empfohlen.
9. Explizit während Overlap aktivierte neue Tracks behalten beim Finish ihren
   aktuellen Live-/Aktivierungszustand; kein Reset auf den gespeicherten
   Zustand.
10. Legacy-Audio-Tails klingen nach manuellem Finish maximal 2 Sekunden ohne
    neue Legacy-Events aus und werden danach erzwungen gestoppt; die
    benötigten Legacy-Render-Objekte bleiben bis zum Tail-Ende oder erzwungenen
    Stop lebendig. MIDI-/Gate-Cleanup bleibt kontrolliert.
11. V1 kennt nur manuelles Finish; kein Auto-Finish.
12. 7-Segment-Anzeige verwendet zustandsabhängige Vier-Zeichen-Codes `PrEP`,
    `ovEr`, `FInI`, `FAIL`; die Glyphen-Lesbarkeit wird vor der
    UI-Implementierung validiert.
13. Kein produktseitiges OVERLAP-Timeout; lange Overlaps werden später auf
    Hardware/Stabilität getestet. SAVE bleibt gesperrt. Optionales Löschen
    ungenutzter Tracks vor dem Laden und Abklingenlassen der Tails vor Finish
    sind keine Voraussetzung.

### Vor D1 zu entscheiden

Keine offenen Punkte; die früheren D0-Produktentscheidungen sind unter
„Festgelegt“ geregelt.

---

## 12. Aufwand

Ohne D2-Ownership-Spike ist eine genaue Schätzung nicht belastbar.

- **D0-D2:** etwa 2-4 Wochen
- **D3-D4:** etwa 3-6 Wochen nach bestandenem D2
- **D5/Härtung:** etwa 2-4 Wochen
- **Gesamt V1:** grob 7-14 Wochen, abhängig von Ownership- und Hardwarebefunden

Eine kleinere erste Version mit manuellem Finish, striktem Preflight und weniger
Komfort ist vorzuziehen gegenüber einem breiten, nicht sicher zerstörbaren
Grafting-Pfad.
