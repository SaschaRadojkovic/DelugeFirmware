"""Tests for song_magnitude_convert.py.

Every test uses a synthetic mini song (strings / tmp_path), never the real
library, and covers exactly one field class.
"""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import song_magnitude_convert as smc  # noqa: E402


def song_text(magnitude, *lines):
    """Minimal song: <song> opening tag with the magnitude attribute + lines.

    Every real song carries the tempo pair, and one that must change magnitude
    without it is rejected (tempo_missing), so the mini song always has it.
    """
    body = "".join("\t%s\n" % line for line in lines)
    return (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<song\n"
        '\tname="Mini"\n'
        '\temcoding="XML"\n'
        '\tinputTickMagnitude="%d"\n'
        '\t%s\n'
        "\t>\n"
        "%s"
        "</song>\n" % (magnitude, tempo_line(magnitude, 120), body)
    )


def convert(text, src_mag, target_mag=3):
    counts = smc.new_counts()
    return smc.convert_text(text, src_mag, target_mag, counts), counts


def note_record(pos, length, tail):
    return "%08x%08x%s" % (pos, length, tail)


# --- note hex blobs: one test per stride ------------------------------------

def test_note_data_with_lift_stride_22():
    blob = note_record(24, 96, "464014") + note_record(120, 48, "5A8001")
    text = song_text(2, 'noteDataWithLift="0x%s"' % blob)
    out, counts = convert(text, 2)
    assert 'noteDataWithLift="0x%s"' % (note_record(48, 192, "464014") + note_record(240, 96, "5A8001")) in out
    assert counts["notes"] == 2


def test_note_data_stride_20_and_high_lift_value_survives():
    # lift 0xFF really occurs in the library (note_row.cpp writes a uint8), so it
    # must not be mistaken for an implausible record.
    blob = note_record(0, 346, "46FF14")
    text = song_text(2, 'noteData="0x%s"' % blob)
    out, _counts = convert(text, 2)
    assert 'noteData="0x%s"' % note_record(0, 692, "46FF14") in out


def test_note_data_with_split_prob_stride_28():
    blob = note_record(96, 192, "46400A001100")
    text = song_text(1, 'noteDataWithSplitProb="0x%s"' % blob)
    out, counts = convert(text, 1)
    assert 'noteDataWithSplitProb="0x%s"' % note_record(384, 768, "46400A001100") in out
    assert counts["notes"] == 1


def test_note_data_with_iterance_and_fill_stride_26():
    # Nightly 1.3 builds before custom iterances wrote this tag (note_row.cpp:3518-3524).
    blob = note_record(96, 192, "46400A0011")
    text = song_text(1, 'noteDataWithIteranceAndFill="0x%s"' % blob)
    out, counts = convert(text, 1)
    assert 'noteDataWithIteranceAndFill="0x%s"' % note_record(384, 768, "46400A0011") in out
    assert counts["notes"] == 1


def test_note_blob_with_no_plausible_stride_is_rejected():
    # Velocity 0xff at offset 16 makes every candidate stride implausible.
    text = song_text(2, 'noteData="0x0000000000000060FF00"')
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 2)
    assert excinfo.value.reason == "unknown_note_format"


def test_note_blob_plausible_at_two_strides_is_rejected_as_ambiguous():
    # 220 hex chars are exactly 10 records at stride 20 and 10 at stride 22, and
    # every all-zero record is plausible at both: the layout cannot be decided.
    with pytest.raises(smc.Reject) as excinfo:
        smc.detect_note_stride("noteData", "0" * 220)
    assert excinfo.value.reason == "ambiguous_note_stride"


def test_clip_instances_scales_pos_and_length_but_not_clip_code():
    # pos, length, clipCode (bit 31 = session clip flag, must stay untouched).
    blob = "%08x%08x%08x" % (2400, 4800, 0x80000003)
    text = song_text(2, 'noteRow\n\t\t\tclipInstances="0x%s"' % blob)
    out, counts = convert(text, 2)
    assert "clipInstances=\"0x%08x%08x%08x\"" % (4800, 9600, 0x80000003) in out
    assert counts["instances"] == 1


def test_track_instances_is_an_alias_of_clip_instances():
    # output.cpp:338 reads both names with the identical 24-hex layout.
    blob = "%08x%08x%08x" % (2400, 4800, 0x80000003)
    text = song_text(2, 'output\n\t\t\ttrackInstances="0x%s"' % blob)
    out, counts = convert(text, 2)
    assert "trackInstances=\"0x%08x%08x%08x\"" % (4800, 9600, 0x80000003) in out
    assert counts["instances"] == 1


# --- automation -------------------------------------------------------------

def test_automation_scales_node_pos_and_keeps_interpolated_bit():
    # value_now, then (node value, node pos with bit 31 set).
    blob = "01020304" + "0a0b0c0d" + "%08x" % (0x80000000 | 192)
    text = song_text(2, 'volume="0x%s"' % blob)
    out, counts = convert(text, 2)
    assert 'volume="0x010203040a0b0c0d%08x"' % (0x80000000 | 384) in out
    assert counts["automation"] == 1


def test_automation_without_nodes_is_left_alone():
    text = song_text(2, 'lpfFrequency="0x0000ffff"')
    out, counts = convert(text, 2)
    assert 'lpfFrequency="0x0000ffff"' in out
    assert counts["automation"] == 0


def test_automation_pos_overflow_is_rejected():
    text = song_text(1, 'volume="0x0000000100000000%08x"' % 0x20000000)
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 1)
    assert excinfo.value.reason == "tick_overflow"


# --- decimal tick fields ----------------------------------------------------

def test_clip_and_note_row_length_are_scaled():
    text = song_text(2, 'instrumentClip\n\tlength="384"', 'noteRow\n\ty="1"\n\tlength="1536"')
    out, counts = convert(text, 2)
    assert 'length="768"' in out
    assert 'length="3072"' in out
    assert counts["decimal"] == 2


def test_track_length_alias_is_scaled():
    text = song_text(1, 'audioClip\n\ttrackLength="192"')
    out, counts = convert(text, 1)
    assert 'trackLength="768"' in out
    assert counts["decimal"] == 1


def test_current_track_instance_arrangement_pos_is_scaled():
    text = song_text(2, 'currentTrackInstanceArrangementPos="2400"')
    out, counts = convert(text, 2)
    assert 'currentTrackInstanceArrangementPos="4800"' in out
    assert counts["decimal"] == 1


def test_zoom_and_scroll_fields_are_scaled_and_counted_as_zoom():
    text = song_text(
        2,
        'xZoom="1536"\n\txZoomArrangementView="384"\n\txScroll="96"',
        'xScrollArrangementView="192"\n\txScrollSongView="48"\n\txZoomSongView="768"',
    )
    out, counts = convert(text, 2)
    for expected in (
        'xZoom="3072"',
        'xZoomArrangementView="768"',
        'xScroll="192"',
        'xScrollArrangementView="384"',
        'xScrollSongView="96"',
        'xZoomSongView="1536"',
    ):
        assert expected in out
    assert counts["zoom"] == 6


def test_sample_positions_and_rows_are_not_scaled():
    text = song_text(2, 'startSamplePos="1000"\n\tendSamplePos="2000"\n\tyScroll="12"\n\tnotePattern="3"')
    out, counts = convert(text, 2)
    assert 'startSamplePos="1000"' in out and 'endSamplePos="2000"' in out
    assert 'yScroll="12"' in out and 'notePattern="3"' in out
    assert counts["decimal"] == 0 and counts["zoom"] == 0


def test_triplets_level_is_scaled_as_a_tick_value():
    # song.h:204 "number of ticks in one of the three triplets"; the firmware sets
    # it from xZoom (timeline_view.cpp:401) and only compares it with tick values,
    # and writes/reads it without magnitude correction (song.cpp:1205-1206).
    # The library really has 16 at magnitude 1 and 32 at magnitude 2.
    text = song_text(2, 'tripletsLevel="32"')
    out, counts = convert(text, 2)
    assert 'tripletsLevel="64"' in out
    assert counts["decimal"] == 1
    assert smc.needs_review_scan(text) == []


def test_triplets_level_downscale_must_be_divisible():
    text = song_text(5, 'tripletsLevel="34"')
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 5, 3)
    assert excinfo.value.reason == "lossy_downscale"


# --- sync levels ------------------------------------------------------------

def firmware_sync_note_magnitude(file_value, magnitude):
    """The note magnitude the firmware derives from a magnitude-coded SyncLevel
    file value (sync.cpp:56-78 -> getNoteMagnitudeFfromNoteLength,
    functions.cpp:1854-1863). It is what the user sees and what the effect
    actually syncs to, so a conversion must keep it identical."""
    internal = max(1, min(9, file_value + 1 - magnitude))
    note_length = 3 << (9 - internal)
    note_magnitude = -5 - magnitude
    level = 3
    while level < note_length:
        note_magnitude += 1
        level <<= 1
    return note_magnitude


def test_keeping_the_file_value_is_what_preserves_the_note_value():
    # The rule the converter follows, shown against the old +delta rule:
    # file 7 stays "16th" from magnitude 2 to 3; file 8 at magnitude 3 is one
    # step faster ("32nd") - that was the Firewall 4 bug.
    assert firmware_sync_note_magnitude(7, 2) == firmware_sync_note_magnitude(7, 3)
    assert firmware_sync_note_magnitude(7, 2) != firmware_sync_note_magnitude(8, 3)


def test_sync_level_and_swing_interval_stay_unchanged():
    text = song_text(2, 'syncLevel="7"\n\tswingInterval="8"\n\t\tsidechain\n\t\t\tsyncLevel="0"')
    out, counts = convert(text, 2)
    assert 'syncLevel="7"' in out
    assert 'swingInterval="8"' in out
    assert 'syncLevel="0"' in out  # 0 means "off" and stays off
    assert counts["synclevel_kept"] == 2  # the OFF value is not counted
    assert counts["synclevel_raw_shifted"] == 0
    assert counts["synclevel_clamped"] == 0


def test_arp_override_shifts_by_minus_delta_while_the_others_stay():
    # Both encodings coexist in one file: the sound-level arpeggiator is written
    # magnitude-coded (sound.cpp:4230 -> arpeggiator.cpp:1849), the clip-level
    # override with the raw internal value of that moment's magnitude
    # (instrument_clip.cpp:2405 passes nullptr -> arpeggiator.cpp:1852).
    # SONG490.XML is exactly this case.
    text = song_text(
        2,
        '<output name="A">\n'
        '\t<sound>\n'
        '\t\t<lfo1 type="triangle" syncLevel="6" />\n'
        '\t\t<arpeggiator mode="off" numOctaves="2" syncLevel="7" />\n'
        '\t</sound>\n'
        '</output>\n'
        '<instrumentClip length="192">\n'
        '\t<arpeggiator mode="up" numOctaves="1" syncLevel="8" />\n'
        "</instrumentClip>",
    )
    out, counts = convert(text, 2)
    assert '<lfo1 type="triangle" syncLevel="6" />' in out  # magnitude-coded: kept
    assert '<arpeggiator mode="off" numOctaves="2" syncLevel="7" />' in out  # output arp: kept
    assert '<arpeggiator mode="up" numOctaves="1" syncLevel="7" />' in out  # raw: 8 -> 7
    assert 'length="384"' in out
    assert counts["synclevel_kept"] == 2
    assert counts["synclevel_raw_shifted"] == 1


def test_non_audio_drum_arp_sync_level_shifts_too():
    # non_audio_drum.cpp:90 passes nullptr too; its tags are midiOutput
    # (midi_drum.cpp:89) and gateOutput (gate_drum.cpp:77).
    text = song_text(
        2,
        '<output name="Kit">\n'
        '\t<sound>\n'
        '\t\t<midiOutput channel="1" noteForDrum="60">\n'
        '\t\t\t<arpeggiator mode="up" numOctaves="1" syncLevel="5" />\n'
        "\t\t</midiOutput>\n"
        "\t</sound>\n"
        "</output>",
    )
    out, counts = convert(text, 2)
    assert 'syncLevel="4"' in out
    assert counts["synclevel_raw_shifted"] == 1
    assert counts["synclevel_kept"] == 0


def test_reverb_sidechain_sync_level_stays_despite_the_raw_write():
    # song.cpp:1264 writes the reverb <compressor> syncLevel raw but
    # song.cpp:1499-1502 reads it magnitude-converted - the read decides, so the
    # file value carries the musical value and stays.
    text = song_text(2, '<reverb>\n\t<compressor syncLevel="4" attack="1" />\n</reverb>')
    out, counts = convert(text, 2)
    assert 'syncLevel="4"' in out
    assert counts["synclevel_kept"] == 1
    assert counts["synclevel_raw_shifted"] == 0


def test_sync_value_the_target_magnitude_cannot_express_is_reported():
    # 2 + 1 - 3 = 0, so the firmware clamps the internal value to 1 and the
    # duration cannot be carried exactly. Kept as is and reported.
    text = song_text(2, 'syncLevel="2"')
    out, counts = convert(text, 2)
    assert 'syncLevel="2"' in out
    assert counts["synclevel_out_of_range"] == 1


def test_raw_sync_level_is_clamped_like_the_firmware():
    # A raw override at the fastest level cannot shift down below 1.
    text = song_text(2, '<instrumentClip length="192">\n\t<arpeggiator syncLevel="1" />\n</instrumentClip>')
    out, counts = convert(text, 2)
    assert 'syncLevel="1"' in out
    assert counts["synclevel_clamped"] == 1


# --- tempo ------------------------------------------------------------------

def tempo_line(magnitude, bpm):
    """timePerTimerTick / timerTickFraction for a BPM, both halves signed."""
    total = int(round(110250.0 / bpm * (1 << 32) / (2 ** magnitude)))
    return 'timePerTimerTick="%d"\n\ttimerTickFraction="%d"' % (
        smc.int32_of(total >> 32),
        smc.int32_of(total),
    )


def test_tempo_64_bit_stays_at_the_same_bpm():
    text = song_text(1)
    out, counts = convert(text, 1)
    assert counts["tempo"] == 1
    src_bpm = smc.bpm_of(smc.tempo_total(text), 1)
    dst_bpm = smc.bpm_of(smc.tempo_total(out), 3)
    assert abs(src_bpm - dst_bpm) < smc.BPM_TOLERANCE


def test_tempo_with_negative_fraction_stays_at_the_same_bpm():
    # 981 of the real songs carry a negative timerTickFraction (int32 text form).
    text = song_text(2)
    assert 'timerTickFraction="-' in text
    out, _counts = convert(text, 2)
    assert abs(smc.bpm_of(smc.tempo_total(text), 2) - smc.bpm_of(smc.tempo_total(out), 3)) < smc.BPM_TOLERANCE


def test_tempo_attributes_missing_are_rejected():
    # Without the tempo pair the BPM of a magnitude-changed file is undefined.
    text = '<?xml version="1.0" encoding="utf-8"?>\n<song\n\tinputTickMagnitude="2"\n\t>\n</song>\n'
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 2)
    assert excinfo.value.reason == "tempo_missing"


def test_chain_1_to_3_equals_1_to_2_then_2_to_3():
    blob = note_record(96, 192, "464014")
    text = song_text(
        1,
        'noteDataWithLift="0x%s"\n\tlength="384"\n\tsyncLevel="6"' % blob,
    )
    direct, _ = convert(text, 1, 3)
    via_two, _ = convert(text, 1, 2)
    via_three, _ = convert(via_two, 2, 3)
    assert direct == via_three


# --- rejections -------------------------------------------------------------

def test_downscale_rejects_when_ticks_are_not_divisible():
    text = song_text(5, 'instrumentClip\n\tlength="102"')
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 5, 3)
    assert excinfo.value.reason == "lossy_downscale"


def test_downscale_allowed_when_everything_is_divisible():
    text = song_text(4, 'instrumentClip\n\tlength="100"')
    out, _counts = convert(text, 4, 3)
    assert 'length="50"' in out


def test_decimal_overflow_is_rejected():
    text = song_text(1, 'instrumentClip\n\tlength="%d"' % (smc.K_MAX_SEQUENCE_LENGTH // 2))
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 1)
    assert excinfo.value.reason == "tick_overflow"


def test_legacy_xml_notes_are_rejected():
    # Firmware before V1.4 stored notes as <notes><note pos= length= ... /></notes>
    # (note_row.cpp:3287-3330); their ticks are in decimal attributes the
    # converter does not parse, so the file must not be half-converted.
    text = song_text(2, '<notes>\n\t\t\t<note pos="96" length="48" velocity="100" />\n\t\t</notes>')
    with pytest.raises(smc.Reject) as excinfo:
        convert(text, 2)
    assert excinfo.value.reason == "legacy_note_xml"


# --- whole file handling ----------------------------------------------------

def test_unknown_tags_and_malformed_markup_survive_byte_exact():
    # "duplicate attribute": not well formed XML; only the magnitude tag and the
    # tempo pair change, the magnitude-coded syncLevel value stays.
    malformed = 'midiLoopback="1" sidechain\n\t\tsyncLevel="6"\n\t\tsidechain="7"'
    text = song_text(2, malformed)
    out, _counts = convert(text, 2)
    assert '\tmidiLoopback="1" sidechain\n\t\tsyncLevel="6"\n\t\tsidechain="7"\n' in out


def test_magnitude_tag_is_updated_in_place():
    text = song_text(2, 'xZoom="1536"')
    out, _counts = convert(text, 2)
    assert 'inputTickMagnitude="3"' in out
    assert out.count("inputTickMagnitude") == 1


def test_hex_attribute_of_unexpected_length_is_reported_not_scaled():
    text = song_text(2, 'mysteryData="0x00112233445566"')
    out, _counts = convert(text, 2)
    assert 'mysteryData="0x00112233445566"' in out
    assert smc.needs_review_scan(text) == ["mysteryData"]


# --- directory level: mapping, conflicts, dry-run, verify -------------------

def make_tree(root, files, magnitude=2):
    for rel, text in files.items():
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode("latin-1"))


def write_moves(root, lines):
    moves = root / "moves.txt"
    moves.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return moves


def test_dry_run_writes_nothing(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"KREIS-2/g/a.XML": song_text(2, 'xZoom="1536"')})
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst)]) == 0
    assert not dst.exists()


def test_move_restores_original_paths_and_converts(tmp_path):
    src = tmp_path / "src"
    make_tree(
        src,
        {
            "KREIS-2/GENRE/a.XML": song_text(2, 'instrumentClip\n\tlength="384"'),
            "KREIS-1/unmapped/b.XML": song_text(1, 'instrumentClip\n\tlength="384"'),
            "TECHNO-EXOT/c.XML": song_text(2, 'instrumentClip\n\tlength="384"'),
        },
    )
    moves = write_moves(tmp_path, ["GENRE/a.XML\tKREIS-2/GENRE/a.XML"])
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(moves)]) == 0
    assert (dst / "GENRE/a.XML").is_file()
    assert (dst / "unmapped/b.XML").is_file()  # unmapped: leading KREIS-1/ stripped
    assert (dst / "TECHNO-EXOT/c.XML").is_file()  # outside KREIS: path kept
    assert 'length="384"' in (src / "KREIS-2/GENRE/a.XML").read_text()  # source untouched
    assert 'length="768"' in (dst / "GENRE/a.XML").read_text()
    assert (dst / "conversion-report.txt").is_file()


def test_without_a_moves_map_the_kreis_prefix_is_stripped(tmp_path, capsys):
    # The map is one user's private library state and is not shipped, so the
    # fallback (strip the leading KREIS-<n>/) has to work on its own.
    src = tmp_path / "src"
    make_tree(src, {"KREIS-2/GENRE/a.XML": song_text(2)})
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move"]) == 0
    assert (dst / "GENRE/a.XML").is_file()
    assert "not given" in capsys.readouterr().out


def test_move_does_not_overwrite_and_reports_conflict(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"KREIS-2/g/x.XML": song_text(2, 'xZoom="1536"')})
    moves = write_moves(tmp_path, ["g/x.XML\tKREIS-2/g/x.XML", "g/x.XML\tKREIS-2/g/y.XML"])
    dst = tmp_path / "dst"
    (dst / "g").mkdir(parents=True)
    (dst / "g/x.XML").write_text("existing\n", encoding="utf-8")
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(moves)]) == 0
    assert (dst / "g/x.XML").read_text() == "existing\n"


def test_two_sources_mapping_to_one_destination_report_conflict(tmp_path, capsys):
    src = tmp_path / "src"
    make_tree(src, {"KREIS-2/g/a.XML": song_text(2), "KREIS-1/g/b.XML": song_text(1)})
    moves = write_moves(tmp_path, ["g/x.XML\tKREIS-2/g/a.XML", "g/x.XML\tKREIS-1/g/b.XML"])
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(moves)]) == 0
    report = capsys.readouterr().out
    assert "conflict" in report
    assert "conflict=1" in report
    assert len([p for p in (dst / "g").iterdir() if p.suffix == ".XML"]) == 1


def test_missing_magnitude_tag_is_copied_unchanged(tmp_path, capsys):
    src = tmp_path / "src"
    text = '<song\n\tname="NoTag"\n\t>\n\t<name>NoTag</name>\n</song>\n'
    make_tree(src, {"g/a.XML": text})
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(tmp_path / "none.txt")]) == 0
    assert (dst / "g/a.XML").read_text() == text
    assert "skipped:missing_tag" in capsys.readouterr().out


def test_verify_accepts_a_good_copy_and_rejects_a_tampered_one(tmp_path):
    src = tmp_path / "src"
    make_tree(
        src,
        {
            "KREIS-2/g/a.XML": song_text(2, 'noteDataWithLift="0x%s"\n\tlength="384"\n\tsyncLevel="7"'
                                            % note_record(96, 192, "464014")),
            "KREIS-3/g/b.XML": song_text(3, 'instrumentClip\n\tlength="384"'),
        },
    )
    moves = write_moves(tmp_path, ["g/a.XML\tKREIS-2/g/a.XML", "g/b.XML\tKREIS-3/g/b.XML"])
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(moves)]) == 0
    assert smc.main(["--verify", str(src), str(dst), "--moves-map", str(moves)]) == 0

    (dst / "g/a.XML").write_text((dst / "g/a.XML").read_text().replace('syncLevel="7"', 'syncLevel="9"'),
                                 encoding="utf-8")
    assert smc.main(["--verify", str(src), str(dst), "--moves-map", str(moves)]) != 0


def test_verify_rejects_a_tick_value_that_was_not_scaled(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"g/a.XML": song_text(2, 'instrumentClip\n\tlength="384"')})
    dst = tmp_path / "dst"
    make_tree(dst, {"g/a.XML": song_text(3, 'instrumentClip\n\tlength="384"')})
    ok, lines = smc.run_verify(str(src), str(dst), 3, None)
    assert not ok
    assert "tick value" in lines[0]


def test_verify_requires_delta_zero_files_to_be_byte_identical(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"g/a.XML": song_text(3, 'instrumentClip\n\tlength="384"')})
    dst = tmp_path / "dst"
    make_tree(dst, {"g/a.XML": song_text(3, 'instrumentClip\n\tlength="385"')})
    ok, lines = smc.run_verify(str(src), str(dst), 3, None)
    assert not ok
    assert "byte-identical" in lines[0]


def test_rejected_file_is_reported_and_not_written(tmp_path, capsys):
    src = tmp_path / "src"
    make_tree(src, {"g/a.XML": song_text(5, 'instrumentClip\n\tlength="102"')})
    dst = tmp_path / "dst"
    assert smc.main([str(src), str(dst), "--move", "--moves-map", str(tmp_path / "none.txt")]) == 0
    assert "rejected:lossy_downscale" in capsys.readouterr().out
    assert not (dst / "g/a.XML").exists()
    # The intentional absence is accepted by verify.
    assert smc.main(["--verify", str(src), str(dst), "--moves-map", str(tmp_path / "none.txt")]) == 0


def test_keep_rejected_copies_the_file_byte_identical(tmp_path, capsys):
    src = tmp_path / "src"
    bad = song_text(5, 'instrumentClip\n\tlength="102"')
    make_tree(src, {"g/a.XML": bad})
    dst = tmp_path / "dst"
    keep = ["--keep-rejected", "--moves-map", str(tmp_path / "none.txt")]
    assert smc.main([str(src), str(dst), "--move"] + keep) == 0
    assert "rejected:lossy_downscale" in capsys.readouterr().out
    assert (dst / "g/a.XML").read_text() == bad  # status stays rejected, bytes are kept
    assert smc.main(["--verify", str(src), str(dst)] + keep) == 0

    # With --keep-rejected, verify insists on the byte-identical copy.
    (dst / "g/a.XML").write_text(bad.replace('length="102"', 'length="204"'), encoding="utf-8")
    assert smc.main(["--verify", str(src), str(dst)] + keep) != 0


def test_verify_reports_an_unparseable_blob_instead_of_crashing(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"g/a.XML": song_text(2, 'noteData="0x%s"' % note_record(96, 192, "4640"))})
    dst = tmp_path / "dst"
    # velocity 0xff: no candidate stride is plausible -> the blob cannot be parsed
    make_tree(dst, {"g/a.XML": song_text(3, 'noteData="0x%s"' % note_record(384, 768, "FF40"))})
    ok, lines = smc.run_verify(str(src), str(dst), 3, None)
    assert not ok
    assert "unparseable blob (unknown_note_format)" in lines[0]


def test_moves_map_duplicate_keys_are_reported(tmp_path, capsys):
    # moves.txt has stale flat entries besides the real KREIS ones.
    src = tmp_path / "src"
    make_tree(src, {"KREIS-2/GENRE-120-129-05/SONG272C.XML": song_text(2)})
    moves = write_moves(
        tmp_path,
        ["SONG272C.xml\tKREIS-2/GENRE-120-129-05/SONG272C.XML",
         "GENRE-120-129-05/SONG272C.XML\tKREIS-2/GENRE-120-129-05/SONG272C.XML"],
    )
    assert smc.main([str(src), str(tmp_path / "dst"), "--moves-map", str(moves)]) == 0
    assert "map_duplicate_keys=1" in capsys.readouterr().out


def test_move_into_the_source_tree_is_refused(tmp_path, capsys):
    src = tmp_path / "src"
    make_tree(src, {"g/a.XML": song_text(2, 'xZoom="1536"')})
    assert smc.main([str(src), str(src / "copy"), "--move", "--moves-map",
                     str(tmp_path / "none.txt")]) == 2
    assert "refusing to write into the source directory" in capsys.readouterr().err
    assert not (src / "copy").exists()


def test_jobs_greater_than_one_gives_the_same_result(tmp_path):
    src = tmp_path / "src"
    make_tree(src, {"g/%d.XML" % i: song_text(2, 'instrumentClip\n\tlength="384"') for i in range(6)})
    one, two = tmp_path / "d1", tmp_path / "d2"
    smc.main([str(src), str(one), "--move", "--moves-map", str(tmp_path / "none.txt")])
    smc.main([str(src), str(two), "--move", "--jobs", "3", "--moves-map", str(tmp_path / "none.txt")])
    for name in sorted(p.name for p in (one / "g").iterdir()):
        assert (one / "g" / name).read_bytes() == (two / "g" / name).read_bytes()


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-v"]))
