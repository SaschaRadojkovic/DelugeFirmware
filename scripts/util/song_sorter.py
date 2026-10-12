#!/usr/bin/env python3

# Deluge song sorter: group songs into DJ-mode compatibility circles.
# Crossload (DJ mode) only works between songs sharing the same tick
# magnitude, read from the inputTickMagnitude tag in each song XML.
# Real firmware files (song.cpp writeAttribute) carry it as an attribute
# on the <song> opening tag: inputTickMagnitude="N".
# Missing tag -> firmware default 2 (FlashStorage::defaultMagnitude).
# Circles: KREIS-1/2/3 for magnitudes 1/2/3; other values are "exotics"
# and stay in place. Files prefixed with "__" are system files: skipped.
import argparse
import platform
import re
import shutil
import sys
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_MAGNITUDE = 2
CIRCLE_FOR_MAGNITUDE = {1: "KREIS-1", 2: "KREIS-2", 3: "KREIS-3"}
# Real firmware form: attribute on the <song> opening tag (song.cpp:1201).
MAGNITUDE_SONG_ATTR_RE = re.compile(r'\binputTickMagnitude\s*=\s*"(-?\d+)"')
MAGNITUDE_ATTR_RE = re.compile(r'<inputTickMagnitude\s+value\s*=\s*"(-?\d+)"')
MAGNITUDE_CONTENT_RE = re.compile(r"<inputTickMagnitude\s*>(-?\d+)</inputTickMagnitude>")
CIRCLE_DIR_RE = re.compile(r"^KREIS-(\d+)$")


@dataclass
class Report:
    scanned: int = 0
    planned: list = field(default_factory=list)  # (src_rel, dest_rel, magnitude)
    exotics: list = field(default_factory=list)  # (rel, magnitude)
    system_files: list = field(default_factory=list)  # rel
    already_sorted: list = field(default_factory=list)  # (rel, circle)
    mismatches: list = field(default_factory=list)  # (rel, circle, magnitude)
    conflicts: list = field(default_factory=list)  # (src_rel, dest_rel)
    moved: list = field(default_factory=list)  # src_rel
    missing_tags: int = 0


def parse_magnitude(path):
    """Tick magnitude from a song XML; DEFAULT_MAGNITUDE when the tag is missing."""
    text = path.read_text(encoding="utf-8", errors="replace")
    match = (
        MAGNITUDE_SONG_ATTR_RE.search(text)
        or MAGNITUDE_ATTR_RE.search(text)
        or MAGNITUDE_CONTENT_RE.search(text)
    )
    if match:
        return int(match.group(1)), True
    return DEFAULT_MAGNITUDE, False


def default_root():
    if platform.system() == "Darwin":
        return Path("/Volumes/DELUGE/SONGS")
    return Path("./SONGS")


def scan(root):
    """Walk the SONGS tree and build a move plan (no filesystem changes)."""
    report = Report()
    for path in sorted(root.rglob("*")):
        if not path.is_file() or path.suffix.lower() != ".xml":
            continue
        report.scanned += 1
        rel = path.relative_to(root).as_posix()
        if path.name.startswith("__"):
            report.system_files.append(rel)
            continue
        magnitude, tag_found = parse_magnitude(path)
        if not tag_found:
            report.missing_tags += 1
        circle = CIRCLE_FOR_MAGNITUDE.get(magnitude)
        circle_dir = CIRCLE_DIR_RE.match(rel.split("/")[0])
        if circle_dir:
            # Already inside a circle directory: verify only, never move.
            in_circle = "KREIS-" + circle_dir.group(1)
            if in_circle == circle:
                report.already_sorted.append((rel, in_circle))
            else:
                report.mismatches.append((rel, in_circle, magnitude))
            continue
        if circle is None:
            report.exotics.append((rel, magnitude))
            continue
        dest_rel = circle + "/" + rel
        if (root / dest_rel).exists():
            report.conflicts.append((rel, dest_rel))
        else:
            report.planned.append((rel, dest_rel, magnitude))
    return report


def execute(root, report):
    """Move planned files. Conflicts are excluded from `planned` by scan()."""
    for src_rel, dest_rel, _magnitude in report.planned:
        dest = root / dest_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(root / src_rel, dest)
        report.moved.append(src_rel)


def print_report(root, mode, report):
    print("Song-Sorter")
    print("  SONGS root: " + str(root))
    print("  Mode: " + mode + (" (no files will be moved)" if mode == "DRY-RUN" else ""))
    print("  XML files scanned: " + str(report.scanned) + "\n")

    counts = {circle: 0 for circle in CIRCLE_FOR_MAGNITUDE.values()}
    for _src, _dest, magnitude in report.planned:
        counts[CIRCLE_FOR_MAGNITUDE[magnitude]] += 1
    for _rel, circle in report.already_sorted:
        counts[circle] += 1
    for _rel, circle, _magnitude in report.mismatches:
        counts[circle] += 1
    print("Songs per circle (default magnitude 2 when tag is missing):")
    for circle, count in counts.items():
        print("  " + circle + ": " + str(count))
    print("")

    print("Moves (" + ("dry-run, use --move to apply" if mode == "DRY-RUN" else "planned") + "): " + str(len(report.planned)))
    for src_rel, dest_rel, _magnitude in report.planned:
        print("  " + src_rel + "  ->  " + dest_rel)
    print("")

    print("Already sorted (in KREIS-x, verified OK, not moved): " + str(len(report.already_sorted)))
    print("")

    print("MISMATCH (in KREIS-x but magnitude differs, not moved): " + str(len(report.mismatches)))
    for rel, circle, magnitude in report.mismatches:
        print("  " + rel + "  (magnitude " + str(magnitude) + ", in " + circle + ")")
    print("")

    print("Exotics (left in place): " + str(len(report.exotics)))
    for rel, magnitude in report.exotics:
        print("  " + rel + "  (magnitude " + str(magnitude) + ")")
    print("")

    print("System files (__-prefix, skipped): " + str(len(report.system_files)))
    for rel in report.system_files:
        print("  " + rel)
    print("")

    print("CONFLICT (target exists, not overwritten): " + str(len(report.conflicts)))
    for src_rel, dest_rel in report.conflicts:
        print("  " + src_rel + "  ->  " + dest_rel)
    print("")

    print(
        "Summary: scanned=" + str(report.scanned)
        + " planned=" + str(len(report.planned))
        + " sorted_ok=" + str(len(report.already_sorted))
        + " mismatch=" + str(len(report.mismatches))
        + " exotics=" + str(len(report.exotics))
        + " system=" + str(len(report.system_files))
        + " conflicts=" + str(len(report.conflicts))
        + " missing_tag=" + str(report.missing_tags)
    )


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Sort Deluge songs into KREIS-x circles by tick magnitude (dry-run by default)."
    )
    parser.add_argument(
        "songs",
        nargs="?",
        help="path to the SONGS directory (default: /Volumes/DELUGE/SONGS on macOS, ./SONGS otherwise)",
    )
    parser.add_argument("--move", help="actually move the files (default: dry-run)", action="store_true")
    args = parser.parse_args(argv)

    root = Path(args.songs) if args.songs else default_root()
    if not root.is_dir():
        print("error: SONGS directory not found: " + str(root), file=sys.stderr)
        print("Pass the SONGS path as an argument, or run with --help.", file=sys.stderr)
        return 2

    report = scan(root)
    print_report(root, "MOVE" if args.move else "DRY-RUN", report)
    if args.move:
        execute(root, report)
        print("Moved " + str(len(report.moved)) + " file(s).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
