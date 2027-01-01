# TemperSynth 1.0.0 - "First Edition"

A temperament synthesizer for Akai MPC standalone (OS 3.10.1+ / 3.11), by Wesley Howe.
8-voice polyphonic (or Mono), built with the Akai MPC Plugin Builder SDK 1.2.

There has been some interest in historical tunings and A=432 Hz.
432 Hz was one of many bases widely used when the pythagorean scale domonated.

One of the reasons the equal temperament scale is what we use stems form the fact that tuning
and instrument on some old scales made terrible sound on others. Retuning your piano for different
pieces was not very practical, thus was born the desire for a "Well Tempered Clavier".
Modern technology allows that limitation to be overcome with a single knob change:

TemperSynth does the MIDI-note-to-frequency math, so you can play the same keyboard in
Equal (12-TET), Pythagorean, Quarter-Comma Meantone, 5-Limit Just Intonation or Neutral
(Maqam Rast) tuning, anchored to A = 440, 432 or 415 Hz.

**Root Key** does not transpose the keyboard. The chosen Root Key note always sounds at its
normal 12-TET pitch (so every key stays aligned to concert A), and the temperament's ratios are
measured from that root. Moving Root Key to the key of the piece puts the old "wolf" intervals
out of the way while being able to play as written. **Temper Blend** morphs smoothly (in cents) from
Equal at 0% to the selected temperament at 100%.

## Factory Presets (v1.0)

TemperSynth has 20 built-in factory presets, available from the MPC preset list. Choosing a preset sets every control. Saving your own edited preset keeps your settings, but the MPC continues to show the name of the selected built-in preset.

1. **Temper Init**: Original startup sound: 432 Hz, Pythagorean, root C.
2. **Pure Equal**: The Temper Init voice in Equal temperament, for A/B comparison.
3. **Just Strings**: Just intonation strings with a slow attack and chorus.
4. **Meantone Harpsichord**: Bright Pluck tone in Meantone, with a short decay.
5. **Neutral Pipe**: Breathy Pipe tone in Neutral temperament.
6. **Pythagorean Reed**: Pythagorean Reed lead with light vibrato.
7. **Chime Bells**: Chime bells in Just intonation, with a long release and echo.
8. **Gospel Leslie**: Organ voice with a slow Leslie.
9. **Leslie Fast**: The same organ voice as Gospel Leslie, with a fast Leslie.
10. **Sync Wobble**: Vibrato and tremolo together at 5.0 Hz.
11. **Beat Drift**: Slow vibrato and tremolo at 0.50 and 0.55 Hz, drifting in and out of step.
12. **Mono Glide Lead**: Monophonic lead with 180 ms glide and a bend range of 12 semitones.
13. **Sub Bass**: Monophonic bass, one octave down, with a strong sub-oscillator and closed filter.
14. **Wide Pad**: Wide stereo pad with heavy chorus and a long release.
15. **Echo Pluck**: Plucked tone with 375 ms echoes, a dotted eighth note at 120 BPM.
16. **Expression Swell**: Starts dry; raising Expression (CC11) brings in chorus, echo, tremolo and vibrato.
17. **Cut Me Babe**: Equal temperament at 440 Hz, Pluck tone, short release and fast echoes.
18. **Fast Eddie**: Bright Pythagorean Reed tone with slow tremolo and a very short release. Master Level is set to 60.
19. **The Breath**: Slow-attack Pipe pad in Equal temperament, with full stereo spread and a long release.
20. **Cluckey Click**: Short monophonic Pythagorean sound at 440 Hz, with strong upper harmonics and 110 ms glide.

To change these presets, edit addFactoryPrograms() in TemperSynth/src/TemperSynth.cpp.

## Controls (4 tabs)

| Tab | Controls |
|---|---|
| **TUNING** | `Ref Pitch` (440 / 432 / 415 Hz), `Fine Tune` (-50..+50 cents), `Temperament` (Equal / Pythagorean / Meantone / Just / Neutral), `Root Key` (C..B letter dial), `Temper Blend` (0-100%), `Transpose` (-12..+12). `Reset Tune` (bottom right) returns this tab to its defaults. Cyan grid; the bottom left shows a compact plain-words guide to how each temperament is built; the full cents and ratios tables are below. |
| **SYNTH** | `H1 Fund`, `H2 Oct`, `H3 Fifth`, `H4 2Oct`, `H5 Third` (additive harmonics, 0-100%), `Sub Wave` (Off / Saw / Pulse / Tri / Bell / Organ), `Cutoff` (80-16000 Hz), `Resonance` (0-90%), `Attack` (1-2000 ms), `Decay` (10-4000 ms), `Sustain` (0-100%), `Release` (10-5000 ms), `Reset Synth` (bottom right). Light green grid. |
| **MIX** | `Add Level` (0-100%), `Sub Level` (0-100%), `Tone Layer` (Off / Pluck / Chime / Reed / Pipe), `Tone Mix` (0-100%), `Filter Env` (0-100%), `Keytrack` (0-100%), `Stereo Spread` (0-100%, mono-safe), `Master Level` (0-11 amp dial with whole-number 0-11 readout, smooth 0-100% underneath), `Expression` (0-100%, default 100, row 3; FX wet/send multiplier for Chorus, Echo, Vibrato and Tremolo, also driven by CC11), `Reset Mix` (bottom right). Yellow grid. |
| **FX** | `Trem Rate` (Off, 0.1-30 Hz, logarithmic), `Trem Depth` (0-100%), `Trem Shape` (Sine / Tri / Repeat Perc), `Chorus Mix` (0-100%), `Echo Time` (40-800 ms), `Echo Fdbk` (0-85%), `Echo Mix` (0-100%), `Poly / Mono` (2-state rocker switch), `Glide` (0-1000 ms, mono), `Bend Range` (Off, 1..12 st), `Vib Rate` (Off, 0.1-30 Hz, logarithmic), `Vib Depth` (0-100 cents), `Leslie` (0-100%, default 0, row 4; rotary speaker, also driven by CC1), `Reset FX` (bottom right). White grid. |

Every stepped selector (Ref Pitch, Temperament, Root Key, Transpose, Sub Wave, Tone Layer, Trem Shape,
Poly / Mono, Bend Range, and the four Reset controls) is listed in the skin's `replacementStrings`, so the screen, data wheel and
Q-Link knobs jump cleanly from step to step.

Vibrato is pitch modulation applied inside the tuning calculation; Tremolo is amplitude modulation,
with a choppy "Repeat Perc" gate in the style of the 1960s Ampeg repeat percussion. Pitch bend is
continuous up to the Bend Range. Sustain pedal (CC64), All Sound Off (CC120) and All Notes Off (CC123)
are supported. Stereo Spread, Chorus and Echo never invert polarity, so the sound stays full when
summed to mono.

## Startup Defaults

TemperSynth starts on **A = 432 Hz, Pythagorean**, Root Key C, Temper Blend 100%. Most "432 Hz"
demos only move A down by 8 Hz and keep equal temperament; here the 432 Hz reference is paired with
real Pythagorean intervals (pure 3:2 fifths).

## Per-Tab Reset

Each tab has a Reset button (`Reset Tune`, `Reset Synth`, `Reset Mix`, `Reset FX`): a rounded
rectangle that is **gray** when Off and **red** when pressed. Pressing it restores only that tab's
parameters to their defaults (TUNING returns to 432 Hz Pythagorean, Root C, Blend 100%, Fine Tune 0,
Transpose 0; Vib Rate and Vib Depth moved to FX and are now restored by Reset FX). The plugin then tells the MPC host about every changed parameter
(`audioMasterAutomate`) from a small background thread, so the on-screen knobs move to their defaults.
The button stays red for 150 ms (timed by counting audio samples), then turns itself back to gray,
and the host is told that the button is Off again.
The Reset buttons are not automatable.

## Leslie Rotary Speaker and MIDI Controllers

**Leslie** (FX tab, 0-100%, default 0) is a rotary-speaker effect. At 0 it is bypassed; moving away
from 0 crossfades it in over about 25 ms so there is no click. The signal is split at 800 Hz into a
horn (highs) and a drum (lows):

- `Leslie` sets the rotor speed. Near 1% the rotors turn slowly (Chorale, about 0.8 Hz horn and
  0.7 Hz drum). At 100% they reach the fast Tremolo speed: `Vib Rate` Hz when `Vib Rate` is above
  Off, otherwise 6.5 Hz for the horn and about 0.82 of that for the drum.
- The rotors have motor inertia. The horn takes about 1.2 s to spin up and 1.8 s to coast down;
  the heavier drum takes about 2.0 s up and 2.6 s down, so speed changes glide instead of jumping.
- The horn gets a Doppler pitch shift (a short delay swept between about 0.8 and 2.8 ms), a
  directional volume swell, and a brightness sweep: louder and brighter when the horn faces you,
  softer and darker when it faces away. The drum gets a gentler swell and a subtle Doppler shift.
- `Vib Depth` sets how deep the swirl is. At `Vib Depth` 0 the Leslie still swirls at about 35%
  depth, and it deepens to 100% at full `Vib Depth`. So turning up `Leslie` on the default patch
  already gives a clear rotary sound.
- `Stereo Spread` sets the angle between the left and right virtual microphones: 0 degrees at 0%
  (mono) up to 120 degrees at 100%. The microphones are never placed opposite each other, so the
  mono sum stays full.
- **Vibrato handoff:** while `Leslie` is above 0, the plain oscillator vibrato is switched off, so
  `Vib Rate` and `Vib Depth` drive the Leslie without a second pitch wobble. At `Leslie` 0 the
  oscillator vibrato works as before.

Signal order: voices (oscillator vibrato depth scaled by Expression) -> Chorus (wet scaled by Expression) -> Leslie (unaffected by Expression) -> Echo (send scaled by Expression) -> Tremolo (depth scaled by Expression) -> Master Level -> limiter.
The Leslie comes before the Echo, so echo repeats carry the rotating-speaker motion.

**Expression** (MIX tab, 0-100%, default 100) is a smoothed (~15 ms) multiplier on
**Chorus** wet amount, **Echo** send (input into the delay line, so existing
repeats trail off naturally when Expression is pulled down), **Tremolo** depth, and the
oscillator **Vib Depth**. The dry synth
note stays at full level, effects whose own controls are off stay off, and **Leslie** is unaffected.

## Vibrato and Expression

While Leslie is 0, Expression scales the oscillator vibrato depth the same way it scales Tremolo
depth: at Expression 0 the vibrato pitch swing is gone, at 100 the full Vib Depth is heard. The
vibrato keeps its phase running while it is gated. The Vib Depth setting itself is not changed, so
when Leslie is above 0 the Leslie depth (which uses Vib Depth) is independent of Expression, and
the oscillator vibrato stays off as before.

## Visual Refresh

- **Amp-style knobs** with fixed upper-left lighting, scalloped edges, and rotating pointer.
  `Master Level` uses a 0-11 numeral dial with whole-number 0-11 readout (`floor(value/100 * 11)`)
  over smooth 0-100% volume control. `Root Key` uses a C-B letter dial with its printed value.
  All other knobs sit inside a flat black-to-white halo arc with their label and printed value.
- **Poly / Mono** is a two-state household rocker switch.
- **3D Reset buttons** (gray recessed Off, red raised On) occupy the identical bottom-right slot
  on all four tabs (and Q-Link 4 on every tab).
- **Color-coded grids** on the dark panel: cyan (TUNING), light green (SYNTH), yellow (MIX), white (FX).

MIDI controllers:

| CC | Controls | Notes |
|---|---|---|
| CC1 Mod Wheel | `Leslie` | 0..127 maps to 0..100% |
| CC11 Expression | `Expression` | 0..127 maps to 0..100%; starts at 100% |
| CC7 Volume | `Master Level` | post-FX channel level |
| CC121 Reset All Controllers | `Leslie` -> 0%, `Expression` -> 100% | `Master Level` is left alone |

Each of these CC messages moves the matching on-screen knob. The plugin tells the MPC host about the
change from its background thread, never from the audio thread. Rapid streams of CC messages are
combined into about one knob update every 20 ms per knob, and the final resting value is always sent.

`Reset Mix` also restores `Expression` to 100% (and `Master Level` to 75%). `Reset FX` also restores
`Leslie` to 0%.

## Rate Knobs

Vib Rate and Trem Rate both run from Off up to 30 Hz on the same logarithmic curve, so equal knob
positions always give equal rates. A logarithmic curve cannot include 0, so the curve runs from
0.1 Hz to 30 Hz and the very bottom of the knob travel is Off (the default, and where Reset FX
returns both). Slow rates get more of the travel and move in smaller steps. Knob positions:
1 Hz at about 40%, 5 Hz at about 69%, 12 Hz at about 84%, 30 Hz at the top.
The readout shows two decimals below 1 Hz (for example 0.50) and one decimal from 1 Hz up (for example 5.0).
While Leslie is on and Vib Rate is Off, the Leslie fast speed is still 6.5 Hz.

Saved projects and presets store each parameter both as its real value (Hz) and as its knob position.
When a saved knob position no longer matches the saved real value, the real value is used, so rates
saved come back at the same Hz. The knob position for that rate changes because the curve changed.

## Temperament Reference

How each temperament is built:

| Temperament | Logic |
|---|---|
| Equal | uniform 100-cent semitones |
| Pythagorean | pure 3:2 fifths |
| Meantone (1/4 comma) | pure 5:4 major thirds |
| Just (5-limit) | pure 3rds and 5ths from the Root Key |
| Neutral (Maqam Rast) | quarter-tone (neutral) 3rd and 7th |

**Cents above the Root Key**

| Temperament | 1 | b2 | 2 | b3 | 3 | 4 | b5 | 5 | b6 | 6 | b7 | 7 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Equal (12-TET) | 0 | 100.0 | 200.0 | 300.0 | 400.0 | 500.0 | 600.0 | 700.0 | 800.0 | 900.0 | 1000.0 | 1100.0 |
| Pythagorean | 0 | 90.2 | 203.9 | 294.1 | 407.8 | 498.0 | 611.7 | 702.0 | 792.2 | 905.9 | 996.1 | 1109.8 |
| Meantone (1/4 comma) | 0 | 76.0 | 193.2 | 310.3 | 386.3 | 503.4 | 579.5 | 696.6 | 772.6 | 889.7 | 1006.8 | 1082.9 |
| Just (5-limit) | 0 | 111.7 | 203.9 | 315.6 | 386.3 | 498.0 | 590.2 | 702.0 | 813.7 | 884.4 | 1017.6 | 1088.3 |
| Neutral (Maqam Rast) | 0 | 150.6 | 203.9 | 315.6 | 354.5 | 498.0 | 551.3 | 702.0 | 852.6 | 905.9 | 996.1 | 1049.4 |

**Exact ratios relative to the Root Key (1/1)**

| Temperament | 1 | b2 | 2 | b3 | 3 | 4 | b5 | 5 | b6 | 6 | b7 | 7 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Equal (12-TET) | 1/1 | 2^(1/12) | 2^(2/12) | 2^(3/12) | 2^(4/12) | 2^(5/12) | 2^(6/12) | 2^(7/12) | 2^(8/12) | 2^(9/12) | 2^(10/12) | 2^(11/12) |
| Pythagorean | 1/1 | 256/243 | 9/8 | 32/27 | 81/64 | 4/3 | 729/512 | 3/2 | 128/81 | 27/16 | 16/9 | 243/128 |
| Meantone (1/4 comma) | 1/1 | 5^(7/4)/16 | 5^(1/2)/2 | 4/5^(3/4) | 5/4 | 2/5^(1/4) | 5^(3/2)/8 | 5^(1/4) | 25/16 | 5^(3/4)/2 | 4/5^(1/2) | 5^(5/4)/4 |
| Just (5-limit) | 1/1 | 16/15 | 9/8 | 6/5 | 5/4 | 4/3 | 45/32 | 3/2 | 8/5 | 5/3 | 9/5 | 15/8 |
| Neutral (Maqam Rast) | 1/1 | 12/11 | 9/8 | 6/5 | 27/22 | 4/3 | 11/8 | 3/2 | 18/11 | 27/16 | 16/9 | 11/6 |


| Temperament | 1 | b2 | 2 | b3 | 3 | 4 | b5 | 5 | b6 | 6 | b7 | 7 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Equal | 0 | 100.0 | 200.0 | 300.0 | 400.0 | 500.0 | 600.0 | 700.0 | 800.0 | 900.0 | 1000.0 | 1100.0 |
| Pythagorean | 0 | 90.2 | 203.9 | 294.1 | 407.8 | 498.0 | 611.7 | 702.0 | 792.2 | 905.9 | 996.1 | 1109.8 |
| Meantone (1/4 comma) | 0 | 76.0 | 193.2 | 310.3 | 386.3 | 503.4 | 579.5 | 696.6 | 772.6 | 889.7 | 1006.8 | 1082.9 |
| Just (5-limit) | 0 | 111.7 | 203.9 | 315.6 | 386.3 | 498.0 | 590.2 | 702.0 | 813.7 | 884.4 | 1017.6 | 1088.3 |
| Neutral (Maqam Rast) | 0 | 150.6 | 203.9 | 315.6 | 354.5 | 498.0 | 551.3 | 702.0 | 852.6 | 905.9 | 996.1 | 1049.4 |

Note: the quarter-comma meantone minor third (Eb above C) is 4 / 5^(3/4) = 310.3 cents, i.e. three
meantone fifths down plus two octaves. (The design notes wrote "8 / f5^3", which would land an octave
too high at 1510 cents; the musically correct 4 / f5^3 is used.)

## Installing on Your MPC

Copy the folder:
```
VST2 Plugins/Wes Howe - VST - TemperSynth
```
into a folder named exactly **`VST2 Plugins`** at the root of an SD card, USB drive, or internal drive, then power-cycle your MPC. TemperSynth appears as an instrument under **External Plugins**.

## Building on Linux Mint (No Git, No Pillow/NumPy Needed)

Pre-baked UI skins live in `TemperSynth/skins/`, so building only needs `python3` (3.9+) and the unzipped Akai MPC Plugin Builder SDK:

```sh
SDK=/path/to/mpc-plugin-builder-sdk-main ./build.sh
```

Use `./build.sh --no-desktop` for faster standalone-MPC-only builds, or `./build.sh --test` to also render `test/tempersynth-demo.wav`.

`TemperSynth/tools/make_skins.py` (standard library only) re-applies the tab backgrounds and the discrete `replacementStrings` if the skin is ever regenerated.

## License

MIT License - Copyright (c) 2026 Wesley Howe. See `LICENSE` and `LICENSE-inMusic-SDK.txt`.
