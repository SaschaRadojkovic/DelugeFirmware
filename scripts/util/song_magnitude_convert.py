#!/usr/bin/env python3

# Deluge song magnitude converter: rewrite whole song libraries from their
# current tick magnitude (inputTickMagnitude) to a target magnitude
# (default 3) so that crossload / Song Transition Mode works across the whole library.
#
# HARD FORMAT RULES (verified against firmware sources and the real library):
# - Song XMLs are NOT reliably well-formed (284 of 1540 files fail expat, 270 of
#   them on a duplicate attribute). Therefore NO XML parser is used. The file is
#   read as text and only the affected attributes/blobs are rewritten by regex;
#   everything else must survive byte-exact (tabs, indentation, unknown tags
#   like midiLoopback, commas, ordering).
# - Files are read/written as latin-1 (1:1 byte<->char) so untouched regions
#   round-trip byte-exact regardless of encoding.
# - Magnitude: attribute inputTickMagnitude="N" on the <song> opening tag
#   (song.cpp). Missing attribute -> file is reported as
#   "skipped:missing_tag" and copied unchanged (never invent the attribute).
# - 1 bar = 96 * 2^magnitude ticks.
# - Hex blobs, pos/length are 8 hex chars each, read as uint32 (firmware uses
#   them signed but they stay < 2^31). Empirically validated strides
#   (velocity <= 127, pos/length < 1e7). Velocity is a real discriminator, but
#   lift is NOT: note_row.cpp writes it as a raw uint8 and this library really
#   contains lift values up to 255, so checking it would reject 26 good files.
#     noteDataWithSplitProb="0x..."        stride 28 (pos,len,vel,lift,prob,iter4,fill)
#     noteDataWithIteranceAndFill="0x..."  stride 26 (nightly 1.3 builds before custom
#                                          iterances: note_row.cpp:3518-3524)
#     noteDataWithLift="0x..."             stride 22 (pos,len,vel,lift,prob)
#     noteData="0x..."                     stride 20 (pos,len,vel,prob)
#     clipInstances / trackInstances      stride 24 (pos,len,clipCode; clipCode NOT
#                                          scaled) - output.cpp:338 reads both names
#                                          with the identical layout, so they alias.
#   SplitProb / IteranceAndFill / clipInstances strides are fixed by their tag.
#   noteData and noteDataWithLift only ever use 20 or 22 (note_row.cpp:3505-3527);
#   both are tried and exactly one must be plausible: no candidate ->
#   reject:unknown_note_format, more than one -> reject:ambiguous_note_stride
#   (picking the first would silently rewrite note records in the wrong layout).
# - Notes stored as XML by firmware before V1.4 (`<notes>` containing
#   `<note pos="N" length="N" />`, note_row.cpp:3287-3330) keep their ticks in
#   decimal attributes this converter does not parse -> reject:legacy_note_xml
#   rather than half-converting the file.
# - Automation parameters are hex strings: 8 hex = value only (NOT ticks,
#   stays); 8 + k*16 hex = value + k*(value8 + pos8). Bit 31 of pos is the
#   "interpolated" flag (auto_param.cpp, AutoParam::writeToFile): keep it,
#   scale only (pos & 0x7FFFFFFF); reject if the scaled pos >= 2^31.
#   vendorId/productId are MIDI device IDs, not automation: never touched.
# - Decimal tick fields: length="N"/trackLength="N" (Clip loopLength and
#   NoteRow loopLengthIfIndependent), currentTrackInstanceArrangementPos="N",
#   tripletsLevel="N" (song.h:204 "number of ticks in one of the three triplets",
#   written from xZoom in timeline_view.cpp:401 and only ever compared against
#   tick / xZoom values, timeline_view.cpp:415-490 and clip_view.cpp:328-347;
#   written and read without any magnitude correction in song.cpp:1205-1206 and
#   song.cpp:1700-1703), plus the display fields xZoom, xZoomArrangementView,
#   xScroll,
#   xScrollArrangementView, xScrollSongView, xZoomSongView (they are stored in
#   ticks: song.cpp:145/146 builds the defaults by shifting a bar length by the
#   magnitude); the display fields are counted as the "zoom" category.
# - NOT scaled (not ticks): startSamplePos, endSamplePos, preview,
#   notePattern, all sampler *Note* raster data and everything else.
#   Also checked and NOT ticks: startLoopPos/endLoopPos (sample loop points),
#   songGridScrollX/Y (track index), sequenceLength (arp steps),
#   yScroll*/drums*/inKey* (row based), retrigPhase (oscillator phase).
#   Suspicious-looking unhandled attributes are listed in the report as
#   not_scaled_needs_review: hex attributes of unexpected length.
# - SyncLevel fields have TWO encodings inside the very same file:
#   a) magnitude-coded: fileValue = internal - 1 + magnitude (song.cpp:5836
#      writeAbsoluteSyncLevelToFile), read back as internal = fileValue + 1 -
#      magnitude clamped to 1..9 (song.cpp:5821-5833). Writers pass the Song:
#      sound.cpp:4230 (output / drum arpeggiator), sound.cpp:4173-4195 (lfo1..4),
#      mod_controllable_audio.cpp:422/466 (delay / sidechain), song.cpp:1203
#      (swingInterval).
#   b) RAW internal value: ArpeggiatorSettings::writeCommonParamsToFile runs with
#      songToConvertSyncLevel == nullptr and falls back to the plain
#      writeAttribute("syncLevel", syncLevel) (arpeggiator.cpp:1847-1854; the
#      reader mirrors that at arpeggiator.cpp:1735-1742). That nullptr is passed
#      by the clip-level arpeggiator override (instrument_clip.cpp:2405, read
#      with nullptr at instrument_clip.cpp:2678) and by non-audio drums
#      (non_audio_drum.cpp:90, read :106), whose tags are the ones this firmware
#      really writes: midiOutput (midi_drum.cpp:89) and gateOutput
#      (gate_drum.cpp:77).
#   WHY THE FILE VALUE IS THE MUSICAL VALUE (measured on the real library:
#   "Firewall 4" played its synced delays/LFOs twice as fast after the first
#   conversion, which is what the previous +delta rule produced):
#   the internal SyncLevel is MAGNITUDE-RELATIVE - sync.cpp:56-78 turns it into
#   noteLength = 3 << (SYNC_LEVEL_256TH - level) ticks and names that through
#   getNoteMagnitudeFfromNoteLength(noteLength, magnitude) (functions.cpp:1854),
#   and the runtime does the same (sidechain.cpp:97-118 shifts its rate by
#   9 - syncLevel ticks). So the real duration is
#       2^(9 - internal) ticks / (96 << magnitude) bars,
#   i.e. raising the magnitude shortens an unchanged internal value by 2^delta.
#   The magnitude-coded FILE value is the one that carries the musical value:
#   file 7 at magnitude 2 -> internal 6 -> "16th-notes", and file 7 at
#   magnitude 3 -> internal 5 -> "16th-notes" again; file 8 at magnitude 3 ->
#   internal 6 -> "32nd-notes" (twice as fast - the bug).
#   Therefore:
#   a) every syncLevel / swingInterval the firmware READS through
#      convertSyncLevelFromFileValueToInternalValue keeps its file value
#      UNCHANGED (counted as synclevel_kept); the firmware re-derives the
#      internal value from the new inputTickMagnitude itself. Writers that go
#      this way: sound.cpp:4230 (output / drum arpeggiator), sound.cpp:4173-4195
#      (lfo1..4), mod_controllable_audio.cpp:422/466 (delay / sidechain),
#      song.cpp:1203 (swingInterval), and the reverb <compressor> syncLevel,
#      which song.cpp:1264 writes raw but song.cpp:1499-1502 reads
#      magnitude-converted - the read decides, so it stays unchanged too.
#      If value + 1 - target falls outside 1..9 the firmware clamps it and the
#      value cannot be carried exactly at the target magnitude -> counted as
#      synclevel_out_of_range (report only).
#   b) the RAW internal values (clip-level arpeggiator override and non-audio
#      drums, written with songToConvertSyncLevel == nullptr at
#      arpeggiator.cpp:1847-1854 and read raw at arpeggiator.cpp:1735-1742,
#      instrument_clip.cpp:2678, non_audio_drum.cpp:106; the tags this firmware
#      really writes are midiOutput (midi_drum.cpp:89) and gateOutput
#      (gate_drum.cpp:77)) store the internal value of the OLD magnitude, so
#      they must be shifted by -delta (counted as synclevel_raw_shifted; when
#      the 1..9 clamp bites, synclevel_clamped).
#   The decision is made per attribute from the enclosing tag chain, using a
#   tolerant scanner over `<tag`, `<tag .../>`, `>` and `</tag` (the files are
#   not well-formed, so no XML parser): a syncLevel inside an <arpeggiator>
#   directly under instrumentClip/audioClip, or inside a non-audio drum block,
#   is the raw case. 0 means "off", stays 0 in both encodings and is counted in
#   neither.
# - Tempo: timePerTimerTick="I" + timerTickFraction="F" form the uint64
#   (I<<32)|F (samples per timer tick, 64.32 fixed point, both halves are
#   written as signed int32 text). If either attribute is absent the tempo of a
#   file that must change magnitude cannot be carried over ->
#   reject:tempo_missing. BPM = 110250 / (total/2^32 * 2^mag)
#   (playback_handler.cpp). Magnitude change: total >>= delta (delta > 0) or
#   total <<= -delta (delta < 0); if the BPM shifts by more than 0.01 ->
#   reject:tempo_precision.
# - Overflow: every scaled 8-hex tick value must stay < 2^31, every decimal
#   tick value < 1610612736 (kMaxSequenceLength) -> reject:tick_overflow.
# - Down-conversion (delta < 0) only if every tick value (pos, length, clip
#   instances, automation pos, decimal fields) is evenly divisible by
#   2^(-delta) -> otherwise reject:lossy_downscale.
#
# Usage:
#   Dry-run (writes nothing, prints report):
#     python3 song_magnitude_convert.py SRC_DIR DST_DIR [--target-magnitude 3]
#   Convert: writes converted tree to DST_DIR (never touches SRC_DIR, never
#   overwrites an existing destination file). --keep-rejected additionally copies
#   rejected files byte-identical so no song is lost from the copy (their status
#   stays rejected:<reason> and their ticks keep the source magnitude):
#     python3 song_magnitude_convert.py SRC_DIR DST_DIR --move [--jobs N] [--keep-rejected]
#   Verify an already created copy against the invariants (exit code != 0 on a
#   violation; --moves-map is needed when the source is inside KREIS folders,
#   --keep-rejected must be repeated so kept rejected files are expected):
#     python3 song_magnitude_convert.py --verify SRC_DIR DST_DIR [--moves-map F]
import argparse
import re
import sys
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_TARGET_MAGNITUDE = 3
TICK_HEX_LIMIT = 2 ** 31
K_MAX_SEQUENCE_LENGTH = 1610612736
BPM_SAMPLES_FACTOR = 110250.0
BPM_TOLERANCE = 0.01
PLAUSIBLE_TICK_MAX = 10_000_000

NOTE_BLOB_TAGS = ("noteDataWithSplitProb", "noteDataWithIteranceAndFill",
                  "noteDataWithLift", "noteData")
# The tag the firmware writes fixes the stride; noteData / noteDataWithLift only
# ever use 20 or 22, so both are tried and must yield exactly one plausible
# reading (note_row.cpp:3505-3531).
STRIDE_FIX = {"noteDataWithSplitProb": (28,), "noteDataWithIteranceAndFill": (26,),
              "noteData": (20, 22), "noteDataWithLift": (22, 20)}
# output.cpp:338 reads trackInstances and clipInstances with one and the same
# 24-hex layout, so they are aliases.
CLIP_INSTANCES_TAGS = ("clipInstances", "trackInstances")
CLIP_INSTANCES_STRIDE = 24
BLOB_TAGS = set(NOTE_BLOB_TAGS) | set(CLIP_INSTANCES_TAGS)
# Known non-automation hex attributes (MIDI USB ids, 4 hex chars). They are also
# excluded by is_automation_hex (too short), the name list is the explicit guard
# so a MIDI id can never be mistaken for automation if its length ever changes.
AUTOMATION_EXCLUDED_NAMES = {"vendorId", "productId"}
VELOCITY_LIMIT = 0x7F  # note velocity is capped at 127 by the firmware
# The tags whose <arpeggiator> child is written with a RAW syncLevel (see the
# header comment).
ARPEGGIATOR_TAG = "arpeggiator"
CLIP_TAGS = {"instrumentClip", "audioClip"}
NON_AUDIO_DRUM_TAGS = {"midiOutput", "gateOutput"}
RAW_ARP_PARENT_TAGS = CLIP_TAGS | NON_AUDIO_DRUM_TAGS

MAGNITUDE_RE = re.compile(r'\binputTickMagnitude\s*=\s*"(-?\d+)"')
NOTE_BLOB_RES = {tag: re.compile(r'\b' + tag + r'\s*=\s*"(0x[0-9a-fA-F]*)"') for tag in STRIDE_FIX}
CLIP_INSTANCES_RE = re.compile(r'\b(' + "|".join(CLIP_INSTANCES_TAGS) + r')\s*=\s*"(0x[0-9a-fA-F]*)"')
AUTOMATION_RE = re.compile(r'([A-Za-z_][A-Za-z0-9_.]*)\s*=\s*"(0x[0-9a-fA-F]*)"')
LENGTH_RE = re.compile(r'\b(length|trackLength)\s*=\s*"(-?\d+)"')
ARRANGER_POS_RE = re.compile(r'\b(currentTrackInstanceArrangementPos)\s*=\s*"(-?\d+)"')
TRIPLETS_RE = re.compile(r'\b(tripletsLevel)\s*=\s*"(-?\d+)"')
ZOOM_RE = re.compile(
    r'\b(xZoom|xZoomArrangementView|xScroll|xScrollArrangementView|xScrollSongView|xZoomSongView)\s*=\s*"(-?\d+)"'
)
SYNC_RE = re.compile(r'\b(syncLevel|swingInterval)\s*=\s*"(-?\d+)"')
# The tolerant tag scanner: an opening tag, a closing tag, or a sync attribute.
TAG_OR_SYNC_RE = re.compile(r'<\s*(/?)\s*([A-Za-z_][A-Za-z0-9_.]*)|' + SYNC_RE.pattern)
LEGACY_NOTES_RE = re.compile(r'<\s*notes[\s>/]')
TIME_PER_TICK_RE = re.compile(r'\btimePerTimerTick\s*=\s*"(-?\d+)"')
TIMER_FRACTION_RE = re.compile(r'\btimerTickFraction\s*=\s*"(-?\d+)"')
ATTR_NAME_RE = re.compile(r'([A-Za-z_][A-Za-z0-9_.]*)\s*=')
TAG_NAME_RE = re.compile(r'</?\s*([A-Za-z_][A-Za-z0-9_.]*)')
KREIS_RE = re.compile(r"^KREIS-(\d+)/")
CATEGORIES = ("notes", "instances", "automation", "decimal", "synclevel_kept",
              "synclevel_raw_shifted", "tempo", "zoom")


class Reject(Exception):
    def __init__(self, reason):
        super().__init__(reason)
        self.reason = reason


def read_song_text(path):
    """Byte-exact text: latin-1 maps every byte to one char and back."""
    return path.read_bytes().decode("latin-1")


def write_song_text(path, text):
    path.write_bytes(text.encode("latin-1"))


def parse_magnitude(text):
    """inputTickMagnitude from the <song> tag, or None when absent."""
    match = MAGNITUDE_RE.search(text)
    return int(match.group(1)) if match else None


def int_to_hex32(value):
    return "%08x" % (value & 0xFFFFFFFF)


def int32_of(bits):
    """Low 32 bits as a signed int32 (the firmware writes both tempo halves signed)."""
    bits &= 0xFFFFFFFF
    return bits - (1 << 32) if bits >= (1 << 31) else bits


def shift_value(value, delta):
    """The magnitude arithmetic; shared by the converter and the verify pass."""
    return value << delta if delta > 0 else value >> -delta


def is_divisible_by(value, delta):
    """True when value can be shifted down by -delta without losing bits."""
    return value % (1 << -delta) == 0


def scale_unsigned_tick(value, delta):
    """Scale one non-negative hex-blob tick value; None when impossible."""
    if value >= TICK_HEX_LIMIT:
        return None
    if delta < 0 and not is_divisible_by(value, delta):
        return None
    new = shift_value(value, delta)
    if new >= TICK_HEX_LIMIT:
        return None
    return new


def scale_decimal_tick(value, delta):
    """Scale one decimal tick value; None on lossy or overflow."""
    if delta < 0 and not is_divisible_by(value, delta):
        return None
    new = shift_value(value, delta)  # arithmetic shift, matches C int semantics
    if abs(new) >= K_MAX_SEQUENCE_LENGTH:
        return None
    return new


def scale_automation_pos(pos, delta):
    """Scale an automation node position, keeping bit 31 (the interpolated flag)."""
    flag = pos & 0x80000000
    body = pos & 0x7FFFFFFF
    if delta < 0 and not is_divisible_by(body, delta):
        raise Reject("lossy_downscale")
    new_body = shift_value(body, delta)
    if new_body >= (1 << 31):
        raise Reject("tick_overflow")
    return new_body | flag


def sync_file_value(value, target_mag):
    """Magnitude-coded SyncLevel: the file value is kept as it is.

    The firmware derives the magnitude-relative internal value from it at load
    time (internal = file + 1 - magnitude, song.cpp:5817), which keeps the
    musical duration identical across magnitudes. Returns (file value,
    out_of_range) where out_of_range means the firmware would clamp that
    internal value at the target magnitude.
    """
    if value == 0:
        return 0, False  # 0 means "off" (song.cpp:5821) and stays off
    return value, not (1 <= value + 1 - target_mag <= 9)


def raw_sync_value(value, delta):
    """Raw (clip-override / non-audio-drum) SyncLevel: shift by -delta.

    The file holds the internal value of the old magnitude, and that internal
    value is magnitude-relative, so a magnitude increase of delta must lower it
    by delta to keep the same duration. Returns (new value, clamped)."""
    if value == 0:
        return 0, False
    shifted = value - delta
    clamped = max(1, min(9, shifted))
    return clamped, clamped != shifted


def iter_blob_records(hexdata, stride):
    """Yield (pos, length) of every record of a hex blob."""
    for i in range(0, len(hexdata), stride):
        yield int(hexdata[i:i + 8], 16), int(hexdata[i + 8:i + 16], 16)


def note_records_plausible(hexdata, stride):
    """Firmware-validated plausibility: pos/length < 1e7, velocity <= 127.

    Velocity is the third field of every note record layout (hex offset 16).
    Lift is deliberately not checked: note_row.cpp writes it as a raw uint8 and
    real songs contain lift values up to 255.
    """
    if len(hexdata) % stride:
        return False
    for i in range(0, len(hexdata), stride):
        pos, length = int(hexdata[i:i + 8], 16), int(hexdata[i + 8:i + 16], 16)
        if pos >= PLAUSIBLE_TICK_MAX or length >= PLAUSIBLE_TICK_MAX:
            return False
        if int(hexdata[i + 16:i + 18], 16) > VELOCITY_LIMIT:
            return False
    return True


def detect_note_stride(tag, hexdata):
    """The one stride that is plausible for this blob.

    Guessing between two plausible readings would rewrite note records in the
    wrong layout, so more than one candidate is a rejection.
    """
    candidates = [stride for stride in STRIDE_FIX[tag] if note_records_plausible(hexdata, stride)]
    if len(candidates) > 1:
        raise Reject("ambiguous_note_stride")
    return candidates[0] if candidates else None


def convert_pos_length_blob(hexdata, stride, delta):
    """Scale pos and length of every record; each record's tail (velocity, lift,
    probability, iterance, clipCode ...) is copied verbatim.

    Returns (new_hex, number_of_records).
    """
    out = []
    for i in range(0, len(hexdata), stride):
        pos = int(hexdata[i:i + 8], 16)
        length = int(hexdata[i + 8:i + 16], 16)
        new_pos = scale_unsigned_tick(pos, delta)
        new_length = scale_unsigned_tick(length, delta)
        if new_pos is None or new_length is None:
            raise Reject("lossy_downscale" if delta < 0 else "tick_overflow")
        out.append(int_to_hex32(new_pos) + int_to_hex32(new_length) + hexdata[i + 16:i + stride])
    return "".join(out), len(hexdata) // stride


def convert_note_blob(tag, hexdata, delta):
    stride = detect_note_stride(tag, hexdata)
    if stride is None:
        raise Reject("unknown_note_format")
    return convert_pos_length_blob(hexdata, stride, delta)


def convert_clip_instances(hexdata, delta):
    if len(hexdata) % CLIP_INSTANCES_STRIDE:
        raise Reject("unknown_note_format")
    return convert_pos_length_blob(hexdata, CLIP_INSTANCES_STRIDE, delta)


def tag_end_index(text, start):
    """Index of the '>' that ends the tag opened at `start` (quotes respected)."""
    i = start
    in_quotes = False
    while i < len(text):
        char = text[i]
        if char == '"':
            in_quotes = not in_quotes
        elif char == ">" and not in_quotes:
            return i
        i += 1
    return len(text)


def raw_sync_positions(text):
    """Start offsets of the syncLevel attributes the firmware stores RAW.

    Those are the ones inside an <arpeggiator> directly under a clip tag, or
    inside a non-audio drum block; everything else (swingInterval, output /
    sound level arps, LFOs, delay, sidechain, reverbSidechain) is
    magnitude-coded. The scanner is deliberately tolerant: song files are not
    well-formed XML, so only `<tag`, `<tag .../>`, `</tag` and `>` are tracked
    (see the header comment).
    """
    stack = []  # (tag name, end offset when self-closing else None, raw flag)
    raw = set()
    for match in TAG_OR_SYNC_RE.finditer(text):
        closing, tag, attribute, _value = match.groups()
        while stack and stack[-1][1] is not None and stack[-1][1] < match.start():
            stack.pop()  # a self-closing element cannot be an ancestor any more
        if tag is not None:
            if closing:
                if any(entry[0] == tag for entry in stack):
                    while stack and stack[-1][0] != tag:
                        stack.pop()
                    stack.pop()
            else:
                end = tag_end_index(text, match.end())
                parent = stack[-1][0] if stack else None
                raw_flag = (tag == ARPEGGIATOR_TAG and parent in RAW_ARP_PARENT_TAGS)
                stack.append((tag, end if text[end - 1:end] == "/" else None, raw_flag))
        elif any(entry[2] for entry in stack):
            raw.add(match.start())
    return raw


def sync_matches(text):
    """Yield (match, is_raw) for every syncLevel / swingInterval attribute."""
    raw = raw_sync_positions(text)
    for match in SYNC_RE.finditer(text):
        yield match, match.start() in raw


def is_automation_hex(hexattr):
    """Automation blobs are "0x" + value8 + k*(value8 + pos8) (auto_param.cpp)."""
    return len(hexattr) >= 10 and (len(hexattr) - 10) % 16 == 0


def convert_automation_blob(hexdata, delta):
    """Scale node positions, keep parameter values and the interpolated flag.

    Returns (new_hex, number_of_nodes).
    """
    out = [hexdata[:8]]  # the current value, not a tick
    for i in range(8, len(hexdata), 16):
        value = hexdata[i:i + 8]
        pos = int(hexdata[i + 8:i + 16], 16)
        out.append(value + int_to_hex32(scale_automation_pos(pos, delta)))
    return "".join(out), (len(hexdata) - 8) // 16


def tempo_total(text):
    """timePerTimerTick/timerTickFraction as the firmware uint64, or None."""
    match_i = TIME_PER_TICK_RE.search(text)
    match_f = TIMER_FRACTION_RE.search(text)
    if not match_i or not match_f:
        return None
    high = int(match_i.group(1)) & 0xFFFFFFFF
    low = int(match_f.group(1)) & 0xFFFFFFFF
    return (high << 32) | low


def bpm_of(total, magnitude):
    return BPM_SAMPLES_FACTOR / ((total / 2 ** 32) * (2 ** magnitude))


def convert_tempo(text, delta, src_mag, target_mag):
    """Shift the 64.32 fixed point tempo so BPM stays identical. Returns (text, n)."""
    total = tempo_total(text)
    if total is None:
        # A file that must change magnitude but has no tempo pair would silently
        # play at the wrong BPM.
        raise Reject("tempo_missing")
    # Inverse of the tick direction: a higher magnitude means more ticks per
    # bar, so the samples per timer tick must shrink (playback_handler.cpp).
    new_total = shift_value(total, -delta)
    if new_total >= (1 << 64):
        raise Reject("tick_overflow")
    if abs(bpm_of(total, src_mag) - bpm_of(new_total, target_mag)) > BPM_TOLERANCE:
        raise Reject("tempo_precision")

    text = TIME_PER_TICK_RE.sub(
        lambda match: rewrite_value(match, "%d" % int32_of(new_total >> 32)), text, count=1
    )
    text = TIMER_FRACTION_RE.sub(
        lambda match: rewrite_value(match, "%d" % int32_of(new_total)), text, count=1
    )
    return text, 1


def rewrite_value(match, new_value):
    """Rebuild name="value" keeping the original name and spacing untouched."""
    return '%s"%s"' % (match.group(0).split('"')[0], new_value)


def convert_text(text, src_mag, target_mag, counts):
    """Rewrite one song's magnitude-critical fields. Raises Reject."""
    delta = target_mag - src_mag
    if delta == 0:
        return text

    if LEGACY_NOTES_RE.search(text):
        raise Reject("legacy_note_xml")

    def note_repl(match, tag):
        new_hex, num_records = convert_note_blob(tag, match.group(1)[2:], delta)
        counts["notes"] += num_records
        return rewrite_value(match, "0x" + new_hex)

    for tag in NOTE_BLOB_TAGS:
        text = NOTE_BLOB_RES[tag].sub(lambda match, t=tag: note_repl(match, t), text)

    def clip_repl(match):
        new_hex, num_records = convert_clip_instances(match.group(2)[2:], delta)
        counts["instances"] += num_records
        return rewrite_value(match, "0x" + new_hex)

    text = CLIP_INSTANCES_RE.sub(clip_repl, text)

    def automation_repl(match):
        name, hexattr = match.group(1), match.group(2)
        if name in BLOB_TAGS or name in AUTOMATION_EXCLUDED_NAMES or not is_automation_hex(hexattr):
            return match.group(0)
        new_hex, num_nodes = convert_automation_blob(hexattr[2:], delta)
        counts["automation"] += num_nodes
        return rewrite_value(match, "0x" + new_hex)

    text = AUTOMATION_RE.sub(automation_repl, text)

    def decimal_repl(match, category):
        new_value = scale_decimal_tick(int(match.group(2)), delta)
        if new_value is None:
            raise Reject("lossy_downscale" if delta < 0 else "tick_overflow")
        counts[category] += 1
        return rewrite_value(match, "%d" % new_value)

    text = LENGTH_RE.sub(lambda match: decimal_repl(match, "decimal"), text)
    text = ARRANGER_POS_RE.sub(lambda match: decimal_repl(match, "decimal"), text)
    text = TRIPLETS_RE.sub(lambda match: decimal_repl(match, "decimal"), text)
    text = ZOOM_RE.sub(lambda match: decimal_repl(match, "zoom"), text)

    text = replace_sync_values(text, delta, target_mag, counts)

    text, tempo_values = convert_tempo(text, delta, src_mag, target_mag)
    counts["tempo"] += tempo_values

    # Finally the magnitude tag itself (first occurrence = <song> opening tag).
    text = MAGNITUDE_RE.sub(lambda match: rewrite_value(match, "%d" % target_mag), text, count=1)
    return text


def replace_sync_values(text, delta, target_mag, counts):
    """Keep the magnitude-coded sync values, shift the raw ones by -delta.

    A single left-to-right pass: the earlier attribute rewrites may have shifted
    offsets, so the raw / magnitude-coded classification is done on this text.
    """
    pieces = []
    last = 0
    for match, is_raw in sync_matches(text):
        value = int(match.group(2))
        if is_raw:
            new_value, was_clamped = raw_sync_value(value, delta)
            if value != 0:
                counts["synclevel_raw_shifted"] += 1
            if was_clamped:
                counts["synclevel_clamped"] += 1
        else:
            new_value, out_of_range = sync_file_value(value, target_mag)
            if value != 0:
                counts["synclevel_kept"] += 1
            if out_of_range:
                counts["synclevel_out_of_range"] += 1
        if new_value == value:
            continue
        pieces.append(text[last:match.start()])
        pieces.append(rewrite_value(match, "%d" % new_value))
        last = match.end()
    pieces.append(text[last:])
    return "".join(pieces)


def needs_review_scan(text):
    """Attributes we did NOT scale but that a reviewer should look at."""
    flagged = set()
    for match in AUTOMATION_RE.finditer(text):
        name, hexattr = match.group(1), match.group(2)
        if name in BLOB_TAGS or name in AUTOMATION_EXCLUDED_NAMES or is_automation_hex(hexattr):
            continue
        flagged.add(name)
    return sorted(flagged)


def collect_tick_values(text):
    """Every value the converter treats as a tick, in file order.

    Verify uses this on source and destination to compare the two file by file,
    value by value (invariant 2) with the very same parsing the converter uses.
    """
    blob_tags = BLOB_TAGS
    values = []
    for tag in NOTE_BLOB_TAGS:
        for match in NOTE_BLOB_RES[tag].finditer(text):
            hexdata = match.group(1)[2:]
            stride = detect_note_stride(tag, hexdata)
            if stride is None:
                raise Reject("unknown_note_format")
            for pos, length in iter_blob_records(hexdata, stride):
                values.extend((pos, length))
    for match in CLIP_INSTANCES_RE.finditer(text):
        hexdata = match.group(2)[2:]
        if len(hexdata) % CLIP_INSTANCES_STRIDE:
            raise Reject("unknown_note_format")
        for pos, length in iter_blob_records(hexdata, CLIP_INSTANCES_STRIDE):
            values.extend((pos, length))
    for match in AUTOMATION_RE.finditer(text):
        name, hexattr = match.group(1), match.group(2)
        if name in blob_tags or name in AUTOMATION_EXCLUDED_NAMES or not is_automation_hex(hexattr):
            continue
        hexdata = hexattr[2:]
        for i in range(8, len(hexdata), 16):
            values.append(int(hexdata[i + 8:i + 16], 16) & 0x7FFFFFFF)
    for regex in (LENGTH_RE, ARRANGER_POS_RE, TRIPLETS_RE, ZOOM_RE):
        for match in regex.finditer(text):
            values.append(int(match.group(2)))
    return values


def collect_sync_values(text):
    """All SyncLevel / swingInterval file values with their encoding, file order.

    Each entry is (file value, is raw internal value); the magnitude-coded ones
    must survive a conversion unchanged, the raw ones shifted by -delta.
    """
    return [(int(match.group(2)), is_raw) for match, is_raw in sync_matches(text)]


def build_reverse_map(moves_path):
    """KREISPFAD -> ORIGINALPFAD from a moves map, plus the duplicate-key count.

    A map can carry stale flat entries next to the real KREIS path of the same
    file name: the last entry wins, and the number of such collisions is
    reported so they stay visible.
    """
    reverse = {}
    duplicates = 0
    if not moves_path:
        return reverse, duplicates
    moves_path = Path(moves_path)
    if not moves_path.is_file():
        return reverse, duplicates
    for line in moves_path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or "\t" not in line:
            continue
        orig, kreis = line.split("\t", 1)
        if kreis in reverse:
            duplicates += 1
        reverse[kreis] = orig
    return reverse, duplicates


def map_destination_rel(rel, reverse_map):
    """Restore the original folder structure for KREIS-x files."""
    if not KREIS_RE.match(rel):
        return rel  # exotic outside KREIS-*: keep path 1:1
    if rel in reverse_map:
        return reverse_map[rel]
    return rel.split("/", 1)[1]  # fallback: strip leading KREIS-<digit>/


def scan_song_files(root):
    return sorted(p for p in Path(root).rglob("*") if p.is_file() and p.suffix.lower() == ".xml")


@dataclass
class FileRecord:
    src_rel: str
    dst_rel: str
    status: str = ""  # converted | unchanged | conflict | rejected:<reason> | skipped:missing_tag
    src_mag: int = 0
    dst_mag: int = 0
    delta: int = 0
    counts: dict = field(default_factory=dict)
    needs_review: list = field(default_factory=list)


def new_counts():
    return {category: 0 for category in CATEGORIES + ("synclevel_clamped",
                                                      "synclevel_out_of_range")}


def convert_one(rel_src, src_root, target_mag, moves_map_serialized):
    """Read + convert a single file. Returns (record, new text or None)."""
    reverse_map = dict(m.split("\t", 1) for m in moves_map_serialized)
    text = read_song_text(Path(src_root) / rel_src)
    record = FileRecord(rel_src, map_destination_rel(rel_src, reverse_map))
    record.needs_review = needs_review_scan(text)
    mag = parse_magnitude(text)
    if mag is None:
        record.status = "skipped:missing_tag"
        return record, text
    record.src_mag = mag
    record.dst_mag = target_mag
    record.delta = target_mag - mag
    if record.delta == 0:
        record.status = "unchanged"
        return record, text
    counts = new_counts()
    try:
        new_text = convert_text(text, mag, target_mag, counts)
    except Reject as reject:
        record.status = "rejected:" + reject.reason
        return record, None
    record.counts = counts
    record.status = "converted"
    return record, new_text


def _convert_one_worker(args):
    return convert_one(*args)


def name_histograms(text):
    attrs = {}
    for match in ATTR_NAME_RE.finditer(text):
        attrs[match.group(1)] = attrs.get(match.group(1), 0) + 1
    tags = {}
    for match in TAG_NAME_RE.finditer(text):
        tags[match.group(1)] = tags.get(match.group(1), 0) + 1
    return attrs, tags


def run_verify(src_dir, dst_dir, target_mag, moves_path, keep_rejected=False):
    """Check the invariants over a converted copy; returns (ok, lines)."""
    lines = []
    problems = 0
    rejected_total = 0
    src_dir, dst_dir = Path(src_dir), Path(dst_dir)
    reverse_map, map_duplicates = build_reverse_map(moves_path)
    src_files = scan_song_files(src_dir)
    dst_files = {p.relative_to(dst_dir).as_posix(): p for p in scan_song_files(dst_dir)}
    expected_dst = set()
    for src_path in src_files:
        rel = src_path.relative_to(src_dir).as_posix()
        dst_rel = map_destination_rel(rel, reverse_map)
        expected_dst.add(dst_rel)
        dst_path = dst_files.get(dst_rel)
        src_text = read_song_text(src_path)
        src_mag = parse_magnitude(src_text)
        # delta 0 also covers "skipped:missing_tag": those files are copied as is.
        delta = 0 if src_mag is None else target_mag - src_mag
        if delta == 0:
            # Invariant 6: delta=0 (and missing tag) files stay byte-identical.
            if dst_path is None or read_song_text(dst_path) != src_text:
                lines.append("VERIFY FAIL %s: delta=0 file must be copied byte-identical" % rel)
                problems += 1
            continue
        try:
            counts = new_counts()
            expected = convert_text(src_text, src_mag, target_mag, counts)
        except Reject as reject:
            # Without --keep-rejected a rejected file must not have been written
            # into the copy; with it, it must be byte-identical to the source.
            rejected_total += 1
            if keep_rejected:
                if dst_path is None or read_song_text(dst_path) != src_text:
                    lines.append(
                        "VERIFY FAIL %s: kept rejected (%s) file must be byte-identical to the source"
                        % (rel, reject.reason)
                    )
                    problems += 1
            elif dst_path is not None:
                lines.append("VERIFY FAIL %s: rejected (%s) but destination exists" % (rel, reject.reason))
                problems += 1
            continue
        if dst_path is None:
            lines.append("VERIFY FAIL %s: missing in destination tree" % rel)
            problems += 1
            continue
        dst_text = read_song_text(dst_path)
        # Invariant 1: target magnitude on every converted file.
        dst_mag = parse_magnitude(dst_text)
        if dst_mag != target_mag:
            lines.append("VERIFY FAIL %s: inputTickMagnitude %s != target %d" % (rel, dst_mag, target_mag))
            problems += 1
            continue
        # The verify parsers can reject too (blob of an unknown layout); that is
        # a report line, never a traceback.
        try:
            src_ticks = collect_tick_values(src_text)
            dst_ticks = collect_tick_values(dst_text)
            src_sync = collect_sync_values(src_text)
            dst_sync = collect_sync_values(dst_text)
        except Reject as reject:
            lines.append("VERIFY FAIL %s: unparseable blob (%s)" % (rel, reject.reason))
            problems += 1
            continue
        # Invariant 2: every tick value is the source value * 2^delta, in place.
        expected_ticks = [shift_value(value, delta) for value in src_ticks]
        if dst_ticks != expected_ticks:
            index = next(
                (i for i, (got, want) in enumerate(zip(dst_ticks, expected_ticks)) if got != want),
                min(len(dst_ticks), len(expected_ticks)),
            )
            lines.append(
                "VERIFY FAIL %s: tick value #%d is %s, expected %s (source had %s)"
                % (rel, index,
                   dst_ticks[index] if index < len(dst_ticks) else "<missing>",
                   expected_ticks[index] if index < len(expected_ticks) else "<missing>",
                   src_ticks[index] if index < len(src_ticks) else "<missing>")
            )
            problems += 1
            continue
        # Invariant 3: magnitude-coded SyncLevel / swingInterval unchanged, raw
        # clip / non-audio-drum arp values shifted by -delta (firmware clamp).
        expected_sync = [(raw_sync_value(value, delta)[0] if is_raw else value, is_raw)
                         for value, is_raw in src_sync]
        if dst_sync != expected_sync:
            lines.append("VERIFY FAIL %s: syncLevel/swingInterval values differ" % rel)
            problems += 1
            continue
        # Invariant 4: BPM(src, src_mag) == BPM(dst, target).
        src_total = tempo_total(src_text)
        dst_total = tempo_total(dst_text)
        if src_total is not None and dst_total is not None:
            diff = abs(bpm_of(src_total, src_mag) - bpm_of(dst_total, target_mag))
            if diff > BPM_TOLERANCE:
                lines.append("VERIFY FAIL %s: BPM differs by %.4f" % (rel, diff))
                problems += 1
        # Invariant 5: tag/attribute counts per name must be identical.
        src_attrs, src_tags = name_histograms(src_text)
        dst_attrs, dst_tags = name_histograms(dst_text)
        if src_attrs != dst_attrs:
            diff_names = sorted(
                name for name in set(src_attrs) | set(dst_attrs) if src_attrs.get(name) != dst_attrs.get(name)
            )
            lines.append("VERIFY FAIL %s: attribute counts differ: %s" % (rel, ", ".join(diff_names[:8])))
            problems += 1
        if src_tags != dst_tags:
            diff_names = sorted(
                name for name in set(src_tags) | set(dst_tags) if src_tags.get(name) != dst_tags.get(name)
            )
            lines.append("VERIFY FAIL %s: tag counts differ: %s" % (rel, ", ".join(diff_names[:8])))
            problems += 1
        # Whole-file check: the only differences are the ones the converter makes.
        if expected != dst_text:
            lines.append("VERIFY FAIL %s: converted text differs from deterministic re-conversion" % rel)
            problems += 1
    for rel in sorted(set(dst_files) - expected_dst):
        lines.append("VERIFY FAIL %s: unexpected file in destination tree" % rel)
        problems += 1
    if problems == 0:
        lines.append(
            "verify OK: %d source file(s), %d rejected %s, %d moves-map duplicate key(s), all invariants hold"
            % (len(src_files), rejected_total,
               "kept byte-identical (--keep-rejected)" if keep_rejected else "and intentionally absent",
               map_duplicates)
        )
    return problems == 0, lines


def format_record_line(record):
    counts = record.counts or {}
    parts = [
        "%s -> %s" % (record.src_rel, record.dst_rel),
        "mag %s -> %s (delta=%+d)" % (record.src_mag, record.dst_mag, record.delta),
        " ".join("%s=%d" % (c, counts.get(c, 0)) for c in CATEGORIES),
    ]
    line = " | ".join(parts)
    for flag in ("synclevel_clamped", "synclevel_out_of_range"):
        if counts.get(flag, 0):
            line += " | %s=%d" % (flag, counts[flag])
    line += " | " + record.status
    return line


def format_report_header(src_dir, dst_dir, target_mag, move, jobs, moves_path, map_entries, map_duplicates):
    return [
        "Deluge Song Magnitude Converter",
        "  Source (read-only): %s" % src_dir,
        "  Destination:        %s%s" % (dst_dir, "" if move else " (dry-run: nothing written)"),
        "  Target magnitude:   %d" % target_mag,
        "  Moves map:          %s (%d entries, map_duplicate_keys=%d)"
        % (moves_path if moves_path else "not given - KREIS-<n>/ prefix stripped",
           map_entries, map_duplicates),
        "  Jobs:               %d" % jobs,
        "",
    ]


def copy_to_dest(record, src_dir, dst_dir, move, mode, new_text=None):
    """Write one result file to DST_DIR; never overwrite. Returns 1 if written."""
    if not move:
        return 0
    dst_path = Path(dst_dir) / record.dst_rel
    if dst_path.exists():
        record.status = "conflict:dest_exists"
        return 0
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    if mode == "converted":
        write_song_text(dst_path, new_text)
    else:
        write_song_text(dst_path, read_song_text(Path(src_dir) / record.src_rel))
    return 1


def run_convert(src_dir, dst_dir, target_mag, move, jobs, moves_path, keep_rejected=False):
    src_dir, dst_dir = Path(src_dir), Path(dst_dir)
    # moves_path may be None (no map given): build_reverse_map then yields an
    # empty map and map_destination_rel falls back to stripping KREIS-<n>/.
    reverse_map, map_duplicates = build_reverse_map(moves_path)
    files = scan_song_files(src_dir)
    serialized = ["%s\t%s" % (kreis, orig) for kreis, orig in reverse_map.items()]

    report_lines = format_report_header(
        src_dir, dst_dir, target_mag, move, jobs, moves_path, len(reverse_map), map_duplicates
    )

    summary = {"total": len(files), "converted": 0, "unchanged": 0, "rejected": 0, "conflict": 0,
               "skipped_missing_tag": 0}
    reject_reasons = {}
    category_sums = {category: 0 for category in CATEGORIES}
    clamped_total = 0
    out_of_range_total = 0
    review_counts = {}

    # Destination-path conflicts are detectable from names alone: resolve them
    # up front so neither colliding file is ever written.
    dest_owner = {}
    records = []
    for path in files:
        rel = path.relative_to(src_dir).as_posix()
        records.append(FileRecord(rel, map_destination_rel(rel, reverse_map)))
    for record in records:
        if record.dst_rel in dest_owner:
            record.status = "conflict:dest_path_duplicated(with %s)" % dest_owner[record.dst_rel]
        else:
            dest_owner[record.dst_rel] = record.src_rel

    # Convert every non-conflicted file (workers only read; the parent writes).
    to_convert = [r for r in records if not r.status]
    convert_args = [(r.src_rel, str(src_dir), target_mag, serialized) for r in to_convert]
    if jobs > 1:
        with ProcessPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(_convert_one_worker, convert_args, chunksize=8))
    else:
        results = [convert_one(*args) for args in convert_args]
    converted = {record.src_rel: (record, new_text) for record, new_text in results}

    written = 0
    for record in records:
        if not record.status:
            worker_record, new_text = converted[record.src_rel]
            record.status = worker_record.status
            record.src_mag = worker_record.src_mag
            record.dst_mag = worker_record.dst_mag
            record.delta = worker_record.delta
            record.counts = worker_record.counts
            record.needs_review = worker_record.needs_review

        # Writing happens first: a blocked write downgrades the status to
        # conflict:dest_exists, and only afterwards do we count the outcome.
        if record.status == "converted":
            written += copy_to_dest(record, src_dir, dst_dir, move, mode="converted",
                                    new_text=converted[record.src_rel][1])
        elif record.status in ("unchanged", "skipped:missing_tag"):
            written += copy_to_dest(record, src_dir, dst_dir, move, mode="copy")
        elif keep_rejected and record.status.startswith("rejected:"):
            # Byte-identical copy: the song is not lost from the tree, but its
            # ticks stay at the source magnitude and the status stays rejected.
            written += copy_to_dest(record, src_dir, dst_dir, move, mode="copy")

        if record.status.startswith("conflict"):
            summary["conflict"] += 1
        elif record.status.startswith("rejected:"):
            summary["rejected"] += 1
            reason = record.status.split(":", 1)[1]
            reject_reasons[reason] = reject_reasons.get(reason, 0) + 1
        elif record.status == "skipped:missing_tag":
            summary["skipped_missing_tag"] += 1
        elif record.status == "unchanged":
            summary["unchanged"] += 1
        elif record.status == "converted":
            summary["converted"] += 1
            for category in CATEGORIES:
                category_sums[category] += record.counts.get(category, 0)
            clamped_total += record.counts.get("synclevel_clamped", 0)
            out_of_range_total += record.counts.get("synclevel_out_of_range", 0)
        for name in record.needs_review:
            review_counts[name] = review_counts.get(name, 0) + 1
        report_lines.append(format_record_line(record))

    report_lines.append("")
    report_lines.append(
        "Summary: total=%d converted=%d unchanged=%d rejected=%d conflict=%d skipped_missing_tag=%d written=%d"
        % (summary["total"], summary["converted"], summary["unchanged"], summary["rejected"],
           summary["conflict"], summary["skipped_missing_tag"], written if move else 0)
    )
    report_lines.append(
        "Rejections by reason: " + (", ".join("%s=%d" % kv for kv in sorted(reject_reasons.items())) or "none")
    )
    report_lines.append("Category sums: " + " ".join("%s=%d" % (c, category_sums[c]) for c in CATEGORIES))
    report_lines.append(
        "SyncLevel raw values clamped to 1..9: %d; magnitude-coded values the "
        "firmware cannot express at the target magnitude: %d"
        % (clamped_total, out_of_range_total)
    )
    report_lines.append(
        "Not scaled (needs review): "
        + (", ".join("%s in %d file(s)" % (name, count) for name, count in sorted(review_counts.items())) or "none")
    )
    return "\n".join(report_lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=(
            "Convert Deluge song XMLs from their tick magnitude to a target magnitude "
            "(default dry-run: writes nothing)."
        )
    )
    parser.add_argument("src", nargs="?", help="source SONGS directory (read-only)")
    parser.add_argument("dst", nargs="?", help="destination directory for the converted copy")
    parser.add_argument("--target-magnitude", type=int, default=DEFAULT_TARGET_MAGNITUDE)
    parser.add_argument("--move", action="store_true", help="write the converted copy (default: dry-run)")
    parser.add_argument("--keep-rejected", action="store_true",
                        help="with --move: copy rejected files byte-identical (they keep the source magnitude); "
                             "must be repeated with --verify")
    parser.add_argument("--jobs", type=int, default=1, help="parallel workers (default 1)")
    parser.add_argument("--verify", nargs=2, metavar=("SRC_DIR", "DST_DIR"),
                        help="verify a converted copy against the invariants and exit")
    parser.add_argument("--moves-map", default=None,
                        help="map file (ORIGINALPFAD\\tKREISPFAD, one per line) used to restore "
                             "original paths; without it the leading KREIS-<n>/ prefix is stripped")
    args = parser.parse_args(argv)

    if args.verify:
        ok, lines = run_verify(args.verify[0], args.verify[1], args.target_magnitude, args.moves_map,
                               args.keep_rejected)
        print("\n".join(lines))
        return 0 if ok else 1

    if not args.src or not args.dst:
        parser.error("SRC_DIR and DST_DIR are required (or use --verify SRC_DIR DST_DIR)")
    src_dir = Path(args.src)
    if not src_dir.is_dir():
        print("error: source directory not found: %s" % src_dir, file=sys.stderr)
        return 2
    if args.move:
        src_res, dst_res = src_dir.resolve(), Path(args.dst).resolve()
        if src_res == dst_res or src_res in dst_res.parents:
            print("error: refusing to write into the source directory (or a subdirectory of it)",
                  file=sys.stderr)
            return 2

    report = run_convert(args.src, args.dst, args.target_magnitude, args.move, max(1, args.jobs),
                         args.moves_map, args.keep_rejected)
    sys.stdout.write(report)
    if args.move:
        dst_dir = Path(args.dst)
        dst_dir.mkdir(parents=True, exist_ok=True)
        (dst_dir / "conversion-report.txt").write_text(report, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
