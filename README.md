# Deluge Community Firmware

> **This fork carries one experimental feature: Song Transition Mode.** Everything else is
> the official community firmware at the `v1.3.0` tag. Not endorsed or tested by Synthstrom —
> if you only want firmware, use the official project (https://delugecommunity.com/).
>
> **Compatibility:** This is the tested `v1.3.0`-based line. It is **not currently compatible
> with Nightly or the current `main` branch**; the 1.4 development line is separate.
>
> Load the next song **while the current one keeps playing** and hand over at the next bar
> line instead of doing a silent hard swap. Off by default:
> `Settings > Community Features > Song Transition Mode`.
>
> * Feature and its limits: [`SONG-TRANSITION-MODE.md`](./SONG-TRANSITION-MODE.md)
> * Why it is built this way: [`DESIGN-song-transition-mode.md`](./DESIGN-song-transition-mode.md)
> * Open problems are filed as issues here rather than left silent
> * Firmware tag: `transition-mode-1.3.0-b85fac25` (SD-card flashing only)
> * Card tooling from the same work: `scripts/util/song_sorter.py`,
>   `scripts/util/song_magnitude_convert.py`

## Dear Deluge owners
If you want to start using the community firmware please visit https://delugecommunity.com/ for all relevant details.

## About
The [Deluge](https://synthstrom.com/product/deluge/) from [Synthstrom Audible](https://synthstrom.com/) is a portable sequencer, synthesizer and sampler. Synthstrom Audible decided to [open source](https://synthstrom.com/open/) the firmware application that runs on the Deluge to allow the community to customize and extend the capabilities of the device. 

The hardware is built around a Renesas RZ/A1L processor with an Arm® Cortex®-A9 core running at 400MHz and 3MB of on-chip SRAM. Connected to that is a 64MB SDRAM chip, a PIC for button handling and either a 7-Segment array or an OLED screen. The application is written in C and C++ and some occasional assembly in bare metal style without an operating system.

## Important links
* For acquiring and using the firmware visit the [community firmware website](https://delugecommunity.com/)
* Once you have the firmware, consult our detailed [update guide](https://github.com/SynthstromAudible/DelugeFirmware/wiki/Update-guide) for instructions on how to install it
* To contribute to the project with code, bug reports, suggestions, and feedback see: [How to contribute to Deluge Firmware](https://github.com/SynthstromAudible/DelugeFirmware/blob/main/docs/CONTRIBUTING.md)
* To learn about the toolchain, application, and to start working on the code continue with: [Getting Started with Deluge Development](https://delugecommunity.com/development/deluge/getting_started/)
* Please also visit the [Synthstrom Forum](https://forums.synthstrom.com/) and the community [Discord](https://discord.gg/BnRcyFSgaT) to interact with other users and the developers
* You can donate to the project using the [Synthstrom Patreon](https://www.patreon.com/Synthstrom)
