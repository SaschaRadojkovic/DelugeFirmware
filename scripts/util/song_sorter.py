#!/usr/bin/env python3

# Deluge song sorter: group songs into Song Transition Mode compatibility circles.
# Crossload (Song Transition Mode) only works between songs sharing the same tick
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


def format_report(root, mode, report):
    lines = []
    lines.append("Song-Sorter")
    lines.append("  SONGS root: " + str(root))
    lines.append("  Mode: " + mode + (" (no files will be moved)" if mode == "DRY-RUN" else ""))
    lines.append("  XML files scanned: " + str(report.scanned) + "\n")

    counts = {circle: 0 for circle in CIRCLE_FOR_MAGNITUDE.values()}
    for _src, _dest, magnitude in report.planned:
        counts[CIRCLE_FOR_MAGNITUDE[magnitude]] += 1
    for _rel, circle in report.already_sorted:
        counts[circle] += 1
    for _rel, circle, _magnitude in report.mismatches:
        counts[circle] += 1
    lines.append("Songs per circle (default magnitude 2 when tag is missing):")
    for circle, count in counts.items():
        lines.append("  " + circle + ": " + str(count))
    lines.append("")

    lines.append(
        "Moves (" + ("dry-run, use --move to apply" if mode == "DRY-RUN" else "planned") + "): "
        + str(len(report.planned))
    )
    for src_rel, dest_rel, _magnitude in report.planned:
        lines.append("  " + src_rel + "  ->  " + dest_rel)
    lines.append("")

    lines.append("Already sorted (in KREIS-x, verified OK, not moved): " + str(len(report.already_sorted)))
    lines.append("")

    lines.append("MISMATCH (in KREIS-x but magnitude differs, not moved): " + str(len(report.mismatches)))
    for rel, circle, magnitude in report.mismatches:
        lines.append("  " + rel + "  (magnitude " + str(magnitude) + ", in " + circle + ")")
    lines.append("")

    lines.append("Exotics (left in place): " + str(len(report.exotics)))
    for rel, magnitude in report.exotics:
        lines.append("  " + rel + "  (magnitude " + str(magnitude) + ")")
    lines.append("")

    lines.append("System files (__-prefix, skipped): " + str(len(report.system_files)))
    for rel in report.system_files:
        lines.append("  " + rel)
    lines.append("")

    lines.append("CONFLICT (target exists, not overwritten): " + str(len(report.conflicts)))
    for src_rel, dest_rel in report.conflicts:
        lines.append("  " + src_rel + "  ->  " + dest_rel)
    lines.append("")

    lines.append(
        "Summary: scanned=" + str(report.scanned)
        + " planned=" + str(len(report.planned))
        + " sorted_ok=" + str(len(report.already_sorted))
        + " mismatch=" + str(len(report.mismatches))
        + " exotics=" + str(len(report.exotics))
        + " system=" + str(len(report.system_files))
        + " conflicts=" + str(len(report.conflicts))
        + " missing_tag=" + str(report.missing_tags)
    )
    return "\n".join(lines)


def print_report(root, mode, report):
    print(format_report(root, mode, report))


def run_gui():
    """tkinter GUI: pick a SONGS folder, inspect the report, apply moves."""
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext

    win = tk.Tk()
    win.title("Deluge Song-Sorter - Song Transition Mode-Kreise")
    win.geometry("840x560")

    path_var = tk.StringVar(value=str(default_root()))
    state = {"root": None}

    top = tk.Frame(win)
    top.pack(fill="x", padx=8, pady=(8, 4))
    tk.Label(top, text="SONGS-Ordner:").pack(side="left")
    tk.Entry(top, textvariable=path_var).pack(side="left", fill="x", expand=True, padx=6)

    def choose():
        picked = filedialog.askdirectory(title="SONGS-Ordner waehlen", initialdir=str(default_root()))
        if picked:
            path_var.set(picked)

    tk.Button(top, text="Ordner waehlen...", command=choose).pack(side="left")

    btns = tk.Frame(win)
    btns.pack(fill="x", padx=8, pady=4)
    btn_move = tk.Button(btns, text="Sortieren (Move)", state="disabled")
    status = tk.Label(win, text="Ordner waehlen, dann \"Analyse\" klicken.", anchor="w")
    status.pack(fill="x", padx=10)

    text = scrolledtext.ScrolledText(win, state="disabled", font=("Menlo", 11))
    text.pack(fill="both", expand=True, padx=8, pady=(4, 8))

    def show(report, root_dir, mode):
        text.config(state="normal")
        text.delete("1.0", "end")
        text.insert("1.0", format_report(root_dir, mode, report))
        text.config(state="disabled")

    def on_scan():
        root_dir = Path(path_var.get()).expanduser()
        if not root_dir.is_dir():
            messagebox.showerror("Ordner nicht gefunden", str(root_dir))
            return
        status.config(text="Laeuft: Ordner wird gescannt...")
        win.update()
        report = scan(root_dir)
        state["root"] = root_dir
        show(report, root_dir, "DRY-RUN")
        btn_move.config(state="normal" if report.planned else "disabled")
        status.config(text="Scan fertig: {} Songs, {} Moves geplant.".format(report.scanned, len(report.planned)))

    def on_move():
        root_dir = state["root"]
        if root_dir is None or root_dir != Path(path_var.get()).expanduser():
            status.config(text="Zuerst \"Analyse\" fuer den gewaehlten Ordner klicken.")
            return
        report = scan(root_dir)
        if not report.planned:
            status.config(text="Nichts zu sortieren.")
            return
        if not messagebox.askyesno("Sortieren", "Wirklich {} Song-Datei(en) verschieben?".format(len(report.planned))):
            return
        execute(root_dir, report)
        status.config(text="{} Datei(en) verschoben. Scan aktualisiert.".format(len(report.moved)))
        report = scan(root_dir)
        show(report, root_dir, "DRY-RUN")
        btn_move.config(state="normal" if report.planned else "disabled")

    tk.Button(btns, text="Analyse (Dry-run)", command=on_scan).pack(side="left")
    btn_move.config(command=on_move)
    btn_move.pack(side="left", padx=8)

    win.mainloop()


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
    parser.add_argument("--gui", help="open the tkinter GUI instead of the CLI", action="store_true")
    args = parser.parse_args(argv)

    if args.gui:
        run_gui()
        return 0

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
