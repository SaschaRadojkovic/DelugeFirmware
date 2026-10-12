import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import song_sorter  # noqa: E402


def make_song(path, magnitude=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    tag = f'<inputTickMagnitude value="{magnitude}"/>' if magnitude is not None else "<note/>"
    path.write_text(f"<song>{tag}</song>\n")


# Realistic firmware file shape: inputTickMagnitude as an attribute on the
# <song> opening tag (song.cpp:1201 writeAttribute, one attribute per line).
REALISTIC_SONG = """<?xml version="1.0" encoding="utf-8"?>
<song
\tinputTickMagnitude="{magnitude}"
\tname="{name}"
\t>
\t<name>{name}</name>
</song>
"""


def make_realistic_song(path, magnitude, name="Gorg 2"):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(REALISTIC_SONG.format(magnitude=magnitude, name=name))


def test_real_song_attribute_form_magnitude_1(tmp_path):
    make_realistic_song(tmp_path / "TECHNO-120/Gorg 2.XML", 1)
    report = song_sorter.scan(tmp_path)
    assert report.planned == [("TECHNO-120/Gorg 2.XML", "KREIS-1/TECHNO-120/Gorg 2.XML", 1)]


def test_real_song_attribute_form_magnitude_3(tmp_path):
    make_realistic_song(tmp_path / "GENRE/b.XML", 3)
    report = song_sorter.scan(tmp_path)
    assert ("GENRE/b.XML", "KREIS-3/GENRE/b.XML", 3) in report.planned


def test_real_song_attribute_form_negative_magnitude_is_exotic(tmp_path):
    make_realistic_song(tmp_path / "GENRE/x.XML", -1)
    report = song_sorter.scan(tmp_path)
    assert report.exotics == [("GENRE/x.XML", -1)]
    assert report.planned == []


def test_real_song_attribute_form_missing_defaults_to_circle_2(tmp_path):
    make_realistic_song(tmp_path / "GENRE/n.XML", 2)
    path = tmp_path / "GENRE/none.XML"
    path.write_text("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<song\n\tname=\"NoTag\"\n\t>\n\t<name>NoTag</name>\n</song>\n")
    report = song_sorter.scan(tmp_path)
    assert ("GENRE/none.XML", "KREIS-2/GENRE/none.XML", 2) in report.planned
    assert report.missing_tags == 1


def test_value_attribute_maps_to_circle(tmp_path):
    make_song(tmp_path / "GENRE/a.XML", 1)
    report = song_sorter.scan(tmp_path)
    assert report.planned == [("GENRE/a.XML", "KREIS-1/GENRE/a.XML", 1)]


def test_tag_content_maps_to_circle(tmp_path):
    path = tmp_path / "GENRE/b.XML"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("<song><inputTickMagnitude>3</inputTickMagnitude></song>\n")
    report = song_sorter.scan(tmp_path)
    assert ("GENRE/b.XML", "KREIS-3/GENRE/b.XML", 3) in report.planned


def test_missing_tag_defaults_to_circle_2(tmp_path):
    make_song(tmp_path / "c.XML")
    report = song_sorter.scan(tmp_path)
    assert ("c.XML", "KREIS-2/c.XML", 2) in report.planned
    assert report.missing_tags == 1


def test_exotic_magnitude_stays_in_place(tmp_path):
    make_song(tmp_path / "GENRE/x.XML", 5)
    report = song_sorter.scan(tmp_path)
    assert report.exotics == [("GENRE/x.XML", 5)]
    assert report.planned == []


def test_system_file_is_skipped(tmp_path):
    make_song(tmp_path / "__STARTUP_OFF_CHECK_SONGS_SONG554.XML", 1)
    report = song_sorter.scan(tmp_path)
    assert report.system_files == ["__STARTUP_OFF_CHECK_SONGS_SONG554.XML"]
    assert report.planned == []


def test_nested_subfolder_is_mirrored_into_circle(tmp_path):
    make_song(tmp_path / "TECHNO-120/a/b/Gorg 2.XML", 2)
    report = song_sorter.scan(tmp_path)
    assert ("TECHNO-120/a/b/Gorg 2.XML", "KREIS-2/TECHNO-120/a/b/Gorg 2.XML", 2) in report.planned
    song_sorter.execute(tmp_path, report)
    assert (tmp_path / "KREIS-2/TECHNO-120/a/b/Gorg 2.XML").is_file()
    assert not (tmp_path / "TECHNO-120/a/b/Gorg 2.XML").exists()
    assert report.moved == ["TECHNO-120/a/b/Gorg 2.XML"]


def test_already_sorted_not_moved_and_mismatch_reported(tmp_path):
    make_song(tmp_path / "KREIS-1/GENRE/ok.XML", 1)
    make_song(tmp_path / "KREIS-1/GENRE/wrong.XML", 2)
    report = song_sorter.scan(tmp_path)
    assert report.already_sorted == [("KREIS-1/GENRE/ok.XML", "KREIS-1")]
    assert report.mismatches == [("KREIS-1/GENRE/wrong.XML", "KREIS-1", 2)]
    assert report.planned == []
    song_sorter.execute(tmp_path, report)
    assert (tmp_path / "KREIS-1/GENRE/wrong.XML").is_file()


def test_conflict_is_not_overwritten(tmp_path):
    make_song(tmp_path / "GENRE/dup.XML", 1)
    dest = tmp_path / "KREIS-1" / "GENRE" / "dup.XML"
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text("<song>existing</song>\n")
    report = song_sorter.scan(tmp_path)
    assert report.conflicts == [("GENRE/dup.XML", "KREIS-1/GENRE/dup.XML")]
    assert report.planned == []
    song_sorter.execute(tmp_path, report)
    assert dest.read_text() == "<song>existing</song>\n"


def test_case_insensitive_xml_extension(tmp_path):
    make_song(tmp_path / "A.XML", 1)
    make_song(tmp_path / "B.xml", 3)
    report = song_sorter.scan(tmp_path)
    assert {src for src, _dest, _mag in report.planned} == {"A.XML", "B.xml"}


def test_missing_root_exits_nonzero(tmp_path):
    assert song_sorter.main([str(tmp_path / "missing")]) == 2


def test_format_report_lists_circles_and_summary(tmp_path):
    make_song(tmp_path / "a.XML", 1)
    make_song(tmp_path / "b.XML", 3)
    report = song_sorter.scan(tmp_path)
    text = song_sorter.format_report(tmp_path, "DRY-RUN", report)
    assert "KREIS-1: 1" in text
    assert "KREIS-3: 1" in text
    assert "Summary: scanned=2 planned=2" in text


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-v"]))
