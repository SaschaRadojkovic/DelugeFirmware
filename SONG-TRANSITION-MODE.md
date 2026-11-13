# Song Transition Mode (Transition Load) — Funktionsweise & Known Issues

Dieses Feature-Repo baut auf der Deluge Community Firmware auf und ergänzt
einen **Song Transition Mode**: Während der aktuelle Song läuft, wird der nächste Song
geladen und „ingrafted" — der DJ kann den nächsten Track starten, ohne dass
das Set kurz innehält (kein kompletter Song-Swap mit Stille).

Technische Grundlage: `DESIGN-song-transition-mode.md` (Semantik & Invarianten).

## Wie es funktioniert

### Ablauf einer Transition

1. **Opt-in + aktiver Clock:** Der Transition Load Mode muss aktiviert sein
   und der Song muss spielen (Clock läuft).
2. **Song wählen & laden:** Im Song-Browser den nächsten Song laden. Die
   Firmware prüft vor dem Load (**Preflight**, `src/deluge/model/song/crossload_plan.cpp`):
   - aktueller Song spielt im **Session-Modus** (kein Arrangement)
   - keine Arrangement-Playback/Recording, keine Track-Recording/Overdub
   - **gleiche Tick-Magnitude** (→ die KREIS-Kreise, s. u.)
   - **gleiches Session-Layout** (Rows ↔ Rows, Grid ↔ Grid)
   - genug freie Section-IDs für die neuen Sections
   - RAM-Reserve des neuen Songs passt in den größten freien Block
3. **Graft am Takt-Boundary:** Bei Accept wird der neue Song zum nächsten
   Takt-Grenze (Quantisierung) „ingrafted" — beide Songs sind geladen, die
   Übergabe passiert nahtlos.
4. **OVERLAP:** Beide Songs koexistieren. Die Tracks des neuen Songs sind
   dabei **gesperrt/stumm, bis sie aktiviert werden** (Design: nichts
   startet ungefragt). Man kann z. B. den neuen Bass-Sound aktivieren,
   während die alten Drums weiterlaufen.
5. **Finish:** **Long-press SAVE** während des OVERLAP armiert den Finish
   und löst ihn am nächsten Takt-Boundary aus. **Tempo:** dabei den
   **TEMPO-Button gedrückt halten**, wenn das Tempo des vorherigen
   (Legacy-)Tracks behalten werden soll (Preserve-Tempo, gleiche
   Konvention wie beim normalen Song-Load). Ohne TEMPO übernimmt der
   neue Song sein eigenes Tempo. Am Boundary:
   - alte (Legacy-)Spuren werden nach einem **2-Sekunden-Tail** (Ausklingen)
     stillgelegt und das alte Song-Objekt aufgeräumt,
   - globaler Zustand wird übernommen (Tempo je Preserve-Tempo, Swing,
     Key, Name, Global-FX/Reverb),
   - danach ist wieder normaler Save möglich.

### Abbruch / Ablehnung

Wird der Preflight abgelehnt (z. B. unterschiedliche Magnitude, Layout-
Mismatch), fällt der Load **stumm auf den normalen Hard-Swap** zurück
(upstream-Verhalten): Der alte Song wird komplett ersetzt, neuer Song wird
frisch geladen. Es gibt keinen Rückweg mehr, sobald der Load gestartet ist.

## Die drei Kreise (KREIS-1 / KREIS-2 / KREIS-3)

Deluge-Songs speichern eine **Tick-Magnitude** (`inputTickMagnitude` im
Song-XML, als Attribut im `<song>`-Tag). Sie definiert die zeitliche
Auflösung der Song-World. **Transition funktioniert nur zwischen Songs mit
gleicher Magnitude** — deshalb die drei Kompatibilitäts-Kreise:

| Kreis | Magnitude | Bedeutung |
|-------|-----------|-----------|
| `KREIS-1` | 1 | feine Tick-Basis |
| `KREIS-2` | 2 | **Firmware-Default** (Songs ohne Tag laden als 2) |
| `KREIS-3` | 3 | grobe Tick-Basis |

Songs mit anderen Werten („Exoten", z. B. −1 oder 5) gehören in keinen
Kreis. Innerhalb eines KREIS-Ordners ist jeder Song-Pair-Load
magnitude-seitig transition-fähig; Ordnerwechsel = maximal 1 geplanter
Hard-Swap.

**Tool:** `scripts/util/song_sorter.py` scannt die `SONGS/`-Verzeichnisse
einer Deluge-Karte und sortiert/listet die Songs in die KREIS-Ordner
(Dry-run-Standard, `--move` zum Ausführen; Doppelklick-Wrapper pro OS:
`song-transition-songs.command` / `song-transition-songs.bat` / `song-transition-songs.sh`). Details:
`scripts/util/README.md`.

## Known Issues

### 1. MIDI-Transpose-Song friert den Load (HW-8, offen)

**Symptom:** Wird ein Song geladen, dessen Legacy-Song einen **aktiven
Clip auf einem Track mit MIDI-Transpose** enthält, friert die Deluge ein
— es kommt ein **hohes Dauer-„Piiep"** (Single-Sample-Wiederholung,
Symptom-Klasse SSI-Underrun). Der Freeze tritt **vor dem OVERLAP** auf,
d. h. während der Load-/Präparationsphase bzw. am Graft-Boundary; den
OVERLAP-Zustand erreicht die Transition in diesem Fall gar nicht.
Mit inaktivem Clip (oder ohne Transpose-Track) läuft der Load sauber
durch. Status: **offen, bewusst noch ohne Lösungssuche** — Details im
`HANDOFF.md` (HW-8). **Workaround:** Transpose-Tracks in Legacy-Songs
nicht aktiv lassen (Clip stummschalten/entfernen), wenn Transition-Loads
kommen sollen.

### 2. Session → Grid: Transition funktioniert nicht (Design-Limit V1)

Songs mit **unterschiedlichem Session-Layout** (Rows vs. Grid) werden vom
Preflight mit `SESSION_LAYOUT_MISMATCH` abgelehnt — die Transition schlägt
ins **Hard-Swap** ab. Das ist **design-konform**: V1 unterstützt nur
Session-Playback, gemischte Layouts sind bewusst reject. Grid-Songs kann
man also immer laden (normaler Swap), aber nicht transition-fähig aus
einem Rows-Song heraus wechseln. Grid-Transitionen sind ein Post-V1-
Kandidat.

### 3. Geladene (gesperrte) Spuren leuchten grün — Aktivierung erst beim zweiten Druck (HW-9, offen)

**Symptom:** Nach dem Graft ins OVERLAP sind die Spuren des neuen Songs
zwar stumm und launch-gesperrt, aber eine Spur, die **nicht stumm
gespeichert** war, leuchtet **grün**. Die Anzeige zeigt also den
gespeicherten Zustand statt des tatsächlichen Lock-Zustands — korrekt
wären alle neuen Spuren rot (bzw. gedimmt). Wer die Spur starten will,
muss **zweimal** drücken: der erste Druck schaltet auf rot (Toggle ins
Inaktive), erst der zweite Druck aktiviert die Spur wirklich und sie
spielt.

**Einordnung:** Anzeig-/Toggle-Sequenz-Problem, kein Audio-Problem (die
Lock-Policy selbst arbeitet korrekt — die Spur ist tatsächlich stumm).
Verwandt mit HW-3 (Locked-Tracks nicht gedimt) und dem bekannten
`activeIfNoSolo`-Verhalten. **Status: Fix im Branch** (`b2403848`), **Geräte-Test ausstehend**. Getestet auf `djmode-on-v1.3.0`-Basis
(Nutzerbefund 2026-11-17).

### 4. Clip-Cursor laufen im OVERLAP spurweise unterschiedlich (HW-10, offen)

**Symptom:** Nach dem Load im Übergangsmodus (OVERLAP, vor dem Finish)
laufen die Lauflicht-Cursor der Spuren **uneinheitlich** — manche Spuren
zählen rückwärts, manche vorwärts.

**Einordnung:** Nutzerbefund auf `djmode-on-v1.3.0` (2026-11-17), **noch
keine Analyse**. Auffällig ist, dass der Graft die Clips unverändert
übernimmt (nur die Section wird umgebogen) und die neuen Clips im OVERLAP
nie gestartet werden — ihre Position ist damit möglicherweise undefiniert.
Ob die Cursor-Richtung auch **hörbar** falsch ist (echte Playback-Position)
oder **nur die Anzeige**, ist der entscheidende nächste Test: Spur
aktivieren und beobachten, ob der Cursor danach korrekt läuft.
**Status: Fix im Branch** (`b2403848`), **Geräte-Test ausstehend** — Ursache gefunden (`TODO-23602a07`).

### 5. SHIFT + Mute im OVERLAP: neuer Track startet außerhalb der Phase (HW-11, offen)

**Symptom:** Drückt man den Mute-/Track-Button des neuen Tracks **normal**,
startet die Spur quantisiert im Takt — alles synchron. Mit **SHIFT + Mute**
(Sofort-Start) startet sie **daneben**; erst Stop und erneutes Play auf dem
Transport bringt saubere Synchronisation.

**Einordnung:** Nutzerbefund auf `djmode-on-v1.3.0` (2026-11-17), **noch
keine Analyse**. Der SHIFT-Weg läuft über den Upstream-„late start“, also
Start zum aktuellen Tick statt am Raster. Bei Clips, die erst kurz vorher in
den laufenden Song übernommen (gegraftet) wurden, fehlt offenbar die
Verankerung an den aktuellen Session-Takt. **Status: Fix im Branch** (`47bc689b`, Re-Sync bei Instant-Aktivierung; Build + Tests grün), **Geräte-Test ausstehend** (`TODO-25219806`).

## Referenzen

- `DESIGN-song-transition-mode.md` — vollständige Design-Semantik, Invarianten, Phasen
- `HANDOFF.md` — Projektstand, offene Aufgaben, Known-Issue-Historie (HW-3, HW-6, HW-8, HW-9, HW-10, HW-11)
- `KNOWLEDGE.md` — Build-/Testbefehle, Geräte-Rezepte (Flash, SysEx-Log), Songformat-Fakten, HW-Befund-Tabelle
- `firmware_artifacts/magnitude-kreise-2026-10-07.md` — Scan der Song-Bibliothek
- `src/deluge/model/song/crossload_*.cpp` — Implementierung
  (Preflight, Plan, Graft, Transfer, Finish, Lock-Policy)
