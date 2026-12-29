#!/usr/bin/env python3
"""Seed NOVA Synth's 8 Universal Hardware 8-Macro starter archetype patches (.novasynth)
and verify EVERY archetype via 48kHz stereo headless renders + `--verify-macros` (8/8 audible,
zero clipping, zero +12dB jumps).

Universal Hardware 8-Macro Standard (Akai MPK K1-K8 / PreSonus ATOM Page A + B):
  Group A (Page A): 1:CUTOFF, 2:GRIT, 3:ATTACK, 4:DECAY
  Group B (Page B): 5:WIDTH,  6:SPACE, 7:PUMP,  8:AIR
"""

from __future__ import annotations

import os

import base64
import copy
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
WT_DIR = Path.home() / "Bitwig Studio" / "Library" / "Presets" / "NOVA-User" / "NOVA-Synth-Wavetables"

MACRO_NAMES = {
    "macro1": "CUTOFF",
    "macro2": "GRIT",
    "macro3": "ATTACK",
    "macro4": "DECAY",
    "macro5": "WIDTH",
    "macro6": "SPACE",
    "macro7": "PUMP",
    "macro8": "AIR",
}


def env_t(seconds: float) -> float:
    """Convert seconds to Vital/NOVA Synth 4th-root envelope parameter scale."""
    return round(float(max(0.0, seconds) ** 0.25), 5)


def make_waveform_wt(name: str, kind: str) -> dict[str, Any]:
    n = 2048
    t = np.linspace(0.0, 2.0 * math.pi, n, endpoint=False)
    frames: list[tuple[int, np.ndarray]] = []
    if kind == "sine_to_warm":
        f0 = np.sin(t) + 0.12 * np.sin(2 * t)
        f1 = np.sin(t) + 0.30 * np.sin(2 * t) + 0.16 * np.sin(3 * t) + 0.08 * np.sin(4 * t)
        f2 = np.zeros(n)
        for h in range(1, 20):
            f2 += (1.0 / h) * np.sin(h * t)
        frames = [(0, f0), (128, f1), (256, f2)]
    elif kind == "supersaw":
        f0 = np.zeros(n)
        f1 = np.zeros(n)
        for h in range(1, 64):
            f0 += ((-1) ** (h + 1)) * (1.0 / h) * np.sin(h * t)
            f1 += ((-1) ** (h + 1)) * (1.0 / (h ** 0.78)) * np.sin(h * t)
        frames = [(0, f0), (256, f1)]
    elif kind == "fm_bell":
        f0 = np.sin(t) + 0.38 * np.sin(2 * t) + 0.24 * np.sin(4 * t) + 0.16 * np.sin(7 * t)
        f1 = np.sin(t + 1.8 * np.sin(3 * t))
        f2 = np.sin(t + 3.2 * np.sin(5 * t))
        frames = [(0, f0), (128, f1), (256, f2)]
    else:
        frames = [(0, np.sin(t))]

    keyframes = []
    for pos, arr in frames:
        arr = arr - np.mean(arr)
        pk = float(np.max(np.abs(arr)))
        if pk > 1e-7:
            arr = arr / pk
        b64 = base64.b64encode(arr.astype("<f4").tobytes()).decode("ascii")
        keyframes.append({"position": int(pos), "wave_data": b64})

    return {
        "author": "NOVA Synth",
        "full_normalize": True,
        "groups": [
            {
                "components": [
                    {
                        "interpolation": 1,
                        "interpolation_style": 1,
                        "keyframes": keyframes,
                        "type": "Wave Source",
                    }
                ]
            }
        ],
        "name": name,
        "remove_all_dc": True,
        "version": "1.5.5",
    }


def load_wt(filename: str) -> dict[str, Any] | None:
    p = WT_DIR / filename
    if p.is_file():
        return json.loads(p.read_text(encoding="utf-8"))
    return None


def set_modulations(patch: dict[str, Any], routes: list[tuple[str, str, float, float]]) -> None:
    settings = patch["settings"]
    mods = [{"destination": "", "source": ""} for _ in range(64)]
    for i in range(1, 65):
        settings[f"modulation_{i}_amount"] = 0.0
        settings[f"modulation_{i}_bipolar"] = 0.0
        settings[f"modulation_{i}_power"] = 0.0
        settings[f"modulation_{i}_stereo"] = 0.0
        settings[f"modulation_{i}_bypass"] = 0.0

    for idx, (src, dst, amt, bip) in enumerate(routes[:64]):
        mods[idx] = {"source": src, "destination": dst}
        settings[f"modulation_{idx + 1}_amount"] = float(amt)
        settings[f"modulation_{idx + 1}_bipolar"] = float(bip)
    settings["modulations"] = mods


def build_patch(
    base_init: dict[str, Any],
    name: str,
    style: str,
    comments: str,
    params: dict[str, float],
    mod_routes: list[tuple[str, str, float, float]],
    wavetables: dict[int, dict[str, Any]] | None = None,
    macro_overrides: list[tuple[str, str, float, float]] | None = None,
) -> dict[str, Any]:
    p = copy.deepcopy(base_init)
    p["preset_name"] = name
    p["author"] = "NOVA Synth / Caleb"
    p["preset_style"] = style
    p["comments"] = comments
    for mk, mv in MACRO_NAMES.items():
        p[mk] = mv

    s = p["settings"]
    # Keep all 8 macro destination FX blocks armed (mix=0 when clean) so 8/8 macros are live & audible!
    s["filter_1_on"] = 1.0
    s["distortion_on"] = 1.0
    s["distortion_type"] = 0.0
    s["distortion_drive"] = 1.0
    s["distortion_mix"] = 0.28
    s["chorus_on"] = 1.0
    s["chorus_dry_wet"] = 0.0
    s["reverb_on"] = 1.0
    s["reverb_dry_wet"] = 0.0
    s["reverb_decay_time"] = 2.0
    s["eq_on"] = 1.0
    s["eq_high_cutoff"] = 92.0
    s["eq_high_mode"] = 0.0
    s["eq_high_gain"] = 0.0
    s["nova_sub_mono_hz"] = 120.0  # guarantee <120Hz mono even when WIDTH macro is cranked!

    for k, v in params.items():
        s[k] = float(v)

    # Universal Hardware 8-Macro routing:
    # Page A: 1=CUTOFF, 2=GRIT, 3=ATTACK, 4=DECAY
    # Page B: 5=WIDTH,  6=SPACE, 7=PUMP,  8=AIR
    default_macros: list[tuple[str, str, float, float]] = [
        ("macro_control_1", "filter_1_cutoff", 0.30, 0.0),      # 1: CUTOFF
        ("macro_control_2", "distortion_drive", 0.36, 0.0),     # 2: GRIT (drive)
        ("macro_control_2", "osc_1_wave_frame", 0.24, 0.0),     # 2: GRIT (wavetable morph)
        ("macro_control_3", "env_1_attack", 0.38, 0.0),         # 3: ATTACK
        ("macro_control_4", "env_1_release", 0.42, 0.0),        # 4: DECAY / release tail
        ("macro_control_4", "env_1_decay", 0.35, 0.0),          # 4: DECAY
        ("macro_control_5", "chorus_dry_wet", 0.45, 0.0),       # 5: WIDTH (stereo spread, <120Hz mono!)
        ("macro_control_5", "osc_1_unison_detune", 0.25, 0.0),  # 5: WIDTH (unison detune)
        ("macro_control_6", "reverb_dry_wet", 0.42, 0.0),       # 6: SPACE
        ("macro_control_7", "nova_pump_depth", 0.78, 0.0),      # 7: PUMP (click-free PPQ bus)
        ("macro_control_8", "eq_high_gain", 0.32, 0.0),         # 8: AIR (high shelf lift)
        ("macro_control_8", "filter_1_cutoff", 0.10, 0.0),      # 8: AIR (harmonic open)
    ]
    if macro_overrides:
        default_macros = macro_overrides
    set_modulations(p, default_macros + mod_routes)

    if wavetables:
        wts = s.get("wavetables", [])
        for idx, wt in wavetables.items():
            if wt is not None and 0 <= idx < len(wts):
                wts[idx] = wt
    return p


def main() -> int:
    PATCH_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="nova_seed_") as td:
        td_path = Path(td)
        init_json_path = td_path / "init.novasynth"
        subprocess.run([str(HEADLESS_BIN), "--dump-init", str(init_json_path)], check=True)
        base_init = json.loads(init_json_path.read_text(encoding="utf-8"))

        wt_sine_warm = make_waveform_wt("NOVA Pure Sub Morph", "sine_to_warm")
        wt_supersaw = make_waveform_wt("NOVA Hyper Saw", "supersaw")
        wt_bell = make_waveform_wt("NOVA FM Glass Bell", "fm_bell")
        wt_vowels = load_wt("Caleb_Vowels_Formant.vitaltable")
        wt_singing = load_wt("Caleb_Singing_Lead.vitaltable")
        wt_breathy = load_wt("Caleb_Breathy_Air.vitaltable")
        wt_guitar_harm = load_wt("Caleb_Fried_Guitar_Harmonics.vitaltable")
        wt_bass_growl = load_wt("Caleb_Fried_Bass_Growl.vitaltable")

        archetypes: list[tuple[str, dict[str, Any], str]] = [
            (
                "pure-sub",
                build_patch(
                    base_init,
                    name="NOVA Pure Sub",
                    style="Bass",
                    comments="Clean mono sub bass with subtle analog warmth and 140Hz M/S sub-mono lock.",
                    params={
                        "polyphony": 1.0,
                        "legato": 1.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.85,
                        "osc_1_unison_voices": 1.0,
                        "osc_1_wave_frame": 36.0,
                        "osc_1_transpose": -12.0,
                        "osc_2_on": 0.0,
                        "filter_1_cutoff": 58.0,
                        "filter_1_drive": 2.5,
                        "distortion_drive": 2.5,
                        "distortion_mix": 0.30,
                        "chorus_dry_wet": 0.0,
                        "reverb_dry_wet": 0.0,
                        "eq_high_cutoff": 76.0,
                        "env_1_attack": env_t(0.004),
                        "env_1_decay": env_t(0.45),
                        "env_1_sustain": 0.86,
                        "env_1_release": env_t(0.10),
                        "nova_sub_mono_hz": 140.0,
                        "nova_pocket_hpf_hz": 0.0,
                        "nova_pump_depth": 0.0,
                        "nova_output_trim_db": -2.5,
                    },
                    mod_routes=[],
                    wavetables={0: wt_sine_warm},
                ),
                "36",
            ),
            (
                "dubstep-growl-sub",
                build_patch(
                    base_init,
                    name="NOVA Dubstep Growl Sub",
                    style="Bass",
                    comments="Caleb Fried Bass Growl wavetable + locked mono sine sub, OTT crush, formant drive, 135Hz sub-mono.",
                    params={
                        "polyphony": 1.0,
                        "legato": 1.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.76,
                        "osc_1_unison_voices": 3.0,
                        "osc_1_unison_detune": 1.4,
                        "osc_1_wave_frame": 100.0,
                        "osc_1_transpose": -12.0,
                        "osc_1_distortion_type": 1.0,
                        "osc_1_distortion_amount": 0.56,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.68,
                        "osc_2_unison_voices": 1.0,
                        "osc_2_transpose": -12.0,
                        "osc_2_destination": 3.0,
                        "filter_1_model": 1.0,
                        "filter_1_cutoff": 66.0,
                        "filter_1_resonance": 0.32,
                        "filter_1_drive": 8.0,
                        "filter_1_osc1_input": 1.0,
                        "distortion_type": 2.0,
                        "distortion_drive": 11.0,
                        "distortion_mix": 0.56,
                        "compressor_on": 1.0,
                        "compressor_mix": 0.62,
                        "env_1_attack": env_t(0.003),
                        "env_1_decay": env_t(0.65),
                        "env_1_sustain": 0.80,
                        "env_1_release": env_t(0.14),
                        "env_2_attack": env_t(0.015),
                        "env_2_decay": env_t(0.45),
                        "env_2_sustain": 0.25,
                        "nova_sub_mono_hz": 135.0,
                        "nova_pump_depth": 0.25,
                        "nova_pump_rate": 1.0,
                        "nova_output_trim_db": -4.0,
                    },
                    mod_routes=[
                        ("env_2", "filter_1_cutoff", 0.26, 0.0),
                        ("lfo_1", "osc_1_wave_frame", 0.28, 0.0),
                    ],
                    wavetables={0: wt_bass_growl or wt_supersaw, 1: wt_sine_warm},
                ),
                "36",
            ),
            (
                "16v-supersaw",
                build_patch(
                    base_init,
                    name="NOVA 16v Supersaw",
                    style="Chords",
                    comments="Massive 16-voice + 8-voice wide supersaw stack with 175Hz pocket HPF, 120Hz sub-mono, half-time pump.",
                    params={
                        "polyphony": 12.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.70,
                        "osc_1_unison_voices": 16.0,
                        "osc_1_unison_detune": 3.2,
                        "osc_1_stereo_spread": 0.90,
                        "osc_1_wave_frame": 120.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.50,
                        "osc_2_unison_voices": 8.0,
                        "osc_2_unison_detune": 2.4,
                        "osc_2_stereo_spread": 0.85,
                        "osc_2_transpose": 12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 92.0,
                        "filter_1_resonance": 0.12,
                        "filter_1_drive": 3.0,
                        "chorus_dry_wet": 0.20,
                        "compressor_on": 1.0,
                        "compressor_mix": 0.48,
                        "reverb_dry_wet": 0.18,
                        "reverb_decay_time": 2.1,
                        "env_1_attack": env_t(0.012),
                        "env_1_decay": env_t(0.55),
                        "env_1_sustain": 0.82,
                        "env_1_release": env_t(0.32),
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 175.0,
                        "nova_pump_depth": 0.55,
                        "nova_pump_rate": 1.0,
                        "nova_output_trim_db": -5.0,
                    },
                    mod_routes=[],
                    wavetables={0: wt_supersaw, 1: wt_supersaw},
                ),
                "48,55,60,64",
            ),
            (
                "dark-velvet-pad",
                build_patch(
                    base_init,
                    name="NOVA Dark Velvet Pad",
                    style="Pad",
                    comments="Caleb Vowels Formant wavetable blended with warm detuned saw, lush dark hall, 160Hz pocket HPF.",
                    params={
                        "polyphony": 12.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.68,
                        "osc_1_unison_voices": 7.0,
                        "osc_1_unison_detune": 2.3,
                        "osc_1_stereo_spread": 0.86,
                        "osc_1_wave_frame": 80.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.48,
                        "osc_2_unison_voices": 5.0,
                        "osc_2_unison_detune": 1.8,
                        "osc_2_transpose": -12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 64.0,
                        "filter_1_resonance": 0.16,
                        "chorus_dry_wet": 0.25,
                        "reverb_dry_wet": 0.34,
                        "reverb_decay_time": 3.4,
                        "reverb_size": 0.72,
                        "env_1_attack": env_t(0.28),
                        "env_1_decay": env_t(0.80),
                        "env_1_sustain": 0.80,
                        "env_1_release": env_t(0.65),
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 160.0,
                        "nova_pump_depth": 0.20,
                        "nova_pump_rate": 1.0,
                        "nova_output_trim_db": -4.0,
                    },
                    mod_routes=[
                        ("lfo_1", "osc_1_wave_frame", 0.32, 0.0),
                        ("lfo_2", "filter_1_cutoff", 0.08, 1.0),
                    ],
                    wavetables={0: wt_vowels or wt_supersaw, 1: wt_supersaw},
                ),
                "48,55,60,63",
            ),
            (
                "shimmer-pad",
                build_patch(
                    base_init,
                    name="NOVA Shimmer Pad",
                    style="Pad",
                    comments="Caleb Breathy Air vocal wavetable + octave shimmer harmonic layer, crystalline reverb & stereo delay.",
                    params={
                        "polyphony": 12.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.64,
                        "osc_1_unison_voices": 8.0,
                        "osc_1_unison_detune": 2.6,
                        "osc_1_stereo_spread": 0.92,
                        "osc_1_wave_frame": 110.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.42,
                        "osc_2_unison_voices": 6.0,
                        "osc_2_unison_detune": 2.0,
                        "osc_2_transpose": 12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 88.0,
                        "filter_1_resonance": 0.14,
                        "eq_high_gain": 2.5,
                        "delay_on": 1.0,
                        "delay_dry_wet": 0.20,
                        "delay_feedback": 0.40,
                        "reverb_dry_wet": 0.38,
                        "reverb_decay_time": 3.8,
                        "env_1_attack": env_t(0.24),
                        "env_1_decay": env_t(0.75),
                        "env_1_sustain": 0.78,
                        "env_1_release": env_t(0.70),
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 180.0,
                        "nova_pump_depth": 0.22,
                        "nova_pump_rate": 1.0,
                        "nova_output_trim_db": -5.0,
                    },
                    mod_routes=[
                        ("lfo_1", "osc_1_wave_frame", 0.36, 0.0),
                    ],
                    wavetables={0: wt_breathy or wt_supersaw, 1: wt_bell},
                ),
                "53,60,64,67",
            ),
            (
                "bell-arp",
                build_patch(
                    base_init,
                    name="NOVA Bell Arp",
                    style="Pluck",
                    comments="Glassy FM bell arp with snappy decay, ping-pong stereo delay, sparkle air, 185Hz pocket HPF.",
                    params={
                        "polyphony": 10.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.80,
                        "osc_1_unison_voices": 3.0,
                        "osc_1_unison_detune": 1.1,
                        "osc_1_wave_frame": 100.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.38,
                        "osc_2_transpose": 12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 76.0,
                        "filter_1_resonance": 0.20,
                        "delay_on": 1.0,
                        "delay_style": 2.0,
                        "delay_dry_wet": 0.24,
                        "delay_feedback": 0.40,
                        "reverb_dry_wet": 0.22,
                        "reverb_decay_time": 1.8,
                        "env_1_attack": env_t(0.002),
                        "env_1_decay": env_t(0.55),
                        "env_1_sustain": 0.36,
                        "env_1_release": env_t(0.45),
                        "env_2_attack": env_t(0.001),
                        "env_2_decay": env_t(0.32),
                        "env_2_sustain": 0.15,
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 185.0,
                        "nova_output_trim_db": -3.0,
                    },
                    mod_routes=[
                        ("env_2", "filter_1_cutoff", 0.28, 0.0),
                        ("env_2", "osc_1_wave_frame", 0.24, 0.0),
                    ],
                    wavetables={0: wt_bell, 1: wt_sine_warm},
                ),
                "60,67,72",
            ),
            (
                "hyperpop-lead",
                build_patch(
                    base_init,
                    name="NOVA Hyperpop Lead",
                    style="Lead",
                    comments="Glossy vocal-formant lead powered by Caleb Singing Lead wavetable + bright detuned saw, drive, OTT.",
                    params={
                        "polyphony": 4.0,
                        "legato": 1.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.76,
                        "osc_1_unison_voices": 5.0,
                        "osc_1_unison_detune": 2.0,
                        "osc_1_stereo_spread": 0.78,
                        "osc_1_wave_frame": 110.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.50,
                        "osc_2_unison_voices": 5.0,
                        "osc_2_unison_detune": 2.3,
                        "osc_2_transpose": 12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 96.0,
                        "filter_1_resonance": 0.16,
                        "filter_1_drive": 4.5,
                        "distortion_drive": 7.5,
                        "distortion_mix": 0.42,
                        "compressor_on": 1.0,
                        "compressor_mix": 0.55,
                        "chorus_dry_wet": 0.20,
                        "delay_on": 1.0,
                        "delay_dry_wet": 0.16,
                        "reverb_dry_wet": 0.18,
                        "env_1_attack": env_t(0.005),
                        "env_1_decay": env_t(0.45),
                        "env_1_sustain": 0.80,
                        "env_1_release": env_t(0.20),
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 180.0,
                        "nova_output_trim_db": -5.0,
                    },
                    mod_routes=[
                        ("lfo_1", "osc_1_wave_frame", 0.20, 1.0),
                    ],
                    wavetables={0: wt_singing or wt_supersaw, 1: wt_supersaw},
                ),
                "64,71",
            ),
            (
                "glitch-pluck",
                build_patch(
                    base_init,
                    name="NOVA Glitch Pluck",
                    style="Pluck",
                    comments="Snappy Caleb Fried Guitar Harmonics pluck with crisp filter transient, stereo bounce, 170Hz pocket HPF.",
                    params={
                        "polyphony": 10.0,
                        "osc_1_on": 1.0,
                        "osc_1_level": 0.84,
                        "osc_1_unison_voices": 4.0,
                        "osc_1_unison_detune": 1.5,
                        "osc_1_stereo_spread": 0.72,
                        "osc_1_wave_frame": 95.0,
                        "osc_2_on": 1.0,
                        "osc_2_level": 0.36,
                        "osc_2_transpose": 12.0,
                        "osc_2_destination": 0.0,
                        "filter_1_osc1_input": 1.0,
                        "filter_1_osc2_input": 1.0,
                        "filter_1_cutoff": 64.0,
                        "filter_1_resonance": 0.24,
                        "filter_1_drive": 4.0,
                        "distortion_drive": 5.5,
                        "distortion_mix": 0.34,
                        "delay_on": 1.0,
                        "delay_dry_wet": 0.22,
                        "delay_feedback": 0.35,
                        "reverb_dry_wet": 0.16,
                        "env_1_attack": env_t(0.002),
                        "env_1_decay": env_t(0.36),
                        "env_1_sustain": 0.28,
                        "env_1_release": env_t(0.24),
                        "env_2_attack": env_t(0.001),
                        "env_2_decay": env_t(0.22),
                        "env_2_sustain": 0.12,
                        "nova_sub_mono_hz": 120.0,
                        "nova_pocket_hpf_hz": 170.0,
                        "nova_output_trim_db": -2.5,
                    },
                    mod_routes=[
                        ("env_2", "filter_1_cutoff", 0.38, 0.0),
                        ("env_2", "osc_1_wave_frame", 0.28, 0.0),
                    ],
                    wavetables={0: wt_guitar_harm or wt_bell, 1: wt_bell},
                ),
                "55,62,67",
            ),
        ]

        report = []
        all_ok = True
        for slug, patch, notes in archetypes:
            out_p = PATCH_DIR / f"{slug}.novasynth"
            out_p.write_text(json.dumps(patch, separators=(",", ":")), encoding="utf-8")
            wav_p = td_path / f"{slug}.wav"
            r = subprocess.run(
                [
                    str(HEADLESS_BIN),
                    "--patch", str(out_p),
                    "-o", str(wav_p),
                    "--bpm", "128",
                    "--bars", "4",
                    "--sr", "48000",
                    "--notes", notes,
                    "--oversampling", "0",
                    "--json",
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            info = json.loads(r.stdout.strip())
            audio, sr = sf.read(str(wav_p), always_2d=True, dtype="float32")
            l, rch = audio[:, 0], audio[:, 1]
            mid = 0.5 * (l + rch)
            side = 0.5 * (l - rch)
            width = float(np.sqrt(np.mean(side * side) + 1e-12) / (np.sqrt(np.mean(mid * mid) + 1e-12) + 1e-9))
            spec_l = np.fft.rfft(l[:65536])
            spec_r = np.fft.rfft(rch[:65536])
            freqs = np.fft.rfftfreq(len(l[:65536]), 1.0 / sr)
            sub_m = (freqs >= 25.0) & (freqs <= 115.0)
            num = float(np.real(np.sum(spec_l[sub_m] * np.conj(spec_r[sub_m]))))
            den = float(np.sqrt(np.sum(np.abs(spec_l[sub_m]) ** 2) * np.sum(np.abs(spec_r[sub_m]) ** 2)) + 1e-12)
            sub_corr = num / den

            # Run --verify-macros on this archetype!
            vm = subprocess.run(
                [
                    str(HEADLESS_BIN),
                    "--patch", str(out_p),
                    "--verify-macros",
                    "--bpm", "128",
                    "--sr", "48000",
                    "--notes", notes,
                    "--oversampling", "0",
                ],
                capture_output=True,
                text=True,
            )
            vm_info = json.loads(vm.stdout.strip()) if vm.stdout.strip().startswith("{") else {"ok": False, "macros_passed": 0}
            failed_macros = [m["name"] for m in vm_info.get("macros", []) if not m.get("ok")]
            if not vm_info.get("ok"):
                all_ok = False

            report.append({
                "slug": slug,
                "render_ms": round(info["render_ms"], 1),
                "rms_db": round(info["rms_db"], 1),
                "peak_db": round(info["peak_db"], 1),
                "width": round(width, 3),
                "sub_corr": round(sub_corr, 4),
                "macros_passed": f"{vm_info.get('macros_passed', 0)}/8",
                "failed_macros": failed_macros,
            })

        print(json.dumps({"ok": all_ok, "count": len(report), "archetypes": report}, indent=2))
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
