# State fixtures

Saved by the **released** ST DN 0.1.0 binaries (arm64, installed 18 December 2026), hosted as VST3 and AU. Never regenerate them
with new code: they stand for the sessions people already have. `../StateCompat.cpp` loads them
(`StDnPluginTests --state-compat`, also part of the normal run).

| File | What |
|---|---|
| `sessions-0.1.0.zip` | per state `<state>.vst3` (the component chunk a VST3 host stores) and `<state>.au` (the `jucePluginState` data of the AU's ClassInfo); `user.stpreset`: a preset saved with the header's Save button |
| `released-params.csv` | every parameter: host ID, param ID, name, default, steps, unit, texts, choices, and its value after the old plug-in loaded each state |
| `released-typed.csv` | what typing a text gives: the plug-in's own texts and `typedTexts()` (`../StateCompatShared.h`) |
| `released-host.csv` | which binaries these were (size, hash), latency per state, the AU's parameter list, the reference renders (latency, hash of the input, the noise learned meanwhile, then a hash per 1024 or more samples) |
| `released-renders.f32` | 5 x 80 samples of each render and channel as floats, in the order of `renderSpecs()` |

States (48): `default`; `dense` (all five parameters away from their default, Delta and Bypass on); `dense_audible` (the same idea
worth hearing); `delta`, `bypass`, `strength_0`, `threshold_low`, `threshold_high`; `random0..7`; `learned_stereo`, `learned_mono`,
`learned_other` (saved after playing: the learned noise of two channels, one, and one with the other one empty); `ui_default` (editor
opened and closed); `edited` (threshold line, knobs, Delta and Bypass moved with the mouse), `undo` (then 9 steps back and 6 forward);
`ui_2`, `ui_8`, `ui_16` (display time, window size, a user preset's name); `user_saved` (after Save), `user_reloaded` (that preset loaded
from the list); `preset00..10` (every factory preset); `preset_kept` (one loaded while Delta and Bypass were on); `ab_a`, `ab_b`;
`sweep000..100` (every parameter at that percentage of its range).

The display time is a native menu in the old editor, which the capture can't click: that setting was put into the session the way
the editor writes it, then the old editor was opened and the plug-in saved it itself.

The test signal (3.2 s, `makeSignal()`) has noise, muted notes, a chord that rings out, digital silence and a soft note, long enough
for the noise to be learned and used. It is rounded so that every compiler makes the same floats; its hash is checked first.

## Exact or with a tolerance

Two instances, VST3 and AU all give the same bits.

- Optimised arm64 Mac builds (the references' own arithmetic): loaded values and every sample must be identical.
  Values that went through a second save or preset may be off by 2e-7, because the released version's are too. There the test
  compares the numbers both write to the session file, exactly.
- Other builds (Intel, Windows, Debug): values 1e-6, sound -90 dB RMS in each kept piece, learned noise 0.1 dB. The same code
  built for arm64 without fused multiply-add, which is how those round, is -128 dB off at most.

If a new compiler breaks "identical" in *every* render, `default` included, by very little, build commit `8340389` (0.1.0) with that
compiler: if it differs in the same way, the sound engine hasn't changed.

The side-by-side part (the same sessions and random settings in the released AU and in this build, new sessions opened by the old
version) needs the released `ST DN.component`: in `$STDN_RELEASED_AU`, in any folder of `dist/` in the checkout or above it, or still
installed. It is recognised by its binary and the part is skipped when there is none.

An instance that has learned noise keeps it when a session without any is loaded over it. 0.1.0 does that, so it is compared, not
judged.

## A new release

Build `capture/`, run it on the released bundles (they are loaded where they are, nothing gets installed or registered), add its
output here under names of that version and teach `StateCompat.cpp` to go through both.

    cmake -S tests/fixtures/capture -B <dir> -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=<JUCE>
    CFFIXED_USER_HOME=<empty folder> <dir>/capture_artefacts/Release/capture "<ST DN.vst3>" "<ST DN.component>" <version> <outdir>

Its clicks and drags fit the 0.1.0 editor: for a later one, check the coordinates with the `<version>-editor-*.png` it writes.
