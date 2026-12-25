# Findings: host clock, MIDI timing, pedals, and the patch bay

Notes from working on how the plugin talks to the host and to the emulated synth. What was tested is
separated from what was not. Everything here was measured headlessly (no DAW) on firmware 2.2.0.
Tools: `tools/synctest.cpp` (timing, clock, pedal, menu screenshots), `tools/cvprobe.cpp` (analog inputs,
output tracing), `tools/uisnapshot.cpp` (editor screenshots and clicks).

## Host clock (tested)

- The firmware only follows external clock when **SYSTEM page 4 (MIDI) > Clk Sync** is not `INT RUN`.
  Options per the owner's manual: Internal, USB, MIDI In, Auto (priority USB > MIDI > Internal).
  Default here is `INT RUN`, which ignores clock completely (measured: beat light stayed at 120 bpm
  while 100 and 160 bpm clock was fed in).
- With **MIDI IN** or **AUTO** the TAP TEMPO light (button LED 33) followed raw clock: 100.0 and ~160 bpm.
  USB is not modelled in the emulator, so use MIDI IN or AUTO.
- Reaching the setting from the panel: SYSTEM (id 27), DOWN (id 61) three times, then turn encoder 0.
  It needs many detents: about 30 for MIDI IN, about 60 for AUTO. Other encoders move one step per
  about 6 detents.
- `plugin/HostClock.h` turns the host's tempo and transport into Start/Stop and 24 ticks per quarter
  note. Ticks flow whenever the host gives a tempo (so a held arpeggio runs with the transport stopped);
  the first tick after Start is on the next quarter note; a seek or loop wrap is Stop then Start at the
  new position. 14 unit checks (`synctest unit`). With a fake transport and Clk Sync on MIDI IN or AUTO:
  tempo change, stopped transport and a 4-quarter loop all tracked; beat gaps stretch to about 1 s around
  loop wraps because the arpeggiator restarts there.
- Not tested: a real host (tempo automation, how a host reports loops and seeks). A seek that is not a
  loop wrap is noticed one block late. Hosts that give a tempo but no beat position get no clock.

## MIDI timing (tested)

- The emulator runs freely on its own threads behind a ring buffer, so a MIDI message used to enter
  whenever the emulator noticed it. Messages of up to three bytes are now stamped with their place in
  the audio (host block start + offset, plus the reported latency) and delivered when the emulator's
  clock reaches that tick (`Emulator::sendMidiAt`). Longer messages (SysEx) still go in at once.
- Time from a note to its sound, spread over 40 notes at varied offsets, host callbacks deliberately
  late: timestamped std dev 0.7 to 0.8 ms (range about 3 ms); immediate delivery 1.8 ms at block 256 up
  to 5.9 ms (range 19 ms) at block 1024. The Mac was heavily loaded, so notes with an underrun around
  them were dropped from the statistics. Delivery is quantised to the emulator's 1 ms run chunks.
- Offline (faster than real time) bounces are not handled: the emulator cannot run faster than real time.

## Pedals from a MIDI keyboard (sustain tested)

- Panel pedal jacks are not needed. The manual's system controls: sustain pedal CC 64, expression pedal
  CC 11, mod wheel CC 1, volume CC 7; the Param Tx/Rx setting does not affect them.
- Tested: with CC 64 down a released note keeps sounding at the same level until the pedal goes up;
  without it the note is silent a second after release (`synctest pedal`).
- Not tested: CC 11 (it should drive an `ExpPedal` route in the mod matrix).

## Patch bay (CV in and out): what is known

The firmware has the features: SYSTEM page 9 is "CV-Mods" (IM1/IM2 range and offset for the inputs,
OM1/OM2 for the outputs). The manual (Deluxe, 2.0.1) lists the CV inputs as mod sources `Mod In 1` and
`Mod In 2`, with ranges +/-5 V, 0-10 V, 0-5 V, 0-1 V and an offset of +/-3 V.

**Inputs.** The main CPU's ADC only reads the 24 pad inputs. The panel MCU samples ADC channels 0, 1,
2, 3 and 5. Assigned in `front_panel.cpp`: encoders (ch 0 and 1), three knobs and four arp switches
(ch 2 and 5). Of the unassigned ones, **nine are forwarded to the main CPU** as raw readings (driving
them to 4000 or 100 makes new reply bytes appear in the panel link): ch2 mux 1 and 6, ch3 mux 4, ch5 mux
1, 2, 4, 5, 6, 7. The rest are sampled but not forwarded. Which two are Mod In 1 and 2 is **not known**;
the others are probably pedals, wheels or ribbon. `Emulator::PanelInput::Kind::Analog` (index = channel
* 8 + mux, amount = 12-bit reading) drives any of them.
- Tried and did not work: counting panel-link frames (housekeeping traffic swamps it); the mod matrix
  "assign" page (it does not learn from analog inputs).
- The way forward: set a mod-matrix slot with source `Mod In 1` to something audible (the source field
  responds to encoder 1, but about 30 detents per two steps and the list is long), then drive each
  candidate and see which one moves it. Destination and depth fields are on the same page; not yet
  worked out.

**Outputs (Pitch, Gate, Mod 1/2, Clock).** Nothing found. While holding a low note, releasing it and
holding a high one, no note-dependent writes appeared in: the panel MCU's DAC (a logging stub), its
SPI3 (a tap shows no traffic), its GPIO or timers, the I2C buses (no unanswered addresses), or the main
CPU's unmodelled registers (the only changing GPIO bits are the ADC multiplexer). Either this
board has no CV output path the firmware drives, or it goes through something not traced.

**Options if this is picked up again:** (1) identify the two inputs as above, then expose them as
parameters scaled by the IM1/IM2 range and offset; (2) as a cheaper stand-in, two automatable
parameters sent as MIDI CCs for a mod-matrix `CC nn` source (does not follow the CV range/offset
settings); (3) outputs only as substitutes from MIDI/host clock, which ignore the firmware's CV
settings, and only if wanted.

## Settings from the plugin (parked)

- The system settings are only reachable through the panel menu. The manual's CC chart covers patch
  parameters and four system controls only; no SysEx or NRPN for Clk Sync, Local or MIDI channels was
  found. The NRPN chart is on ASM's website and was not read.
- `Emulator::Config::systemSettings` already sets a few settings at boot, as (page, item) -> value
  (the plugin sets `{5, 7}` = Pgm Chg RX on). That may be a cleaner route to a settings panel than
  scripting the menu, but how items map to values was not explored.
- Menu navigation works headlessly (`synctest menu`, see its comments) and the display can be read
  back as a picture.

## Sources

- ASM Hydrasynth Deluxe Owner's Manual 2.0.1 (the manufacturer's PDF); pages: MIDI page 4 (clock sync),
  page 5 to 7 (channels, param Tx/Rx), CV pages 8 to 10, MIDI CC chart (p. 124).
- The firmware itself was only studied for behaviour; nothing from it is copied into this repository.
