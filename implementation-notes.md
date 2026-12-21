# Playback instrument implementation

## Approved plan
- Preserve the eight user-approved `buckle_v3.py` gestures as editable curves.
- Manual, curve and physical controls drive a shared stereo varispeed reader.
- Repeated impulses accumulate; MIDI velocity, automation, sidechain and XY control.
- Montage sync: catch up by default, short crossfade on buffer exhaustion.
- Verify reference trajectories, repeatability, sample offsets, state and host integration.

## Decisions
- Legacy parameter IDs and neutral restoration remain supported.
- New VST instances use the playback instrument. Legacy DSP remains selectable.
- VST latency is fixed at 1500 ms, including legacy mode, avoiding latency changes during automation.
  The standalone legacy engine retains its 50 ms default. DAW compensation aligns playback;
  live MIDI/monitoring has the full delay. The UI must disclose this.
- Editable curves have at most 24 points, stored as host parameters (time, speed, smoothness).
  DAW presets/projects save the complete curve.
- Source position and speed are distinct: returning to 1x does not repay displacement.

## Deviations
- Prowl has no workspace index in this repository; bounded source reads are used.
- System Python lacks scipy. A project-local test environment will be used for reference comparisons.

## Verification (20.12.2026)
- `./build/rel/sb_engine_tests` - 104 checks, 0 failed.
- `./build/rel/sb_motion_tests` - PASS (0 failures; curves, impacts, splices, repeatability).
- `python tests/reference_motion.py buckle_v3.py build/rel` (test env with numpy/scipy)
  - all 8 gestures pass; worst rate error 2.88e-05 (Launch), worst low-band RMS difference 2.68e-04.
- `tests/plugin_e2e.sh build/rel` - all passed (save/reopen, presets, bypass, 44.1/96 kHz, transport jump).
- `tests/motion_plugin_e2e.sh build/rel` - passed (8 gestures reopen/realtime/random blocks bit-identical,
  10 accumulated impacts, MIDI note 61 == Physics Trigger bit-identical, sidechain bit-identical).
- `tests/gui_e2e.sh build/rel` and `tests/motion_gui_e2e.sh build/rel` - passed.
- Steinberg validator: 537/537 passed, 0 failed. One non-fatal Info: hidden read-only meter parameter
  id 103 ("Playing") does not parse a string via getParamValueByString.
- `tools/make_gui_assets.py` now crops backdrop to 1100x820; that fixed stale-pixel/ghosting after the
  preset popup (the old 780x600 bitmap did not cover the frame).
- `tools/sbgui.cpp` explicitly maps the VSTGUI X11 child window after `attached()` (kept patch).
- REAPER 7.86: scan, editor, reopened A/B project, sample-aligned dry stereo and Trigger render passed. See docs/STATE.md. Live monitoring remains to be assessed.
