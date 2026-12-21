# Third-party components

| Component | Version | License | Use |
|---|---|---|---|
| Steinberg VST3 SDK (`external/vst3sdk`) | tag `v3.8.1_build_84`, commit `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96` | MIT (`external/vst3sdk/LICENSE.txt`) | plug-in interfaces and helpers, validator, hosting helpers for the test host |
| VSTGUI 4.15 (submodule of the SDK, commit `5db2722`) | - | BSD-3-Clause (`external/vst3sdk/vstgui4/LICENSE`) | the editor (library part only, built from the pinned source) |

A binary release must include the VSTGUI BSD notice and the SDK MIT notice in its documentation.

SDK submodule commits at that tag: base `fcf9da0`, cmake `054c914`, doc `8bfca19`, pluginterfaces `4f547e8`,
public.sdk `586dc5e`, tutorials `33b73df`, vstgui4 `5db2722`.

Editor images (`plugin/resources/label.png`, `backdrop.png`) are made from images generated for this
project with the OpenAI Codex CLI image tool; prompts and raw files are in `assets/raw/` (see its README).
Everything else in the editor is drawn in code.

Test material: `tools/make_test_material.py` synthesizes music and drums; the speech file is spoken by a
local Piper voice (`ru_RU-irina-medium`). Check that voice's license before publishing the speech demo.

Reference recordings (John Lennon, "Genius" videos) are NOT part of this repository and must not be
published with it; only links and timecodes are kept in docs/.
