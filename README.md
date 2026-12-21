# Signal Buckle

Open VST3 audio effect for Linux that turns playback itself into an instrument. The input is read
through a moving playhead, so its **speed and pitch** follow a gesture: a record launch, a falling
tape, a dip-and-snap, a decaying wobble. The movement is directed by hand, by an editable curve
editor, by physical impulses (Hit / Push / Brake / Hold / Release / Shake), or by MIDI, host
automation and an audio sidechain. No noise, vinyl samples or recorded material are added. The
original fixed-choreography effect (wow/flutter, filters, width, level) remains available as the
*Legacy* mode. Spec: [docs/TZ.md](docs/TZ.md); implementation notes: [implementation-notes.md](implementation-notes.md).

Status: DSP, plug-in and the playback-physics editor build and pass all automated tests. The eight
legacy gestures match the approved `buckle_v3.py` prototype curves and audio within measurement
error. No real DAW test yet; no preset has been approved by ear.

## What it does (modes)

Playback Mode selects what moves the playhead:

- **Legacy** - the original effect: Shape, Strength, Duration, Hold, Wow/Flutter, Low/High Cut,
  Mid Push, Width, Level Drop, Release. Factory `.vstpreset` files use this mode.
- **Manual** - hold Speed (0-4x) plus Depth; Inertia, Tension, Damping and Chaos shape how speed
  settles; a spring makes it wobble around the target. Speed offsets the read position, speed 0
  fades to silence, returning to 1x does not rewind what was already read.
- **Curve** - a shape-preserving cubic curve (PCHIP) of speed over time, ported from
  `buckle_v3.py`, with the same discrete rebound correction and front/tail splice/fade semantics.
  Eight approved gestures: Launch, Fall, Speech, Zip, Shock, Coast, Strike, Waver, plus Custom.
- **Physics** - a spring oscillator whose state is kicked by impulses. Every impact (Hit, Push,
  Brake, Hold Speed, Release Speed, Shake, Trigger, MIDI note, sidechain hit) adds velocity to the
  system that is already rocking. Depth, Inertia, Tension, Damping, Chaos (reproducible value
  noise) and Asymmetry tune the response.

In Curve and Physics modes, Duration sets the gesture length; Impact Strength (velocity) scales
impacts. The **Return** parameter chooses how the motion returns to clean audio: *Catch Up* (smooth,
default) or *Splice* (short crossfade). Montage sync: the engine reads a delay buffer aligned to the
host timeline; when the buffer is exhausted it performs a short crossfade splice instead of gliding.

## Latency and sync

VST latency is fixed at **1500 ms** in every mode (`Engine::kMotionLatencyMs`) and reported to the
host, which compensates it. The move is deliberate: the read position can drift far from the input,
and Trigger/Hold/MIDI/sidechain events are aligned to the input that reaches the output after that
delay. The editor and the header strip show "latency 1500 ms / DAW compensated". Live monitoring and
live MIDI therefore hear the effect 1.5 s late; offline render and DAW playback are aligned. The
standalone legacy `Engine` default remains 50 ms for old tooling/tests.

## Editor (1100x820)

- Header: preset list (Wavering Tail / Short Buckle / Signal Collapse (exp), which switch to Legacy;
  custom curves are saved through the host's preset/project state), Mode selector, gesture label,
  and the state strip Dry / Effect / Hold / Return.
- **Curve editor**: grey line = stored control curve, orange = actual speed including rebound
  correction. Double-click adds a point, drag moves it, wheel changes smoothness, Delete removes,
  `I` inverts, gesture menu picks a factory curve; sliders set Rebound in/out and Curve splice.
  Edits apply on the next Trigger. The header shows gesture, duration, current speed and read
  position in ms. Up to 24 points, each stored as a host parameter (time, speed, smoothness).
- **XY pad**: X = speed target (0.4x), Y = depth; dragging steers the spring directly.
- **Performance knobs**: Speed, Depth, Inertia, Tension, Damping, Chaos, Asymmetry, Impact.
- **Physics buttons**: Trigger, Hit, Push, Brake, Hold (Hold Speed), Release (Release Speed),
  Shake, Bypass. Hit/Push/Brake/Shake are momentary impulses; Hold/Release are toggles.
- **Sliders**: Duration, Mix, Return (Catch Up / Splice), Output, Seed, Sidechain, Threshold,
  Retrigger.
- **MIDI**: notes 60..66 = Trigger, Hit, Push, Brake, Hold, Release, Shake; velocity scales impact.
- **Sidechain**: the aux mono sidechain bus (bus 1) feeds a trigger-aligned detector; transients
  above Threshold (with Retrigger hold-off) inject impacts at the same fixed latency as MIDI.

Keyboard: Tab / Shift+Tab navigate, arrows change values (Shift = fine), PageUp/PageDown = large
steps, Home/End = min/max, Delete = default, Space/Return press a button. Mouse: drag (Shift =
fine), wheel, double click = default. `SB_SIMPLE_UI=1` (or `-DSB_WITH_GUI=OFF`) shows the host's
generic parameter editor.

## Parameters

All parameters (plain ranges; legacy IDs unchanged, new IDs appended):

| ID | Key | Range | |
|---|---|---|---|
| 0 | shape | Wavering Tail / Short Buckle / Signal Collapse | Legacy choreography |
| 1 | strength | 0-100 % | scales deviations from neutral |
| 2 | duration | 50-6000 ms | Trigger/gesture length; Hold reach time |
| 3 | mix | 0-100 % | dry / effect |
| 4-6 | trigger, hold, bypass | 0/1 | |
| 10-23 | wow_depth, wow_rate, flutter_depth, flutter_rate, irregularity, bend, low_cut, high_cut, mid_push, width, level_drop, release, trim, seed | see editor | Legacy parameters |
| 24 | mode | Legacy / Manual / Curve / Physics | default Curve |
| 25 | gesture | Launch, Fall, Speech, Zip, Shock, Coast, Strike, Waver, Custom | default Launch |
| 26-32 | speed, depth, inertia, tension, damping, chaos, asymmetry | 0-4x, 0-100 %, 10-1000 ms, 0.1-10 Hz, 0.05-2, 0-100 %, ±100 % | motion/physics |
| 33-38 | hit, push, brake, freeze, let_go, shake | 0/1 action | impact/toggles |
| 39 | sync | Catch Up / Splice | return style |
| 40-43 | sidechain, threshold, retrigger, velocity | on/off, -60..0 dB, 10-1000 ms, 0-100 % | detection / impact |
| 44-46 | rebound_start, rebound_end, curve_splice | 0-1, 0-1, 0-2 | curve correction |
| 60 | points | 2-24 | curve point count |
| 160-231 | point_N_time / _speed / _smooth | 0-1 s, 0-4x, 0-1 | 24 curve points |

Factory presets: `presets/*.vstpreset` (source values in `core/include/sb/presets.h`). State is
versioned; old version-1 states load into Legacy mode unchanged.

## Build (Linux x86_64)
Needs CMake >= 3.25, a C/C++17 compiler, Ninja (optional). No network at build time once the SDK is
checked out. The editor needs the X11/cairo libraries VSTGUI uses; on Arch:
`pacman -S --needed libx11 libxcb xcb-util xcb-util-cursor xcb-util-keysyms libxkbcommon-x11 cairo pango fontconfig freetype2 wayland expat`
(gtkmm is not needed: the VSTGUI standalone parts are not built).
```sh
git submodule update --init --recursive        # Steinberg VST3 SDK, pinned
cmake -S . -B build/rel -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/rel                         # also runs the Steinberg validator on the plug-in
```
Result: `build/rel/VST3/Release/SignalBuckle.vst3`. Install for the current user:
```sh
mkdir -p ~/.vst3 && cp -r build/rel/VST3/Release/SignalBuckle.vst3 ~/.vst3/
mkdir -p "$HOME/.vst3/presets/Signal Buckle Project/Signal Buckle" && cp presets/*.vstpreset "$_"
```
Editor assets (`plugin/resources/label.png`, `backdrop.png`) are generated from the images in
`assets/raw/` by `tools/make_gui_assets.py` (backdrop cropped to 1100x820).

## Test
```sh
./build/rel/sb_engine_tests                     # DSP: null, latency, mono, pitch, clicks, long Hold, state (104 checks)
./build/rel/sb_motion_tests                     # curves vs PCHIP, impacts, splice, repeatability (PASS)
python3 tools/make_test_material.py demo/dry    # original dry material
tests/plugin_e2e.sh build/rel                   # built .vst3 through the VST3 host path
tests/motion_plugin_e2e.sh build/rel            # gestures, impacts, MIDI, sidechain, save/reopen
python3 tests/reference_motion.py buckle_v3.py build/rel   # vs the approved prototype (numpy/scipy needed)
./build/rel/bin/Release/validator -e build/rel/VST3/Release/SignalBuckle.vst3   # 537/537
tools/render_demos.sh build/rel && python3 tools/make_listening_pack.py        # A/B demos
tests/gui_e2e.sh build/rel                      # editor on virtual X (Xvfb, xdotool, ImageMagick)
tests/motion_gui_e2e.sh build/rel               # curve editing, XY pad, physics buttons
```
Offline render without a DAW: `build/rel/sbrender IN.wav OUT.wav --set mode=2 --set gesture=1`
(engine) or `build/rel/bin/Release/sbhost build/rel/VST3/Release/SignalBuckle.vst3 IN.wav OUT.wav ...`
(the built plug-in). Usage is printed when run without arguments.

## Layout
- `core/` - DSP engine and motion model (no VST3 dependency), parameter table, presets, versioned state
- `plugin/` - VST3 processor, controller, factory, editor; `plugin/resources/` label and backdrop images
- `assets/raw/` - generated source images with their prompts (see its README)
- `tools/` - renderer, test hosts (`sbhost`, `sbgui`), preset writer, test material, demo and asset scripts
- `tests/` - engine/motion tests, plug-in and editor end-to-end scripts, reference comparison
- `docs/` - spec (`TZ.md`) and state (`STATE.md`)
- `external/vst3sdk` - Steinberg VST3 SDK submodule (see THIRD_PARTY.md)
