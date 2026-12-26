# HYDRASCHMERZ

A VST3 / LV2 / standalone instrument that runs a Hydrasynth Desktop's own firmware on an emulated
board and puts its front panel on screen. Version 0.2.0 ([changelog](CHANGELOG.md)).

![The HYDRASCHMERZ panel](docs/ui.png)

It is a personal, educational project, built mainly for macOS. No firmware is included: you supply
`Hydrasynth_Desktop_Firmware_2.2.0.dat` from the manufacturer's published firmware pack, and the project
only reads it. Nothing from it is copied here. See [License](#license) for the rest.

## What you get

- **The synth as the firmware runs it.** The firmware's main board, its panel microcontroller, the DSP
  cores and both effects processors are emulated, so patches, the mod matrix, the arpeggiator and the
  effects behave as the firmware makes them. The plugin has 111 MIDI CC parameters and an output gain
  for automation.
- **The front panel.** Buttons, encoders, knobs and pads are clickable (drag or scroll the knobs). The
  five displays, button LEDs, encoder rings, pad colours and the patch ring come from the emulated
  hardware, not from a picture. SHIFT latches on a click, and the computer's Shift key holds it while the
  mouse is over the panel.
- **A patch library.** The LIBRARY pill (or the panel's BROWSE button) opens a list of your banks with
  sources, search and favourites. SHIFT + BROWSE stars the selected patch (stored in
  `~/Documents/HYDRASCHMERZ/favourites.txt`). The big knob, PREV and NEXT walk through it. IMPORT takes
  `.hydra` banks and `.patch` files; the firmware file holds no factory patches, so get banks from the
  manufacturer, or send SysEx from a librarian.
- **Host sync.** The host's tempo and transport become MIDI Start, Stop and clock, so the arpeggiator and
  tempo-synced effects can follow the DAW. MIDI notes arrive at their sample position rather than
  whenever the emulator notices them. Sustain (CC 64) works from a MIDI keyboard (tested); expression (CC 11) and
  the mod wheel (CC 1) are in the firmware's CC chart but untested here.
- **A resizable window.** It keeps the panel's proportions. The KEYBOARD pill adds a playable piano
  under the panel (it also answers to the computer keyboard: A W S E D F T G Y H U J K O L P ;), and the
  window scales with it.
- **State that survives.** The project saves the parameters and the instrument's flash (settings and
  user banks), so stored patches come back with the session.
- **Versioning.** The version is shown in the top bar; hover it for the exact build (`git describe`, with
  `-dirty` if there were uncommitted changes).

### Things to know

- **Clock sync is off by default.** The firmware's SYSTEM > MIDI > Clk Sync starts on INT RUN, which
  ignores incoming clock. Set it to **MIDI In** or **Auto** to follow the host. USB is not modelled.
  Reaching it takes many turns of the data encoder (about 30 detents to MIDI In, about 60 to Auto).
- **CV is drawn but not wired.** The CV/GATE jacks are on the panel; the Mod 1 / Mod 2 inputs and the
  Pitch, Gate, Mod and Clock outputs do nothing yet. What was found out is in
  [docs/findings-clock-and-patch-bay.md](docs/findings-clock-and-patch-bay.md).
- **Latency.** The emulator runs on its own threads, ahead of the host by the latency you pick in the top
  bar (6, 12, 23 or 46 ms; at least one host block plus about 3 ms). Output is resampled from 44.1 kHz to
  the host rate. How fast it runs depends on the machine: about three times real time on an x86-64 desktop, and
  about 1.8 times on an Apple M1 Pro, where the main CPU and panel emulation on one thread are the limit.
  That thin margin, plus any other load, is the usual cause of underruns (the top bar counts them), so pick a larger latency if it crackles. Firmware code that runs for the first time
  needs a few milliseconds of translation, so the first note after sending a patch can crackle once.
- **Offline bounce** works when the host says it is rendering offline: the plugin then waits for the
  emulator instead of returning silence (the top bar shows "offline render"), so a bounce takes as long as the
  emulator needs (about 3 times real time here, tested headless). A host that bounces without saying so gets
  silence for what the emulator has not made yet.
- **Tested headlessly.** Clock following, MIDI timing, pedals, the library and the window layout were
  checked with the test tools below, not in a DAW. Real-host behaviour (resize, loops, tempo automation)
  is not verified.

## Install and build

Tools on macOS:

    brew install cmake ninja boost

Fetch dependencies and build (the DSP cores run through a JIT on both x86-64 and Apple Silicon; `HYDRA_DSP_JIT=0` switches it off):

    scripts/fetch-deps.sh
    cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build-release

The plugin lands in `build-release/HYDRASCHMERZ_artefacts/Release/` as `VST3/HYDRASCHMERZ.vst3`,
`LV2/HYDRASCHMERZ.lv2` and `Standalone/HYDRASCHMERZ.app`. Copy the VST3 to `~/Library/Audio/Plug-Ins/VST3/`
(or `~/.vst3/` on Linux) and the LV2 to `~/.lv2/`. On macOS, `./run.sh` starts or restarts the standalone.
A plain `cmake -S . -B build` makes a `RelWithDebInfo` build (over 200 MB standalone, about 7% slower);
use Release for everyday work.

**Firmware.** Choose the `.dat` file with the FIRMWARE button in the editor, or put it in
`~/.local/share/HYDRASCHMERZ/`, or set `HYDRA_FIRMWARE`. Settings are stored in
`~/Library/Application Support/.config/HYDRASCHMERZ/HYDRASCHMERZ.settings` on macOS (`~/.config/HYDRASCHMERZ/` on Linux)
and the patch library lives in `~/Documents/HYDRASCHMERZ/`.

## Releasing

The version is set once, in `project(... VERSION x.y.z)` in `CMakeLists.txt`; the bundle, the top bar and
the changelog follow it. To release: bump it, add an entry to `CHANGELOG.md`, commit, and tag `vX.Y.Z`.

## How it is put together

- `src/emulator.*` (`hydra::Emulator`) runs a `hydra::Machine` on its own threads: the audio ring, a
  MIDI queue (messages of up to three bytes carry a target time and are delivered when the emulator's
  clock reaches it), panel input and capture, patch upload and flash capture for the state.
- `src/front_panel.*` (`hydra::FrontPanel`) turns panel input into what the boards read and reads the
  lights back.
- `plugin/` is the JUCE side: `HydraProcessor` (parameters, state, resampling, host MIDI),
  `HostClock.h` (host transport to MIDI clock), `HydraEditor` (top bar, window layout), `PanelView` (the
  front panel and its drawing) and `LibraryBrowser`.
- `tools/` holds the test and diagnostic programs. `synctest` runs clock, timing, pedal and menu
  checks (`synctest unit` is a quick self-check); `uisnapshot` opens the editor headless and writes
  PNGs, with options for window size, the piano and BROWSE clicks; `cvprobe` traces analog inputs and
  outputs. Also `emurun` (a host-like throughput and underrun test), `hydraboot` (boots the firmware from
  the command line, plays a note, writes a WAV), `panelboot`, `waverom`, `dsptest` and `armdis`.
- `docs/hardware.md` and `docs/findings-clock-and-patch-bay.md` hold the notes on the hardware and on
  what was measured.

## Lineage

HYDRASCHMERZ is a fork of [markldn/sydrahynth-macos](https://github.com/markldn/sydrahynth-macos), a
macOS-capable fork of Sydrahynth, the Linux emulator by systemfreund, who wrote the emulator core
(the first commits in this history are theirs). This fork adds
the panel redesign, the library, host clock and timed MIDI, window behaviour and versioning.

## License

Free software under the GNU Affero General Public License version 3 (SPDX: `AGPL-3.0-only`); see
`LICENSE`. It builds on JUCE (used under its AGPLv3 option), Dynarmic and Xbyak, each under its own
licence.

The firmware is not part of this project and is not redistributed; you supply it from the manufacturer's
firmware pack. Hydrasynth is a trademark of Ashun Sound Machines; this project is not affiliated with or
endorsed by them. It is for personal and educational use, not for sale or commercial use, and its name,
panel artwork and logo are its own.
