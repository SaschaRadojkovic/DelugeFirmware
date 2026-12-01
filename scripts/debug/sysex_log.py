#!/usr/bin/env python3
"""Live sysex debug-log reader for the Deluge (HW-1 diagnostics).

Activates the firmware's debug-print sysex channel
(Debug::sysexReceived subcommand 0/1) on a Deluge USB MIDI port and prints
all incoming debug-print sysex messages as text, with timestamps. Also
decodes the fault-handler lines (PTR 0x..., XFAULT ...) when they arrive on
any connected input port (e.g. a DIN MIDI interface capturing the
MIDI-DIN-UART fault output).

Usage:
  sysex_log.py --list                 show MIDI ports
  sysex_log.py [--port SUBSTR] [--out FILE] [--all]
                                      SUBSTR filters ports (default: deluge)

Needs `mido` (pip install mido). Run it with any interpreter that has mido
importable, e.g. a dedicated venv.
"""

import argparse
import sys
import time
from datetime import datetime

import mido

DEBUG_PRINT_HEADER = [0x00, 0x21, 0x7B, 0x01, 0x03, 0x40, 0x00]
ACTIVATE_SYSEX = [0x00, 0x21, 0x7B, 0x01, 0x03, 0x00, 0x01]
DEACTIVATE_SYSEX = [0x00, 0x21, 0x7B, 0x01, 0x03, 0x00, 0x00]


def ts() -> str:
    return datetime.now().strftime("%H:%M:%S.%f")[:-3]


def decode_debug_sysex(data: list[int]) -> str | None:
    """Return text if msg data is a Deluge debug-print sysex, else None."""
    if data[: len(DEBUG_PRINT_HEADER)] == DEBUG_PRINT_HEADER:
        payload = data[len(DEBUG_PRINT_HEADER) :]
        return bytes(payload).decode("ascii", errors="replace")
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list", action="store_true", help="list ports and exit")
    parser.add_argument("--port", default="deluge", help="case-insensitive port substring filter")
    parser.add_argument("--out", help="also append all lines to this file")
    parser.add_argument("--all", action="store_true", help="print non-sysex MIDI too")
    args = parser.parse_args()

    input_names = mido.get_input_names()
    output_names = mido.get_output_names()

    if args.list:
        print("INPUTS:")
        for name in input_names:
            print(f"  {name}")
        print("OUTPUTS:")
        for name in output_names:
            print(f"  {name}")
        return 0

    def match(names: list[str]) -> list[str]:
        return [n for n in names if args.port.lower() in n.lower()]

    in_matches = match(input_names)
    out_matches = match(output_names)
    if not in_matches:
        print(f"No input port matching '{args.port}'. Inputs: {input_names}", file=sys.stderr)
        return 1

    logfile = open(args.out, "a", buffering=1) if args.out else None

    def line(text: str) -> None:
        stamped = f"[{ts()}] {text}"
        print(stamped, flush=True)
        if logfile:
            logfile.write(stamped + "\n")

    inputs = []
    for name in in_matches:
        inp = mido.open_input(name)
        # A shared queue is unnecessary: print directly per port via callback-free loop below.
        inputs.append((name, inp))
        line(f"# listening on input: {name}")

    out_port = None
    if out_matches:
        out_port = mido.open_output(out_matches[0])
        out_port.send(mido.Message("sysex", data=ACTIVATE_SYSEX))
        line(f"# debug sysex activated on output: {out_matches[0]}")
    else:
        line(f"# WARNING: no output port matching '{args.port}' — debug prints not activated")

    line("# --- log start ---")
    try:
        # mido CallbackPort-free polling: iterate ports with iter_pending via a small loop.
        while True:
            for name, inp in inputs:
                for msg in inp.iter_pending():
                    if msg.type == "sysex":
                        text = decode_debug_sysex(list(msg.data))
                        line(f"{name} | {text if text is not None else 'SYSEX ' + ' '.join(f'{b:02X}' for b in msg.data)}")
                    elif args.all:
                        line(f"{name} | {msg}")
                    else:
                        # Any other sysex-shaped or realtime traffic: keep the console readable.
                        continue
            time.sleep(0.01)
    except KeyboardInterrupt:
        pass
    finally:
        if out_port:
            out_port.send(mido.Message("sysex", data=DEACTIVATE_SYSEX))
            out_port.close()
            line("# debug sysex deactivated")
        for _, inp in inputs:
            inp.close()
        line("# --- log end ---")
    return 0


if __name__ == "__main__":
    sys.exit(main())
