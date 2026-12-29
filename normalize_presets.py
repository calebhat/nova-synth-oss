#!/usr/bin/env python3
"""Retroactive NOVA Synth v1.3.2 preset metadata normalizer.

Normalizes every `.novasynth` and `.novasynthfx` JSON across:
  - ~/Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-Patches/
  - ~/Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-FX/
  - $NOVA_TRACKS_DIR/*/novasynth-staged/

Guarantees:
  - Clean human-readable `preset_name` (fixing legacy slugs like `test_vox_chop`,
    `blood-from-a-stone-bass`, `velvet-vocal-cloud`, etc., while preserving
    already polished human titles!)
  - Canonical `preset_style` in the exact 9 v1.3.2 categories
  - Valid `section` in {"verse", "build", "drop", "fill", "any"}
  - 3-5 accurate sonic `tags` derived from real patch DSP settings + existing tags
  - Atomic file writes (`tmp` + `os.replace`) safe against concurrent readers/writers.
"""

from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path
from typing import Any

CANONICAL_STYLES = {
    "Bass / Sub",
    "Supersaw",
    "Pad",
    "Pluck / Keys",
    "Lead",
    "Wub / FX Hit",
    "Vocal Chop",
    "Vocal FX",
    "Bus / Pump FX",
}

VALID_SECTIONS = {"verse", "build", "drop", "fill", "any"}

# Explicit polished human names, canonical styles & sections for legacy presets
CURATED_OVERRIDES: dict[str, tuple[str, str, str]] = {
    # NOVA-Synth-FX racks
    "blood-from-a-stone-velvet-vocal-cloud.novasynthfx": (
        "Blood From A Stone - Velvet Vocal Cloud",
        "Vocal FX",
        "drop",
    ),
    "halftime-dubstep-pump.novasynthfx": (
        "Halftime Dubstep Pump",
        "Bus / Pump FX",
        "drop",
    ),
    "hyperpop-formant-vocal.novasynthfx": (
        "Hyperpop Formant Vocal",
        "Vocal FX",
        "drop",
    ),
    "punk-shout-vocal.novasynthfx": (
        "Punk Shout Vocal",
        "Vocal FX",
        "drop",
    ),
    "quarter-pump-rack.novasynthfx": (
        "Quarter-Note Sidechain Pump",
        "Bus / Pump FX",
        "drop",
    ),
    "velvet-vocal-cloud.novasynthfx": (
        "Velvet Vocal Cloud",
        "Vocal FX",
        "verse",
    ),
    "vocal-chop-lead.novasynthfx": (
        "Vocal Chop Lead FX",
        "Vocal FX",
        "drop",
    ),
    "cheerleader-punk-shout-vocal.novasynthfx": (
        "Cheerleader - Punk Shout Vocal FX",
        "Vocal FX",
        "drop",
    ),
    "kasbo-atlantis-breathy-vocal-fx.novasynthfx": (
        "Kasbo Atlantis - Breathy Vocal Cloud FX",
        "Vocal FX",
        "drop",
    ),
    "atticus-die-for-you-rock-vocal-fx.novasynthfx": (
        "Die For You - Hyperpop Rock Vocal FX",
        "Vocal FX",
        "drop",
    ),
    # NOVA-Synth-Patches legacy starters & Track 1-5 evolved patches
    "16v-supersaw.novasynth": ("16-Voice Hyper Supersaw", "Supersaw", "drop"),
    "atticus-die-for-you-hyperpop-rock-chords.novasynth": ("Die For You - Hyperpop Rock Supersaw", "Supersaw", "drop"),
    "atticus-die-for-you-rock-lead.novasynth": ("Die For You - Rock Synth Lead", "Lead", "drop"),
    "atticus-die-for-you-rock-sub.novasynth": ("Die For You - Rock Mono Sub", "Bass / Sub", "drop"),
    "bell-arp.novasynth": ("Crystal Bell Arp", "Pluck / Keys", "verse"),
    "cheerleader-bright-supersaw.novasynth": ("Cheerleader - Bright Pop-Punk Supersaw", "Supersaw", "drop"),
    "cheerleader-hyperpop-lead.novasynth": ("Cheerleader - Hyperpop Glitch Lead", "Lead", "drop"),
    "cheerleader-punk-bass.novasynth": ("Cheerleader - Electric Punk Bass", "Bass / Sub", "drop"),
    "kasbo-atlantis-organic-chords.novasynth": ("Kasbo Atlantis - Tape-Washed Organic Chords", "Supersaw", "drop"),
    "kasbo-atlantis-shimmer-lead.novasynth": ("Kasbo Atlantis - Organic Shimmer Lead", "Lead", "drop"),
    "kasbo-atlantis-warm-bass.novasynth": ("Kasbo Atlantis - Warm Organic Sub", "Bass / Sub", "drop"),
    "blood-from-a-stone-bass.novasynth": ("Blood From A Stone - Velvet Sub Bass", "Bass / Sub", "drop"),
    "blood-from-a-stone-chords.novasynth": ("Blood From A Stone - Dark Velvet Chords", "Pad", "drop"),
    "blood-from-a-stone-lead.novasynth": ("Blood From A Stone - Glass Pluck Lead", "Pluck / Keys", "drop"),
    "blood-from-a-stone-vox-synth.novasynth": ("Blood From A Stone - Velvet Vocal Chop", "Vocal Chop", "drop"),
    "caleb-vocal-chop-lead.novasynth": ("Caleb Vocal Chop Lead", "Vocal Chop", "drop"),
    "dark-velvet-pad.novasynth": ("Dark Velvet Pad", "Pad", "verse"),
    "dubstep-growl-sub.novasynth": ("Dubstep Growl Sub", "Bass / Sub", "drop"),
    "glitch-pluck.novasynth": ("Glitch Hyperpop Pluck", "Pluck / Keys", "drop"),
    "hyperpop-lead.novasynth": ("Hyperpop Saw Lead", "Lead", "drop"),
    "outer-dimensions-bass.novasynth": ("Outer Dimensions - Growl Sub Bass", "Bass / Sub", "drop"),
    "outer-dimensions-chords.novasynth": ("Outer Dimensions - 16v Supersaw Wall", "Supersaw", "drop"),
    "outer-dimensions-lead.novasynth": ("Outer Dimensions - Bell Arp Lead", "Pluck / Keys", "drop"),
    "outer-dimensions-vox-chop.novasynth": ("Outer Dimensions - Vocal Chop Lead", "Vocal Chop", "drop"),
    "pure-sub.novasynth": ("Pure Mono Sub", "Bass / Sub", "any"),
    "shimmer-pad.novasynth": ("Shimmer Air Pad", "Pad", "build"),
}

TRACK_TITLES = {
    "atticus-die-for-you": "Die For You",
    "cheerleader": "Cheerleader",
    "kasbo-atlantis": "Atlantis",
    "underscores-peace": "Peace",
    "blood-from-a-stone": "Blood From A Stone",
    "outer-dimensions": "Outer Dimensions",
}


def normalize_style(raw: str, hint: str) -> str:
    s = (raw or "").strip().lower()
    h = f"{s} {hint.lower()}"
    if s in {"bass / sub", "bass", "sub", "sub bass", "reese", "808"}:
        return "Bass / Sub"
    if s in {"supersaw", "chords", "saw", "supersaws"}:
        return "Supersaw"
    if s in {"pad", "pads", "atmosphere", "ambient", "cloud"}:
        return "Pad"
    if s in {"pluck / keys", "pluck / arp", "pluck", "arp", "sequence", "bell", "bells", "keys", "piano", "organ", "rhodes"}:
        return "Pluck / Keys"
    if s in {"lead", "leads", "synth"}:
        return "Lead"
    if s in {"wub / fx hit", "wub", "wubs", "one-shot", "oneshot", "fx hit", "sfx", "percussion", "ear candy", "riser", "impact", "sweep", "downlifter", "fill"}:
        return "Wub / FX Hit"
    if s in {"vocal chop", "vox chop", "chop", "chopper"}:
        return "Vocal Chop"
    if s in {"vocal fx", "vocal", "vocals", "vox"}:
        return "Vocal FX"
    if s in {"bus / pump fx", "bus fx", "pump", "fx", "rack"}:
        return "Bus / Pump FX"

    if any(k in h for k in ("vocal-chop", "vox-chop", "vox_chop", "chop-lead")):
        return "Vocal Chop"
    if ".novasynthfx" in h or "pump-rack" in h or "dubstep-pump" in h:
        return "Vocal FX" if any(k in h for k in ("vocal", "vox", "shout")) else "Bus / Pump FX"
    if any(k in h for k in ("vocal", "vox", "shout")):
        return "Vocal FX"
    if any(k in h for k in ("wub", "fxhit", "fx-hit", "one-shot", "oneshot", "riser", "impact", "ear-candy", "downlifter")):
        return "Wub / FX Hit"
    if any(k in h for k in ("bass", "sub", "growl", "reese")):
        return "Bass / Sub"
    if any(k in h for k in ("supersaw", "chord")):
        return "Supersaw"
    if any(k in h for k in ("pad", "velvet", "shimmer")):
        return "Pad"
    if any(k in h for k in ("pluck", "arp", "bell", "key", "piano", "rhodes")):
        return "Pluck / Keys"
    return "Lead"


def normalize_section(raw: str, style: str, hint: str) -> str:
    s = (raw or "").strip().lower()
    if s in VALID_SECTIONS:
        return s
    h = f"{style.lower()} {hint.lower()}"
    if any(k in h for k in ("verse", "breakdown", "intro")):
        return "verse"
    if any(k in h for k in ("build", "pre-chorus", "prechorus", "riser")):
        return "build"
    if style == "Wub / FX Hit" or any(k in h for k in ("wub", "fill", "fxhit", "one-shot", "ear-candy")):
        return "fill"
    if any(k in h for k in ("drop", "chorus", "supersaw", "growl", "hyper", "punk")):
        return "drop"
    return "any"


def is_ugly_slug(name: str) -> bool:
    n = (name or "").strip()
    if not n:
        return True
    if n.lower() in {"test_vox_chop", "init", "untitled", "bass", "chords", "lead", "vocal", "pad", "pluck", "synth"}:
        return True
    if ("_" in n or "-" in n) and " " not in n:
        return True
    return False


def humanize_staged_name(path: Path, current_name: str) -> str:
    # Check if inside tracks/<slug>/novasynth-staged/
    parts = path.parts
    track_slug = None
    for idx, part in enumerate(parts):
        if part == "novasynth-staged" and idx >= 1:
            track_slug = parts[idx - 1]
            break
    if track_slug and is_ugly_slug(current_name):
        title = TRACK_TITLES.get(track_slug, track_slug.replace("-", " ").title())
        clean = current_name.replace("-", " ").replace("_", " ").title()
        return f"{title} - {clean}"
    if is_ugly_slug(current_name):
        base = path.stem if current_name.lower().startswith("test_") else current_name
        return base.replace("-", " ").replace("_", " ").title()
    return current_name


def infer_sonic_tags(patch: dict[str, Any], style: str, section: str, path: Path) -> list[str]:
    tags: list[str] = []

    def add(t: str) -> None:
        t = t.strip().lower()
        if t and t not in tags:
            tags.append(t)

    # Preserve up to 3 curated/existing meaningful tags first
    existing = patch.get("tags")
    if isinstance(existing, list):
        for t in existing:
            if isinstance(t, str) and t.strip():
                tl = t.strip().lower()
                if tl not in {"chorus"}:  # avoid redundant duplicate of drop
                    add(tl)

    s = patch.get("settings") or {}
    g = lambda k, d=0.0: float(s.get(k, d)) if isinstance(s.get(k, d), (int, float)) else d

    if g("nova_sub_mono_hz") >= 40.0:
        add("mono-sub")
    if g("nova_chop_mode") >= 0.5:
        add("chopper")
    if g("nova_pitch_snap") >= 0.15:
        add("key-locked")
    if abs(g("nova_formant_shift")) >= 0.4:
        add("formant")
    if g("nova_vocal_double") >= 0.15:
        add("velvet-dbl")
    if g("nova_pump_depth") >= 0.15:
        add("halftime" if int(round(g("nova_pump_rate"))) == 1 else "pumping")
    if g("osc_1_unison_voices") >= 12.0 or g("osc_2_unison_voices") >= 12.0:
        add("16v")
    if g("osc_1_stereo_spread") >= 0.7 or (g("chorus_on") > 0.5 and g("chorus_dry_wet") >= 0.25):
        add("wide")
    if g("distortion_on") > 0.5 and g("distortion_drive") >= 4.0 and g("distortion_mix") >= 0.18:
        add("gritty")
    if g("filter_1_on") > 0.5 and g("filter_1_cutoff") <= 74.0:
        add("dark")
    elif (g("eq_on") > 0.5 and g("eq_high_gain") >= 1.8) or (g("filter_1_on") > 0.5 and g("filter_1_cutoff") >= 106.0):
        add("bright")
    if g("reverb_on") > 0.5 and g("reverb_dry_wet") >= 0.30:
        add("velvet")

    for wt in (s.get("wavetables") or []):
        if isinstance(wt, dict) and any(k in str(wt.get("name", "")).lower() for k in ("caleb", "fried", "nova")):
            add("caleb-wt")
            break

    hint = f"{path.name} {patch.get('preset_name', '')} {patch.get('comments', '')}".lower()
    if "caleb" in hint and ("vox" in hint or "vocal" in hint):
        add("caleb-vox")
    if "velvet" in hint:
        add("velvet")
    if "shimmer" in hint or "air" in hint:
        add("air")
    if "punk" in hint:
        add("punk")
    if "hyperpop" in hint:
        add("hyperpop")
    if "dubstep" in hint or "growl" in hint:
        add("dubstep")
    if "bell" in hint or "glass" in hint or "crystal" in hint:
        add("bright")
    if "pluck" in hint or "arp" in hint:
        add("pluck")

    if len(tags) < 3 and g("nova_pocket_hpf_hz") >= 100.0:
        add("pocket-hpf")
    if len(tags) < 3 and g("compressor_on") > 0.5 and g("compressor_mix") >= 0.3:
        add("ott")
    if len(tags) < 3 and style == "Bass / Sub":
        add("sub")
    if len(tags) < 3 and style == "Pad":
        add("lush")
    if len(tags) < 3 and style == "Bus / Pump FX":
        add("sidechain")
    if len(tags) < 3:
        add("nova")

    return tags[:5]


def bake_v14_dynamics(data: dict[str, Any], path: Path) -> bool:
    """Bake Upgrade 15 (#130) & Upgrade 16 (#132 v1.5) section-smart studio defaults."""
    settings = data.get("settings")
    if not isinstance(settings, dict):
        return False

    changed = False
    style = str(data.get("preset_style", ""))
    section = str(data.get("section", ""))
    hint = f"{path.name} {data.get('preset_name', '')}".lower()

    def set_if_unset(key: str, val: float) -> None:
        nonlocal changed
        cur = settings.get(key)
        if cur is None or float(cur) == 0.0:
            settings[key] = val
            changed = True

    # 1. Vocal FX racks (Verse vs Drop/Chorus per vibe)
    if path.suffix == ".novasynthfx" and style == "Vocal FX":
        is_velvet = any(k in hint for k in ("velvet", "breathy", "atlantis", "kasbo", "blood", "outer", "cloud", "halo"))
        is_hyperpop = any(k in hint for k in ("hyperpop", "peace", "underscores", "chop"))
        is_punk = any(k in hint for k in ("punk", "shout", "cheerleader", "atticus", "die-for-you", "rock"))

        deess = 4.2 if (is_punk or is_hyperpop) else (3.4 if is_velvet else 3.6)
        mud = 2.6 if is_velvet else (2.2 if (is_punk or is_hyperpop) else 2.4)
        fx_duck = 0.50 if ("velvet-vocal-cloud" in path.name.lower() or is_velvet) else 0.35
        set_if_unset("nova_dyn_deess_db", deess)
        set_if_unset("nova_dyn_mud_db", mud)
        set_if_unset("nova_fx_duck", fx_duck)
        if settings.get("nova_bus_role") is None:
            settings["nova_bus_role"] = 1.0
            changed = True

        if section == "verse":
            # Verse vocal racks: clean, intimate, no harmony clutter
            if settings.get("nova_harmony_mix") is None:
                settings["nova_harmony_mix"] = 0.0
                changed = True
            set_if_unset("nova_shimmer_mix", 0.05)
            set_if_unset("nova_tape_warmth", 0.18)
            set_if_unset("nova_soft_clip", 0.30)
        else:
            # Drop / Chorus vocal racks: vibe-matched harmony, shimmer, air & soft-clip polish
            if is_hyperpop:
                set_if_unset("nova_harmony_mix", 0.25)
                if settings.get("nova_harmony_mode") is None or float(settings.get("nova_harmony_mode", 0.0)) == 0.0:
                    settings["nova_harmony_mode"] = 2.0  # Octaves
                    changed = True
                set_if_unset("nova_air_exciter", 0.32)
                set_if_unset("nova_soft_clip", 0.50)
            elif is_punk:
                set_if_unset("nova_harmony_mix", 0.18)
                if settings.get("nova_harmony_mode") is None or float(settings.get("nova_harmony_mode", 0.0)) == 0.0:
                    settings["nova_harmony_mode"] = 1.0  # 3rd + 5th
                    changed = True
                set_if_unset("nova_tape_warmth", 0.26)
                set_if_unset("nova_air_exciter", 0.26)
                set_if_unset("nova_soft_clip", 0.45)
            else:
                set_if_unset("nova_harmony_mix", 0.22)
                if settings.get("nova_harmony_mode") is None:
                    settings["nova_harmony_mode"] = 0.0  # 3rd Duet
                    changed = True
                set_if_unset("nova_shimmer_mix", 0.24)
                set_if_unset("nova_granular_mix", 0.16)
                set_if_unset("nova_air_exciter", 0.24)
                set_if_unset("nova_soft_clip", 0.38)

    # 2. Bass / Sub Drop patches: dynamic <150 Hz low-shelf kick duck + -0.3 dBFS soft clip
    elif style == "Bass / Sub" and section == "drop":
        set_if_unset("nova_sc_low_db", 3.5)
        set_if_unset("nova_soft_clip", 0.52)

    # 3. Pads & Shimmer Chords: lush shimmer + granular + analog tape warmth
    elif style == "Pad":
        if section == "drop":
            set_if_unset("nova_vocal_pocket_db", 2.5)
        set_if_unset("nova_shimmer_mix", 0.28 if "shimmer" in hint else 0.22)
        set_if_unset("nova_granular_mix", 0.18 if "shimmer" in hint else 0.14)
        set_if_unset("nova_tape_warmth", 0.25)

    # 4. Drop Supersaws & Leads: 3-band Mid-only vocal pocket + air sheen + soft clip
    elif style == "Supersaw" and section == "drop":
        set_if_unset("nova_vocal_pocket_db", 3.0)
        set_if_unset("nova_air_exciter", 0.22)
        set_if_unset("nova_soft_clip", 0.40)
    elif style == "Lead" and section == "drop":
        set_if_unset("nova_air_exciter", 0.22)
        set_if_unset("nova_soft_clip", 0.40)

    # 5. Wub / FX Hit patches: punchy soft clip + beat-synced stutter/roll/tape-stop on glitch hits!
    elif style == "Wub / FX Hit":
        set_if_unset("nova_soft_clip", 0.58)
        if "stutter" in hint or "glitch" in hint:
            set_if_unset("nova_stutter_mode", 2.0)  # 1/32 glitch stutter
            set_if_unset("nova_stutter_mix", 0.65)
        elif "dive" in hint or "downlifter" in hint:
            set_if_unset("nova_stutter_mode", 5.0)  # Tape stop
            set_if_unset("nova_stutter_mix", 0.50)

    return changed


def normalize_file(path: Path) -> tuple[bool, str]:
    raw_text = path.read_text(encoding="utf-8")
    data = json.loads(raw_text)
    before = (
        data.get("preset_name"),
        data.get("preset_style"),
        data.get("section"),
        data.get("tags"),
    )

    fname = path.name
    in_staged = "novasynth-staged" in path.parts

    if not in_staged and fname in CURATED_OVERRIDES:
        cur_name, cur_style, cur_sec = CURATED_OVERRIDES[fname]
        data["preset_name"] = cur_name
        data["preset_style"] = cur_style
        data["section"] = cur_sec
    else:
        name = humanize_staged_name(path, str(data.get("preset_name", "")))
        data["preset_name"] = name
        hint = f"{name} {fname} {data.get('comments', '')}"
        style = normalize_style(str(data.get("preset_style", "")), hint)
        data["preset_style"] = style
        section = normalize_section(str(data.get("section", "")), style, hint)
        data["section"] = section

    # Bake v1.4 vocal dynamics & sidechain defaults cleanly
    v14_changed = bake_v14_dynamics(data, path)

    # Normalize tags to 3-5 clean tags (preserve rich tags if already 3-5 clean)
    tags = infer_sonic_tags(data, data["preset_style"], data["section"], path)
    data["tags"] = tags

    after = (
        data.get("preset_name"),
        data.get("preset_style"),
        data.get("section"),
        data.get("tags"),
    )

    if before != after or v14_changed:
        tmp = path.with_suffix(path.suffix + ".tmp")
        tmp.write_text(json.dumps(data, indent=2), encoding="utf-8")
        os.replace(tmp, path)
        return True, f"{fname}: name={after[0]!r} | style={after[1]!r} | sec={after[2]!r} | tags={after[3]}"
    return False, f"{fname}: unchanged"


def main() -> int:
    roots = [
        Path.home() / "Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-Patches",
        Path.home() / "Bitwig Studio/Library/Presets/NOVA-User/NOVA-Synth-FX",
        Path(os.environ.get("NOVA_TRACKS_DIR", "tracks")),
    ]
    files: list[Path] = []
    for root in roots:
        if not root.is_dir():
            continue
        for p in sorted(root.rglob("*")):
            if p.is_file() and p.suffix in {".novasynth", ".novasynthfx"}:
                files.append(p)

    updated = 0
    errors = 0
    for p in files:
        try:
            changed, msg = normalize_file(p)
            if changed:
                updated += 1
                print(f"  [UPD] {msg}")
        except Exception as exc:
            errors += 1
            print(f"  [ERR] {p}: {exc}", file=sys.stderr)

    # Full post-validation pass
    bad = []
    style_counts: dict[str, int] = {}
    sec_counts: dict[str, int] = {}
    for p in files:
        d = json.loads(p.read_text(encoding="utf-8"))
        st = d.get("preset_style")
        sc = d.get("section")
        tg = d.get("tags")
        nm = d.get("preset_name", "")
        style_counts[st] = style_counts.get(st, 0) + 1
        sec_counts[sc] = sec_counts.get(sc, 0) + 1
        if st not in CANONICAL_STYLES or sc not in VALID_SECTIONS or not isinstance(tg, list) or len(tg) < 3 or not nm or is_ugly_slug(nm):
            bad.append((str(p), nm, st, sc, tg))

    print(f"\nNormalized {updated}/{len(files)} preset files (errors={errors}, validation_failures={len(bad)}).")
    print("Styles:", json.dumps(style_counts, sort_keys=True))
    print("Sections:", json.dumps(sec_counts, sort_keys=True))
    if bad:
        for b in bad:
            print("  [FAIL]", b, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
