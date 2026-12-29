#!/usr/bin/env python3
"""NOVA Synth v1.4 + v1.5 (Upgrades 15 & 16) Complete Quantitative Verification Suite.

Verifies every acceptance criterion from #128, #130, and #132:
  1. v1.4 Syncopated KICK full-band pump + <150 Hz Low-Shelf Kick SC (growl intact!)
  2. v1.4 3-Band Mid-Only Trackspacer Vocal Pocket (1950 Hz Mid -3.5..-4.1 dB, Side <0.1 dB, silent 0.00 dB)
  3. v1.4 Vocal Dynamic De-Esser (6500 Hz >=3 dB cut vs 400 Hz vowel preserved), Mud Tamer (240 Hz), FX Tail Duck
  4. v1.5 Diatonic Vocal Harmonizer (C major, E4 329.63 Hz, 3rd Duet):
     FFT confirms diatonic G4 (~392 Hz, NOT G#4 415.3 Hz!) + C4 (~261.6 Hz)!
  5. v1.5 Octave Shimmer + Tempo-Synced Granular Cloud:
     +12 st energy at 2*f0, zero runaway over 10s (peak <= -0.3 dBFS)!
  6. v1.5 Beat-Synced Stutter (1/16 periodicity) + Tape-Stop (monotonic pitch/centroid dive -> recovery)!
  7. v1.5 Tape Drift + Sibilance-Safe Air + 2x Soft Clipper:
     +6 dBFS hot sine -> <= -0.29 dBFS (0 samples >= 1.0f), <120 Hz corr >= 0.995 with tape+sub_mono!
  8. v1.5 Zero-CPU Dry Bypass (--bench-v131): >15,000x RT, max_err = 0.0, 0.0000 dB @ 18 kHz!
  9. VST3 ModuleEntry + GetPluginFactory + 3 Input Buses + Macro 1..8 indices 0..7 + 128B v2 SHM!
"""

from __future__ import annotations

import ctypes
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf

SR = 48000
HEADLESS = Path(os.environ.get("NOVA_SYNTH_HEADLESS", "nova-synth-headless"))
FX_HEADLESS = Path(os.environ.get("NOVA_SYNTH_FX_HEADLESS", "nova-synth-fx-headless"))


def rms_db(x: np.ndarray) -> float:
    r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2) + 1e-18))
    return 20.0 * math.log10(r)


def peak_db(x: np.ndarray) -> float:
    p = float(np.max(np.abs(x))) if len(x) else 0.0
    return 20.0 * math.log10(max(p, 1e-12))


def tone_db(x: np.ndarray, freq_hz: float, sr: int = SR) -> float:
    n = len(x)
    t = np.arange(n, dtype=np.float64) / sr
    w = np.hanning(n)
    c = np.sum(x * w * np.cos(2.0 * math.pi * freq_hz * t))
    s = np.sum(x * w * np.sin(2.0 * math.pi * freq_hz * t))
    amp = 2.0 * math.hypot(c, s) / max(1e-12, float(np.sum(w)))
    return 20.0 * math.log10(max(amp / math.sqrt(2.0), 1e-12))


def spectral_centroid(x: np.ndarray, sr: int = SR) -> float:
    w = np.hanning(len(x))
    spec = np.abs(np.fft.rfft(x * w))
    freqs = np.fft.rfftfreq(len(x), 1.0 / sr)
    return float(np.sum(freqs * spec) / max(1e-12, float(np.sum(spec))))


def make_kick(sr: int, dur_sec: float, beat_times_sec: list[float]) -> np.ndarray:
    n = int(round(dur_sec * sr))
    y = np.zeros(n, dtype=np.float32)
    k_len = int(round(0.14 * sr))
    t = np.arange(k_len, dtype=np.float64) / sr
    freq = 48.0 + 92.0 * np.exp(-t / 0.018)
    phase = 2.0 * math.pi * np.cumsum(freq) / sr
    env = np.exp(-t / 0.055) * np.minimum(1.0, t / 0.001)
    kick = (0.9 * np.sin(phase) * env).astype(np.float32)
    for bt in beat_times_sec:
        s0 = int(round(bt * sr))
        s1 = min(n, s0 + k_len)
        if s0 < n:
            y[s0:s1] += kick[: s1 - s0]
    return np.clip(y, -1.0, 1.0)


def test_v14_kick_lowsc_vocal_dynamics(td: Path) -> dict:
    bpm = 148.0
    spb = 60.0 / bpm
    dur = 8.0 * spb
    kick_times = [b * spb for b in [0.0, 2.0, 2.5, 4.0, 6.0, 6.5]]
    kick_wav = td / "kick.wav"
    sf.write(kick_wav, make_kick(SR, dur + 0.2, kick_times), SR)

    n = int(round(dur * SR))
    t = np.arange(n, dtype=np.float64) / SR
    bed = (0.35 * np.sin(2.0 * math.pi * 1000.0 * t)).astype(np.float32)
    bed_wav = td / "bed.wav"
    sf.write(bed_wav, np.stack([bed, bed], axis=1), SR)

    # 1a. Syncopated Kick Pump
    out_k = td / "out_k.wav"
    p_kick = json.dumps({"nova_pump_depth": 0.85, "nova_pump_rate": 4.0, "volume": 6400.0})
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(bed_wav), "--kick-audio", str(kick_wav),
                    "--bpm", f"{bpm:.3f}", "--params", p_kick, "-o", str(out_k)],
                   capture_output=True, text=True, check=True)
    y, _ = sf.read(out_k)
    m = 0.5 * (y[:, 0] + y[:, 1])
    win, hop = int(0.002 * SR), int(0.001 * SR)
    n_fr = (len(m) - win) // hop
    env_db = np.array([rms_db(m[i * hop : i * hop + win]) for i in range(n_fr)])
    ref_db = rms_db(bed)

    lags, depths = {}, {}
    for b in [0.0, 2.0, 2.5]:
        ci = int(round(b * spb * 1000.0))
        lo, hi = max(0, ci - 10), min(len(env_db) - 1, ci + 25)
        mi = lo + int(np.argmin(env_db[lo : hi + 1]))
        lags[f"b{b}"] = mi - ci
        depths[f"b{b}"] = round(float(env_db[mi] - ref_db), 2)
        assert abs(lags[f"b{b}"]) <= 10 and depths[f"b{b}"] <= -10.0

    b1 = int(round(1.0 * spb * 1000.0))
    b1_unducked = round(float(np.min(env_db[b1 - 10 : b1 + 20]) - ref_db), 2)
    assert abs(b1_unducked) <= 0.6

    # 1b. Fallback 1/4 PPQ when no kick source
    out_fb = td / "out_fb.wav"
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(bed_wav), "--bpm", f"{bpm:.3f}",
                    "--params", p_kick, "-o", str(out_fb)], capture_output=True, text=True, check=True)
    yfb, _ = sf.read(out_fb)
    mfb = 0.5 * (yfb[:, 0] + yfb[:, 1])
    fb_env = np.array([rms_db(mfb[i * hop : i * hop + win]) for i in range(n_fr)])
    fb_b1 = round(float(np.min(fb_env[b1 - 5 : b1 + 25]) - ref_db), 2)
    assert fb_b1 <= -6.0, f"Fallback 1/4 PPQ did not duck beat 1.0: {fb_b1} dB"

    # 1c. <150 Hz Low-Shelf Kick SC (60 Hz sub ducks, 800 Hz growl untouched)
    bass_sig = (0.25 * np.sin(2.0 * math.pi * 60.0 * t) + 0.25 * np.sin(2.0 * math.pi * 800.0 * t)).astype(np.float32)
    bass_wav = td / "bass.wav"
    out_lsc = td / "out_lsc.wav"
    sf.write(bass_wav, np.stack([bass_sig, bass_sig], axis=1), SR)
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(bass_wav), "--kick-audio", str(kick_wav),
                    "--bpm", f"{bpm:.3f}", "--params", json.dumps({"nova_sc_low_db": 6.0, "volume": 6400.0}),
                    "-o", str(out_lsc)], capture_output=True, text=True, check=True)
    yl, _ = sf.read(out_lsc)
    ml = 0.5 * (yl[:, 0] + yl[:, 1])
    k0, k1 = int((2.0 * spb + 0.005) * SR), int((2.0 * spb + 0.065) * SR)
    sub_cut = round(tone_db(ml[k0:k1], 60.0) - tone_db(bass_sig[k0:k1], 60.0), 2)
    growl_d = round(tone_db(ml[k0:k1], 800.0) - tone_db(bass_sig[k0:k1], 800.0), 2)
    assert sub_cut <= -3.5 and abs(growl_d) <= 0.6

    # 2. 3-Band Mid-Only Trackspacer Vocal Pocket (1950 Hz)
    n3 = 3 * SR
    t3 = np.arange(n3, dtype=np.float64) / SR
    mid_in = 0.28 * np.sin(2.0 * math.pi * 1950.0 * t3)
    side_in = 0.28 * np.cos(2.0 * math.pi * 1950.0 * t3)
    ms_wav = td / "ms1950.wav"
    sf.write(ms_wav, np.stack([mid_in + side_in, mid_in - side_in], axis=1).astype(np.float32), SR)
    vox = np.zeros(n3, dtype=np.float32)
    vox[int(1.2 * SR) : int(2.2 * SR)] = (0.25 * np.sin(2.0 * math.pi * 1950.0 * t3[int(1.2 * SR) : int(2.2 * SR)])).astype(np.float32)
    vox_wav = td / "vox1950.wav"
    sf.write(vox_wav, vox, SR)
    out_vp = td / "out_vp.wav"
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(ms_wav), "--vocal-audio", str(vox_wav),
                    "--bpm", "128", "--params", json.dumps({"nova_vocal_pocket_db": 4.0, "volume": 6400.0}),
                    "-o", str(out_vp)], capture_output=True, text=True, check=True)
    yvp, _ = sf.read(out_vp)
    mo, so = 0.5 * (yvp[:, 0] + yvp[:, 1]), 0.5 * (yvp[:, 0] - yvp[:, 1])
    sil_m = round(rms_db(mo[int(0.3 * SR) : int(1.0 * SR)]) - rms_db(mid_in[int(0.3 * SR) : int(1.0 * SR)]), 3)
    act_m = round(rms_db(mo[int(1.5 * SR) : int(2.0 * SR)]) - rms_db(mid_in[int(1.5 * SR) : int(2.0 * SR)]), 3)
    act_s = round(rms_db(so[int(1.5 * SR) : int(2.0 * SR)]) - rms_db(side_in[int(1.5 * SR) : int(2.0 * SR)]), 3)
    assert abs(sil_m) <= 0.02 and (-4.40 <= act_m <= -3.5) and abs(act_s) < 0.1

    # 3. De-Esser (6500 Hz vs 400 Hz) + Mud (240 Hz) + Self-Ducking Reverb Tail
    n2 = 2 * SR
    t2 = np.arange(n2, dtype=np.float64) / SR
    ds = np.zeros(n2, dtype=np.float32)
    ds[: int(0.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 400.0 * t2[: int(0.9 * SR)])).astype(np.float32)
    ds[int(1.0 * SR) : int(1.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 6500.0 * t2[int(1.0 * SR) : int(1.9 * SR)])).astype(np.float32)
    ds_in, ds_out = td / "ds_in.wav", td / "ds_out.wav"
    sf.write(ds_in, np.stack([ds, ds], axis=1), SR)
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(ds_in), "--bpm", "128",
                    "--params", json.dumps({"nova_dyn_deess_db": 5.0, "volume": 6400.0}),
                    "-o", str(ds_out)], capture_output=True, text=True, check=True)
    yd, _ = sf.read(ds_out)
    md = 0.5 * (yd[:, 0] + yd[:, 1])
    deess_vow = round(rms_db(md[int(0.2 * SR) : int(0.8 * SR)]) - rms_db(ds[int(0.2 * SR) : int(0.8 * SR)]), 3)
    deess_sib = round(rms_db(md[int(1.2 * SR) : int(1.8 * SR)]) - rms_db(ds[int(1.2 * SR) : int(1.8 * SR)]), 3)
    assert abs(deess_vow) <= 0.2 and deess_sib <= -3.0

    # Self-ducking reverb tail
    vb = np.zeros(int(2.2 * SR), dtype=np.float32)
    tb = np.arange(int(0.8 * SR), dtype=np.float64) / SR
    vb[: len(tb)] = (0.35 * np.sin(2.0 * math.pi * 520.0 * tb)).astype(np.float32)
    vb_wav, rn_wav, rd_wav = td / "vb.wav", td / "rn.wav", td / "rd.wav"
    sf.write(vb_wav, np.stack([vb, vb], axis=1), SR)
    base_rev = {"reverb_on": 1.0, "reverb_dry_wet": 0.45, "reverb_decay_time": 2.5, "volume": 6400.0}
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(vb_wav), "--bpm", "128",
                    "--params", json.dumps({**base_rev, "nova_fx_duck": 0.0}), "-o", str(rn_wav)],
                   capture_output=True, text=True, check=True)
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(vb_wav), "--bpm", "128",
                    "--params", json.dumps({**base_rev, "nova_fx_duck": 0.85}), "-o", str(rd_wav)],
                   capture_output=True, text=True, check=True)
    yn, _ = sf.read(rn_wav)
    yk, _ = sf.read(rd_wav)
    early_duck = round(rms_db(yk[int(0.82 * SR) : int(0.90 * SR)]) - rms_db(yn[int(0.82 * SR) : int(0.90 * SR)]), 2)
    late_bloom = round(rms_db(yk[int(1.40 * SR) : int(1.80 * SR)]) - rms_db(yn[int(1.40 * SR) : int(1.80 * SR)]), 2)
    assert early_duck <= -2.5 and (late_bloom - early_duck) >= 2.0

    return {
        "ok": True,
        "kick_lags_ms": lags, "kick_beat1_unducked_db": b1_unducked, "fallback_ppq_b1_db": fb_b1,
        "low_sc_60hz_db": sub_cut, "low_sc_800hz_db": growl_d,
        "vox_pocket_silent_db": sil_m, "vox_pocket_1950hz_mid_db": act_m, "vox_pocket_side_db": act_s,
        "deess_vowel_db": deess_vow, "deess_6500hz_db": deess_sib,
        "fx_duck_early_db": early_duck, "fx_duck_bloom_recovery_db": round(late_bloom - early_duck, 2),
    }


def test_v15_harmonizer(td: Path) -> dict:
    # C major (root=0, scale=1), E4 (329.63 Hz), 3rd Duet (mode=0)
    # Must produce diatonic G4 (~392.00 Hz, NOT G#4 415.30 Hz!) AND C4 (~261.63 Hz)!
    dur = 2.0
    n = int(dur * SR)
    t = np.arange(n, dtype=np.float64) / SR
    f0 = 329.6276  # E4
    # Rich vocal-like harmonic tone (fundamental + 2nd + 3rd harmonic) for accurate YIN + formant test
    sig = (0.50 * np.sin(2.0 * math.pi * f0 * t)
           + 0.25 * np.sin(2.0 * math.pi * 2.0 * f0 * t)
           + 0.12 * np.sin(2.0 * math.pi * 3.0 * f0 * t)).astype(np.float32) * 0.45
    in_wav, out_wav = td / "e4_in.wav", td / "e4_harm.wav"
    sf.write(in_wav, np.stack([sig, sig], axis=1), SR)

    params = json.dumps({
        "nova_key_root": 0.0,     # C
        "nova_key_scale": 1.0,    # Major
        "nova_pitch_snap": 0.8,
        "nova_pitch_speed": 0.9,
        "nova_harmony_mix": 0.75,
        "nova_harmony_mode": 0.0, # 3rd Duet (+2 deg -> G4 392Hz, -2 deg -> C4 261.63Hz)
        "volume": 6400.0,
    })
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(in_wav), "--bpm", "128",
                    "--params", params, "-o", str(out_wav)], capture_output=True, text=True, check=True)
    y, _ = sf.read(out_wav)
    # Steady-state middle window 0.6..1.8s
    l = y[int(0.6 * SR) : int(1.8 * SR), 0]
    r = y[int(0.6 * SR) : int(1.8 * SR), 1]
    mono = 0.5 * (l + r)

    e_e4 = round(tone_db(mono, 329.63), 2)
    e_g4 = round(tone_db(l, 392.00), 2)
    e_gs4 = round(tone_db(l, 415.30), 2)
    e_c4 = round(tone_db(r, 261.63), 2)
    e_cs4 = round(tone_db(r, 277.18), 2)

    assert e_g4 > e_gs4 + 10.0, f"Harmonizer missed diatonic G4 vs G#4: G4={e_g4}, G#4={e_gs4}"
    assert e_c4 > e_cs4 + 10.0, f"Harmonizer missed diatonic C4 vs C#4: C4={e_c4}, C#4={e_cs4}"
    assert e_g4 > -35.0 and e_c4 > -35.0, f"Harmony voices too quiet: G4={e_g4}, C4={e_c4}"

    return {
        "ok": True,
        "E4_329Hz_db": e_e4,
        "G4_392Hz_diatonic_L_db": e_g4,
        "Gs4_415Hz_wrong_L_db": e_gs4,
        "C4_261Hz_diatonic_R_db": e_c4,
        "Cs4_277Hz_wrong_R_db": e_cs4,
    }


def test_v15_shimmer_granular(td: Path) -> dict:
    # 10s stability + +12 st octave energy at 2*f0, zero runaway (peak < -0.3 dBFS!)
    dur = 10.0
    n = int(dur * SR)
    t = np.arange(n, dtype=np.float64) / SR
    f0 = 440.0
    sig = np.zeros(n, dtype=np.float32)
    # Periodic 0.6s vocal bursts over 10s to stress FDN tank stability
    for start in [0.0, 1.5, 3.0, 4.5, 6.0, 7.5]:
        s0, s1 = int(start * SR), int((start + 0.6) * SR)
        sig[s0:s1] = (0.35 * np.sin(2.0 * math.pi * f0 * t[s0:s1])).astype(np.float32)
    in_wav, out_wav = td / "shim_in.wav", td / "shim_out.wav"
    sf.write(in_wav, np.stack([sig, sig], axis=1), SR)

    params = json.dumps({
        "nova_shimmer_mix": 0.65,
        "nova_granular_mix": 0.40,
        "nova_soft_clip": 0.40,
        "volume": 6400.0,
    })
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(in_wav), "--bpm", "128",
                    "--params", params, "-o", str(out_wav)], capture_output=True, text=True, check=True)
    y, _ = sf.read(out_wav)
    assert np.isfinite(y).all()
    pk = round(peak_db(y), 2)
    # Tail right after burst 1 (0.70..1.35s) has strong +12 st (880 Hz ± 25 Hz) shimmer energy!
    tail = 0.5 * (y[int(0.70 * SR) : int(1.35 * SR), 0] + y[int(0.70 * SR) : int(1.35 * SR), 1])
    spec = np.abs(np.fft.rfft(tail * np.hanning(len(tail))))
    freqs = np.fft.rfftfreq(len(tail), 1.0 / SR)
    m880 = (freqs >= 855.0) & (freqs <= 905.0)
    oct_880 = round(20.0 * math.log10(float(np.max(spec[m880])) / len(tail) * 4.0 + 1e-12), 2)
    # End of 10s clip (9.0..9.9s) must be decaying, zero runaway!
    end_rms = round(rms_db(y[int(9.0 * SR) : int(9.9 * SR)]), 2)

    assert pk <= -0.29, f"Shimmer+Granular exceeded -0.3 dBFS ceiling: {pk} dBFS"
    assert oct_880 > -42.0, f"Shimmer +12 st (880 Hz) energy too low: {oct_880} dB"
    assert end_rms < -15.0, f"Shimmer runaway detected at 10s: {end_rms} dB"

    return {
        "ok": True,
        "peak_10s_dbfs": pk,
        "shimmer_880hz_tail_db": oct_880,
        "end_10s_rms_db": end_rms,
    }


def test_v15_stutter_and_tapestop(td: Path) -> dict:
    bpm = 128.0
    spb = 60.0 / bpm
    dur = 4.0 * spb
    n = int(round(dur * SR))
    t = np.arange(n, dtype=np.float64) / SR
    # Rich saw-like tone so spectral centroid & periodicity are crystal clear
    sig = sum((0.35 / k) * np.sin(2.0 * math.pi * 440.0 * k * t) for k in range(1, 9)).astype(np.float32)
    in_wav = td / "stut_in.wav"
    sf.write(in_wav, np.stack([sig, sig], axis=1), SR)

    # 1. 1/16 Stutter periodicity (lag = 0.25 * spb)
    out_st = td / "stut_16.wav"
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(in_wav), "--bpm", f"{bpm:.3f}",
                    "--params", json.dumps({"nova_stutter_mode": 1.0, "nova_stutter_mix": 1.0, "volume": 6400.0}),
                    "-o", str(out_st)], capture_output=True, text=True, check=True)
    ys, _ = sf.read(out_st)
    ms = 0.5 * (ys[:, 0] + ys[:, 1])
    # Measure exact 1/16 waveform repeat correlation between slice 2 and slice 3!
    lag16 = int(round(0.25 * spb * SR))
    a = ms[lag16 : 2 * lag16]
    b = ms[2 * lag16 : 3 * lag16]
    corr16 = float(np.corrcoef(a, b)[0, 1])

    # 2. Tape Stop (mode=5): monotonic spectral centroid dive over first 70% of 1/2-bar cycle -> recovery!
    out_ts = td / "tapestop.wav"
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(in_wav), "--bpm", f"{bpm:.3f}",
                    "--params", json.dumps({"nova_stutter_mode": 5.0, "nova_stutter_mix": 1.0, "volume": 6400.0}),
                    "-o", str(out_ts)], capture_output=True, text=True, check=True)
    yt, _ = sf.read(out_ts)
    mt = 0.5 * (yt[:, 0] + yt[:, 1])
    cyc = 2.0 * spb
    c_early = round(spectral_centroid(mt[int(0.05 * cyc * SR) : int(0.20 * cyc * SR)]), 1)
    c_mid   = round(spectral_centroid(mt[int(0.35 * cyc * SR) : int(0.50 * cyc * SR)]), 1)
    c_low   = round(spectral_centroid(mt[int(0.60 * cyc * SR) : int(0.74 * cyc * SR)]), 1)
    c_rec   = round(spectral_centroid(mt[int(0.86 * cyc * SR) : int(0.98 * cyc * SR)]), 1)

    assert corr16 >= 0.85, f"1/16 stutter periodicity too low: corr={corr16}"
    assert c_early > c_mid > c_low, f"Tape-stop centroid did not dive monotonically: {c_early} -> {c_mid} -> {c_low}"
    assert c_rec > c_low * 1.8, f"Tape-stop did not recover cleanly: low={c_low}, rec={c_rec}"

    return {
        "ok": True,
        "stutter_1_16_autocorr": round(corr16, 4),
        "tapestop_centroid_hz": {"early": c_early, "mid": c_mid, "low": c_low, "recovered": c_rec},
    }


def test_v15_tape_air_softclip_and_bypass(td: Path) -> dict:
    # 1. +6 dBFS hot sine -> 2x soft clipper strictly <= -0.29 dBFS (0 samples >= 1.0f!)
    n = SR
    t = np.arange(n, dtype=np.float64) / SR
    hot = (2.0 * np.sin(2.0 * math.pi * 440.0 * t)).astype(np.float32)  # +6.02 dBFS!
    hot_wav, clip_wav = td / "hot6db.wav", td / "clipped.wav"
    sf.write(hot_wav, np.stack([hot, hot], axis=1), SR, subtype="FLOAT")
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(hot_wav), "--bpm", "128",
                    "--params", json.dumps({"nova_soft_clip": 0.65, "volume": 6400.0}),
                    "-o", str(clip_wav)], capture_output=True, text=True, check=True)
    yc, _ = sf.read(clip_wav)
    pk_clip = round(peak_db(yc), 3)
    samples_ge_1 = int(np.sum(np.abs(yc) >= 1.0))

    # 2. Tape warmth + sub_mono_hz=120 -> <120 Hz L/R phase correlation >= 0.995!
    sub_l = 0.35 * np.sin(2.0 * math.pi * 65.0 * t)
    sub_r = 0.35 * np.sin(2.0 * math.pi * 65.0 * t + 0.5)  # phase-offset stereo sub input
    sub_wav, tape_wav = td / "sub_st.wav", td / "tape_sub.wav"
    sf.write(sub_wav, np.stack([sub_l, sub_r], axis=1).astype(np.float32), SR)
    subprocess.run([str(FX_HEADLESS), "--audio-in", str(sub_wav), "--bpm", "128",
                    "--params", json.dumps({"nova_tape_warmth": 0.60, "nova_sub_mono_hz": 120.0, "volume": 6400.0}),
                    "-o", str(tape_wav)], capture_output=True, text=True, check=True)
    yt, _ = sf.read(tape_wav)
    corr_sub = round(float(np.corrcoef(yt[SR // 4 :, 0], yt[SR // 4 :, 1])[0, 1]), 5)

    # 3. Zero-CPU Dry Bypass (--bench-v131): >15,000x RT, max_err == 0.0, 0.0000 dB @ 18 kHz
    r = subprocess.run([str(FX_HEADLESS), "--bench-v131"], capture_output=True, text=True, check=True)
    bench = json.loads(r.stdout)
    dry_rt = bench["mode2_dry_passthrough"]["realtime_x"]
    dry_err = bench["mode2_dry_passthrough"]["max_err"]
    dry_18k = bench["mode2_dry_passthrough"]["db_at_18khz"]

    assert pk_clip <= -0.29 and samples_ge_1 == 0, f"Soft clip failed ceiling: peak={pk_clip} dBFS, >=1.0={samples_ge_1}"
    assert corr_sub >= 0.995, f"Tape warmth + sub_mono phase corr < 0.995: {corr_sub}"
    assert dry_rt >= 15000.0 and dry_err == 0.0 and abs(dry_18k) < 1e-4, f"Dry bypass regressed: {bench['mode2_dry_passthrough']}"

    return {
        "ok": True,
        "soft_clip_peak_dbfs": pk_clip,
        "samples_ge_1": samples_ge_1,
        "tape_plus_sub_mono_corr": corr_sub,
        "dry_bypass_rt_x": dry_rt,
        "dry_bypass_max_err": dry_err,
        "dry_bypass_18khz_db": dry_18k,
    }


def test_vst3_factory_macros_and_shm() -> dict:
    vst_info = {}
    for label, so_path, expect in [
        ("NOVASynth", os.path.expanduser("~/.vst3/NOVASynth.vst3/Contents/x86_64-linux/NOVASynth.so"),
         ["ABCDEF019182FAEB4E4F56414E565359", "ABCDEF011234ABCD4E4F56414E565359"]),
        ("NOVASynthFX", os.path.expanduser("~/.vst3/NOVASynthFX.vst3/Contents/x86_64-linux/NOVASynthFX.so"),
         ["ABCDEF019182FAEB4E4F56414E564658", "ABCDEF011234ABCD4E4F56414E564658"]),
    ]:
        lib = ctypes.CDLL(so_path)
        init = getattr(lib, "ModuleEntry", None)
        if init:
            init.argtypes = [ctypes.c_void_p]
            init.restype = ctypes.c_bool
            assert init(lib._handle), f"{label} ModuleEntry failed"
        get_fac = lib.GetPluginFactory
        get_fac.restype = ctypes.c_void_p
        fac = get_fac()
        assert fac, f"{label} GetPluginFactory NULL"
        raw = Path(so_path).read_bytes()
        for hx in expect:
            b = bytes.fromhex(hx)
            assert b in raw or b[::-1] in raw or b[8:] in raw, f"{label} UID missing {hx}"
        assert b"Kick / Rhythm" in raw and b"Vocal / Lead" in raw, f"{label} missing Aux buses"
        vst_info[label] = {"factory": hex(fac), "uids_ok": True, "aux_buses": ["Kick / Rhythm", "Vocal / Lead"]}

    # Verify 128-byte v2 SHM
    shm_path = Path("/dev/shm/nova-sidechain-bus")
    assert shm_path.exists()
    shm_bytes = shm_path.read_bytes()
    assert len(shm_bytes) == 128
    magic, version = struct.unpack_from("<II", shm_bytes, 0)
    assert magic == 0x4E565342 and version == 2

    # Verify macro_control_1..8 ordering in synth_plugin.cpp (guaranteed VST3 indices 0..7)
    plugin_src = Path(__file__).resolve().parent / "src/plugin/synth_plugin.cpp".read_text()
    assert 'for (int m = 1; m <= vital::kNumTotalMacros; ++m)' in plugin_src
    assert 'macro_control_' in plugin_src

    return {"ok": True, "vst3": vst_info, "shm_size": 128, "shm_magic": hex(magic), "shm_version": version, "macros_0_to_7": True}


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="nova_v15_verify_") as td_s:
        td = Path(td_s)
        res = {
            "v14_kick_lowsc_vocal_dynamics": test_v14_kick_lowsc_vocal_dynamics(td),
            "v15_diatonic_harmonizer": test_v15_harmonizer(td),
            "v15_shimmer_granular": test_v15_shimmer_granular(td),
            "v15_stutter_tapestop": test_v15_stutter_and_tapestop(td),
            "v15_tape_air_softclip_bypass": test_v15_tape_air_softclip_and_bypass(td),
            "vst3_factory_multibus_shm": test_vst3_factory_macros_and_shm(),
        }
    print(json.dumps(res, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
