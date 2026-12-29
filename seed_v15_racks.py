#!/usr/bin/env python3
"""Seed the 3 flagship NOVA Synth v1.5 showcase .novasynthfx racks."""

from __future__ import annotations

import copy
import json
import os
from pathlib import Path

FX_DIR = Path.home() / "Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-FX"
BASE_TEMPLATE = FX_DIR / "velvet-vocal-cloud.novasynthfx"


def write_atomic(path: Path, data: dict) -> None:
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, indent=2), encoding="utf-8")
    os.replace(tmp, path)


def main() -> int:
    base = json.loads(BASE_TEMPLATE.read_text(encoding="utf-8"))

    # 1. Diatonic Choir Harmonizer (4-Voice Key-Locked Choir + Velvet Cloud + De-Ess/Mud + Soft Clip)
    choir = copy.deepcopy(base)
    choir["preset_name"] = "Diatonic Choir Harmonizer"
    choir["preset_style"] = "Vocal FX"
    choir["section"] = "drop"
    choir["author"] = "NOVA Audio"
    choir["comments"] = "v1.5 Key-locked 4-voice diatonic vocal choir (+3rd, +5th, -12, +12) with 18/25ms Haas spread, self-ducking shimmer halo, and sibilance-safe air."
    choir["tags"] = ["key-locked", "harmony", "choir", "velvet", "air"]
    s = choir["settings"]
    s.update({
        "nova_pitch_snap": 0.85,
        "nova_pitch_speed": 0.78,
        "nova_formant_shift": 0.0,
        "nova_vocal_double": 0.25,
        "nova_harmony_mix": 0.48,
        "nova_harmony_mode": 3.0,      # 4-Voice Choir
        "nova_dyn_deess_db": 3.8,
        "nova_dyn_mud_db": 2.4,
        "nova_fx_duck": 0.45,
        "nova_shimmer_mix": 0.22,
        "nova_granular_mix": 0.14,
        "nova_stutter_mode": 0.0,
        "nova_stutter_mix": 1.0,
        "nova_tape_warmth": 0.16,
        "nova_air_exciter": 0.26,
        "nova_soft_clip": 0.38,
        "nova_bus_role": 1.0,
    })
    write_atomic(FX_DIR / "diatonic-choir-harmonizer.novasynthfx", choir)

    # 2. Shimmer Granular Halo (Lush +12 st FDN Shimmer + 6-Grain Reverse Cloud + Tape Drift)
    halo = copy.deepcopy(base)
    halo["preset_name"] = "Shimmer Granular Halo"
    halo["preset_style"] = "Vocal FX"
    halo["section"] = "drop"
    halo["author"] = "NOVA Audio"
    halo["comments"] = "v1.5 Self-ducking +12 st octave shimmer FDN + tempo-synced 6-grain reverse cloud + subtle analog tape drift for euphoric vocal & pad clouds."
    halo["tags"] = ["shimmer", "granular", "velvet", "wide", "air"]
    s = halo["settings"]
    s.update({
        "nova_pitch_snap": 0.65,
        "nova_pitch_speed": 0.55,
        "nova_formant_shift": 0.0,
        "nova_vocal_double": 0.35,
        "nova_harmony_mix": 0.22,
        "nova_harmony_mode": 0.0,      # 3rd Duet
        "nova_dyn_deess_db": 3.4,
        "nova_dyn_mud_db": 2.6,
        "nova_fx_duck": 0.50,
        "nova_shimmer_mix": 0.38,
        "nova_granular_mix": 0.32,
        "nova_stutter_mode": 0.0,
        "nova_stutter_mix": 1.0,
        "nova_tape_warmth": 0.24,
        "nova_air_exciter": 0.28,
        "nova_soft_clip": 0.36,
        "nova_bus_role": 1.0,
    })
    write_atomic(FX_DIR / "shimmer-granular-halo.novasynthfx", halo)

    # 3. Hyperpop Stutter Tape-Stop (1/16 Beat-Synced Glitch Stutter + Octaves + Air + Hard -0.3 dBFS Soft Clip)
    stut = copy.deepcopy(base)
    stut["preset_name"] = "Hyperpop Stutter Tape-Stop"
    stut["preset_style"] = "Bus / Pump FX"
    stut["section"] = "fill"
    stut["author"] = "NOVA Audio"
    stut["comments"] = "v1.5 Beat-synced 1/16 stutter / accel roll / tape-stop turnaround rack with sibilance-safe air sheen and -0.30 dBFS 2x soft clipper."
    stut["tags"] = ["stutter", "tape-stop", "hyperpop", "glitch", "fill"]
    s = stut["settings"]
    s.update({
        "nova_pitch_snap": 0.0,
        "nova_vocal_double": 0.0,
        "nova_harmony_mix": 0.0,
        "nova_dyn_deess_db": 3.2,
        "nova_dyn_mud_db": 1.8,
        "nova_fx_duck": 0.30,
        "nova_shimmer_mix": 0.10,
        "nova_granular_mix": 0.0,
        "nova_stutter_mode": 1.0,      # 1/16 stutter ready on load (switch to 3=ROLL / 5=STOP!)
        "nova_stutter_mix": 1.0,
        "nova_tape_warmth": 0.22,
        "nova_air_exciter": 0.30,
        "nova_soft_clip": 0.52,
        "reverb_on": 0.0,
        "delay_on": 0.0,
        "nova_bus_role": 0.0,
    })
    write_atomic(FX_DIR / "hyperpop-stutter-tapestop.novasynthfx", stut)

    print("Seeded 3 flagship v1.5 showcase racks in", FX_DIR)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
