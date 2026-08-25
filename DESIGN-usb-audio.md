# Deluge als USB-Audio-Host — technisch belastbarer Umsetzungsplan

**Ziel:** Der Deluge arbeitet im USB-Host-Modus mit einem Class-Compliant-
USB-Audiointerface. Die erste Version unterstützt bewusst nur einen klar
abgegrenzten Stereo-Pfad. Mehrkanal-Routing folgt erst nach bestandenem
Transport-, Clock- und CPU-Gate.

**Basis:** Deluge Community Firmware 1.3.0 Beta, Commit `685b4fb`
(shallow Clone, direkt im Projektordner).

**Status:** Technische Planung. Noch keine Implementierung und kein
Hardware-Nachweis.

---

## 1. V1-Scope

### Muss funktionieren

- USB-Host, USB Audio Class 1 (UAC1), Full-Speed
- genau ein Stereo-Input und ein Stereo-Output
- 44,1 kHz
- zunächst ein festgelegtes PCM-Format, vorzugsweise 24 Bit packed; 16 Bit bleibt
  als Spike-/Kompatibilitätsformat zulässig
- gleichzeitiger Betrieb des internen SSI0-Codecs
- USB-Audio-IN kann auf dem internen Stereo-Ausgang abgehört/aufgenommen werden
- der interne Stereo-Mix kann an USB-Audio-OUT gesendet werden
- Hot-Unplug endet kontrolliert und ohne Absturz
- vorhandenes USB-MIDI bleibt ohne Regression nutzbar; gleichzeitiger Betrieb
  von MIDI und Audio ist ein explizites Gate, keine Annahme

### Nicht Bestandteil von V1

- frei routbares 8x8- oder 32x32-Audio
- UAC2
- High-Speed-USB
- mehrere Audiointerfaces gleichzeitig
- beliebige Sample-Rates
- Aggregate Devices
- garantierte Kompatibilität mit allen „Class-Compliant“-Interfaces
- vollständige Feature-Unit-Unterstützung; Mute/Volume sind optional, wenn der
  Stream ohne sie funktioniert

### Go/No-Go

Der USB-Audio-Pfad wird erst in AudioEngine, Song-Modell und UI integriert,
wenn M0 nachweislich besteht. Ein Descriptor-Dump oder einzelne Pakete sind
noch kein bestandenes M0.

---

## 2. Verifizierter Ist-Zustand

### 2.1 Audio

- `src/RZA1/cpu_specific.h:81-84` setzt je einen Stereo-Ein- und -Ausgang
  sowie die zugehörigen Zweierpotenz-Magnituden.
- `src/definitions.h:53-54` leitet daraus die Mono-Kanalzahlen ab.
- Die SSI-DMA-Puffer skalieren ihre Größe mit diesen Konstanten:
  `src/deluge/drivers/ssi/ssi.c:23-25`.
- Das bedeutet **nicht**, dass die gesamte Engine frei mehrkanalfähig ist.
  Der Renderpfad arbeitet mit `StereoSample { l, r }`
  (`src/deluge/dsp/stereo_sample.h:25`) und schreibt explizit nur Kanal 0
  und 1 (`src/deluge/processing/engines/audio_engine.cpp:1191-1197`).
- Auch Monitoring liest explizit `input_ptr[0]` und `input_ptr[1]`
  (`src/deluge/processing/audio_output.cpp:230-231`).
- Die vorhandene Eingangsauswahl kennt LEFT, RIGHT, STEREO und BALANCED, aber
  keine dynamische Geräte-/Kanal-ID
  (`src/definitions_cxx.hpp:853` und
  `src/deluge/gui/context_menu/audio_input_selector.cpp`).

**Folgerung:** Die SSI-Puffer sind statisch kanalparametrisiert; AudioEngine,
Routing, Recorder und UI sind dagegen im Kern stereo. V1 bleibt deshalb stereo.

### 2.2 USB

- Laufzeitwechsel zwischen Host und Peripheral existiert über
  `openUSBHost()` / `openUSBPeripheral()`
  (`src/RZA1/usb/USBConnection.c:60,89`).
- Der vorhandene Host-Class-Treiber ist auf USB-MIDI/Hub zugeschnitten.
- Der Tree enthält bereits ISO-Fragmente:
  - ISO-Pipe-Typ und Endpoint-Erkennung:
    `r_usb_hdriver.c:1836-1844`
  - ISO wird bei laufendem Transfer anders als Bulk behandelt:
    `r_usb_hdriver.c:257`
  - öffentliche Pipe-Transfers:
    `r_usb_usbif_api.c:1189,1291`
  - ISO-spezifische Callback-/Restart- und NRDY-Zweige:
    `r_usb_hlibusbip.c:1147-1179,1441`
- Trotzdem existiert **kein nachgewiesener, für kontinuierliches USB-Audio
  integrierter Host-Datenpfad**. Die aktiven BRDY/BEMP-Interruptpfade rufen die
  MIDI-/Hub-Spezialpfade auf (`r_usb_hdriver.c:623,631`), und ein SOF-Ereignis
  wird im aktuellen Pfad ohne weitere Verarbeitung beendet
  (`r_usb_preg_abs.c:300`).
- ISO-Pipes sind derzeit auf Pipe 1 oder 2 beschränkt
  (`r_usb_hdriver.c:1838-1840`). USB-MIDI verwendet Pipe 1 zum Senden und ab
  Pipe 2 zum Empfangen
  (`src/RZA1/usb/userdef/r_usb_hmidi_config.h:40-47`).

**Folgerung:** Es fehlt nicht „sämtlicher ISO-Code“. Es fehlen die belastbare
Integration, kontinuierliches Scheduling, Audio-Class-Treiber, konfliktfreie
Pipe-Zuteilung und der Hardware-Nachweis. Der Pipe-Konflikt ist ein M0-Blocker.

---

## 3. Protokollgrenze

### 3.1 UAC1, nicht UAC2

V1 implementiert UAC1 Full-Speed. Der Class-Treiber muss mindestens verarbeiten:

- AudioControl- und AudioStreaming-Interfaces
- Interface Association bzw. zusammengesetzte Geräte, soweit im Zielgerät nötig
- Alternate Settings, insbesondere Zero-Bandwidth und Streaming-Altsetting
- Format-Type-I-Descriptor: Kanalzahl, Subframe-Größe, Bitauflösung und Raten
- isochrone Endpoint-Descriptoren inklusive Synchronisationstyp
- optionalen Synchronisations-/Feedback-Endpunkt
- UAC1 Sampling-Frequency Control am Streaming-Endpunkt (`SET_CUR`, drei Byte)

„Clock Source Entity“ ist UAC2-Terminologie und wird für V1 nicht als
UAC1-Mechanismus eingeplant. Ein Gerät kann eine feste Rate besitzen oder
`SET_CUR` ablehnen; das muss aus Descriptoren und Request-Ergebnis folgen.

### 3.2 Paketgrößen bei 44,1 kHz

44,1 kHz sind nicht ganzzahlig durch 1.000 USB-Frames/s teilbar. Der Stream
enthält deshalb im Mittel 44,1 Sampleframes pro Millisekunde, typischerweise eine
Folge aus 44 und 45 Sampleframes.

Für Stereo ergeben sich:

| Format | 44 Frames | 45 Frames |
|---|---:|---:|
| 16 Bit, 2 Kanäle | 176 Byte | 180 Byte |
| 24 Bit packed, 2 Kanäle | 264 Byte | 270 Byte |

Der Transport darf weder konstante 132-Byte-Pakete annehmen noch die Paketlänge
allein aus der nominellen Sample-Rate ableiten. Maßgeblich sind Descriptor,
Endpoint-MaxPacketSize, Synchronisationstyp und gegebenenfalls Feedback.

### 3.3 Bandbreite

UAC1 Full-Speed erlaubt pro isochronem Endpoint maximal 1.023 Byte pro
1-ms-Frame. Ein 32x32-Versprechen ist daher kein Beleg für UAC1 Full-Speed.
Der MPC One bleibt lediglich eine Produktreferenz dafür, dass ein Standalone-
Gerät externe Audiointerfaces bedienen kann; er beweist weder diesen Treiber
noch diese Hardwarearchitektur.

---

## 4. Clock-Domains und Latenz

Es existieren mindestens zwei unabhängige Taktquellen:

1. SSI0/CS4270 und damit der interne 44,1-kHz-Rendertakt
2. die Clock des USB-Audiointerfaces

Gleiche Nominalrate bedeutet nicht gleiche reale Frequenz. Ein Ringbuffer mit
8-16 ms Reserve glättet kurzfristigen USB-Jitter, verhindert aber keinen
langfristigen Drift. Ohne Regelung läuft der Buffer irgendwann leer oder voll.

### 4.1 USB OUT

Der Host muss Pakete gemäß Endpoint-Synchronisation erzeugen:

- Bei asynchronem OUT mit Feedback-Endpunkt wird die gemeldete Rate gefiltert
  und für Paketplanung/Füllstandsregelung verwendet.
- Bei adaptivem/synchronem Endpoint gilt das durch Descriptor und Controller
  vorgegebene Verfahren.
- Wenn USB- und SSI-Clock nicht gekoppelt sind, wird der interne Stereo-Mix über
  einen kleinen adaptiven Fractional-Resampler in die USB-Domain überführt.

### 4.2 USB IN

Die vom Gerät gelieferten Paketgrößen bestimmen die USB-Eingangsrate. Für
Monitoring und Aufnahme in der SSI-/AudioEngine-Domain wird ein Ringbuffer mit
Füllstandsregler und adaptiver Driftkorrektur benötigt. Einzelne Samples hart zu
duplizieren oder zu verwerfen ist höchstens ein diagnostischer Spike, nicht das
Qualitätsziel.

### 4.3 Separat: 48 kHz

Die dauerhafte Driftkorrektur bei nominell 44,1 kHz und die Konvertierung
44,1↔48 kHz sind unterschiedliche Probleme. 48 kHz wird erst nach stabiler
44,1-kHz-V1 geplant.

### Messgrößen

- Ringbuffer-Minimum, -Maximum und Zielwert
- Under-/Overruns
- Feedback-Rohwert und gefilterte Rate
- Resampler-Ratio und Regelabweichung
- Pakete pro Sekunde sowie 44/45-Verteilung
- CPU-Zeit und maximale ISR-Laufzeit
- BRDY/BEMP/NRDY/FIFO-/Frame-Fehler

---

## 5. Zielarchitektur V1

```text
USB UAC1 Interface
  AC/AS Deskriptoren + Control Requests
                │
                ▼
UsbAudioDevice
  - Geräte-/Altsetting-Auswahl
  - Format und Endpoint-Sync-Type
  - Start/Stop/Disconnect State Machine
                │
                ▼
UsbIsoTransport
  - Pipe Allocation
  - 1-ms Transfer Scheduling
  - IN/OUT Packet Metadata
  - ISR-sichere SPSC-Ringbuffer
                │
        ┌───────┴────────┐
        ▼                ▼
 Adaptive Clock      Diagnosezähler
 Bridge IN/OUT
        │
        ▼
Stereo Audio Adapter
  USB IN -> Monitoring/Recorder
  Stereo Mix -> USB OUT
        │
        ▼
Bestehende AudioEngine (Stereo) + SSI0
```

### Schichten

1. **Treiberkorrektur in `src/RZA1/usb/`**
   - generische BRDY/BEMP-Behandlung für zugewiesene ISO-Pipes
   - kontrolliertes SOF-/Frame-Scheduling, falls für den Controllerpfad nötig
   - dynamische oder wenigstens konfliktfrei geplante Pipe-Zuteilung
   - MIDI-Spezialpfade dürfen nicht stillschweigend ISO-Ereignisse konsumieren

2. **`src/deluge/io/usb_audio/usb_audio_device.*`**
   - UAC1-Descriptorparser und Streaming-State-Machine
   - keine Audiopufferlogik im Parser

3. **`usb_audio_transport.*`**
   - Transfer-Queues, Packet-Metadaten und SPSC-Ringbuffer
   - ISR produziert/konsumiert nur vorbereitete Blöcke; keine Allokation, Logs
     oder komplexen Descriptoroperationen in der ISR

4. **`usb_audio_clock_bridge.*`**
   - Füllstandsregler, Feedbackfilter, adaptiver Resampler
   - unabhängig vom UAC-Descriptorparser testbar

5. **Stereo-Adapter zur AudioEngine**
   - V1 ergänzt explizite USB-STEREO-Quellen/-Senken
   - keine Erhöhung von `NUM_MONO_*` als Ersatz für Routing

### Speicher- und Nebenläufigkeitsregeln

- Puffer werden vor Streamstart statisch bzw. aus einer festen Reserve angelegt.
- USB-ISR und AudioEngine kommunizieren über Single-Producer/Single-Consumer-
  Indizes mit definierter Memory-Ordering-Strategie.
- Kein Mutex, keine Heap-Allokation und kein Datei-I/O in Echtzeitpfaden.
- Disconnect setzt zunächst den Streamzustand atomar auf STOPPING, deaktiviert
  Pipes/Interrupts und gibt Speicher erst frei, wenn kein ISR-Zugriff mehr
  möglich ist.

---

## 6. Meilensteine und Gates

### M0 — Hardware-Machbarkeit

#### M0.1 Descriptor- und Pipe-Spike

**Lieferumfang**
- Zielinterface wird zuverlässig enumeriert.
- AC/AS, Altsettings, Format und Endpoints werden als strukturierter Dump
  ausgegeben.
- Eine explizite Pipe-Belegung für Audio sowie MIDI/Hub wird erstellt.

**Exit**
- Kein Pipe-Doppelbesitz.
- Zero-Bandwidth/Streaming-Altsetting kann gesetzt und zurückgesetzt werden.
- Unbekannte/inkompatible Descriptoren führen zu sauberer Ablehnung.

**Stop/Fallback**
- Kann der Controller nicht gleichzeitig die benötigten Pipe-Typen bereitstellen,
  wird V1 auf „Audio oder MIDI“ begrenzt oder das Projekt gestoppt. Keine stille
  Regression von MIDI.

#### M0.2 ISO OUT

**Lieferumfang**
- kontinuierliche 44,1-kHz-Testdaten zum Interface
- korrekte variable Paketplanung
- Transferzähler und Fehlertelemetrie

**Exit**
- mindestens 2 Stunden ohne unerklärten Transferstillstand
- keine FIFO-Overruns und keine wachsende Fehlerzahl
- hörbarer bzw. extern gemessener stabiler Testton

#### M0.3 ISO IN

**Lieferumfang**
- kontinuierlicher Empfang variabler Pakete
- Rohdaten-Ringbuffer und Sequenz-/Längenprüfung

**Exit**
- mindestens 2 Stunden ohne Transferstillstand
- plausible Samplefolge und Paketstatistik
- kein Speicherfehler bei Start/Stop/Hot-Unplug

#### M0.4 Full-Duplex und Clock-Bridge

**Lieferumfang**
- IN und OUT gleichzeitig
- Füllstandsregler, Feedbackbehandlung soweit erforderlich und adaptive
  Driftkorrektur

**Exit**
- 8-Stunden-Lauf ohne Under-/Overrun nach Einregelphase
- Ringbufferfüllstand bleibt begrenzt um den Zielwert
- keine hörbaren periodischen Klicks
- gemessene CPU-/ISR-Reserve wird dokumentiert

#### M0.5 MIDI parallel und Recovery

**Lieferumfang**
- Audio plus vorhandene USB-MIDI-Sende-/Empfangspfade
- wiederholtes Connect/Disconnect und Stream-Recovery

**Exit**
- MIDI-Dauertest parallel zu 8 Stunden Audio ohne verlorenen Treiberzustand
- mindestens 100 Start/Stop- und 50 Hot-Unplug-Zyklen ohne Absturz
- nach Fehler entweder kontrollierter Neustart oder klarer deaktivierter Zustand

**M0-Go:** Alle Teilgates bestanden. Erst dann M1.

### M1 — UAC1-Gerätelayer

**Lieferumfang**
- begrenzter, bounds-geprüfter Descriptorparser
- Geräte-/Interface-/Altsetting-Auswahl
- UAC1 Sampling-Frequency Request, wenn unterstützt
- Start/Stop/Disconnect-State-Machine
- Capability-Objekt für exakt den V1-Stereofall

**Tests/Evidenz**
- Host-Tests mit gültigen und fehlerhaften Descriptor-Fixtures
- Hardwaretests mit mindestens zwei bewusst unterschiedlichen UAC1-Geräten,
  sofern verfügbar
- keine Kompatibilitätsbehauptung für ungetestete Geräte

**Exit**
- unterstützte Geräte starten reproduzierbar
- nicht unterstützte Formate werden mit konkretem Grund abgelehnt

### M2 — AudioEngine-Stereo-Integration

**Lieferumfang**
- USB Stereo IN als explizite Monitoring-/Recorderquelle
- interner Stereo-Mix als USB Stereo OUT
- fest definierte Gain-/Clipping-/Sampleformat-Konvertierung
- Echtzeittelemetrie ohne Logging im Hot Path

**Tests/Evidenz**
- numerische Tests für 16/24-Bit-Konvertierung und Resampler
- Loopback-Messung auf Hardware
- CPU-Last mit realistischem Song, Effekten, Aufnahme und USB-MIDI

**Exit**
- keine zusätzliche Voice-Culling-Spitze außerhalb des akzeptierten Budgets
- keine hörbaren Dropouts im Belastungstest
- interner Codec bleibt unverändert nutzbar

### M3 — Minimales Routing und Persistenz

**Lieferumfang**
- stabile Geräte-/Kanalabstraktion für `USB Stereo In` und `USB Stereo Out`
- Song-Dateiformat nur, wenn Routing wirklich songspezifisch sein soll
- Abwärtskompatibilität: alte Songs laden unverändert; unbekannte neue Tags
  werden von älteren Versionen entsprechend bestehender Regeln behandelt

**Exit**
- Routing speichert/lädt deterministisch
- fehlendes Interface beim Songload führt zu „offline/unavailable“, nicht zu
  falschem Kanal oder Absturz

### M4 — UI und Recovery

**Lieferumfang**
- Gerät, Format, Streamstatus, Fehler und Bufferzustand im OLED-Workflow
- Kanalwahl für den begrenzten Stereo-Scope
- verständliche Meldungen bei inkompatiblem Gerät/Rate/Format

**Exit**
- vollständiger Workflow ohne Computer
- Hot-Unplug während Playback/Recording bleibt bedienbar

### M5 — Mehrkanal-Entscheidung

Kein automatischer Folgeschritt. Zuerst Architektur- und CPU-Review:

- Soll die Engine intern stereo bleiben und nur mehrere Stereo-Busse zu USB
  ausgeben?
- Oder wird ein echtes N-Kanal-Routingmodell benötigt?
- Welche Recorder-, Monitoring-, FX- und Songformatpfade müssen dafür geändert
  werden?
- Welche Full-Speed-Bandbreite bleibt beim gewählten Format real übrig?

Erst nach diesem Review werden 4x4/8x8-Ziele festgelegt. 32x32 gehört nicht in
den UAC1-Full-Speed-Plan.

---

## 7. Testmatrix

### Ohne Hardware

- Descriptorparser: Bounds, unbekannte Subtypen, mehrere Altsettings
- Paketplaner: langfristig exakt 44.100 Frames/s, korrekte 44/45-Verteilung
- Formatkonvertierung: 16/24 Bit, Sign Extension, Endianness, Saturation
- Ringbuffer: Wraparound, Producer/Consumer-Interleavings, Under-/Overrun
- Feedbackfilter/Füllstandsregler: synthetischer Clock-Drift und Jitter
- State Machine: Start, Stop, Fehler, Disconnect in jedem Zustand

### Mit Hardware

- jede unterstützte Kombination aus Gerät, IN/OUT, Bitbreite und Feedbacktyp
- 2 h je Richtung, 8 h Full-Duplex, Belastung mit USB-MIDI
- wiederholter Hotplug und fehlerhafter Start
- Loopback auf Sampleverluste, Latenz, Frequenzfehler und Klicks
- CPU- und maximale ISR-Zeit, nicht nur Durchschnittslast

QEMU/Host-Tests ersetzen keinen USB-Controller- und Clock-Domain-Test.

---

## 8. Risiken

| Risiko / Trigger | Auswirkung | Mitigation / Entscheidung |
|---|---|---|
| Pipe 1/2 bleiben exklusiv für ISO nötig | MIDI und Audio kollidieren | M0.1; Pipe-Allocator/Remapping oder V1 klar auf exklusiven Modus begrenzen |
| MIDI-Spezial-ISR verschluckt ISO-Ereignisse | Stream stoppt oder Datenverlust | generische Dispatch-Schicht pro Pipe; Regressionstest für MIDI/Hub |
| Clock-Drift trotz 44,1 kHz | periodische Dropouts | Feedback/Füllstandsregelung plus adaptive Driftkorrektur vor Integration |
| unbekannter Endpoint-Sync-Type | falsches Scheduling | Descriptor-getriebene Strategie; unbekannte Kombination ablehnen |
| CPU-/ISR-Budget reicht nicht | Voice Culling, Audiofehler | M0/M2 messen; Stereo-Scope, feste Puffer, optimierter Resampler |
| Hot-Unplug während ISR | Use-after-free/Freeze | STOPPING-State, Interrupt/Pipe-Quiesce, danach Speicherfreigabe |
| Gerät ist UAC2 oder proprietär | keine Verbindung | klare Fehlermeldung; kein stilles Fallback |
| Mehrkanal wird als Makroänderung behandelt | Architekturbruch | M5 separates Design-Gate |

---

## 9. Entscheidungen und offene Punkte

### Festgelegt

1. V1 ist UAC1 Full-Speed, 44,1 kHz, genau Stereo-IN plus Stereo-OUT.
2. M0 ist ein echtes Hardware-Go/No-Go.
3. Ringbuffer ohne Driftregelung gilt nicht als Lösung.
4. USB-MIDI parallel ist ein zu beweisendes Gate.
5. Mehrkanal folgt nicht vor stabiler Stereo-V1.

### Vor M0 festzulegen

1. Konkrete zwei Zielinterfaces mit dokumentiertem UAC-Modus und verfügbaren
   IN/OUT-Endpunkten
2. Startformat: 16 Bit für den ersten Transportspike oder direkt 24 Bit packed
3. Messmittel: USB-Analyzer/Controller-Telemetrie, Audio-Loopback und UART/SysEx
4. akzeptiertes CPU-/ISR-Budget und Ziel-Latenz
5. ob V1 notfalls USB-Audio exklusiv ohne gleichzeitiges externes USB-MIDI
   ausliefern dürfte; Standardziel bleibt Parallelbetrieb

---

## 10. Aufwand

Ohne Hardware-Spike ist eine genaue Schätzung nicht seriös.

- **M0:** etwa 4-8 Wochen, hohe Unsicherheit
- **M1-M4 nach bestandenem M0:** etwa 10-18 weitere Wochen
- **Härtung und Gerätekompatibilität:** fortlaufend, abhängig von Testhardware
- **Mehrkanal:** eigenes Folgeprojekt

Ein gescheitertes M0 ist ein valides Ergebnis und verhindert, dass UI,
Songformat und Routing auf einem unbewiesenen Transport aufgebaut werden.
