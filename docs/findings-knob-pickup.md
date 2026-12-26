# Findings: panel knobs that do not match the loaded patch ("pickup")

Status: **parked, nothing implemented in the plugin.** Notes from a headless investigation on firmware 2.2.0.
Tool: `tools/knobprobe.cpp` (research only; usage in its header and below).

## The quirk

On the hardware, after loading a patch or switching FILTER 1 / FILTER 2, the filter knobs sit where you
last left them, not where the patch has the value. Turning one does nothing until it reaches the stored value
(pickup). It may apply to the arpeggiator controls as well; not checked. In the plugin the knobs could
simply be set to the patch's values, which the hardware cannot do.

## What was established

- Cutoff, Resonance and Drive/Morph are analog pots read through the panel ADC (`FrontPanel::Knob`,
  `setPanelAdc`). The arp MODE / OCTAVE / DIVISION / SWING controls are detented switches that read as
  discrete positions (`setArpSwitch`), not pots. FILTER 1 / FILTER 2 are buttons 79 / 80.
- The firmware keeps the pot reading in RAM: for the cutoff knob a 0..64 value at `0x602c38` follows the
  knob, next to several raw copies (`0x49bf8a`, `0x489a58`, ... roughly 512x and 1023x the knob position).
- A MIDI CC (CC 74, Filter 1 cutoff) is written to four RAM words that follow its value exactly:
  `0x602bd4`, `0x602bec`, `0x602c20`, `0x602c34`.
- Moving the knob after a CC did not simply ignore the knob until it crossed the CC value. At the first
  move `0x602c34` became 64 and `0x602c20` 92, then neither followed the knob; only `0x602c38` did. So the
  firmware's comparison is not understood.
- The firmware's copy of the current patch (`0xB498E2`, 2786 bytes) does **not** change with CCs or knobs. It
  is the stored copy, not the live parameters.
- Those four CC words held the same values for three different patches after loading, so they do not
  reflect each patch's stored cutoff either. The live per-patch value, its scaling and the pickup state are
  not located. Nothing was done for the arp or for the FILTER 1/2 switch.
- The headless test did not reproduce "must reach the old value first"; it may not mirror the real sequence.

## Ways forward

1. **Read values from the patch body.** Work out which of the 2786 bytes are filter 1/2 cutoff, resonance,
   drive/morph and the arp settings (diff patches saved after known CC changes, or use the manufacturer's
   published parameter chart). On patch load and on FILTER 1/2, set the emulated pots (and the plugin's
   CC parameters) to those values, which would also satisfy the firmware's pickup.
2. **Disassemble the pickup code** to see what it compares and where the patch value lives (more work, but
   it settles the behaviour; the `armdis` tool exists for this).
3. Drive the existing CC parameters (they set values regardless of pot position); this still needs the patch
   values to show anything.

## Using knobprobe

    knobprobe <firmware.dat> <bank.hydra> <patch index> <mode>

Modes: a knob (0-2) or arp switch (10-13) sweep of the current patch; `ram <knob> [button]` (diff of all
RAM); `cc <cc> <vA> <vB>`; `aba <knob> [button]`; `pickup <cc> <knob>`; `see <knob>` (audio brightness and
display captures to /tmp); `words` (the five words above after a patch load). It loads the patch the way the
plugin does (scratch slot, then select) with Program Change RX on. Not tested in a DAW; headless only.
