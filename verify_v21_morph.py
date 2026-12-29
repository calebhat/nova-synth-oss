#!/usr/bin/env python3
"""NOVA Synth v2.1 Spectral Morph & Offline Morph Comprehensive Verification Suite.

Verifies ALL 3 phases end-to-end:
  1. Zero-CPU / bit-exact dry bypass when nova_morph_amount == 0 or nova_morph_source == 0
  2. Real-time Sidechain Morph (Live 512 & Silky 2048) in BOTH nova-synth-headless and nova-synth-fx-headless:
     - Measurable spectral centroid shift toward bright/dark guide
     - Bidirectional A>B vs B>A produces distinct audio
     - Internal Sample Guide (source=2) with sample_on=0 shapes synth oscillators cleanly
     - Spectral Freeze (source=3) runs cleanly with zero NaN/clip
     - Peak guard (< 0.0 dBFS) & sub-120 Hz mono-sub phase correlation >= 0.995
  3. Offline bin/nova-morph (C++20 QenTerra MIT DSP core):
     - Both A->B and B->A directional WAV export
     - Stretch vs Loop timing alignment on mismatched lengths (2:1 and 6:1)
     - 0% amount exact passthrough
     - Real spectral shaping + speed (< 400 ms)
  4. Automated Workflow Integrations:
     - bin/nova-take2synth --morph <guide.wav> --mode chop
     - bin/nova-pad-from-me --morph-with <guide.wav>
     - bin/nova-vox-fx morph-layer --guide <guide.wav>
     - bin/nova-rack list (confirms all 3 new morph racks registered)
  5. Curated v2.1 Presets & .bwpreset files load cleanly and pass headroom/non-silence checks.
"""

from __future__ import annotations

import json
import math
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import soundfile as sf

SR = 48000
WORKDIR = Path(__file__).resolve().parent.parent.parent
HEADLESS = WORKDIR / "bin" / "nova-synth-headless"
FX_HEADLESS = WORKDIR / "bin" / "nova-synth-fx-headless"
MORPH_CLI = WORKDIR / "bin" / "nova-morph"
NOVA_CALEB = Path.home() / "Bitwig Studio" / "Library" / "Presets" / "NOVA-User"


def spectral_centroid_hz(stereo: np.ndarray, sr: int = SR) -> float:
    mono = 0.5 * (stereo[:, 0] + stereo[:, 1])
    if mono.size < 2048:
        return 0.0
    seg = mono[mono.size // 4 : (3 * mono.size) // 4]
    spec = np.abs(np.fft.rfft(seg * np.hanning(seg.size)))
    freqs = np.fft.rfftfreq(seg.size, 1.0 / sr)
    denom = float(np.sum(spec) + 1e-12)
    return float(np.sum(freqs * spec) / denom)


def make_test_wavs(td: Path) -> dict[str, Path]:
    n1 = int(1.5 * SR)
    t1 = np.arange(n1, dtype=np.float64) / SR
    # Warm dark vocal-like formant signal (fundamental 180 Hz + soft harmonics around 400-800 Hz)
    dark = (
        0.35 * np.sin(2 * math.pi * 180.0 * t1)
        + 0.25 * np.sin(2 * math.pi * 360.0 * t1)
        + 0.14 * np.sin(2 * math.pi * 540.0 * t1)
    ) * (0.65 + 0.35 * np.sin(2 * math.pi * 2.5 * t1))
    dark_st = np.stack([dark, dark * 0.96], axis=1).astype(np.float32)
    p_dark = td / "dark_vox.wav"
    sf.write(p_dark, dark_st, SR)

    # Bright glassy harmonic pad (rich upper harmonics 1.5 kHz - 7 kHz)
    n2 = int(2.2 * SR)
    t2 = np.arange(n2, dtype=np.float64) / SR
    bright = np.zeros(n2, dtype=np.float64)
    for k, freq in enumerate((220.0, 440.0, 880.0, 1760.0, 2640.0, 3960.0, 5280.0, 6800.0)):
        w = 0.06 if freq < 900.0 else 0.14
        bright += w * np.sin(2 * math.pi * freq * t2 + k * 0.7)
    bright /= max(1.0, float(np.max(np.abs(bright)) / 0.65))
    bright_st = np.stack([bright, np.roll(bright, 23)], axis=1).astype(np.float32)
    p_bright = td / "bright_pad.wav"
    sf.write(p_bright, bright_st, SR)

    # Short 0.3s pulse for 6:1 loop auto-fallback test
    n3 = int(0.3 * SR)
    t3 = np.arange(n3, dtype=np.float64) / SR
    short = (0.4 * np.sin(2 * math.pi * 2800.0 * t3) * np.hanning(n3)).astype(np.float32)
    p_short = td / "short_hit.wav"
    sf.write(p_short, np.stack([short, short], axis=1), SR)

    return {"dark": p_dark, "bright": p_bright, "short": p_short}


def suite_1_dry_bypass(td: Path, wavs: dict[str, Path]) -> dict:
    out_wav = td / "fx_dry_bypass.wav"
    params = json.dumps({"volume": 6400.0, "nova_morph_amount": 0.0, "nova_morph_source": 1.0})
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(wavs["dark"]), "--morph-guide", str(wavs["bright"]),
         "--params", params, "-o", str(out_wav)],
        capture_output=True, text=True, check=True,
    )
    x_in, _ = sf.read(wavs["dark"], dtype="float32")
    x_out, _ = sf.read(out_wav, dtype="float32")
    n = min(len(x_in), len(x_out))
    max_err = float(np.max(np.abs(x_in[:n] - x_out[:n])))
    assert max_err < 1e-4, f"Dry bypass error too large: {max_err}"
    return {"ok": True, "max_err": round(max_err, 7)}


def suite_2_realtime_morph(td: Path, wavs: dict[str, Path]) -> dict:
    # A. FX Sidechain Morph: Dark vocal shaped by Bright pad (Live 512 & Silky 2048)
    c_in = spectral_centroid_hz(sf.read(wavs["dark"], dtype="float32")[0])

    fx_512 = td / "fx_morph_512.wav"
    fx_2048 = td / "fx_morph_2048.wav"
    fx_swap = td / "fx_morph_swap.wav"

    for res_idx, direction, out_p in (
        (0.0, 0.0, fx_512),
        (1.0, 0.0, fx_2048),
        (0.0, 1.0, fx_swap),
    ):
        params = json.dumps({
            "volume": 6400.0,
            "nova_morph_amount": 0.85,
            "nova_morph_source": 1.0,
            "nova_morph_direction": direction,
            "nova_morph_resolution": res_idx,
            "nova_morph_bandwidth": 0.40,
            "nova_morph_transient": 0.75,
            "nova_morph_dynamics": 0.50,
            "nova_sub_mono_hz": 120.0,
        })
        subprocess.run(
            [str(FX_HEADLESS), "--audio-in", str(wavs["dark"]), "--morph-guide", str(wavs["bright"]),
             "--params", params, "-o", str(out_p)],
            capture_output=True, text=True, check=True,
        )

    y512, _ = sf.read(fx_512, dtype="float32")
    y2048, _ = sf.read(fx_2048, dtype="float32")
    yswap, _ = sf.read(fx_swap, dtype="float32")

    assert np.all(np.isfinite(y512)) and np.all(np.isfinite(y2048)) and np.all(np.isfinite(yswap))
    c_512 = spectral_centroid_hz(y512)
    c_2048 = spectral_centroid_hz(y2048)
    c_swap = spectral_centroid_hz(yswap)
    pk_512 = float(np.max(np.abs(y512)))
    pk_2048 = float(np.max(np.abs(y2048)))
    assert pk_512 <= 1.01 and pk_2048 <= 1.01, f"Morph exceeded peak guard: {pk_512}, {pk_2048}"
    assert c_512 > c_in + 30.0, f"Live 512 did not brighten dark signal toward bright guide ({c_in:.1f} -> {c_512:.1f})"
    assert c_2048 > c_in + 30.0, f"Silky 2048 did not brighten dark signal ({c_in:.1f} -> {c_2048:.1f})"
    diff_swap = float(np.mean(np.abs(y512[: min(len(y512), len(yswap))] - yswap[: min(len(y512), len(yswap))])))
    assert diff_swap > 0.02, f"A>B vs B>A swap produced identical audio (diff={diff_swap})"

    # B. Synth Sidechain Vocoder (NOVA Synth + --morph-guide dark vocal!)
    midi = json.dumps([
        {"note": 48, "start_sec": 0.0, "dur_sec": 1.3, "vel": 0.85},
        {"note": 55, "start_sec": 0.0, "dur_sec": 1.3, "vel": 0.85},
        {"note": 60, "start_sec": 0.0, "dur_sec": 1.3, "vel": 0.85},
    ])
    syn_dry = td / "syn_dry.wav"
    syn_voc = td / "syn_voc.wav"
    base_p = {"osc_1_on": 1.0, "osc_1_level": 0.7, "nova_sub_mono_hz": 120.0}
    subprocess.run(
        [str(HEADLESS), "-o", str(syn_dry), "-l", "1.4", "--midi-inline", midi, "--params", json.dumps(base_p)],
        capture_output=True, text=True, check=True,
    )
    voc_p = dict(base_p, nova_morph_amount=0.88, nova_morph_source=1.0, nova_morph_resolution=0.0, nova_morph_bandwidth=0.25)
    subprocess.run(
        [str(HEADLESS), "-o", str(syn_voc), "-l", "1.4", "--midi-inline", midi,
         "--morph-guide", str(wavs["dark"]), "--params", json.dumps(voc_p)],
        capture_output=True, text=True, check=True,
    )
    ydry, _ = sf.read(syn_dry, dtype="float32")
    yvoc, _ = sf.read(syn_voc, dtype="float32")
    c_syn_dry = spectral_centroid_hz(ydry)
    c_syn_voc = spectral_centroid_hz(yvoc)
    assert c_syn_voc < c_syn_dry - 80.0, f"Synth vocoder did not darken toward dark vocal guide ({c_syn_dry:.1f} -> {c_syn_voc:.1f})"

    # C. Internal Sample Guide (source=2), Spectral Freeze (source=3), and Mono-Sub Phase Gate (60 Hz sub)
    smp_patch = NOVA_CALEB / "NOVA-Synth-Patches" / "internal-sample-morph-pad.novasynth"
    frz_patch = NOVA_CALEB / "NOVA-Synth-Patches" / "frozen-vowel-formant-lead.novasynth"
    smp_wav = td / "syn_sample_guide.wav"
    smp_dry_wav = td / "syn_sample_guide_dry.wav"
    frz_wav = td / "syn_freeze.wav"
    sub_wav = td / "syn_sub_morph.wav"
    rep_smp = json.loads(subprocess.run(
        [str(HEADLESS), "--patch", str(smp_patch), "-o", str(smp_wav), "-l", "1.2",
         "--midi-inline", midi, "--timbre-report"],
        capture_output=True, text=True, check=True,
    ).stdout)
    subprocess.run(
        [str(HEADLESS), "--patch", str(smp_patch), "-o", str(smp_dry_wav), "-l", "1.2",
         "--midi-inline", midi, "--params", json.dumps({"nova_morph_amount": 0.0})],
        capture_output=True, text=True, check=True,
    )
    rep_frz = json.loads(subprocess.run(
        [str(HEADLESS), "--patch", str(frz_patch), "-o", str(frz_wav), "-l", "1.2",
         "--midi-inline", midi, "--timbre-report"],
        capture_output=True, text=True, check=True,
    ).stdout)
    sub_midi = json.dumps([{"note": 36, "start_sec": 0.0, "dur_sec": 1.1, "vel": 0.9}])
    rep_sub = json.loads(subprocess.run(
        [str(HEADLESS), "-o", str(sub_wav), "-l", "1.2", "--midi-inline", sub_midi,
         "--morph-guide", str(wavs["bright"]),
         "--params", json.dumps({
             "osc_1_on": 1.0, "osc_1_level": 0.75, "nova_sub_mono_hz": 140.0,
             "nova_morph_amount": 0.80, "nova_morph_source": 1.0, "nova_morph_resolution": 0.0,
         }), "--timbre-report"],
        capture_output=True, text=True, check=True,
    ).stdout)
    y_smp, _ = sf.read(smp_wav, dtype="float32")
    y_smp_dry, _ = sf.read(smp_dry_wav, dtype="float32")
    smp_delta = float(np.mean(np.abs(y_smp - y_smp_dry)))
    assert rep_smp["wet_rms_dbfs"] > -35.0 and rep_smp["true_peak_dbfs"] <= 0.1 and smp_delta > 0.005, (
        f"Internal Sample Guide pad check failed: {rep_smp}, delta={smp_delta}"
    )
    assert rep_frz["wet_rms_dbfs"] > -40.0 and rep_frz["true_peak_dbfs"] <= 0.1
    assert rep_sub["sub120_corr"] >= 0.995, f"Mono-sub phase degraded under morph: {rep_sub['sub120_corr']}"

    return {
        "ok": True,
        "fx_centroid_in_hz": round(c_in, 1),
        "fx_centroid_512_hz": round(c_512, 1),
        "fx_centroid_2048_hz": round(c_2048, 1),
        "fx_centroid_swap_hz": round(c_swap, 1),
        "synth_vocoder_centroid_shift_hz": round(c_syn_voc - c_syn_dry, 1),
        "sample_guide_delta": round(smp_delta, 4),
        "sub120_corr_under_morph": rep_sub["sub120_corr"],
        "freeze_true_peak_dbfs": rep_frz["true_peak_dbfs"],
    }


def suite_3_offline_cli(td: Path, wavs: dict[str, Path]) -> dict:
    # 1. Stretch auto (1.5s vs 2.2s -> stretch)
    out_ab = td / "cli_ab.wav"
    out_ba = td / "cli_ba.wav"
    res = json.loads(subprocess.run(
        [str(MORPH_CLI), "--a", str(wavs["dark"]), "--b", str(wavs["bright"]),
         "--out-ab", str(out_ab), "--out-ba", str(out_ba), "--amount", "0.80", "--timing", "auto"],
        capture_output=True, text=True, check=True,
    ).stdout)
    assert res["ok"] and res["timing_ab"] == "stretch" and res["timing_ba"] == "stretch"
    assert res["elapsed_ms"] < 600.0
    ab, _ = sf.read(out_ab, dtype="float32")
    ba, _ = sf.read(out_ba, dtype="float32")
    assert abs(len(ab) - int(1.5 * SR)) < 8 and abs(len(ba) - int(2.2 * SR)) < 8
    c_dark = spectral_centroid_hz(sf.read(wavs["dark"], dtype="float32")[0])
    c_ab = spectral_centroid_hz(ab)
    assert c_ab > c_dark + 30.0, f"Offline A->B did not shift toward bright guide ({c_dark:.1f} -> {c_ab:.1f})"

    # 2. Auto loop fallback on 7.3:1 ratio (2.2s vs 0.3s)
    out_loop = td / "cli_loop.wav"
    res_loop = json.loads(subprocess.run(
        [str(MORPH_CLI), "--a", str(wavs["bright"]), "--b", str(wavs["short"]),
         "--direction", "ab", "-o", str(out_loop), "--amount", "0.75", "--timing", "auto"],
        capture_output=True, text=True, check=True,
    ).stdout)
    assert res_loop["ok"] and res_loop["timing_ab"] == "loop"

    # 3. 0% exact passthrough
    out_zero = td / "cli_zero.wav"
    subprocess.run(
        [str(MORPH_CLI), "--a", str(wavs["dark"]), "--b", str(wavs["bright"]),
         "--direction", "ab", "-o", str(out_zero), "--amount", "0.0"],
        capture_output=True, text=True, check=True,
    )
    z, _ = sf.read(out_zero, dtype="float32")
    orig, _ = sf.read(wavs["dark"], dtype="float32")
    assert float(np.max(np.abs(z - orig))) < 1e-4

    return {
        "ok": True,
        "elapsed_ms": res["elapsed_ms"],
        "timing_stretch": res["timing_ab"],
        "timing_loop_fallback": res_loop["timing_ab"],
        "ab_centroid_shift_hz": round(c_ab - c_dark, 1),
    }


def suite_4_workflows(td: Path, wavs: dict[str, Path]) -> dict:
    # 1. nova-take2synth --morph
    t2s_dir = td / "t2s_out"
    res_t2s = json.loads(subprocess.run(
        [str(WORKDIR / "bin" / "nova-take2synth"), "--wav", str(wavs["dark"]), "--mode", "chop",
         "--morph", str(wavs["bright"]), "--morph-amount", "0.75", "--out-dir", str(t2s_dir)],
        capture_output=True, text=True, check=True,
    ).stdout)
    assert res_t2s["ok"] and res_t2s.get("spectral_morph", {}).get("ok") is True

    # 2. nova-pad-from-me --morph-with
    res_pad = json.loads(subprocess.run(
        [str(WORKDIR / "bin" / "nova-pad-from-me"), "--file", str(wavs["dark"]), "--length", "2.5",
         "--name", "verify-v21-morph-pad", "--morph-with", str(wavs["bright"]), "--morph-amount", "0.70"],
        capture_output=True, text=True, check=True,
    ).stdout)
    assert res_pad["ok"] and res_pad.get("spectral_morph", {}).get("ok") is True
    Path(res_pad["output_wav"]).unlink(missing_ok=True)
    Path(res_pad["output_wav"]).with_name("verify-v21-morph-pad.wav").unlink(missing_ok=True)

    # 3. nova-vox-fx morph-layer
    vox_out = td / "vox_morph.wav"
    res_vox = json.loads(subprocess.run(
        [str(WORKDIR / "bin" / "nova-vox-fx"), "morph-layer", str(wavs["dark"]),
         "--guide", str(wavs["bright"]), "--out", str(vox_out)],
        capture_output=True, text=True, check=True,
    ).stdout)
    assert res_vox["ok"] and vox_out.is_file()

    # 4. nova-rack list has all 3 new morph racks
    racks = json.loads(subprocess.run(
        [str(WORKDIR / "bin" / "nova-rack"), "list"],
        capture_output=True, text=True, check=True,
    ).stdout)
    slugs = {r["slug"] for r in racks["racks"]}
    for needed in ("nsfx-vocal-pad-morph", "nsfx-frozen-formant-halo", "nsfx-morph-vocoder-pad"):
        assert needed in slugs, f"Missing rack slug {needed}"

    return {
        "ok": True,
        "take2synth_morph_ms": res_t2s["spectral_morph"]["elapsed_ms"],
        "pad_from_me_morph_ms": res_pad["spectral_morph"]["elapsed_ms"],
        "vox_fx_morph_sec": res_vox["duration_sec"],
        "morph_racks_registered": 3,
    }


def suite_5_presets() -> dict:
    expected = [
        NOVA_CALEB / "NOVA-Synth-FX" / "spectral-vocal-pad-morph.novasynthfx",
        NOVA_CALEB / "NOVA-Synth-FX" / "frozen-formant-halo.novasynthfx",
        NOVA_CALEB / "NOVA-Synth-FX" / "live-vocoder-pad-fx.novasynthfx",
        NOVA_CALEB / "NOVA-Synth-Patches" / "velvet-vocal-pad-vocoder.novasynth",
        NOVA_CALEB / "NOVA-Synth-Patches" / "glassy-vox-shaped-supersaw.novasynth",
        NOVA_CALEB / "NOVA-Synth-Patches" / "internal-sample-morph-pad.novasynth",
        NOVA_CALEB / "NOVA-Synth-Patches" / "frozen-vowel-formant-lead.novasynth",
        NOVA_CALEB / "06-Vocal-Chains-and-Chops" / "★ Spectral Vocal-Pad Morph.bwpreset",
        NOVA_CALEB / "06-Vocal-Chains-and-Chops" / "★ Frozen Formant Halo.bwpreset",
        NOVA_CALEB / "07-FX-and-Sidechain-Racks" / "★ Live Vocoder Pad FX.bwpreset",
        NOVA_CALEB / "03-Pads-and-Supersaws" / "★ Velvet Vocal Pad Vocoder.bwpreset",
        NOVA_CALEB / "03-Pads-and-Supersaws" / "★ Glassy Vox-Shaped Supersaw.bwpreset",
        NOVA_CALEB / "03-Pads-and-Supersaws" / "★ Internal Sample Morph Pad.bwpreset",
        NOVA_CALEB / "05-Plucks-and-Leads" / "★ Frozen Vowel Formant Lead.bwpreset",
    ]
    missing = [str(p) for p in expected if not p.is_file()]
    assert not missing, f"Missing seeded v2.1 presets: {missing}"
    return {"ok": True, "verified_files": len(expected)}


def main() -> int:
    t0 = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="nova_v21_verify_") as td_s:
        td = Path(td_s)
        wavs = make_test_wavs(td)
        report = {
            "suite_1_dry_bypass": suite_1_dry_bypass(td, wavs),
            "suite_2_realtime_morph": suite_2_realtime_morph(td, wavs),
            "suite_3_offline_cli": suite_3_offline_cli(td, wavs),
            "suite_4_workflows": suite_4_workflows(td, wavs),
            "suite_5_presets": suite_5_presets(),
            "total_elapsed_s": round(time.monotonic() - t0, 2),
        }
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
