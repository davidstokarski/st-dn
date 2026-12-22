# ST DN — guide for agents

ST DN is the noise reduction for guitar and bass of the ST family. Built on the shared module in `../st-shell`
(https://github.com/davidstokarski/st-shell). Read the shell docs first:

- `../st-shell/CLAUDE.md`: non-negotiables (design, real-time safety, native menus, verification)
- `../st-shell/docs/DESIGN.md` ("Silk style"), `../st-shell/docs/ARCHITECTURE.md`, `../st-shell/docs/EXAMPLES.md`

Plugin-specific notes:

- Parameters: `Source/Params.*` (IDs are permanent, never rename them).
- DSP: `Source/dsp/Denoiser.*` is the whole signal path, usable without the plug-in; its header explains the six stages, the
  detectors and the learned noise profile. Zero latency. A stage at 0 dB passes samples through bit for bit: keep that true.
  ST AG's De-Noise is a copy of it: a fix here probably belongs there too.
- Two hues: warm white = what you set and what you hear, purple = the noise taken away.
- `tests/StateCompat.cpp` opens sessions and presets saved by the released version (`tests/fixtures`) and compares values and
  sound. It must keep passing: old sessions have to open the same. Never re-record a reference to make a change pass unless
  the change of sound is intended.
- Verify: `StDnPluginTests`, `StDnPluginTests --snapshot <dir>` (look at the PNGs), `auval -v aufx Stdn StAu`.
- Never mention other companies' products, presets or artwork, in code, comments, docs or tests.
- Release: `scripts/release.sh`. Anything reusable belongs in st-shell, not here.
