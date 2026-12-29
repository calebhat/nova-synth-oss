#!/usr/bin/env python3
"""Seed the 7 flagship NOVA Synth v2.1 Spectral Morph & Vocoder presets + Bitwig .bwpresets."""

from __future__ import annotations

import copy
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
from typing import Any

WORKDIR = Path(__file__).resolve().parent.parent.parent
NOVA_CALEB = Path.home() / "Bitwig Studio" / "Library" / "Presets" / "NOVA-User"
FX_DIR = NOVA_CALEB / "NOVA-Synth-FX"
PATCHES_DIR = NOVA_CALEB / "NOVA-Synth-Patches"

BASE_FX_CANDIDATES = (
    FX_DIR / "velvet-vocal-cloud.novasynthfx",
    FX_DIR / "diatonic-choir-harmonizer.novasynthfx",
)
BASE_PAD_CANDIDATES = (
    PATCHES_DIR / "16v-supersaw.novasynth",
    PATCHES_DIR / "blood-from-a-stone-chords.novasynth",
)
BASE_LEAD_CANDIDATES = (
    PATCHES_DIR / "blood-from-a-stone-lead.novasynth",
    PATCHES_DIR / "bell-arp.novasynth",
)
BASE_SAMPLE_CANDIDATES = (
    PATCHES_DIR / "caleb-vocal-chop-lead.novasynth",
    PATCHES_DIR / "16v-supersaw.novasynth",
)


def _load_builder() -> Any:
    p = WORKDIR / "bin" / "nova-build-vst-preset"
    loader = importlib.machinery.SourceFileLoader("nova_build_vst_preset", str(p))
    spec = importlib.util.spec_from_loader("nova_build_vst_preset", loader)
    assert spec is not None
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def _load_first(paths: tuple[Path, ...]) -> dict[str, Any]:
    for p in paths:
        if p.is_file():
            return json.loads(p.read_text(encoding="utf-8"))
    raise FileNotFoundError(f"None of the template patches exist: {paths}")


def _write_atomic(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, indent=2), encoding="utf-8")
    os.replace(tmp, path)


def _set_std_macros(patch: dict[str, Any]) -> None:
    for idx, lbl in enumerate(("CUTOFF", "GRIT", "ATTACK", "DECAY", "WIDTH", "SPACE", "PUMP", "AIR"), start=1):
        patch[f"macro{idx}"] = lbl


def main() -> int:
    builder = _load_builder()
    base_fx = _load_first(BASE_FX_CANDIDATES)
    base_pad = _load_first(BASE_PAD_CANDIDATES)
    base_lead = _load_first(BASE_LEAD_CANDIDATES)
    base_sample = _load_first(BASE_SAMPLE_CANDIDATES)

    seeded: list[dict[str, str]] = []

    def emit(
        patch: dict[str, Any],
        *,
        slug: str,
        title: str,
        style: str,
        section: str,
        tags: list[str],
        comments: str,
        cat_folder: str,
        is_fx: bool,
    ) -> None:
        patch["preset_name"] = title
        patch["preset_style"] = style
        patch["section"] = section
        patch["author"] = "NOVA Audio"
        patch["tags"] = tags
        patch["comments"] = comments
        _set_std_macros(patch)

        ext = ".novasynthfx" if is_fx else ".novasynth"
        out_json = (FX_DIR if is_fx else PATCHES_DIR) / f"{slug}{ext}"
        _write_atomic(out_json, patch)

        bwp_path = NOVA_CALEB / cat_folder / f"★ {title}.bwpreset"
        bres = builder.build_vst3_bwpreset(
            patch_dict=patch,
            out_path=bwp_path,
            preset_name=title,
            is_fx=is_fx,
            index_vault=True,
        )
        seeded.append({
            "slug": slug,
            "title": title,
            "patch": str(out_json),
            "bwpreset": str(bres["path"]),
            "type": "fx" if is_fx else "synth",
        })

    # --- 1. FX: Spectral Vocal-Pad Morph (Live Aux-2 Sidechain Vocal Sheen) ---
    p1 = copy.deepcopy(base_fx)
    p1["settings"].update({
        "nova_pitch_snap": 0.72,
        "nova_pitch_speed": 0.65,
        "nova_vocal_double": 0.28,
        "nova_dyn_deess_db": 3.4,
        "nova_dyn_mud_db": 2.2,
        "nova_fx_duck": 0.42,
        "nova_morph_amount": 0.68,
        "nova_morph_source": 1.0,       # Aux Bus 2 Sidechain
        "nova_morph_direction": 0.0,    # Vocal shaped by Chords/Pad guide
        "nova_morph_resolution": 0.0,   # Live 512 (10.6 ms)
        "nova_morph_bandwidth": 0.42,
        "nova_morph_transient": 0.80,
        "nova_morph_dynamics": 0.40,
        "nova_shimmer_mix": 0.18,
        "nova_air_exciter": 0.22,
        "nova_soft_clip": 0.32,
        "nova_bus_role": 1.0,
    })
    p1["snapshots"] = {
        "A": {"nova_morph_amount": 0.35, "nova_shimmer_mix": 0.10, "nova_vocal_double": 0.12},
        "B": {"nova_morph_amount": 0.74, "nova_shimmer_mix": 0.24, "nova_vocal_double": 0.34},
        "C": {"nova_morph_amount": 0.88, "nova_shimmer_mix": 0.36, "nova_granular_mix": 0.22},
    }
    p1["active_snapshot"] = "B"
    emit(
        p1,
        slug="spectral-vocal-pad-morph",
        title="Spectral Vocal-Pad Morph",
        style="Vocal FX",
        section="drop",
        tags=["morph", "vocoder", "key-locked", "velvet", "sidechain"],
        comments="v2.1 Live 512 Aux-2 sidechain spectral morph imprinting synth/pad sheen onto live vocals with 80% transient consonant clarity.",
        cat_folder="06-Vocal-Chains-and-Chops",
        is_fx=True,
    )

    # --- 2. FX: Frozen Formant Halo (Spectral Freeze + Shimmer + Granular) ---
    p2 = copy.deepcopy(base_fx)
    p2["settings"].update({
        "nova_pitch_snap": 0.60,
        "nova_pitch_speed": 0.50,
        "nova_vocal_double": 0.34,
        "nova_dyn_deess_db": 3.2,
        "nova_dyn_mud_db": 2.4,
        "nova_fx_duck": 0.48,
        "nova_morph_amount": 0.64,
        "nova_morph_source": 3.0,       # Spectral Freeze
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 1.0,   # Silky 2048
        "nova_morph_bandwidth": 0.34,
        "nova_morph_transient": 0.72,
        "nova_morph_dynamics": 0.25,
        "nova_shimmer_mix": 0.30,
        "nova_granular_mix": 0.22,
        "nova_tape_warmth": 0.18,
        "nova_air_exciter": 0.24,
        "nova_soft_clip": 0.30,
        "nova_bus_role": 1.0,
    })
    p2["snapshots"] = {
        "A": {"nova_morph_amount": 0.38, "nova_shimmer_mix": 0.16, "nova_granular_mix": 0.10},
        "B": {"nova_morph_amount": 0.66, "nova_shimmer_mix": 0.32, "nova_granular_mix": 0.24},
        "C": {"nova_morph_amount": 0.85, "nova_shimmer_mix": 0.42, "nova_granular_mix": 0.34},
    }
    p2["active_snapshot"] = "B"
    emit(
        p2,
        slug="frozen-formant-halo",
        title="Frozen Formant Halo",
        style="Vocal FX",
        section="verse",
        tags=["morph", "freeze", "formant", "shimmer", "velvet"],
        comments="v2.1 Silky 2048 Spectral Freeze formant filter + octave shimmer + 6-grain granular cloud for dreamy vocal clouds.",
        cat_folder="06-Vocal-Chains-and-Chops",
        is_fx=True,
    )

    # --- 3. FX: Live Vocoder Pad FX (10.6ms Live Sidechain Vocoder Bus) ---
    p3 = copy.deepcopy(base_fx)
    p3["settings"].update({
        "nova_pitch_snap": 0.0,
        "nova_vocal_double": 0.0,
        "nova_harmony_mix": 0.0,
        "nova_dyn_deess_db": 2.4,
        "nova_dyn_mud_db": 2.0,
        "nova_fx_duck": 0.30,
        "nova_morph_amount": 0.86,
        "nova_morph_source": 1.0,       # Aux Bus 2 Sidechain (Live Vocals)
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 0.0,   # Live 512 (10.6 ms)
        "nova_morph_bandwidth": 0.22,   # Sharp vocoder formants
        "nova_morph_transient": 0.65,
        "nova_morph_dynamics": 0.78,    # Expressive vocal amplitude contour
        "nova_shimmer_mix": 0.16,
        "nova_tape_warmth": 0.14,
        "nova_air_exciter": 0.22,
        "nova_soft_clip": 0.38,
        "nova_pocket_hpf_hz": 150.0,
        "nova_sub_mono_hz": 120.0,
        "nova_bus_role": 0.0,
    })
    p3["snapshots"] = {
        "A": {"nova_morph_amount": 0.68, "nova_morph_bandwidth": 0.30, "nova_shimmer_mix": 0.10},
        "B": {"nova_morph_amount": 0.88, "nova_morph_bandwidth": 0.20, "nova_shimmer_mix": 0.20},
        "C": {"nova_morph_amount": 0.96, "nova_morph_bandwidth": 0.16, "nova_shimmer_mix": 0.32},
    }
    p3["active_snapshot"] = "B"
    emit(
        p3,
        slug="live-vocoder-pad-fx",
        title="Live Vocoder Pad FX",
        style="Bus / Pump FX",
        section="drop",
        tags=["morph", "vocoder", "sidechain", "live", "wide"],
        comments="v2.1 Live 512 (10.6ms) vocal-driven spectral vocoder rack for any pad/chord track; wire Live Vocals into Aux Bus 2.",
        cat_folder="07-FX-and-Sidechain-Racks",
        is_fx=True,
    )

    # --- 4. Synth: Velvet Vocal Pad Vocoder (Live 512 Sidechain Carrier) ---
    p4 = copy.deepcopy(base_pad)
    p4["settings"].update({
        "nova_morph_amount": 0.84,
        "nova_morph_source": 1.0,       # Aux Bus 2 Sidechain (Live Vocals)
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 0.0,   # Live 512 (10.6 ms)
        "nova_morph_bandwidth": 0.24,   # Crisp vocal formant tracking
        "nova_morph_transient": 0.68,
        "nova_morph_dynamics": 0.76,
        "nova_shimmer_mix": 0.18,
        "nova_tape_warmth": 0.18,
        "nova_air_exciter": 0.20,
        "nova_soft_clip": 0.36,
        "nova_pocket_hpf_hz": 155.0,
        "nova_sub_mono_hz": 160.0,
        "nova_pump_depth": 0.25,
    })
    p4["snapshots"] = {
        "A": {"nova_morph_amount": 0.65, "filter_1_cutoff": 68.0, "nova_shimmer_mix": 0.10, "nova_pump_depth": 0.12},
        "B": {"nova_morph_amount": 0.86, "filter_1_cutoff": 92.0, "nova_shimmer_mix": 0.22, "nova_pump_depth": 0.32},
        "C": {"nova_morph_amount": 0.94, "filter_1_cutoff": 104.0, "nova_shimmer_mix": 0.35, "nova_pump_depth": 0.18},
    }
    p4["active_snapshot"] = "B"
    emit(
        p4,
        slug="velvet-vocal-pad-vocoder",
        title="Velvet Vocal Pad Vocoder",
        style="Pad",
        section="drop",
        tags=["morph", "vocoder", "pad", "sidechain", "velvet"],
        comments="v2.1 Lush 16v pad carrier shaped in real time by Live Vocals on Aux Bus 2 (Live 512, 10.6ms, transient-safe vocoding).",
        cat_folder="03-Pads-and-Supersaws",
        is_fx=False,
    )

    # --- 5. Synth: Glassy Vox-Shaped Supersaw (Silky 2048 Porter/Dream Relic Wall) ---
    p5 = copy.deepcopy(base_pad)
    p5["settings"].update({
        "nova_morph_amount": 0.68,
        "nova_morph_source": 1.0,       # Aux Bus 2 Sidechain
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 1.0,   # Silky 2048
        "nova_morph_bandwidth": 0.42,   # Smooth velvet spectral tilt
        "nova_morph_transient": 0.82,
        "nova_morph_dynamics": 0.50,
        "nova_shimmer_mix": 0.22,
        "nova_tape_warmth": 0.20,
        "nova_air_exciter": 0.28,
        "nova_soft_clip": 0.40,
        "nova_pocket_hpf_hz": 170.0,
        "nova_sub_mono_hz": 165.0,
        "nova_pump_depth": 0.55,
    })
    p5["snapshots"] = {
        "A": {"nova_morph_amount": 0.42, "filter_1_cutoff": 70.0, "nova_pump_depth": 0.22},
        "B": {"nova_morph_amount": 0.70, "filter_1_cutoff": 98.0, "nova_pump_depth": 0.58},
        "C": {"nova_morph_amount": 0.88, "filter_1_cutoff": 108.0, "nova_shimmer_mix": 0.36},
    }
    p5["active_snapshot"] = "B"
    emit(
        p5,
        slug="glassy-vox-shaped-supersaw",
        title="Glassy Vox-Shaped Supersaw",
        style="Supersaw",
        section="drop",
        tags=["morph", "supersaw", "wide", "sidechain", "pumping"],
        comments="v2.1 Silky 2048 sidechain-morphed supersaw wall that borrows vocal warmth and formant shimmer without phase smear.",
        cat_folder="03-Pads-and-Supersaws",
        is_fx=False,
    )

    # --- 6. Synth: Internal Sample Morph Pad (Zero-Sidechain Playable Pad!) ---
    p6 = copy.deepcopy(base_pad)
    # Seed embedded sample from base_sample if present so Internal Sample Guide works immediately out of the box!
    if isinstance(base_sample.get("settings", {}).get("sample"), dict):
        p6["settings"]["sample"] = copy.deepcopy(base_sample["settings"]["sample"])
    p6["settings"].update({
        "sample_on": 0.0,               # Zero raw sample bleed — sample drives spectral guide ONLY!
        "nova_morph_amount": 0.74,
        "nova_morph_source": 2.0,       # Internal SampleSource Guide
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 1.0,   # Silky 2048
        "nova_morph_bandwidth": 0.38,
        "nova_morph_transient": 0.74,
        "nova_morph_dynamics": 0.45,
        "nova_shimmer_mix": 0.26,
        "nova_granular_mix": 0.16,
        "nova_tape_warmth": 0.22,
        "nova_air_exciter": 0.22,
        "nova_soft_clip": 0.32,
        "nova_pocket_hpf_hz": 160.0,
        "nova_sub_mono_hz": 165.0,
        "nova_pump_depth": 0.28,
    })
    p6["snapshots"] = {
        "A": {"nova_morph_amount": 0.45, "nova_shimmer_mix": 0.14, "filter_1_cutoff": 68.0},
        "B": {"nova_morph_amount": 0.76, "nova_shimmer_mix": 0.28, "filter_1_cutoff": 90.0},
        "C": {"nova_morph_amount": 0.92, "nova_shimmer_mix": 0.38, "filter_1_cutoff": 102.0},
    }
    p6["active_snapshot"] = "B"
    emit(
        p6,
        slug="internal-sample-morph-pad",
        title="Internal Sample Morph Pad",
        style="Pad",
        section="verse",
        tags=["morph", "pad", "sample-guide", "velvet", "wide"],
        comments="v2.1 Self-contained Silky 2048 morph pad: oscillators play MIDI chords while the loaded Sample drives the spectral envelope (zero routing required).",
        cat_folder="03-Pads-and-Supersaws",
        is_fx=False,
    )

    # --- 7. Synth: Frozen Vowel Formant Lead (Spectral Freeze Expressive Lead) ---
    p7 = copy.deepcopy(base_lead)
    p7["settings"].update({
        "nova_morph_amount": 0.62,
        "nova_morph_source": 3.0,       # Spectral Freeze
        "nova_morph_direction": 0.0,
        "nova_morph_resolution": 1.0,   # Silky 2048
        "nova_morph_bandwidth": 0.28,
        "nova_morph_transient": 0.82,
        "nova_morph_dynamics": 0.20,
        "nova_air_exciter": 0.26,
        "nova_soft_clip": 0.42,
        "nova_pocket_hpf_hz": 140.0,
        "nova_sub_mono_hz": 120.0,
    })
    p7["snapshots"] = {
        "A": {"nova_morph_amount": 0.35, "filter_1_cutoff": 74.0},
        "B": {"nova_morph_amount": 0.65, "filter_1_cutoff": 96.0},
        "C": {"nova_morph_amount": 0.85, "filter_1_cutoff": 108.0},
    }
    p7["active_snapshot"] = "B"
    emit(
        p7,
        slug="frozen-vowel-formant-lead",
        title="Frozen Vowel Formant Lead",
        style="Lead",
        section="drop",
        tags=["morph", "freeze", "formant", "lead", "bright"],
        comments="v2.1 Expressive formant-imprinted synth lead using Silky 2048 Spectral Freeze + transient guard + -0.30 dBFS soft clip.",
        cat_folder="05-Plucks-and-Leads",
        is_fx=False,
    )

    print(json.dumps({"ok": True, "seeded_count": len(seeded), "presets": seeded}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
