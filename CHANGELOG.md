# Changelog

The version is set once, in `project(... VERSION x.y.z)` in `CMakeLists.txt`; the plugin bundle, the label in the top bar and this
file follow it. Each build also records `git describe` (tag, commits since it, hash, `-dirty` if there were uncommitted changes), shown
as the tooltip on the version label. To release: bump the version, add its entry here, commit, and tag it `vX.Y.Z`.

## Unreleased

- Offline render (bounce, export, freeze): when the host reports non-realtime, the plugin waits for the emulator's audio instead of
  returning silence; the top bar shows "offline render". `synctest offline` checks it headless.

- DSP JIT for Apple Silicon (`src/dsp_jit_a64.cpp`, written with oaknut): the DSP cores now run as native AArch64 code instead of through the
  interpreter, bit-exact with it (`tools/dspjittest.cpp` compares the two on random programs). It halves the DSP cores' CPU use on an M1 Pro;
  overall speed is then limited by the main-CPU thread. `HYDRA_DSP_JIT=0` switches it off.

## 0.2.0

- Renamed to HYDRASCHMERZ; the panel is drawn from the Design artifact (artwork, library panel, top bar, section frames, rails).
- Patch library with sources, favourites, search; the big knob, PREV/NEXT and BROWSE drive it (BROWSE opens and closes it, SHIFT + BROWSE stars a patch).
- Buttons show on/off from the firmware's LEDs; pad colours and the patch ring come from the firmware.
- The host's tempo and transport drive the synth as MIDI clock (set Clk Sync to AUTO or MIDI IN); MIDI is delivered at its place in the audio.
- The window keeps the synth's proportions (with the piano when open); the piano scales with it.
- Findings and tools: `docs/findings-clock-and-patch-bay.md`, `tools/synctest.cpp`, `tools/cvprobe.cpp`.
