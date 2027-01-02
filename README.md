# ST DN

Noise reduction for guitar and bass. It takes the hiss and hum out of a DI between and under the notes, without choking the
sustain: six stages each listen only to what they would turn down, so a ringing note keeps the harmonics it needs while
the buzz above it goes. No latency. It is part of the ST family, built on [st-shell](https://github.com/davidstokarski/st-shell):
the same header, presets, A/B, undo, multiview and design language as [ST EQ](https://github.com/davidstokarski/st-eq),
[ST Comp](https://github.com/davidstokarski/st-comp), [ST Sat](https://github.com/davidstokarski/st-sat) and
[ST Vox](https://github.com/davidstokarski/st-vox).

![ST DN](docs/screenshot.png)

**Download (macOS 11 or later, Apple Silicon + Intel):**
[ST-DN-macOS.zip](https://github.com/davidstokarski/st-dn/releases/latest/download/ST-DN-macOS.zip).
Copy `ST DN.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and `ST DN.component` to `~/Library/Audio/Plug-Ins/Components/`.
The same folders in `/Library`, for every user of the Mac, work too.
The builds are ad-hoc signed. If macOS blocks them, run
`sudo find /Library/Audio/Plug-Ins ~/Library/Audio/Plug-Ins -name "ST DN.*" -exec xattr -dr com.apple.quarantine {} +`.
It asks for your Mac password, which stays invisible while you type.

**Download (Windows, 64-bit):**
[ST-DN-Windows.zip](https://github.com/davidstokarski/st-dn/releases/latest/download/ST-DN-Windows.zip).
On Windows (64-bit, VST3), extract the zip and run `Install.cmd`, or copy `ST DN.vst3` to
`C:\Program Files\Common Files\VST3\`. The builds aren't code-signed yet: if Windows warns you, choose More info, then Run anyway.

**Download (Linux, 64-bit):**
[ST-DN-Linux.tar.gz](https://github.com/davidstokarski/st-dn/releases/latest/download/ST-DN-Linux.tar.gz).
On Linux (64-bit Intel / AMD, VST3; Ubuntu 22.04, Debian 12, Fedora 36 or newer), extract the archive and run `./install.sh`,
or copy `ST DN.vst3` to `~/.vst3/`.

## Quick start

1. Put ST DN first on the track, on the clean DI, in front of any amp or distortion.
2. Stop playing for a moment and drag the threshold line just above the noise. What is turned down shows in purple.
3. Set **Release** to the part: short for tight, palm-muted playing, long for notes that ring out.
4. Hold **Delta** down to hear only what is taken away. You should hear noise, not notes.

## Controls

| Control | What it does |
|---|---|
| **Threshold** | The level that separates the playing from the noise (-90 to 0 dB). Also the line in the display. |
| **Strength** | How far the noise is turned down (0 to 100 %). At 0 % every sample passes unchanged. |
| **Release** | How fast it closes after a note (1 to 300 ms). |
| **Delta** | Plays what is removed. Click to switch it, or press and hold to listen until you let go. |

- **It learns the noise.** Hum sits in the lows and hiss in the highs, so each stage gets a threshold of its own. ST DN learns
  the shape of the noise from what stays below the threshold and saves it with the session.
- **Six stages**: one for the whole signal and five high shelves at 250 Hz, 600 Hz, 1.4 kHz, 3 kHz and 6 kHz, each with its own
  detector. A stage that has nothing to do passes the signal bit for bit.
- **Pick attacks** open every stage at once, so the start of a note stays whole.
- Gestures, as everywhere in the family, on the dials and anywhere along the threshold line: drag or turn the wheel to change, hold
  Shift for fine steps, double-click to type a value, Cmd-click (Ctrl-click on Windows and Linux) or Option-click (Alt-click) to
  reset, right-click for the menu. After turning a dial the pointer is back where it was.

Factory presets for humbuckers, single coils, tight chugs, leads, clean tones and bass DI are a starting point: the threshold
depends on your guitar and your input level, so check it first.

## Build & test

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTDN_BUILD_TESTS=ON && cmake --build build
./build/tests/StDnPluginTests_artefacts/Release/StDnPluginTests                          # every test
./build/tests/StDnPluginTests_artefacts/Release/StDnPluginTests --snapshot /tmp/stdn     # pictures of the window
auval -v aufx Stdn StAu
```

Uses `../st-shell` when it is checked out next to this repo, otherwise fetches it. Windows and Linux builds run on GitHub
(`.github/workflows`). Release: `scripts/release.sh`.

## License

Copyright © 2026 David Stokarski. ST DN is free software under the
[GNU Affero General Public License, version 3](LICENSE) (`AGPL-3.0-only`), and so is every version published before the
license was added. Use it, change it and share it: whoever gets a copy from you, changed or not, gets the same
license and the source code. There is no warranty.

The license does not cover the names "ST DN" and "Stokarski Studios" or the ST logo (its section 7e). Pass on unchanged
copies under them, but give a changed version a name and a logo of its own.

Built on [ST Shell](https://github.com/davidstokarski/st-shell) and [JUCE](https://juce.com) (both AGPL-3.0). All licenses of
parts by others:
[THIRD-PARTY-LICENSES.txt](https://github.com/davidstokarski/st-shell/blob/main/resources/licenses/THIRD-PARTY-LICENSES.txt).
