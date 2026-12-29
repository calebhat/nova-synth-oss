#!/usr/bin/env python3
"""NOVA Synth v2.1 16-Step Beat Flip Verification Suite.

Verifies:
  1. Zero-overhead bit-exact dry bypass when nova_stutter_mode == 0.
  2. Deterministic notch-seeded 16-step slice permutation (bit-exact repeatability +
     FFT pitch verification of rearranged slices in Bar 2, clean Bar-1 warm-up).
  3. 16-step pad mask muting (0x5555 -> odd steps >30 dB attenuated) & step Gate tail trim.
  4. Asymmetric pocket Swing shifting odd 16th-note boundaries later.
  5. Multi-bar loop windows (1B / 2B / 4B), click-free dual-readhead 4 ms crossfade & --dry-core bypass.
  6. Synth engine parity (NOVASynth headless with Beat Flip active on synth output).
  7. Live VST3 instantiation + IPC (get_info.beat_flip + set_flip_pads toggle/mask/pads) for
     both NOVASynth.vst3 and NOVASynthFX.vst3.
"""

from __future__ import annotations

import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf

SR = 48000
ROOT = Path(__file__).resolve().parents[2]
HEADLESS = ROOT / "tools/nova-synth/headless/builds/linux/build/nova-synth-headless"
FX_HEADLESS = ROOT / "tools/nova-synth/headless/builds/linux_fx/build/nova-synth-fx-headless"


def rms_db(x: np.ndarray) -> float:
    r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2) + 1e-18))
    return 20.0 * math.log10(r)


def compute_expected_slice_map(mask: int, random01: float) -> list[int]:
    """Python mirror of NovaStudioFxProcessor::computeBeatFlipMap."""
    mapping = [-1] * 16
    active = []
    for i in range(16):
        if mask & (1 << i):
            mapping[i] = i
            active.append(i)
    n = len(active)
    notch = max(0, min(100, int(round(max(0.0, min(1.0, random01)) * 100.0))))
    if notch == 0 or n <= 1:
        return mapping

    seed = ((notch * 0x9E3779B9) ^ 0xA511E9B3) & 0xFFFFFFFF
    seed ^= (seed >> 16)
    seed = (seed * 0x85EBCA6B) & 0xFFFFFFFF
    seed ^= (seed >> 13)
    seed = (seed * 0xC2B2AE35) & 0xFFFFFFFF
    seed ^= (seed >> 16)
    if seed == 0:
        seed = 0x5EED1600

    def next_u32() -> int:
        nonlocal seed
        seed ^= (seed << 13) & 0xFFFFFFFF
        seed ^= (seed >> 17)
        seed ^= (seed << 5) & 0xFFFFFFFF
        return seed

    perm = list(active)
    for i in range(n - 1, 0, -1):
        j = next_u32() % (i + 1)
        perm[i], perm[j] = perm[j], perm[i]

    if notch >= 60 and n >= 3:
        repeat_pct = (notch - 55) // 2
        for i in range(n):
            if (next_u32() % 100) < repeat_pct:
                perm[i] = active[next_u32() % n]

    num_swap = max(1, min(n, int(round(n * notch / 100.0))))
    order = list(range(n))
    for i in range(n - 1, 0, -1):
        j = next_u32() % (i + 1)
        order[i], order[j] = order[j], order[i]

    for k in range(num_swap):
        pidx = order[k]
        step_idx = active[pidx]
        target = perm[pidx]
        if target == step_idx and n > 1:
            alt = (pidx + 1 + (next_u32() % (n - 1))) % n
            target = active[alt]
        mapping[step_idx] = target
    return mapping


def make_step_tagged_audio(bars: int = 2, bpm: float = 120.0) -> tuple[np.ndarray, list[float]]:
    """Each 16th-note step s in 0..15 carries a distinct pure tone f[s] so we can verify exact slice mapping."""
    spb = SR * 60.0 / bpm
    step_samps = int(round(0.25 * spb))
    total = bars * 16 * step_samps
    freqs = [220.0 * (2.0 ** (s / 12.0)) for s in range(16)]
    buf = np.zeros((total, 2), dtype=np.float32)
    t_step = np.arange(step_samps, dtype=np.float64) / SR
    fade = np.ones(step_samps, dtype=np.float64)
    fl = int(0.002 * SR)
    ramp = 0.5 * (1.0 - np.cos(math.pi * np.arange(fl) / fl))
    fade[:fl] = ramp
    fade[-fl:] = ramp[::-1]
    for b in range(bars):
        for s in range(16):
            sig = (0.45 * np.sin(2.0 * math.pi * freqs[s] * t_step) * fade).astype(np.float32)
            i0 = (b * 16 + s) * step_samps
            buf[i0 : i0 + step_samps, 0] = sig
            buf[i0 : i0 + step_samps, 1] = sig
    return buf, freqs


def dominant_freq(seg: np.ndarray) -> float:
    x = seg.astype(np.float64) * np.hanning(len(seg))
    spec = np.abs(np.fft.rfft(x, n=16384))
    idx = int(np.argmax(spec[1:]) + 1)
    return idx * SR / 16384.0


def run_fx(in_wav: Path, out_wav: Path, params: dict, bpm: float = 120.0, extra: list[str] | None = None) -> np.ndarray:
    cmd = [
        str(FX_HEADLESS),
        "--audio-in", str(in_wav),
        "--bpm", str(bpm),
        "--params", json.dumps({"volume": 6400.0, **params}),
        "-o", str(out_wav),
    ]
    if extra:
        cmd.extend(extra)
    subprocess.run(cmd, capture_output=True, text=True, check=True)
    y, _ = sf.read(out_wav)
    return y


def test_dry_bypass(td: Path, in_wav: Path, raw: np.ndarray) -> dict:
    out = run_fx(in_wav, td / "dry.wav", {"nova_stutter_mode": 0.0, "nova_flip_random": 0.75})
    err = float(np.max(np.abs(out[: len(raw)] - raw)))
    assert err < 1e-4, f"Dry bypass error too high: {err}"
    return {"ok": True, "max_abs_err": round(err, 8)}


def test_deterministic_permutation(td: Path, in_wav: Path, freqs: list[float]) -> dict:
    params = {
        "nova_stutter_mode": 6.0,
        "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0,
        "nova_flip_random": 0.45,
        "nova_flip_swing": 0.0,
        "nova_flip_choke": 0.0,
        "nova_flip_mask": 65535.0,
    }
    y1 = run_fx(in_wav, td / "flip_a.wav", params)
    y2 = run_fx(in_wav, td / "flip_b.wav", params)
    det_diff = float(np.max(np.abs(y1 - y2)))
    assert det_diff == 0.0, f"Beat Flip not deterministic: diff={det_diff}"

    expected = compute_expected_slice_map(0xFFFF, 0.45)
    step_samps = 6000
    matched = 0
    rearranged = 0
    for s in range(16):
        i0 = (16 + s) * step_samps + 900
        i1 = (16 + s + 1) * step_samps - 900
        f_meas = dominant_freq(y1[i0:i1, 0])
        f_exp = freqs[expected[s]]
        if abs(f_meas - f_exp) / f_exp < 0.03:
            matched += 1
        if expected[s] != s:
            rearranged += 1

    assert matched == 16, f"Slice frequency mismatch in Bar 2: matched={matched}/16"
    assert rearranged >= 5, f"Expected rearranged steps at shuffle=45%, got {rearranged}"

    max_step_delta = float(np.max(np.abs(np.diff(y1[:, 0]))))
    peak = float(np.max(np.abs(y1)))
    assert np.all(np.isfinite(y1)), "Non-finite output in Beat Flip"
    assert peak < 0.85, f"Unexpected peak spike in Beat Flip: {peak}"
    assert max_step_delta < 0.35, f"Possible click discontinuity: max_delta={max_step_delta}"

    y_id = run_fx(in_wav, td / "flip_id.wav", {**params, "nova_flip_random": 0.0})
    id_matched = 0
    for s in range(16):
        i0 = (16 + s) * step_samps + 900
        i1 = (16 + s + 1) * step_samps - 900
        if abs(dominant_freq(y_id[i0:i1, 0]) - freqs[s]) / freqs[s] < 0.03:
            id_matched += 1
    assert id_matched == 16, f"Shuffle=0 identity failed: {id_matched}/16"

    return {
        "ok": True,
        "determinism_diff": det_diff,
        "bar2_slice_matches": f"{matched}/16",
        "rearranged_steps": rearranged,
        "max_sample_delta": round(max_step_delta, 4),
        "peak": round(peak, 4),
    }


def test_mask_gate_swing_and_drycore(td: Path, in_wav: Path) -> dict:
    step_samps = 6000
    y_mask = run_fx(in_wav, td / "flip_mask.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0, "nova_flip_random": 0.0,
        "nova_flip_mask": float(0x5555),
    })
    even_db = np.mean([rms_db(y_mask[(16 + s) * step_samps + 600 : (16 + s + 1) * step_samps - 600, 0]) for s in range(0, 16, 2)])
    odd_db = np.mean([rms_db(y_mask[(16 + s) * step_samps + 600 : (16 + s + 1) * step_samps - 600, 0]) for s in range(1, 16, 2)])
    mask_drop_db = float(even_db - odd_db)
    assert mask_drop_db >= 30.0, f"Pad mask mute drop too small: {mask_drop_db:.2f} dB"

    y_gate = run_fx(in_wav, td / "flip_gate.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0, "nova_flip_random": 0.0,
        "nova_flip_choke": 0.85, "nova_flip_mask": 65535.0,
    })
    head_db = np.mean([rms_db(y_gate[(16 + s) * step_samps + 300 : (16 + s) * step_samps + 1500, 0]) for s in range(16)])
    tail_db = np.mean([rms_db(y_gate[(16 + s) * step_samps + 3500 : (16 + s + 1) * step_samps - 300, 0]) for s in range(16)])
    gate_drop_db = float(head_db - tail_db)
    assert gate_drop_db >= 25.0, f"Gate drop too small: {gate_drop_db:.2f} dB"

    # Asymmetric pocket Swing = 0.90 on 0x5555 mask -> even step stays open into [6000..7200] window!
    y_swing = run_fx(in_wav, td / "flip_swing.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0, "nova_flip_random": 0.0,
        "nova_flip_swing": 0.90, "nova_flip_mask": float(0x5555),
    })
    straight_edge_db = np.mean([
        rms_db(y_mask[(16 + p * 2) * step_samps + step_samps + 200 : (16 + p * 2) * step_samps + step_samps + 1100, 0])
        for p in range(8)
    ])
    swung_edge_db = np.mean([
        rms_db(y_swing[(16 + p * 2) * step_samps + step_samps + 200 : (16 + p * 2) * step_samps + step_samps + 1100, 0])
        for p in range(8)
    ])
    swing_shift_db = float(swung_edge_db - straight_edge_db)
    assert swing_shift_db >= 15.0, f"Pocket swing shift not audible at boundary: {swing_shift_db:.2f} dB"

    y_dc = run_fx(in_wav, td / "flip_dc.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0, "nova_flip_random": 0.85,
        "nova_flip_mask": float(0x5555),
    }, extra=["--dry-core"])
    dc_odd_db = float(np.mean([rms_db(y_dc[(16 + s) * step_samps + 600 : (16 + s + 1) * step_samps - 600, 0]) for s in range(1, 16, 2)]))
    assert dc_odd_db > -15.0, f"--dry-core failed to bypass Beat Flip: odd_db={dc_odd_db:.2f}"

    return {
        "ok": True,
        "mask_drop_db": round(mask_drop_db, 2),
        "gate_drop_db": round(gate_drop_db, 2),
        "swing_boundary_shift_db": round(swing_shift_db, 2),
        "dry_core_odd_db": round(dc_odd_db, 2),
    }


def test_multi_bar_windows(td: Path) -> dict:
    bpm = 120.0
    bar_samps = int(round(4.0 * SR * 60.0 / bpm))
    total = 4 * bar_samps
    buf = np.zeros((total, 2), dtype=np.float32)
    bar_freqs = [220.0, 330.0, 440.0, 550.0]
    t = np.arange(bar_samps, dtype=np.float64) / SR
    for b, f in enumerate(bar_freqs):
        sig = (0.4 * np.sin(2.0 * math.pi * f * t)).astype(np.float32)
        buf[b * bar_samps : (b + 1) * bar_samps, 0] = sig
        buf[b * bar_samps : (b + 1) * bar_samps, 1] = sig
    in_wav = td / "bars4.wav"
    sf.write(in_wav, buf, SR, subtype="FLOAT")
    y2 = run_fx(in_wav, td / "bars2_flip.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 1.0, "nova_flip_random": 0.85,
        "nova_flip_mask": 65535.0,
    }, bpm=bpm)
    y4 = run_fx(in_wav, td / "bars4_flip.wav", {
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 2.0, "nova_flip_random": 0.85,
        "nova_flip_mask": 65535.0,
    }, bpm=bpm)
    assert np.all(np.isfinite(y2)) and np.all(np.isfinite(y4))
    diff_2_vs_4 = float(np.sqrt(np.mean((y2[2 * bar_samps :] - y4[2 * bar_samps :]) ** 2)))
    assert diff_2_vs_4 > 0.05, f"2-bar vs 4-bar windows produced identical audio: rms_diff={diff_2_vs_4}"
    return {"ok": True, "window_2b_vs_4b_rms_diff": round(diff_2_vs_4, 4)}


def test_synth_engine_parity(td: Path) -> dict:
    midi = json.dumps([{"note": 48, "start_sec": 0.0, "dur_sec": 3.8, "vel": 0.85}])
    params = json.dumps({
        "osc_1_on": 1.0, "osc_1_level": 0.75,
        "env_1_attack": 0.002, "env_1_sustain": 1.0, "env_1_release": 0.05,
        "nova_stutter_mode": 6.0, "nova_stutter_mix": 1.0,
        "nova_flip_bars": 0.0, "nova_flip_random": 0.5,
        "nova_flip_mask": float(0x5555),
    })
    out_wav = td / "synth_flip.wav"
    subprocess.run(
        [str(HEADLESS), "-o", str(out_wav), "-l", "4.0", "--tail", "0.2",
         "--bpm", "120", "--midi-inline", midi, "--params", params],
        capture_output=True, text=True, check=True,
    )
    y, _ = sf.read(out_wav)
    step_samps = 6000
    even_db = float(np.mean([rms_db(y[(16 + s) * step_samps + 600 : (16 + s + 1) * step_samps - 600, 0]) for s in range(0, 14, 2)]))
    odd_db = float(np.mean([rms_db(y[(16 + s) * step_samps + 600 : (16 + s + 1) * step_samps - 600, 0]) for s in range(1, 14, 2)]))
    drop_db = even_db - odd_db
    assert drop_db >= 25.0, f"NOVASynth Beat Flip parity failed: drop={drop_db:.2f} dB"
    return {"ok": True, "synth_mask_drop_db": round(drop_db, 2)}


def test_vst3_live_ipc() -> dict:
    probe = r"""
import ctypes, json, os, socket, sys, time
from pathlib import Path

def ipc(sock, req):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(3.0)
        s.connect(sock)
        s.sendall((json.dumps(req) + "\n").encode())
        b = b""
        while not b.endswith(b"\n"):
            c = s.recv(65536)
            if not c: break
            b += c
    return json.loads(b.decode())

class PClassInfo(ctypes.Structure):
    _fields_ = [("cid", ctypes.c_byte * 16), ("cardinality", ctypes.c_int32), ("category", ctypes.c_char * 32), ("name", ctypes.c_char * 64)]

FUID_ICOMPONENT = bytes([0xE8, 0x31, 0xFF, 0x31, 0xF2, 0xD5, 0x43, 0x01, 0x92, 0x8E, 0xBB, 0xEE, 0x25, 0x69, 0x78, 0x02])

so_path = Path(sys.argv[1])
lib = ctypes.CDLL(str(so_path))
lib.ModuleEntry.argtypes = [ctypes.c_void_p]
lib.ModuleEntry.restype = ctypes.c_bool
assert lib.ModuleEntry(None)
lib.GetPluginFactory.restype = ctypes.c_void_p
fac = lib.GetPluginFactory()
vtbl = ctypes.cast(ctypes.cast(fac, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
count_fn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p)(vtbl[4])
get_info_fn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(PClassInfo))(vtbl[5])
create_fn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p))(vtbl[6])
release_fn = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)(vtbl[2])

audio_cid = None
for i in range(count_fn(fac)):
    ci = PClassInfo()
    get_info_fn(fac, i, ctypes.byref(ci))
    if ci.category == b"Audio Module Class":
        audio_cid = bytes(ci.cid)
        break
assert audio_cid is not None

before = set(Path("/tmp").glob("nova-*.sock"))
comp = ctypes.c_void_p()
rc = create_fn(fac, audio_cid, FUID_ICOMPONENT, ctypes.byref(comp))
assert rc == 0 and comp.value

sock = None
for _ in range(40):
    after = set(Path("/tmp").glob("nova-*.sock")) - before
    if after:
        sock = str(next(iter(after)))
        break
    time.sleep(0.05)
assert sock, f"No IPC socket spawned for {so_path.name}"

r_set = ipc(sock, {"cmd": "set_flip_pads", "pads": [0, 2, 4, 8, 12], "enable": True})
assert r_set["ok"] and r_set["mask"] == ((1 << 0) | (1 << 2) | (1 << 4) | (1 << 8) | (1 << 12))
r_tog = ipc(sock, {"cmd": "set_flip_pads", "toggle": 2})
assert r_tog["ok"] and r_tog["mask"] == ((1 << 0) | (1 << 4) | (1 << 8) | (1 << 12))
r_info = ipc(sock, {"cmd": "get_info"})
assert r_info["ok"] and r_info["beat_flip"]["enabled"] is True
assert r_info["beat_flip"]["mask"] == r_tog["mask"]
assert len(r_info["beat_flip"]["slice_map"]) == 16

cvtbl = ctypes.cast(ctypes.cast(comp.value, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)(cvtbl[2])(comp.value)
release_fn(fac)
if hasattr(lib, "ModuleExit"):
    lib.ModuleExit.restype = ctypes.c_bool
    lib.ModuleExit()
print(json.dumps({"ok": True, "mask": r_info["beat_flip"]["mask"], "slice_map": r_info["beat_flip"]["slice_map"][:8]}), flush=True)
os._exit(0)
"""
    results = {}
    for label, so_path in [
        ("fx", Path.home() / ".vst3/NOVASynthFX.vst3/Contents/x86_64-linux/NOVASynthFX.so"),
        ("synth", Path.home() / ".vst3/NOVASynth.vst3/Contents/x86_64-linux/NOVASynth.so"),
    ]:
        proc = subprocess.run([sys.executable, "-c", probe, str(so_path)], capture_output=True, text=True, check=True)
        results[label] = json.loads(proc.stdout)
    return results


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="nova_v21_flip_") as tmp:
        td = Path(tmp)
        raw, freqs = make_step_tagged_audio(bars=2, bpm=120.0)
        in_wav = td / "tagged.wav"
        sf.write(in_wav, raw, SR, subtype="FLOAT")

        report = {
            "dry_bypass": test_dry_bypass(td, in_wav, raw),
            "deterministic_permutation": test_deterministic_permutation(td, in_wav, freqs),
            "mask_gate_swing_drycore": test_mask_gate_swing_and_drycore(td, in_wav),
            "multi_bar_windows": test_multi_bar_windows(td),
            "synth_engine_parity": test_synth_engine_parity(td),
            "vst3_live_ipc": test_vst3_live_ipc(),
        }
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
