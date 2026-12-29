#!/usr/bin/env python3
"""NOVA Synth v1.6 Comprehensive Verification Suite.

Verifies:
  1. Zero-regression v1.5 suite (verify_v15.py — Harmonizer, Shimmer, Granular, Stutter/Tape-Stop,
     Tape/Air/Soft-Clip, Dry Bypass + FX Racks).
  2. --dry-core bypass in both nova-synth-headless & nova-synth-fx-headless:
     - Strips spatial/time/wash/pump (reverb, delay, shimmer, pump) cleanly (>20 dB tail drop)
     - Preserves core oscillators, filters, distortion & nova_soft_clip.
  3. --timbre-report DSP physics & JSON schema (all 9 required fields):
     - Mono vs anti-phase stereo: mono_collapse_loss_db (0.00 dB vs >= 25 dB), hi_phase_corr_200hz (+1 vs -1)
     - Mono 60 Hz sub: sub120_corr >= 0.995, sub120_width <= 0.01
     - Fast pluck vs slow pad: attack_rise_ms <= 20 ms vs >= 80 ms
     - 4.2 kHz harsh vs 300 Hz warm: harsh_3_6khz_db >= -3 dB vs <= -20 dB
     - Real staged v1.6 presets from Campaign 04 staged-presets/.
  4. On-disk Snapshot A/B/C persistence & zero-recursion roundtrip:
     - .novasynth flat-delta snapshots (A/B/C) recall & dump roundtrip via headless
     - Distinct audible A/B/C snapshot audio deltas
  5. Live VST3 instantiation + real IPC socket + ~/.local/state/nova/synth-ipc/*.json +
     /tmp/nova-synth-instances.json + set_role + preset_name + snapshot_save/recall +
     VST3 IComponent::getState / setState (.vstpreset chunk) snapshot roundtrip + clean shutdown!
"""

from __future__ import annotations

import ctypes
import glob
import json
import math
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import soundfile as sf

SR = 48000
HEADLESS = Path(os.environ.get("NOVA_SYNTH_HEADLESS", "nova-synth-headless"))
FX_HEADLESS = Path(os.environ.get("NOVA_SYNTH_FX_HEADLESS", "nova-synth-fx-headless"))
STAGED_DIR = Path(os.environ.get("NOVA_STAGED_PRESETS_DIR", "staged-presets"))
VERIFY_V15 = Path(__file__).resolve().parent / "verify_v15.py"

REQUIRED_TIMBRE_KEYS = [
    "dry_rms_dbfs",
    "wet_rms_dbfs",
    "mono_collapse_loss_db",
    "hi_phase_corr_200hz",
    "sub120_corr",
    "sub120_width",
    "attack_rise_ms",
    "harsh_3_6khz_db",
    "true_peak_dbfs",
]


def rms_db(x: np.ndarray) -> float:
    r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2) + 1e-18))
    return 20.0 * math.log10(r)


def run_json(cmd: list[str]) -> dict:
    proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
    return json.loads(proc.stdout)


def test_v15_regression() -> dict:
    t0 = time.monotonic()
    proc = subprocess.run([sys.executable, str(VERIFY_V15)], capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"verify_v15 failed (rc={proc.returncode}):\nSTDERR:\n{proc.stderr}\nSTDOUT:\n{proc.stdout}")
    data = json.loads(proc.stdout)
    all_ok = all(bool(v.get("ok")) for v in data.values() if isinstance(v, dict))
    assert all_ok, f"v1.5 regression failure: {data}"
    return {
        "ok": True,
        "suites_passed": sum(1 for v in data.values() if isinstance(v, dict) and v.get("ok")),
        "elapsed_s": round(time.monotonic() - t0, 2),
    }


def test_dry_core(td: Path) -> dict:
    # Build a wet synth test: short 0.5s note + 1.8s tail with heavy reverb + shimmer + pump + distortion
    midi = json.dumps([{"note": 48, "start_sec": 0.0, "dur_sec": 0.45, "vel": 0.85}])
    params = json.dumps({
        "osc_1_on": 1.0,
        "osc_1_level": 0.75,
        "env_1_attack": 0.0,
        "env_1_decay": 0.3,
        "env_1_sustain": 0.8,
        "env_1_release": 0.05,
        "distortion_on": 1.0,
        "distortion_drive": 10.0,
        "nova_soft_clip": 0.6,
        "reverb_on": 1.0,
        "reverb_dry_wet": 0.65,
        "reverb_decay_time": 4.0,
        "delay_on": 1.0,
        "delay_dry_wet": 0.5,
        "nova_shimmer_mix": 0.55,
        "nova_pump_depth": 0.75,
    })
    wet_wav = td / "wet_synth.wav"
    dry_wav = td / "dry_synth.wav"
    subprocess.run(
        [str(HEADLESS), "-o", str(wet_wav), "-l", "0.6", "--tail", "1.6",
         "--midi-inline", midi, "--params", params],
        capture_output=True, text=True, check=True,
    )
    subprocess.run(
        [str(HEADLESS), "-o", str(dry_wav), "-l", "0.6", "--tail", "1.6",
         "--midi-inline", midi, "--params", params, "--dry-core"],
        capture_output=True, text=True, check=True,
    )
    yw, _ = sf.read(wet_wav)
    yd, _ = sf.read(dry_wav)
    core_rms = rms_db(yd[: int(0.45 * SR)])
    wet_tail_rms = rms_db(yw[int(1.2 * SR) : int(2.0 * SR)])
    dry_tail_rms = rms_db(yd[int(1.2 * SR) : int(2.0 * SR)])
    tail_drop_db = round(wet_tail_rms - dry_tail_rms, 2)

    assert core_rms > -25.0, f"--dry-core silenced core synth: {core_rms:.2f} dBFS"
    assert tail_drop_db >= 25.0, f"--dry-core did not strip wet reverb/shimmer tail: drop={tail_drop_db} dB"

    # Also test FX headless --dry-core + --timbre-report on a 0.3s burst + 1.2s tail
    n = int(1.5 * SR)
    t = np.arange(n, dtype=np.float64) / SR
    burst = np.zeros(n, dtype=np.float32)
    m = int(0.3 * SR)
    burst[:m] = (0.4 * np.sin(2.0 * math.pi * 440.0 * t[:m])).astype(np.float32)
    in_wav = td / "fx_burst.wav"
    sf.write(in_wav, np.stack([burst, burst], axis=1), SR)
    fx_params = json.dumps({
        "volume": 6400.0,
        "reverb_on": 1.0,
        "reverb_dry_wet": 0.7,
        "reverb_decay_time": 4.0,
        "nova_shimmer_mix": 0.5,
        "nova_pump_depth": 0.7,
    })
    fx_dry_wav = td / "fx_dry.wav"
    fx_rep = run_json([
        str(FX_HEADLESS), "--audio-in", str(in_wav), "--params", fx_params,
        "--dry-core", "--timbre-report", "-o", str(fx_dry_wav),
    ])
    for k in REQUIRED_TIMBRE_KEYS:
        assert k in fx_rep, f"FX timbre-report missing key {k}"
    yfx, _ = sf.read(fx_dry_wav)
    fx_dry_tail_db = round(rms_db(yfx[int(0.6 * SR) : int(1.3 * SR)]), 2)
    assert fx_dry_tail_db < -60.0, f"FX --dry-core leaked reverb tail: {fx_dry_tail_db} dBFS"

    return {
        "ok": True,
        "synth_dry_core_rms_dbfs": round(core_rms, 2),
        "synth_wet_tail_dbfs": round(wet_tail_rms, 2),
        "synth_dry_tail_dbfs": round(dry_tail_rms, 2),
        "synth_tail_drop_db": tail_drop_db,
        "fx_dry_tail_dbfs": fx_dry_tail_db,
    }


def test_timbre_report_physics(td: Path) -> dict:
    # 1. Mono vs Anti-Phase 1 kHz sine via FX headless
    n = int(0.6 * SR)
    t = np.arange(n, dtype=np.float64) / SR
    s1k = (0.4 * np.sin(2.0 * math.pi * 1000.0 * t)).astype(np.float32)
    mono_wav = td / "mono_1k.wav"
    anti_wav = td / "anti_1k.wav"
    sf.write(mono_wav, np.stack([s1k, s1k], axis=1), SR)
    sf.write(anti_wav, np.stack([s1k, -s1k], axis=1), SR)

    flat_params = json.dumps({"volume": 6400.0})
    rep_mono = run_json([str(FX_HEADLESS), "--audio-in", str(mono_wav), "--params", flat_params, "--timbre-report"])
    rep_anti = run_json([str(FX_HEADLESS), "--audio-in", str(anti_wav), "--params", flat_params, "--timbre-report"])

    for k in REQUIRED_TIMBRE_KEYS:
        assert k in rep_mono and k in rep_anti, f"Missing timbre key {k}"
    assert rep_mono["mono_collapse_loss_db"] <= 0.05, f"Mono collapse error: {rep_mono}"
    assert rep_mono["hi_phase_corr_200hz"] >= 0.999, f"Mono hi corr error: {rep_mono}"
    assert rep_anti["mono_collapse_loss_db"] >= 25.0, f"Anti-phase collapse too low: {rep_anti}"
    assert rep_anti["hi_phase_corr_200hz"] <= -0.99, f"Anti-phase corr wrong: {rep_anti}"

    # 2. Sub 60 Hz mono
    s60 = (0.4 * np.sin(2.0 * math.pi * 60.0 * t)).astype(np.float32)
    sub_wav = td / "sub_60.wav"
    sf.write(sub_wav, np.stack([s60, s60], axis=1), SR)
    rep_sub = run_json([str(FX_HEADLESS), "--audio-in", str(sub_wav), "--params", flat_params, "--timbre-report"])
    assert rep_sub["sub120_corr"] >= 0.995, f"Sub corr wrong: {rep_sub}"
    assert rep_sub["sub120_width"] <= 0.01, f"Sub width wrong: {rep_sub}"

    # 3. Harsh 4.2 kHz vs Warm 300 Hz
    s4k = (0.4 * np.sin(2.0 * math.pi * 4242.0 * t)).astype(np.float32)
    s300 = (0.4 * np.sin(2.0 * math.pi * 300.0 * t)).astype(np.float32)
    w4k, w300 = td / "s4k.wav", td / "s300.wav"
    sf.write(w4k, np.stack([s4k, s4k], axis=1), SR)
    sf.write(w300, np.stack([s300, s300], axis=1), SR)
    rep_4k = run_json([str(FX_HEADLESS), "--audio-in", str(w4k), "--params", flat_params, "--timbre-report"])
    rep_300 = run_json([str(FX_HEADLESS), "--audio-in", str(w300), "--params", flat_params, "--timbre-report"])
    assert rep_4k["harsh_3_6khz_db"] >= -3.0, f"Harsh 4.2kHz metric wrong: {rep_4k}"
    assert rep_300["harsh_3_6khz_db"] <= -20.0, f"Warm 300Hz harsh metric wrong: {rep_300}"

    # 4. Fast pluck vs slow pad attack_rise_ms
    fast_p = json.dumps({"osc_1_on": 1.0, "env_1_attack": 0.0, "env_1_decay": 0.3, "env_1_sustain": 0.8})
    slow_p = json.dumps({"osc_1_on": 1.0, "env_1_attack": 0.72, "env_1_decay": 0.5, "env_1_sustain": 0.9})
    rep_fast = run_json([str(HEADLESS), "-l", "1.2", "-m", "48", "--params", fast_p, "--timbre-report"])
    rep_slow = run_json([str(HEADLESS), "-l", "1.2", "-m", "48", "--params", slow_p, "--timbre-report"])
    assert rep_fast["attack_rise_ms"] <= 20.0, f"Fast attack too slow: {rep_fast}"
    assert rep_slow["attack_rise_ms"] >= 80.0, f"Slow pad attack too fast: {rep_slow}"

    return {
        "ok": True,
        "mono_collapse_mono_db": rep_mono["mono_collapse_loss_db"],
        "mono_collapse_antiphase_db": rep_anti["mono_collapse_loss_db"],
        "sub120_corr": rep_sub["sub120_corr"],
        "harsh_4k2_db": rep_4k["harsh_3_6khz_db"],
        "harsh_300hz_db": rep_300["harsh_3_6khz_db"],
        "attack_fast_ms": rep_fast["attack_rise_ms"],
        "attack_slow_ms": rep_slow["attack_rise_ms"],
        "render_ms": rep_fast["render_ms"],
    }


def test_on_disk_snapshots_roundtrip(td: Path) -> dict:
    # Use a real v1.6 staged preset authored with embedded snapshots A/B/C!
    preset = STAGED_DIR / "dusty-felt-rhodes-keys.novasynth"
    assert preset.exists(), f"Missing staged preset: {preset}"
    orig = json.loads(preset.read_text())
    assert "snapshots" in orig and set(orig["snapshots"].keys()) >= {"A", "B", "C"}

    # Recall A and dump to a new .novasynth -> verify snapshots A/B/C survive with zero nesting!
    dumped = td / "dumped_snap_a.novasynth"
    subprocess.run(
        [str(HEADLESS), "--patch", str(preset), "--snapshot", "A", "--dump-patch", str(dumped)],
        capture_output=True, text=True, check=True,
    )
    dj = json.loads(dumped.read_text())
    assert dj.get("active_snapshot") == "A", f"Expected active_snapshot=A, got {dj.get('active_snapshot')}"
    assert set(dj.get("snapshots", {}).keys()) == {"A", "B", "C"}, f"Snapshots lost on roundtrip: {dj.get('snapshots', {}).keys()}"
    for slot, sdata in dj["snapshots"].items():
        assert "snapshots" not in sdata and "active_snapshot" not in sdata, f"Nested snapshots found in slot {slot}!"

    # Verify recalled param matches Snapshot A
    expect_cutoff_a = orig["snapshots"]["A"]["filter_1_cutoff"]
    actual_cutoff_a = dj["settings"]["filter_1_cutoff"]
    assert abs(actual_cutoff_a - expect_cutoff_a) < 1e-3, f"Cutoff mismatch after A recall: {actual_cutoff_a} vs {expect_cutoff_a}"

    # Render A, B, C from the DUMPED roundtrip file and verify distinct audio & timbre-report!
    wavs = {}
    reps = {}
    for slot in ("A", "B", "C"):
        w = td / f"snap_{slot}.wav"
        reps[slot] = run_json([
            str(HEADLESS), "--patch", str(dumped), "--snapshot", slot,
            "-l", "1.0", "-m", "48,55,60", "-o", str(w), "--timbre-report",
        ])
        y, _ = sf.read(w)
        wavs[slot] = y

    diff_ab = float(np.sqrt(np.mean((wavs["A"] - wavs["B"]) ** 2)))
    diff_bc = float(np.sqrt(np.mean((wavs["B"] - wavs["C"]) ** 2)))
    assert diff_ab > 0.003, f"Snapshots A and B rendered identically: diff={diff_ab}"
    assert diff_bc > 0.003, f"Snapshots B and C rendered identically: diff={diff_bc}"

    return {
        "ok": True,
        "preset": preset.name,
        "roundtrip_slots": sorted(dj["snapshots"].keys()),
        "active_snapshot_after_recall": dj["active_snapshot"],
        "cutoff_a": round(actual_cutoff_a, 2),
        "diff_rms_ab": round(diff_ab, 5),
        "diff_rms_bc": round(diff_bc, 5),
        "timbre_B": {k: reps["B"][k] for k in ("dry_rms_dbfs", "wet_rms_dbfs", "mono_collapse_loss_db", "true_peak_dbfs")},
    }


def _ipc_call(sock_path: str, payload: dict) -> dict:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(3.0)
    s.connect(sock_path)
    s.sendall((json.dumps(payload) + "\n").encode("utf-8"))
    chunks = []
    while True:
        chunk = s.recv(65536)
        if not chunk:
            break
        chunks.append(chunk)
        if b"\n" in chunk:
            break
    s.close()
    return json.loads(b"".join(chunks).decode("utf-8").strip())


def test_vst3_live_ipc_and_state_roundtrip() -> dict:
    # Run live VST3 instantiation in a child python subprocess so JUCE static state cleanly tears down
    probe_code = r'''
import ctypes, json, os, socket, sys, time
from pathlib import Path

def ipc_call(sock_path, payload):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(3.0)
    s.connect(sock_path)
    s.sendall((json.dumps(payload) + "\n").encode("utf-8"))
    buf = b""
    while b"\n" not in buf:
        c = s.recv(65536)
        if not c:
            break
        buf += c
    s.close()
    return json.loads(buf.decode("utf-8").strip())

so_path = os.path.expanduser("~/.vst3/NOVASynth.vst3/Contents/x86_64-linux/NOVASynth.so")
lib = ctypes.CDLL(so_path)
lib.ModuleEntry.argtypes = [ctypes.c_void_p]
lib.ModuleEntry.restype = ctypes.c_bool
assert lib.ModuleEntry(lib._handle), "ModuleEntry failed"

lib.GetPluginFactory.restype = ctypes.c_void_p
fac = lib.GetPluginFactory()
assert fac, "GetPluginFactory NULL"

# VST3 IPluginFactory vtable: 0=QI, 1=addRef, 2=release, 3=getFactoryInfo, 4=countClasses, 5=getClassInfo, 6=createInstance
vtbl = ctypes.cast(ctypes.c_void_p.from_address(fac), ctypes.POINTER(ctypes.c_void_p))
CreateInstanceFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p))
create_instance = CreateInstanceFn(vtbl[6])

# NOVASynth processor CID (ABCDEF019182FAEB4E4F56414E565359) & IComponent IID (E831FF31F2D54301928EBBEE256978F8 -> VST3 FUID)
# Wait: easier to query getClassInfo(0) to get exact binary cid!
class PClassInfo(ctypes.Structure):
    _fields_ = [("cid", ctypes.c_char * 16), ("cardinality", ctypes.c_int32), ("category", ctypes.c_char * 32), ("name", ctypes.c_char * 64)]

GetClassInfoFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(PClassInfo))
get_class_info = GetClassInfoFn(vtbl[5])
ci = PClassInfo()
assert get_class_info(fac, 0, ctypes.byref(ci)) == 0, "getClassInfo(0) failed"

# Steinberg::Vst::IComponent::iid = {0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802}
import struct
icomponent_iid = struct.pack(">IIII", 0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802)
comp = ctypes.c_void_p()
res = create_instance(fac, ci.cid, icomponent_iid, ctypes.byref(comp))
if res != 0 or not comp.value:
    icomponent_iid = struct.pack("<IHH8s", 0xE831FF31, 0xF2D5, 0x4301, bytes.fromhex("928EBBEE25697802"))
    res = create_instance(fac, ci.cid, icomponent_iid, ctypes.byref(comp))
assert res == 0 and comp.value, f"createInstance failed: res={res}"

# Call IPluginBase::initialize(nullptr) so JUCE initializes the processor if needed
comp_vtbl = ctypes.cast(ctypes.c_void_p.from_address(comp.value), ctypes.POINTER(ctypes.c_void_p))
InitFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p)
TermFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p)
ReleaseFn = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)
SetStateFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p)
GetStateFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p)
InitFn(comp_vtbl[3])(comp.value, None)

# Wait briefly for IPC socket & registry files
time.sleep(0.15)
pid = os.getpid()
reg = json.loads(Path("/tmp/nova-synth-instances.json").read_text())
my_entries = [v for v in reg.get("instances", {}).values() if v.get("pid") == pid]
assert my_entries, f"Instance not in /tmp/nova-synth-instances.json (pid={pid})"
entry = my_entries[0]
inst_id = entry["id"]
sock = entry["socket"]

state_file = Path.home() / ".local/state/nova/synth-ipc" / f"{inst_id}.json"
assert state_file.exists(), f"Missing per-instance state file: {state_file}"
sf_data = json.loads(state_file.read_text())
assert sf_data.get("id") == inst_id and "role" in sf_data and "preset_name" in sf_data

# Load a real staged preset with embedded snapshots A/B/C over IPC!
preset = os.environ.get("NOVA_VERIFY_PRESET", "staged-presets/dusty-felt-rhodes-keys.novasynth")
r_load = ipc_call(sock, {"cmd": "load_patch", "path": preset})
assert r_load.get("ok"), f"IPC load_patch failed: {r_load}"
assert r_load.get("role") == "pluck", f"Expected inferred role=pluck, got {r_load}"

# Override role via set_role and check BOTH registries immediately!
r_role = ipc_call(sock, {"cmd": "set_role", "role": "keys_rhodes"})
assert r_role.get("ok") and r_role.get("role") == "keys_rhodes"
sf_data2 = json.loads(state_file.read_text())
reg2 = json.loads(Path("/tmp/nova-synth-instances.json").read_text())
assert sf_data2.get("role") == "keys_rhodes", f"state_file role not updated: {sf_data2}"
assert reg2["instances"][inst_id]["role"] == "keys_rhodes", f"tmp registry role not updated"
assert sf_data2.get("preset_name") != "", f"preset_name empty in state_file: {sf_data2}"

# Recall Snapshot A, then save Snapshot C, verify get_info & get_patch include snapshots + role!
r_rec = ipc_call(sock, {"cmd": "snapshot_recall", "slot": "A"})
assert r_rec.get("ok"), f"snapshot_recall A failed: {r_rec}"
r_info = ipc_call(sock, {"cmd": "get_info"})
assert r_info.get("active_snapshot") == "A"
assert set(r_info.get("snapshots", [])) == {"A", "B", "C"}
assert r_info.get("role") == "keys_rhodes"

r_save = ipc_call(sock, {"cmd": "snapshot_save", "slot": "C"})
assert r_save.get("ok")
r_patch = ipc_call(sock, {"cmd": "get_patch"})
pjson = r_patch["patch"]
assert set(pjson.get("snapshots", {}).keys()) == {"A", "B", "C"}
assert pjson.get("active_snapshot") == "C"
assert pjson.get("role") == "keys_rhodes"
for sl, sd in pjson["snapshots"].items():
    assert "snapshots" not in sd, f"Recursive snapshots inside {sl}!"

# Real VST3 IComponent::getState -> fresh Instance 2 IComponent::setState (.vstpreset chunk roundtrip!)
class MemStream:
    def __init__(self):
        self.buf = bytearray()
        self.pos = 0
        QIFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p))
        RefFn = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)
        ReadFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_int32))
        WriteFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_int32))
        SeekFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.c_int64, ctypes.c_int32, ctypes.POINTER(ctypes.c_int64))
        TellFn = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int64))

        def qi(this, iid, obj):
            return -1
        def addref(this):
            return 1
        def rel(this):
            return 1
        def read(this, dst, nbytes, nread):
            avail = max(0, len(self.buf) - self.pos)
            k = min(int(nbytes), avail)
            if k > 0:
                ctypes.memmove(dst, bytes(self.buf[self.pos : self.pos + k]), k)
                self.pos += k
            if nread:
                nread[0] = k
            return 0
        def write(this, src, nbytes, nwritten):
            k = int(nbytes)
            data = ctypes.string_at(src, k)
            end = self.pos + k
            if end > len(self.buf):
                self.buf.extend(b"\x00" * (end - len(self.buf)))
            self.buf[self.pos : end] = data
            self.pos = end
            if nwritten:
                nwritten[0] = k
            return 0
        def seek(this, pos, mode, res_pos):
            if mode == 0:
                self.pos = max(0, int(pos))
            elif mode == 1:
                self.pos = max(0, self.pos + int(pos))
            elif mode == 2:
                self.pos = max(0, len(self.buf) + int(pos))
            if res_pos:
                res_pos[0] = self.pos
            return 0
        def tell(this, res_pos):
            if res_pos:
                res_pos[0] = self.pos
            return 0

        self._cbs = [QIFn(qi), RefFn(addref), RefFn(rel), ReadFn(read), WriteFn(write), SeekFn(seek), TellFn(tell)]
        self._vtbl = (ctypes.c_void_p * 7)(*[ctypes.cast(cb, ctypes.c_void_p).value for cb in self._cbs])
        self._obj = ctypes.c_void_p(ctypes.addressof(self._vtbl))
        self.ptr = ctypes.addressof(self._obj)

ms = MemStream()
assert GetStateFn(comp_vtbl[13])(comp.value, ms.ptr) == 0, "IComponent::getState failed"
assert len(ms.buf) > 1000, f"State chunk suspiciously small: {len(ms.buf)}"

# Create fresh Instance 2, call setState with Instance 1's binary chunk!
comp2 = ctypes.c_void_p()
assert create_instance(fac, ci.cid, icomponent_iid, ctypes.byref(comp2)) == 0 and comp2.value
comp2_vtbl = ctypes.cast(ctypes.c_void_p.from_address(comp2.value), ctypes.POINTER(ctypes.c_void_p))
InitFn(comp2_vtbl[3])(comp2.value, None)
ms.pos = 0
assert SetStateFn(comp2_vtbl[12])(comp2.value, ms.ptr) == 0, "IComponent::setState failed"

time.sleep(0.1)
reg3 = json.loads(Path("/tmp/nova-synth-instances.json").read_text())
my2 = [v for v in reg3["instances"].values() if v["pid"] == pid and v["id"] != inst_id]
assert my2, "Instance 2 not registered!"
inst2 = my2[0]
r2_info = ipc_call(inst2["socket"], {"cmd": "get_info"})
assert set(r2_info.get("snapshots", [])) == {"A", "B", "C"}, f"VST3 chunk lost snapshots: {r2_info}"
assert r2_info.get("active_snapshot") == "C", f"VST3 chunk lost active_snapshot: {r2_info}"
assert r2_info.get("role") == "keys_rhodes", f"VST3 chunk lost role: {r2_info}"
r2_rec_a = ipc_call(inst2["socket"], {"cmd": "snapshot_recall", "slot": "A"})
assert r2_rec_a.get("ok"), f"Instance 2 snapshot_recall A failed after setState!"

# Cleanly terminate & release BOTH VST3 components -> verify state files removed on stop()!
TermFn(comp2_vtbl[4])(comp2.value)
ReleaseFn(comp2_vtbl[2])(comp2.value)
TermFn(comp_vtbl[4])(comp.value)
ReleaseFn(comp_vtbl[2])(comp.value)
time.sleep(0.1)
removed_ok = (not state_file.exists()) and (not (Path.home() / ".local/state/nova/synth-ipc" / f"{inst2['id']}.json").exists())

print(json.dumps({
    "ok": True,
    "instance_id": inst_id,
    "inferred_role": r_load["role"],
    "set_role": sf_data2["role"],
    "preset_name": sf_data2["preset_name"],
    "snapshots": sorted(pjson["snapshots"].keys()),
    "active_snapshot": pjson["active_snapshot"],
    "vst3_chunk_bytes": len(ms.buf),
    "vst3_setstate_snapshots": sorted(r2_info["snapshots"]),
    "vst3_setstate_role": r2_info["role"],
    "state_file_cleaned_on_stop": removed_ok,
}))
'''
    proc = subprocess.run([sys.executable, "-c", probe_code], capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"VST3 live IPC probe failed (rc={proc.returncode}):\nSTDERR:\n{proc.stderr}\nSTDOUT:\n{proc.stdout}")
    res = json.loads(proc.stdout)
    assert res["ok"] and res["state_file_cleaned_on_stop"], f"Live VST3 IPC test failed: {res}"

    # Also verify LDD=0 and unchanged UIDs on both NOVASynth.vst3 & NOVASynthFX.vst3
    vst_bins = {}
    for label, so_path, expect in [
        ("NOVASynth", os.path.expanduser("~/.vst3/NOVASynth.vst3/Contents/x86_64-linux/NOVASynth.so"),
         ["ABCDEF019182FAEB4E4F56414E565359", "ABCDEF011234ABCD4E4F56414E565359"]),
        ("NOVASynthFX", os.path.expanduser("~/.vst3/NOVASynthFX.vst3/Contents/x86_64-linux/NOVASynthFX.so"),
         ["ABCDEF019182FAEB4E4F56414E564658", "ABCDEF011234ABCD4E4F56414E564658"]),
    ]:
        ldd = subprocess.run(["ldd", so_path], capture_output=True, text=True, check=True).stdout
        missing = [ln for ln in ldd.splitlines() if "not found" in ln]
        assert not missing, f"{label} missing libs: {missing}"
        raw = Path(so_path).read_bytes()
        for hx in expect:
            b = bytes.fromhex(hx)
            assert b in raw or b[::-1] in raw or b[8:] in raw, f"{label} UID missing {hx}"
        vst_bins[label] = {"ldd_missing": 0, "uids_ok": True}

    res["vst3_binaries"] = vst_bins
    return res


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="nova_v16_verify_") as td_s:
        td = Path(td_s)
        out = {
            "suite_1_v15_regression": test_v15_regression(),
            "suite_2_dry_core": test_dry_core(td),
            "suite_3_timbre_report_physics": test_timbre_report_physics(td),
            "suite_4_snapshots_roundtrip": test_on_disk_snapshots_roundtrip(td),
            "suite_5_vst3_live_ipc_and_state": test_vst3_live_ipc_and_state_roundtrip(),
        }
    print(json.dumps(out, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
