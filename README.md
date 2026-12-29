# NOVA Synth & NOVA Synth FX

Open-source C++20 / JUCE / OpenGL VST3 synthesizer, sample chopper, and studio FX rack with real-time local AF_UNIX JSON IPC for human + AI agent collaboration.

## Features

- **Unified Synth & FX Architecture** — Wavetable synthesizer (`NOVASynth.vst3`) and Audio-In → Audio-Out FX rack (`NOVASynthFX.vst3`) sharing a unified 5-tab OpenGL UI.
- **Real-Time AF_UNIX JSON IPC** — Per-instance local Unix sockets registered in `/tmp/nova-synth-instances.json`. Mutations (`set_params`, `snapshot_recall`, `set_track_meta`, etc.) dispatch safely onto the JUCE message thread via `callAsync` under the engine critical section so the 60fps UI stays synchronized with DSP state and manual edits read back in musical units.
- **Global Session Sync** — Project-wide key, scale, BPM, and active section/snapshot sync atomically via `~/.local/state/nova/session-context.json`.
- **Studio FX & Chopper** — Key-locked pitch/formant correction, velvet micro-doubler, 4-voice diatonic harmony, 16-band stereo PolyBLEP vocoder, spectral morph, 16-step beat flip, sample slicing, and PPQ stutter/tape-stop.
- **Headless Offline Rendering** — Standalone headless CLI renderer for automated macro checks and offline synthesis.

## License & Upstream Attribution (GPLv3)

This project is licensed under the **GNU General Public License v3.0 (GPLv3)** — see [LICENSE](LICENSE).

NOVA Synth & NOVA Synth FX are derivative works forked from **Vital** (originally created by Matt Tytel, GPLv3, base commit `636ca0e`).

### Compliance & Notice

- **Trademarks:** This project does **not** use the names "Vital", "Vital Audio", "Tytel", or "Matt Tytel" to market or name distributed binaries.
- **Web Services:** Builds from this repository do **not** connect to `vital.audio`, `account.vital.audio`, or `store.vital.audio`.
- **Presets:** Proprietary presets distributed with the free version of Vital are **not** included or redistributed here.
- **Third-Party Libraries:** Bundled dependencies under `third_party/` retain their respective licenses (JUCE, VST3 SDK, kissfft, concurrentqueue, json).

## Building (Linux)

Requires C++20 compiler, JUCE/VST3 build dependencies (ALSA, X11, OpenGL, FreeType, libcurl), and standard Linux build tools. See `Makefile` and `NOVA_CHANGES.md` for build targets and architecture details.

## Portability Notes for Helper Scripts

Python seed/verification scripts use environment variables instead of machine-specific paths:

- `NOVA_SYNTH_HEADLESS` — path to `nova-synth-headless`
- `NOVA_SYNTH_FX_HEADLESS` — path to `nova-synth-fx-headless`
- `NOVA_TEST_WAV` — test audio file for FX/chopper scripts
- `NOVA_TRACKS_DIR` / `NOVA_STAGED_PRESETS_DIR` — optional preset verification directories

## Changelog

See [NOVA_CHANGES.md](NOVA_CHANGES.md) for the summary of modifications relative to upstream Vital.
