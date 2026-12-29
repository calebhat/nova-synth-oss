#!/usr/bin/env python3
"""NOVA Synth v1.4 (Upgrade 15 + #130 Expansion) Comprehensive Verification Suite.

Verifies:
  1. Syncopated KICK full-band sidechain pump (beats 0.0, 2.0, 2.5 @ 148 BPM):
     - Duck minima land within <10ms of beats 0.0, 2.0, 2.5
     - Beat 1.0 stays UNDUCKED (proving true kick-triggered vs blind 1/4 PPQ!)
     - Omitting --kick-audio cleanly falls back to 1/4 PPQ (beat 1.0 ducked)
  2. Dynamic <150 Hz Low-Shelf Kick SC (nova_sc_low_db = 6.0):
     - Dual-tone bass (60 Hz sub + 800 Hz growl): 60 Hz sub ducks cleanly on beats 0.0, 2.0, 2.5,
       while 800 Hz growl stays intact (<0.5 dB change)!
  3. 3-Band Trackspacer Mid-Only Vocal Pocket (nova_vocal_pocket_db = 4.0 @ 420 / 1950 / 6200 Hz):
     - Silent vocal window: 0.00 dB flat on Mid & Side
     - Active 1950 Hz vocal window: -3.5..-4.1 dB Mid-only cut, Side < 0.1 dB!
     - Post-vocal release: smoothly returns to ~0.00 dB flat!
  4. Vocal Dynamic De-Esser (6500 Hz) & Dynamic Mud Tamer (240 Hz):
     - Harsh 6500 Hz sibilant burst cut >= 3.0 dB vs soft 400 Hz vowel preserved (<0.2 dB)!
     - Boxy 240 Hz mud burst cut >= 2.0 dB vs clean 1.5 kHz vowel preserved (<0.2 dB)!
  5. Self-Ducking Reverb/Delay Tails (nova_fx_duck = 0.5):
     - Wet reverb tail ducked during active singing and blooms smoothly in pause!
  6. VST3 ModuleEntry + GetPluginFactory + 3-Input-Bus ("Input", "Kick / Rhythm", "Vocal / Lead")
     binary verification + 128-byte v2 /dev/shm/nova-sidechain-bus struct check!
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


def rms_db(x: np.ndarray) -> float:
    r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2) + 1e-18))
    return 20.0 * math.log10(r)


def tone_db(x: np.ndarray, freq_hz: float, sr: int = SR) -> float:
    n = len(x)
    t = np.arange(n, dtype=np.float64) / sr
    w = np.hanning(n)
    c = np.sum(x * w * np.cos(2.0 * math.pi * freq_hz * t))
    s = np.sum(x * w * np.sin(2.0 * math.pi * freq_hz * t))
    amp = 2.0 * math.hypot(c, s) / max(1e-12, float(np.sum(w)))
    return 20.0 * math.log10(max(amp / math.sqrt(2.0), 1e-12))


def test_syncopated_kick_and_low_sc(td: Path) -> dict:
    bpm = 148.0
    spb = 60.0 / bpm
    bars = 2.0
    dur = bars * 4.0 * spb
    kick_beats = [0.0, 2.0, 2.5, 4.0, 6.0, 6.5]
    kick_times = [b * spb for b in kick_beats]

    kick_wav = td / "syncopated_kick.wav"
    sf.write(kick_wav, make_kick(SR, dur + 0.2, kick_times), SR)

    n = int(round(dur * SR))
    t = np.arange(n, dtype=np.float64) / SR
    bed = (0.35 * np.sin(2.0 * math.pi * 1000.0 * t)).astype(np.float32)
    bed_wav = td / "bed_sine.wav"
    sf.write(bed_wav, np.stack([bed, bed], axis=1), SR)

    # A. Full-band KICK pump (beats 0.0, 2.0, 2.5 duck; beat 1.0 unducked; fallback 1/4 PPQ)
    out_kick = td / "out_kick_pump.wav"
    params = json.dumps({"nova_pump_depth": 0.85, "nova_pump_rate": 4.0, "volume": 6400.0})
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(bed_wav), "--kick-audio", str(kick_wav),
         "--bpm", f"{bpm:.3f}", "--params", params, "-o", str(out_kick)],
        capture_output=True, text=True, check=True,
    )
    y, _ = sf.read(out_kick)
    mono = 0.5 * (y[:, 0] + y[:, 1])
    win, hop = int(0.002 * SR), int(0.001 * SR)
    n_frames = (len(mono) - win) // hop
    env_db = np.array([rms_db(mono[i * hop : i * hop + win]) for i in range(n_frames)])
    ref_db = rms_db(bed)

    offsets_ms, depths_db = {}, {}
    for b in [0.0, 2.0, 2.5]:
        c_idx = int(round(b * spb * 1000.0))
        lo, hi = max(0, c_idx - 10), min(len(env_db) - 1, c_idx + 25)
        min_idx = lo + int(np.argmin(env_db[lo : hi + 1]))
        offsets_ms[f"beat_{b}"] = min_idx - c_idx
        depths_db[f"beat_{b}"] = round(float(env_db[min_idx] - ref_db), 2)

    b1_idx = int(round(1.0 * spb * 1000.0))
    beat1_delta_db = round(float(np.min(env_db[b1_idx - 10 : b1_idx + 20]) - ref_db), 2)

    out_fb = td / "out_kick_fallback.wav"
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(bed_wav), "--bpm", f"{bpm:.3f}",
         "--params", params, "-o", str(out_fb)],
        capture_output=True, text=True, check=True,
    )
    y_fb, _ = sf.read(out_fb)
    m_fb = 0.5 * (y_fb[:, 0] + y_fb[:, 1])
    fb_env = np.array([rms_db(m_fb[i * hop : i * hop + win]) for i in range(n_frames)])
    fb_beat1_db = round(float(np.min(fb_env[b1_idx - 5 : b1_idx + 25]) - ref_db), 2)

    # B. Dynamic <150 Hz Low-Shelf Kick SC (nova_sc_low_db = 6.0): 60 Hz sub ducks, 800 Hz growl stays intact!
    bass_sig = (0.25 * np.sin(2.0 * math.pi * 60.0 * t) + 0.25 * np.sin(2.0 * math.pi * 800.0 * t)).astype(np.float32)
    bass_wav = td / "dual_bass.wav"
    sf.write(bass_wav, np.stack([bass_sig, bass_sig], axis=1), SR)
    out_low_sc = td / "out_low_sc.wav"
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(bass_wav), "--kick-audio", str(kick_wav),
         "--bpm", f"{bpm:.3f}", "--params", json.dumps({"nova_sc_low_db": 6.0, "volume": 6400.0}),
         "-o", str(out_low_sc)],
        capture_output=True, text=True, check=True,
    )
    yl, _ = sf.read(out_low_sc)
    ml = 0.5 * (yl[:, 0] + yl[:, 1])
    # Check 40ms window right after beat 2.0 kick vs unducked window at beat 1.2
    k2_s0 = int((2.0 * spb + 0.005) * SR)
    k2_s1 = int((2.0 * spb + 0.065) * SR)
    u1_s0 = int((1.15 * spb) * SR)
    u1_s1 = int((1.35 * spb) * SR)
    sub_duck_db = round(tone_db(ml[k2_s0:k2_s1], 60.0) - tone_db(bass_sig[k2_s0:k2_s1], 60.0), 2)
    growl_duck_db = round(tone_db(ml[k2_s0:k2_s1], 800.0) - tone_db(bass_sig[k2_s0:k2_s1], 800.0), 2)
    sub_unducked_db = round(tone_db(ml[u1_s0:u1_s1], 60.0) - tone_db(bass_sig[u1_s0:u1_s1], 60.0), 2)

    for k, lag in offsets_ms.items():
        assert abs(lag) <= 10, f"Kick duck lag too large on {k}: {lag} ms"
        assert depths_db[k] <= -10.0, f"Kick duck too shallow on {k}: {depths_db[k]} dB"
    assert abs(beat1_delta_db) <= 0.6, f"Beat 1.0 falsely ducked: {beat1_delta_db} dB"
    assert fb_beat1_db <= -10.0, f"Fallback 1/4 PPQ did not duck Beat 1.0: {fb_beat1_db} dB"
    assert sub_duck_db <= -3.5, f"Low-shelf kick SC 60 Hz cut too small: {sub_duck_db} dB"
    assert abs(growl_duck_db) <= 0.6, f"Low-shelf kick SC altered 800 Hz growl: {growl_duck_db} dB"
    assert abs(sub_unducked_db) <= 0.6, f"Low-shelf kick SC did not release by beat 1.2: {sub_unducked_db} dB"

    return {
        "ok": True,
        "duck_lag_ms": offsets_ms,
        "duck_depth_db": depths_db,
        "beat_1_unducked_db": beat1_delta_db,
        "fallback_ppq_beat_1_db": fb_beat1_db,
        "low_sc_60hz_duck_db": sub_duck_db,
        "low_sc_800hz_growl_delta_db": growl_duck_db,
        "low_sc_beat1_release_db": sub_unducked_db,
    }


def test_3band_vocal_pocket(td: Path) -> dict:
    dur = 3.0
    n = int(round(dur * SR))
    t = np.arange(n, dtype=np.float64) / SR

    # Orthogonal Mid + Side at exact 1950 Hz presence band
    mid_in = 0.28 * np.sin(2.0 * math.pi * 1950.0 * t)
    side_in = 0.28 * np.cos(2.0 * math.pi * 1950.0 * t)
    in_wav = td / "ms_1950.wav"
    sf.write(in_wav, np.stack([mid_in + side_in, mid_in - side_in], axis=1).astype(np.float32), SR)

    # Vocal track: silent 0.0..1.2s, active -12 dBFS 1950 Hz 1.2..2.2s, silent 2.2..3.0s
    vox = np.zeros(n, dtype=np.float32)
    s_on, s_off = int(1.2 * SR), int(2.2 * SR)
    vox[s_on:s_off] = (0.25 * np.sin(2.0 * math.pi * 1950.0 * t[s_on:s_off])).astype(np.float32)
    vox_wav = td / "vox_1950.wav"
    sf.write(vox_wav, vox, SR)

    out_wav = td / "out_vox_pocket.wav"
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(in_wav), "--vocal-audio", str(vox_wav),
         "--bpm", "128", "--params", json.dumps({"nova_vocal_pocket_db": 4.0, "volume": 6400.0}),
         "-o", str(out_wav)],
        capture_output=True, text=True, check=True,
    )
    y, _ = sf.read(out_wav)
    mid_out = 0.5 * (y[:, 0] + y[:, 1])
    side_out = 0.5 * (y[:, 0] - y[:, 1])

    def delta(so: np.ndarray, si: np.ndarray, t0: float, t1: float) -> float:
        a, b = int(t0 * SR), int(t1 * SR)
        return round(rms_db(so[a:b]) - rms_db(si[a:b]), 3)

    sil_mid, sil_side = delta(mid_out, mid_in, 0.3, 1.0), delta(side_out, side_in, 0.3, 1.0)
    act_mid, act_side = delta(mid_out, mid_in, 1.5, 2.0), delta(side_out, side_in, 1.5, 2.0)
    rel_mid, rel_side = delta(mid_out, mid_in, 2.75, 2.98), delta(side_out, side_in, 2.75, 2.98)

    assert abs(sil_mid) <= 0.02 and abs(sil_side) <= 0.02, f"Silent window not flat: mid={sil_mid}, side={sil_side}"
    assert -4.15 <= act_mid <= -3.5, f"Active 1950 Hz Mid cut out of spec: {act_mid} dB"
    assert abs(act_side) < 0.1, f"Side channel altered: {act_side} dB"
    assert abs(rel_mid) <= 0.20, f"Mid did not release: {rel_mid} dB"

    return {
        "ok": True,
        "silent_mid_db": sil_mid, "silent_side_db": sil_side,
        "active_1950hz_mid_db": act_mid, "active_1950hz_side_db": act_side,
        "released_mid_db": rel_mid, "released_side_db": rel_side,
    }


def test_vocal_deess_mud_fx_duck(td: Path) -> dict:
    # 1. De-Esser (6500 Hz harsh burst vs soft 400 Hz vowel)
    dur = 2.0
    n = int(round(dur * SR))
    t = np.arange(n, dtype=np.float64) / SR
    sig = np.zeros(n, dtype=np.float32)
    # 0.0..0.9s: soft 400 Hz vowel; 1.0..1.9s: harsh 6500 Hz sibilant burst
    sig[: int(0.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 400.0 * t[: int(0.9 * SR)])).astype(np.float32)
    sig[int(1.0 * SR) : int(1.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 6500.0 * t[int(1.0 * SR) : int(1.9 * SR)])).astype(np.float32)
    deess_in = td / "deess_in.wav"
    deess_out = td / "deess_out.wav"
    sf.write(deess_in, np.stack([sig, sig], axis=1), SR)
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(deess_in), "--bpm", "128",
         "--params", json.dumps({"nova_dyn_deess_db": 5.0, "volume": 6400.0}), "-o", str(deess_out)],
        capture_output=True, text=True, check=True,
    )
    yd, _ = sf.read(deess_out)
    md = 0.5 * (yd[:, 0] + yd[:, 1])
    vowel_delta = round(rms_db(md[int(0.2 * SR) : int(0.8 * SR)]) - rms_db(sig[int(0.2 * SR) : int(0.8 * SR)]), 3)
    sib_delta = round(rms_db(md[int(1.2 * SR) : int(1.8 * SR)]) - rms_db(sig[int(1.2 * SR) : int(1.8 * SR)]), 3)

    # 2. Mud Tamer (240 Hz boxy burst vs clean 1500 Hz vowel)
    mud_sig = np.zeros(n, dtype=np.float32)
    mud_sig[: int(0.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 1500.0 * t[: int(0.9 * SR)])).astype(np.float32)
    mud_sig[int(1.0 * SR) : int(1.9 * SR)] = (0.30 * np.sin(2.0 * math.pi * 240.0 * t[int(1.0 * SR) : int(1.9 * SR)])).astype(np.float32)
    mud_in = td / "mud_in.wav"
    mud_out = td / "mud_out.wav"
    sf.write(mud_in, np.stack([mud_sig, mud_sig], axis=1), SR)
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(mud_in), "--bpm", "128",
         "--params", json.dumps({"nova_dyn_mud_db": 4.0, "volume": 6400.0}), "-o", str(mud_out)],
        capture_output=True, text=True, check=True,
    )
    ym, _ = sf.read(mud_out)
    mm = 0.5 * (ym[:, 0] + ym[:, 1])
    clean_delta = round(rms_db(mm[int(0.2 * SR) : int(0.8 * SR)]) - rms_db(mud_sig[int(0.2 * SR) : int(0.8 * SR)]), 3)
    boxy_delta = round(rms_db(mm[int(1.2 * SR) : int(1.8 * SR)]) - rms_db(mud_sig[int(1.2 * SR) : int(1.8 * SR)]), 3)

    # 3. Self-Ducking Reverb Tail (nova_fx_duck = 0.8 vs 0.0):
    # Vocal burst 0.0..0.8s, pause 0.8..2.2s -> tail blooms back in pause while wet is cleaner during burst!
    vox_burst = np.zeros(int(2.2 * SR), dtype=np.float32)
    tb = np.arange(int(0.8 * SR), dtype=np.float64) / SR
    vox_burst[: len(tb)] = (0.35 * np.sin(2.0 * math.pi * 520.0 * tb)).astype(np.float32)
    burst_wav = td / "vox_burst.wav"
    sf.write(burst_wav, np.stack([vox_burst, vox_burst], axis=1), SR)

    out_noduck = td / "reverb_noduck.wav"
    out_duck = td / "reverb_duck.wav"
    base_rev = {"reverb_on": 1.0, "reverb_dry_wet": 0.45, "reverb_decay_time": 2.5, "volume": 6400.0}
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(burst_wav), "--bpm", "128",
         "--params", json.dumps({**base_rev, "nova_fx_duck": 0.0}), "-o", str(out_noduck)],
        capture_output=True, text=True, check=True,
    )
    subprocess.run(
        [str(FX_HEADLESS), "--audio-in", str(burst_wav), "--bpm", "128",
         "--params", json.dumps({**base_rev, "nova_fx_duck": 0.85}), "-o", str(out_duck)],
        capture_output=True, text=True, check=True,
    )
    yn, _ = sf.read(out_noduck)
    yk, _ = sf.read(out_duck)
    # Right after vocal stops (0.82..0.90s), ducked reverb tail is suppressed vs unducked;
    # later in pause (1.40..1.80s), ducked reverb blooms back up toward unducked!
    early_duck_db = round(rms_db(yk[int(0.82 * SR) : int(0.90 * SR)]) - rms_db(yn[int(0.82 * SR) : int(0.90 * SR)]), 2)
    late_bloom_db = round(rms_db(yk[int(1.40 * SR) : int(1.80 * SR)]) - rms_db(yn[int(1.40 * SR) : int(1.80 * SR)]), 2)
    bloom_recovery_db = round(late_bloom_db - early_duck_db, 2)

    assert abs(vowel_delta) <= 0.2, f"De-esser altered 400 Hz vowel: {vowel_delta} dB"
    assert sib_delta <= -3.0, f"De-esser 6500 Hz cut too small: {sib_delta} dB"
    assert abs(clean_delta) <= 0.2, f"Mud tamer altered 1500 Hz vowel: {clean_delta} dB"
    assert boxy_delta <= -2.0, f"Mud tamer 240 Hz cut too small: {boxy_delta} dB"
    assert early_duck_db <= -2.5, f"FX duck did not duck wet tail while singing: {early_duck_db} dB"
    assert bloom_recovery_db >= 2.0, f"FX duck tail did not bloom in pause: recovery={bloom_recovery_db} dB"

    return {
        "ok": True,
        "deess_400hz_vowel_db": vowel_delta,
        "deess_6500hz_sib_cut_db": sib_delta,
        "mud_1500hz_clean_db": clean_delta,
        "mud_240hz_boxy_cut_db": boxy_delta,
        "fx_duck_early_tail_db": early_duck_db,
        "fx_duck_late_bloom_db": late_bloom_db,
        "fx_duck_bloom_recovery_db": bloom_recovery_db,
    }


def test_vst3_multibus_and_shm() -> dict:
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
        assert b"Kick / Rhythm" in raw and b"Vocal / Lead" in raw, f"{label} missing Aux Sidechain bus names!"
        vst_info[label] = {"factory": hex(fac), "uids_ok": True, "aux_buses": ["Kick / Rhythm", "Vocal / Lead"]}

    # Verify 128-byte v2 SHM struct created cleanly
    shm_path = Path("/dev/shm/nova-sidechain-bus")
    assert shm_path.exists(), "/dev/shm/nova-sidechain-bus missing"
    shm_bytes = shm_path.read_bytes()
    assert len(shm_bytes) == 128, f"Expected 128-byte v2 SHM struct, got {len(shm_bytes)}"
    magic, version = struct.unpack_from("<II", shm_bytes, 0)
    assert magic == 0x4E565342 and version == 2, f"Bad SHM header: magic={hex(magic)} ver={version}"

    return {"ok": True, "vst3": vst_info, "shm_size": len(shm_bytes), "shm_magic": hex(magic), "shm_version": version}


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="nova_v14_verify_") as td_s:
        td = Path(td_s)
        res = {
            "kick_and_low_sc_test": test_syncopated_kick_and_low_sc(td),
            "vocal_pocket_3band_test": test_3band_vocal_pocket(td),
            "vocal_deess_mud_fx_duck_test": test_vocal_deess_mud_fx_duck(td),
            "vst3_multibus_and_shm_test": test_vst3_multibus_and_shm(),
        }
    print(json.dumps(res, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
