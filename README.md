# NOVA Synth & NOVA Synth FX

Open-source C++20 / JUCE / OpenGL VST3 & CLAP 1.2 synthesizer, sample chopper, and studio FX rack with real-time local AF_UNIX JSON IPC for human + AI agent collaboration.

## Features

- **Unified Synth & FX Architecture (VST3 & CLAP 1.2.10)** — Wavetable synthesizer (`NOVASynth.vst3` / `NOVASynth.clap`) and Audio-In → Audio-Out FX rack (`NOVASynthFX.vst3` / `NOVASynthFX.clap`) sharing a unified 5-tab OpenGL UI.
- **Idle Sleep, Low-RAM & Real-Time Safety** — Audio-thread idle sleep engages after `250 ms` at or below `-96 dBFS` with no active voices or wake events (`112x` lower idle CPU), lazy allocations cut RAM footprint by `89%`, and Linux builds invoke safe `mlockall(MCL_CURRENT | MCL_FUTURE)` (gracefully skipped if unprivileged).
- **Compact `0.60x` / `1.0x` UI Scaling** — Overhauled layout, typography, dropdowns, modulation matrix, FX console, and preset browser scaling across `src/interface/` for crisp readability at both compact (`0.60x`) and standard (`1.0x`) sizes.
- **Real-Time AF_UNIX JSON IPC** — Per-instance local Unix sockets registered in `/tmp/nova-synth-instances.json`. Mutations (`set_params`, `snapshot_recall`, `set_track_meta`, etc.) dispatch safely onto the JUCE message thread via `callAsync` under the engine critical section so the 60fps UI stays synchronized with DSP state and manual edits read back in musical units.
- **Global Session Sync** — Project-wide key, scale, BPM, and active section/snapshot sync atomically via `~/.local/state/nova/session-context.json`.
- **Studio FX, MIDI-Gated Vocal Formant Synth & Chopper** — Key-locked pitch/formant correction, velvet micro-doubler, 4-voice diatonic harmony, 4-voice MIDI-gated polyphonic vocal formant/grain synth (`NovaPitchProcessor`), 16-band stereo PolyBLEP vocoder, spectral morph, 16-step beat flip, sample slicing, and PPQ stutter/tape-stop.
- **Lock-Free RTNeural Timbre Transfer Slot** — Optional CPU SIMD causal neural timbre transfer inside `NOVASynthFX` (`src/synthesis/utilities/nova_neural_timbre.{h,cpp}`) supporting RTNeural-compatible JSON models (`dense`, causal `conv1d`, `gru`, `lstm`, activations), loaded off-RT and hot-swapped atomically via IPC (`load_neural_model`, `clear_neural_model`, `get_neural_model_status`) with zero-CPU bypass when unloaded or `mix == 0`.
- **Per-Channel MIDI Isolation** — `allNotesOff(sample, channel)` scopes cleanly per MIDI channel without silencing other channels.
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

### Building CLAP 1.2.10 Plugins

`clap/CMakeLists.txt` wraps the prebuilt `NOVASynth.a` / `NOVASynthFX.a` archives using `free-audio/clap-juce-extensions` (not vendored in-tree). To build `.clap` bundles:

1. Build the VST3 static archives via `Makefile` (`plugin/builds/linux_vst/build/NOVASynth.a` and `plugin/builds/linux_vst_fx/build/NOVASynthFX.a`).
2. Clone `free-audio/clap-juce-extensions` into `third_party/clap-juce-extensions` at commit `b37119e4ddf7da3cc386370ae51831c6b37c0333` and apply `clap/clap-juce-extensions-juce6.patch` for JUCE 6.0 compatibility.
3. Configure and build `clap/` with CMake (`Release` recommended).

## Portability Notes for Helper Scripts

Python seed/verification scripts use environment variables instead of machine-specific paths:

- `NOVA_SYNTH_HEADLESS` — path to `nova-synth-headless`
- `NOVA_SYNTH_FX_HEADLESS` — path to `nova-synth-fx-headless`
- `NOVA_TEST_WAV` — test audio file for FX/chopper scripts
- `NOVA_TRACKS_DIR` / `NOVA_STAGED_PRESETS_DIR` — optional preset verification directories

## Changelog

See [NOVA_CHANGES.md](NOVA_CHANGES.md) for the summary of modifications relative to upstream Vital.
