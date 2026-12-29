#!/usr/bin/env python3
"""Seed and verify NOVA Synth FX's 6 studio .novasynthfx racks.

Writes to ~/Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-FX/:
  1. vocal-chop-lead.novasynthfx
  2. velvet-vocal-cloud.novasynthfx
  3. punk-shout-vocal.novasynthfx
  4. hyperpop-formant-vocal.novasynthfx
  5. quarter-pump-rack.novasynthfx
  6. halftime-dubstep-pump.novasynthfx

Every rack wires the universal 2x4 Hardware Macro Standard:
  Row A: 1:CUTOFF  2:GRIT   3:ATTACK  4:DECAY
  Row B: 5:WIDTH   6:SPACE  7:PUMP    8:AIR
and is verified 8/8 via `nova-synth-headless --audio-in ... --verify-macros`.
"""

from __future__ import annotations

import os

import copy
import json
import subprocess
import sys
from pathlib import Path

HEADLESS = Path(os.environ.get("NOVA_SYNTH_HEADLESS", "nova-synth-headless"))
FX_HEADLESS = Path(os.environ.get("NOVA_SYNTH_FX_HEADLESS", "nova-synth-fx-headless"))
OUT_DIR = Path.home() / "Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-FX"
TEST_WAV = Path(os.environ.get("NOVA_TEST_WAV", "sample.wav"))

MACRO_NAMES = [
    "CUTOFF",
    "GRIT",
    "ATTACK",
    "DECAY",
    "WIDTH",
    "SPACE",
    "PUMP",
    "AIR",
]


def load_init() -> dict:
    tmp = Path("/tmp/nova_fx_init.json")
    subprocess.run([str(FX_HEADLESS), "--dump-init", str(tmp)], check=True)
    return json.loads(tmp.read_text(encoding="utf-8"))


def build_fx_rack(
    base: dict,
    name: str,
    style: str,
    comments: str,
    params: dict[str, float],
    mods: list[tuple[str, str, float]],
) -> dict:
    p = copy.deepcopy(base)
    p["preset_name"] = name
    p["author"] = "NOVA Audio"
    p["preset_style"] = style
    p["comments"] = comments
    for i, mname in enumerate(MACRO_NAMES, start=1):
        p[f"macro{i}"] = mname

    s = p["settings"]
    # Clean studio FX baseline (all modules initialized safely, zero runaway gain)
    s["volume"] = 5473.0  # ~0 dB in Vital's quadratic volume scale
    s["filter_fx_on"] = 1.0
    s["filter_fx_model"] = 0.0  # Analog 12dB
    s["filter_fx_style"] = 0.0
    s["filter_fx_cutoff"] = 96.0
    s["filter_fx_resonance"] = 0.12
    s["filter_fx_mix"] = 1.0
    s["compressor_on"] = 1.0
    s["compressor_mix"] = 0.42
    s["compressor_attack"] = 0.25
    s["compressor_release"] = 0.40
    s["compressor_low_gain"] = 0.0
    s["compressor_band_gain"] = 0.5
    s["compressor_high_gain"] = 0.5
    s["distortion_on"] = 1.0
    s["distortion_type"] = 0.0  # Soft Clip
    s["distortion_drive"] = 2.0
    s["distortion_mix"] = 0.12
    s["chorus_on"] = 1.0
    s["chorus_dry_wet"] = 0.12
    s["chorus_mod_depth"] = 0.35
    s["chorus_voices"] = 4.0
    s["chorus_spread"] = 0.85
    s["delay_on"] = 1.0
    s["delay_sync"] = 1.0
    s["delay_tempo"] = 7.0  # 1/8
    s["delay_aux_sync"] = 1.0
    s["delay_aux_tempo"] = 7.0
    s["delay_feedback"] = 0.30
    s["delay_dry_wet"] = 0.10
    s["delay_filter_cutoff"] = 84.0
    s["delay_filter_spread"] = 0.6
    s["reverb_on"] = 1.0
    s["reverb_decay_time"] = 1.6
    s["reverb_size"] = 0.55
    s["reverb_dry_wet"] = 0.16
    s["reverb_pre_low_cutoff"] = 48.0
    s["reverb_pre_high_cutoff"] = 104.0
    s["eq_on"] = 1.0
    s["eq_low_cutoff"] = 42.0
    s["eq_low_gain"] = 0.0
    s["eq_band_cutoff"] = 68.0
    s["eq_band_gain"] = 0.0
    s["eq_high_cutoff"] = 98.0
    s["eq_high_gain"] = 1.0
    s["nova_sub_mono_hz"] = 0.0
    s["nova_pocket_hpf_hz"] = 160.0
    s["nova_pump_depth"] = 0.15
    s["nova_pump_rate"] = 0.0
    s["nova_output_trim_db"] = -2.0
    s["nova_pitch_snap"] = 0.0
    s["nova_pitch_speed"] = 0.55
    s["nova_formant_shift"] = 0.0
    s["nova_vocal_double"] = 0.0
    s["nova_key_root"] = 1.0   # C# default (auto-synced by session-context.json!)
    s["nova_key_scale"] = 2.0  # Minor

    for k, v in params.items():
        if k in s:
            s[k] = float(v)

    # Clear & populate modulations array cleanly
    mlist = s.get("modulations", [])
    for slot in mlist:
        slot["source"] = ""
        slot["destination"] = ""
    for idx in range(1, 65):
        s[f"modulation_{idx}_amount"] = 0.0
        s[f"modulation_{idx}_bipolar"] = 0.0
        s[f"modulation_{idx}_bypass"] = 0.0
        s[f"modulation_{idx}_power"] = 0.0
        s[f"modulation_{idx}_stereo"] = 0.0

    for i, (src, dst, amt) in enumerate(mods):
        if i >= len(mlist):
            mlist.append({"source": src, "destination": dst})
        else:
            mlist[i]["source"] = src
            mlist[i]["destination"] = dst
        s[f"modulation_{i + 1}_amount"] = float(amt)

    s["modulations"] = mlist
    return p


COMMON_FX_MODS = [
    ("macro_control_1", "filter_fx_cutoff", -0.38),      # CUTOFF sweep
    ("macro_control_2", "distortion_drive", 0.42),       # GRIT drive
    ("macro_control_2", "distortion_mix", 0.35),         # GRIT mix
    ("macro_control_3", "compressor_mix", 0.45),         # ATTACK punch/OTT
    ("macro_control_3", "compressor_band_gain", 0.22),   # ATTACK snap presence
    ("macro_control_4", "reverb_decay_time", 0.45),      # DECAY tail length
    ("macro_control_4", "delay_feedback", 0.38),         # DECAY delay tail
    ("macro_control_4", "reverb_dry_wet", 0.25),         # DECAY tail presence
    ("macro_control_5", "chorus_dry_wet", 0.42),         # WIDTH chorus
    ("macro_control_5", "nova_vocal_double", 0.55),      # WIDTH ±12ct velvet doubler
    ("macro_control_6", "reverb_dry_wet", 0.40),         # SPACE verb
    ("macro_control_6", "delay_dry_wet", 0.30),          # SPACE delay
    ("macro_control_7", "nova_pump_depth", 0.65),        # PUMP PPQ sidechain
    ("macro_control_8", "eq_high_gain", 0.42),           # AIR top shelf
    ("macro_control_8", "nova_formant_shift", 0.22),     # AIR formant lift
]


RACKS = [
    (
        "vocal-chop-lead",
        "Vocal FX",
        "Key-locked vocal chop lead rack: tight auto-tune, formant lift, OTT polish, dotted 1/8 delay, half-time pump",
        {
            "nova_pitch_snap": 0.88,
            "nova_pitch_speed": 0.85,
            "nova_formant_shift": 1.2,
            "nova_vocal_double": 0.22,
            "nova_pocket_hpf_hz": 240.0,
            "nova_pump_depth": 0.22,
            "nova_pump_rate": 1.0,
            "nova_output_trim_db": -3.5,
            "filter_fx_cutoff": 106.0,
            "compressor_mix": 0.45,
            "distortion_drive": 3.2,
            "distortion_mix": 0.20,
            "chorus_dry_wet": 0.14,
            "delay_dry_wet": 0.16,
            "reverb_dry_wet": 0.20,
            "reverb_decay_time": 1.8,
            "eq_high_gain": 2.0,
        },
        COMMON_FX_MODS,
    ),
    (
        "velvet-vocal-cloud",
        "Vocal FX",
        "Lush M83/Dream Relic velvet vocal cloud: ±12ct micro-doubler, wide chorus, huge shimmer reverb, 1/2 pump",
        {
            "nova_pitch_snap": 0.55,
            "nova_pitch_speed": 0.42,
            "nova_formant_shift": 0.0,
            "nova_vocal_double": 0.65,
            "nova_pocket_hpf_hz": 210.0,
            "nova_pump_depth": 0.32,
            "nova_pump_rate": 1.0,
            "nova_output_trim_db": -4.5,
            "filter_fx_cutoff": 98.0,
            "compressor_mix": 0.35,
            "distortion_drive": 1.5,
            "distortion_mix": 0.10,
            "chorus_dry_wet": 0.36,
            "delay_dry_wet": 0.22,
            "reverb_dry_wet": 0.44,
            "reverb_decay_time": 3.4,
            "reverb_size": 0.78,
            "eq_high_gain": 2.5,
        },
        COMMON_FX_MODS,
    ),
    (
        "punk-shout-vocal",
        "Vocal FX",
        "Raw pop-punk / Blink-style gritty vocal rack: natural pitch, overdrive bite, punchy OTT, tight slap room",
        {
            "nova_pitch_snap": 0.22,
            "nova_pitch_speed": 0.25,
            "nova_formant_shift": -0.5,
            "nova_vocal_double": 0.18,
            "nova_pocket_hpf_hz": 175.0,
            "nova_pump_depth": 0.08,
            "nova_pump_rate": 0.0,
            "nova_output_trim_db": -5.0,
            "filter_fx_cutoff": 112.0,
            "compressor_mix": 0.52,
            "distortion_drive": 8.5,
            "distortion_mix": 0.36,
            "chorus_dry_wet": 0.10,
            "delay_dry_wet": 0.14,
            "delay_tempo": 8.0,
            "delay_feedback": 0.18,
            "reverb_dry_wet": 0.12,
            "reverb_decay_time": 0.85,
            "reverb_size": 0.32,
            "eq_band_gain": 1.5,
            "eq_high_gain": 2.5,
        },
        COMMON_FX_MODS,
    ),
    (
        "hyperpop-formant-vocal",
        "Vocal FX",
        "Hard key-locked hyperpop vocal: instant pitch snap, +4st bright formant lift, velvet doubler, OTT sparkle",
        {
            "nova_pitch_snap": 1.0,
            "nova_pitch_speed": 0.96,
            "nova_formant_shift": 4.0,
            "nova_vocal_double": 0.48,
            "nova_pocket_hpf_hz": 255.0,
            "nova_pump_depth": 0.26,
            "nova_pump_rate": 0.0,
            "nova_output_trim_db": -4.5,
            "filter_fx_cutoff": 116.0,
            "compressor_mix": 0.58,
            "distortion_drive": 5.5,
            "distortion_mix": 0.26,
            "chorus_dry_wet": 0.28,
            "delay_dry_wet": 0.20,
            "reverb_dry_wet": 0.26,
            "reverb_decay_time": 2.1,
            "eq_high_gain": 3.2,
        },
        COMMON_FX_MODS,
    ),
    (
        "quarter-pump-rack",
        "Bus FX",
        "Tight 1/4-note house/EDM PPQ-locked sidechain pump bus with pocket HPF, glue OTT, wide chorus & air shelf",
        {
            "nova_pitch_snap": 0.0,
            "nova_formant_shift": 0.0,
            "nova_vocal_double": 0.0,
            "nova_pocket_hpf_hz": 135.0,
            "nova_pump_depth": 0.30,
            "nova_pump_rate": 0.0,  # 1/4 note
            "nova_output_trim_db": -3.5,
            "filter_fx_cutoff": 110.0,
            "compressor_mix": 0.36,
            "distortion_drive": 2.5,
            "distortion_mix": 0.14,
            "chorus_dry_wet": 0.22,
            "delay_dry_wet": 0.10,
            "reverb_dry_wet": 0.16,
            "reverb_decay_time": 1.5,
            "eq_high_gain": 1.8,
        },
        COMMON_FX_MODS,
    ),
    (
        "halftime-dubstep-pump",
        "Bus FX",
        "Heavy melodic-dubstep 1/2-note PPQ sidechain pump bus with aggressive OTT, tube grit & canyon reverb",
        {
            "nova_pitch_snap": 0.0,
            "nova_formant_shift": 0.0,
            "nova_vocal_double": 0.0,
            "nova_pocket_hpf_hz": 160.0,
            "nova_pump_depth": 0.35,
            "nova_pump_rate": 1.0,  # 1/2 note half-time
            "nova_output_trim_db": -4.5,
            "filter_fx_cutoff": 108.0,
            "compressor_mix": 0.50,
            "distortion_drive": 4.8,
            "distortion_mix": 0.24,
            "chorus_dry_wet": 0.26,
            "delay_dry_wet": 0.14,
            "reverb_dry_wet": 0.24,
            "reverb_decay_time": 2.6,
            "eq_high_gain": 2.2,
        },
        COMMON_FX_MODS,
    ),
]


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    base = load_init()
    all_ok = True
    for slug, style, comments, params, mods in RACKS:
        patch = build_fx_rack(base, slug, style, comments, params, mods)
        out_path = OUT_DIR / f"{slug}.novasynthfx"
        out_path.write_text(json.dumps(patch, indent=2), encoding="utf-8")

        res = subprocess.run(
            [
                str(HEADLESS),
                "--audio-in", str(TEST_WAV),
                "--patch", str(out_path),
                "--bpm", "133",
                "--verify-macros",
            ],
            capture_output=True,
            text=True,
        )
        try:
            rep = json.loads(res.stdout)
        except Exception:
            print(f"FAIL {slug}: rc={res.returncode} stdout={res.stdout[:200]} stderr={res.stderr[:200]}")
            all_ok = False
            continue
        passed = rep.get("macros_passed", 0)
        total = rep.get("macros_total", 8)
        rms = rep.get("base_rms_db", -120.0)
        pk = rep.get("base_peak_db", -120.0)
        ms = rep.get("elapsed_ms", 0.0)
        fails = [f"M{m['index']}({m['name']}):diff={m['rel_diff']},pk={m['peak_db']},jmp={m['jump_db']}"
                 for m in rep.get("macros", []) if not m.get("ok")]
        status = "PASS" if rep.get("ok") else f"FAIL {fails}"
        print(f"{slug:26s} | {passed}/{total} | base rms={rms:5.1f}dB pk={pk:5.1f}dB | {ms:5.0f}ms | {status}")
        if not rep.get("ok"):
            all_ok = False
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
