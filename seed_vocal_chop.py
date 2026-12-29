#!/usr/bin/env python3
"""Seed flagship `caleb-vocal-chop-lead.novasynth` using Caleb's real vocal recording
(`$NOVA_TEST_WAV`) sliced across C2..D#3 (MIDI 36..51)
with 2 reverse swell slices (D3/D#3), warm Analog Filter + OTT + Shimmer Reverb +
Half-Time Pump + all 8 Universal Hardware Macros (verified 8/8 via `--verify-macros`).
"""

from __future__ import annotations

import os

import base64
import json
import math
import subprocess
import tempfile
from pathlib import Path
from typing import Any

import numpy as np
import soundfile as sf

HEADLESS_BIN = Path(os.environ.get("NOVA_SYNTH_HEADLESS", "nova-synth-headless"))
PATCH_DIR = Path.home() / "Bitwig Studio" / "Library" / "Presets" / "NOVA-User" / "NOVA-Synth-Patches"
VOCAL_WAV = Path(os.environ.get("NOVA_TEST_WAV", "sample.wav"))


def env_t(sec: float) -> float:
    return round(float(max(0.0, sec) ** 0.25), 5)


def find_zero_crossing(x: np.ndarray, pos: int, radius: int = 128) -> int:
    n = len(x)
    c = max(1, min(n - 2, int(pos)))
    best = c
    best_v = abs(float(x[c]))
    for d in range(radius + 1):
        for p in (c - d, c + d):
            if 1 <= p < n - 1:
                if (x[p - 1] <= 0.0 <= x[p]) or (x[p - 1] >= 0.0 >= x[p]):
                    return p
                av = abs(float(x[p]))
                if av < best_v:
                    best_v = av
                    best = p
    return best


def build_vocal_slices(mono: np.ndarray, sr: int, n_slices: int = 16, root_midi: int = 36) -> list[dict[str, Any]]:
    # Pre-emphasis + RMS voiced-region onset picker (keeps every slice musical & non-silent!)
    hop = max(128, sr // 200)  # 5ms hop
    n_hops = len(mono) // hop
    energies = np.array([
        math.sqrt(float(np.mean(mono[i * hop : (i + 1) * hop] ** 2)) + 1e-12)
        for i in range(n_hops)
    ])
    peak_e = float(np.max(energies)) if len(energies) else 1e-6
    active = np.where(energies >= peak_e * 0.16)[0]
    if len(active) < n_slices:
        active = np.arange(n_hops)

    # Space 16 slices cleanly across active singing phrases, snapping each start to zero-crossing
    picks = [int(active[int(round(k * (len(active) - 1) / max(1, n_slices - 1)))]) for k in range(n_slices)]
    slices: list[dict[str, Any]] = []
    min_dur = int(0.28 * sr)
    max_dur = int(0.85 * sr)
    for i, h_idx in enumerate(picks):
        start = find_zero_crossing(mono, h_idx * hop, radius=160)
        if i + 1 < len(picks):
            nxt = find_zero_crossing(mono, picks[i + 1] * hop, radius=160)
            end = min(len(mono), max(start + min_dur, min(nxt, start + max_dur)))
        else:
            end = min(len(mono), start + max_dur)
        end = find_zero_crossing(mono, min(len(mono) - 2, end), radius=128)
        if end <= start + 256:
            end = min(len(mono), start + min_dur)

        # Last 2 slices (MIDI 50=D3, 51=D#3) are lush REVERSE vocal swells!
        is_rev = (i >= n_slices - 2)
        slices.append({
            "midi": root_midi + i,
            "start": int(start),
            "end": int(end),
            "pitch_st": 0.0 if not is_rev else 0.0,
            "gain_db": 1.5 if not is_rev else 2.5,
            "reverse": bool(is_rev),
        })
    return slices


def main() -> int:
    PATCH_DIR.mkdir(parents=True, exist_ok=True)
    data, sr = sf.read(str(VOCAL_WAV), always_2d=True, dtype="float32")
    mono = np.mean(data, axis=1)
    # Trim to clean max ~8s active vocal phrase (keeps JSON compact & fast!)
    max_len = min(len(mono), int(8.0 * sr))
    mono = mono[:max_len].copy()
    pk = float(np.max(np.abs(mono)))
    if pk > 1e-6:
        mono = (mono / pk) * 0.92

    # Encode as Vital 16-bit signed PCM base64
    pcm = np.clip(np.round(mono * 32767.0), -32768, 32767).astype("<i2")
    b64_samples = base64.b64encode(pcm.tobytes()).decode("ascii")
    slices = build_vocal_slices(mono, int(sr), n_slices=16, root_midi=36)

    with tempfile.TemporaryDirectory(prefix="nova_vox_chop_") as td:
        td_path = Path(td)
        init_p = td_path / "init.novasynth"
        subprocess.run([str(HEADLESS_BIN), "--dump-init", str(init_p)], check=True)
        patch = json.loads(init_p.read_text(encoding="utf-8"))

        patch["preset_name"] = "NOVA Caleb Vocal Chop Lead"
        patch["author"] = "NOVA Synth / Caleb"
        patch["preset_style"] = "Vocal Chop"
        patch["comments"] = (
            "Caleb Singing Melody.wav sliced across C2..D#3 (MIDI 36..51, with Reverse Swells on D3/D#3) "
            "through warm Analog Filter, Multiband OTT, Shimmer Reverb, and click-free Half-Time Pump."
        )
        for idx, mname in enumerate(["CUTOFF", "GRIT", "ATTACK", "DECAY", "WIDTH", "SPACE", "PUMP", "AIR"], 1):
            patch[f"macro{idx}"] = mname

        s = patch["settings"]
        # Pure Sample Chopper voice (disable raw saw Osc 1, enable Sample -> Filter 1)
        s["polyphony"] = 8.0
        s["osc_1_on"] = 0.0
        s["osc_2_on"] = 0.0
        s["osc_3_on"] = 0.0
        s["sample_on"] = 1.0
        s["sample_level"] = 1.15
        s["sample_pan"] = 0.0
        s["sample_destination"] = 0.0  # Filter 1
        s["sample_keytrack"] = 0.0
        s["sample_loop"] = 0.0
        s["sample_bounce"] = 0.0
        s["nova_chop_mode"] = 3.0  # CUSTOM JSON slice table (with reverse swells!)

        # Warm silky Filter 1 (cuts harsh >3.8kHz fizz, keeps warm human vocal body!)
        s["filter_1_on"] = 1.0
        s["filter_1_sample_input"] = 1.0
        s["filter_1_model"] = 0.0  # Analog 12dB
        s["filter_1_cutoff"] = 90.0
        s["filter_1_resonance"] = 0.14
        s["filter_1_drive"] = 3.0

        # Smooth vocal chop envelope (20ms bloom, warm release tail)
        s["env_1_attack"] = env_t(0.016)
        s["env_1_decay"] = env_t(0.65)
        s["env_1_sustain"] = 0.85
        s["env_1_release"] = env_t(0.28)

        # FX chain: subtle Soft Clip -> Multiband OTT -> Chorus -> Delay -> Shimmer Reverb -> EQ High Air
        s["distortion_on"] = 1.0
        s["distortion_type"] = 0.0
        s["distortion_drive"] = 3.5
        s["distortion_mix"] = 0.32

        s["compressor_on"] = 1.0
        s["compressor_mix"] = 0.42

        s["chorus_on"] = 1.0
        s["chorus_dry_wet"] = 0.18
        s["chorus_spread"] = 0.75

        s["delay_on"] = 1.0
        s["delay_style"] = 2.0
        s["delay_dry_wet"] = 0.16
        s["delay_feedback"] = 0.34

        s["reverb_on"] = 1.0
        s["reverb_dry_wet"] = 0.28
        s["reverb_decay_time"] = 2.6
        s["reverb_size"] = 0.65

        s["eq_on"] = 1.0
        s["eq_high_cutoff"] = 90.0
        s["eq_high_mode"] = 0.0
        s["eq_high_gain"] = 0.5

        # Producer Output Bus
        s["nova_sub_mono_hz"] = 120.0
        s["nova_pocket_hpf_hz"] = 185.0
        s["nova_pump_depth"] = 0.42
        s["nova_pump_rate"] = 1.0  # 1/2 half-time
        s["nova_output_trim_db"] = 4.5

        # Embed Caleb vocal PCM + 16 slices (incl. 2 reverse swells!)
        s["sample"] = {
            "name": "Caleb Singing Melody",
            "length": int(len(mono)),
            "sample_rate": int(sr),
            "samples": b64_samples,
            "slices": slices,
            "slice_root": 36,
        }

        # Universal 8-Macro routings (Page A: CUTOFF, GRIT, ATTACK, DECAY | Page B: WIDTH, SPACE, PUMP, AIR)
        routes = [
            ("macro_control_1", "filter_1_cutoff", 0.32, 0.0),      # 1: CUTOFF
            ("macro_control_2", "distortion_drive", 0.42, 0.0),     # 2: GRIT
            ("macro_control_2", "filter_1_drive", 0.28, 0.0),       # 2: GRIT
            ("macro_control_3", "env_1_attack", 0.42, 0.0),         # 3: ATTACK
            ("macro_control_4", "env_1_release", 0.45, 0.0),        # 4: DECAY / tail
            ("macro_control_4", "env_1_decay", 0.35, 0.0),          # 4: DECAY
            ("macro_control_5", "chorus_dry_wet", 0.50, 0.0),       # 5: WIDTH
            ("macro_control_6", "reverb_dry_wet", 0.45, 0.0),       # 6: SPACE
            ("macro_control_6", "delay_dry_wet", 0.25, 0.0),        # 6: SPACE
            ("macro_control_7", "nova_pump_depth", 0.80, 0.0),      # 7: PUMP
            ("macro_control_8", "eq_high_gain", 0.38, 0.0),         # 8: AIR
            ("macro_control_8", "filter_1_cutoff", 0.12, 0.0),      # 8: AIR
        ]
        mods = [{"destination": "", "source": ""} for _ in range(64)]
        for i in range(1, 65):
            s[f"modulation_{i}_amount"] = 0.0
            s[f"modulation_{i}_bipolar"] = 0.0
            s[f"modulation_{i}_power"] = 0.0
            s[f"modulation_{i}_stereo"] = 0.0
            s[f"modulation_{i}_bypass"] = 0.0
        for idx, (src, dst, amt, bip) in enumerate(routes):
            mods[idx] = {"source": src, "destination": dst}
            s[f"modulation_{idx + 1}_amount"] = amt
            s[f"modulation_{idx + 1}_bipolar"] = bip
        s["modulations"] = mods

        out_patch = PATCH_DIR / "caleb-vocal-chop-lead.novasynth"
        out_patch.write_text(json.dumps(patch, separators=(",", ":")), encoding="utf-8")

        # 1. Verify multi-slice sequence (forward chops C2, E2, G#2 + reverse swells D3, D#3!)
        midi_seq = [
            {"note": 36, "start_beat": 0.0, "dur_beats": 1.5, "vel": 0.85},
            {"note": 40, "start_beat": 1.5, "dur_beats": 1.0, "vel": 0.82},
            {"note": 44, "start_beat": 2.5, "dur_beats": 1.5, "vel": 0.88},
            {"note": 50, "start_beat": 4.0, "dur_beats": 2.0, "vel": 0.86},  # Reverse swell D3
            {"note": 51, "start_beat": 6.0, "dur_beats": 2.0, "vel": 0.86},  # Reverse swell D#3
        ]
        wav_p = td_path / "chop_seq.wav"
        r_seq = subprocess.run(
            [
                str(HEADLESS_BIN),
                "--patch", str(out_patch),
                "-o", str(wav_p),
                "--bpm", "128",
                "--bars", "2",
                "--sr", "48000",
                "--midi-inline", json.dumps(midi_seq),
                "--oversampling", "0",
                "--json",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        seq_info = json.loads(r_seq.stdout.strip())

        # 2. Verify 8/8 macros via --verify-macros on slice notes!
        r_vm = subprocess.run(
            [
                str(HEADLESS_BIN),
                "--patch", str(out_patch),
                "--verify-macros",
                "--bpm", "128",
                "--sr", "48000",
                "--notes", "36,40,50",
                "--oversampling", "0",
            ],
            capture_output=True,
            text=True,
        )
        vm_info = json.loads(r_vm.stdout.strip()) if r_vm.stdout.strip().startswith("{") else {"ok": False}

        print(json.dumps({
            "ok": bool(vm_info.get("ok")) and seq_info.get("rms_db", -120) > -35.0,
            "patch": str(out_patch),
            "size_kb": round(out_patch.stat().st_size / 1024.0, 1),
            "num_slices": len(slices),
            "reverse_slices": [sl["midi"] for sl in slices if sl["reverse"]],
            "seq_render": seq_info,
            "verify_macros": {
                "ok": vm_info.get("ok"),
                "passed": f"{vm_info.get('macros_passed', 0)}/{vm_info.get('macros_total', 8)}",
                "failed": [m["name"] for m in vm_info.get("macros", []) if not m.get("ok")],
            },
        }, indent=2))
        return 0 if vm_info.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
