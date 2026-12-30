/* NOVA Synth Headless Offline Renderer (GPLv3)
 *
 * Zero-X11 CLI & persistent NDJSON --worker compiling NOVA Synth's exact
 * SoundEngine (including NovaOutputBus) to render 48kHz stereo WAVs at 150x+
 * real-time (<80ms for 4 bars, <15ms/job overhead in --worker mode).
 *
 * Usage:
 *   nova-synth-headless --patch patch.novasynth -o out.wav --bpm 128 --bars 4 \
 *       --midi-json notes.json [--sr 48000] [--oversampling 0|1|2] \
 *       [--params '{"filter_1_cutoff":72}'] [--automation-json auto.json] \
 *       [--patch-overrides-json ov.json] [--snapshot A|B|C] [--dry-core] [--timbre-report]
 *   nova-synth-headless --worker [--patch base.novasynth]
 *   nova-synth-fx-headless --worker [--patch base.novasynthfx]
 */

#include "JuceHeader.h"
#include "json/json.h"
#include "load_save.h"
#include "modulation_connection_processor.h"
#include "nova_output_bus.h"
#include "nova_pitch_processor.h"
#if NOVA_FX_PLUGIN
#include "nova_neural_timbre.h"
#endif
#include "nova_spectral_morph.h"
#include "nova_studio_fx.h"
#include "comb_filter.h"
#include "delay.h"
#include "reverb.h"
#include "synth_oscillator.h"
#include "sound_engine.h"
#include "synth_base.h"
#include "synth_parameters.h"
#include "tuning.h"
#include "wave_frame.h"
#include "wave_source.h"
#include "wavetable_group.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <vector>

using json = nlohmann::json;

namespace {

struct NoteEvent {
  int sample = 0;
  int note = 60;
  float velocity = 0.8f;
  bool is_on = true;
  int channel = 0;
};

struct AutomationPoint {
  double t_sec = 0.0;
  float val = 0.0f;
};

struct AutomationCurve {
  std::string param;
  std::vector<AutomationPoint> pts;
  bool step = false;
  float min_v = -1e9f;
  float max_v = 1e9f;
  bool has_bounds = false;
};

struct CcEvent {
  int sample = 0;
  int cc = 1;
  int channel = 0;
  float val_01 = 0.0f;
  std::string mapped_param;
};

struct CcCurve {
  int cc = 1;
  int channel = 0;
  std::vector<AutomationPoint> pts;
  bool step = false;
  std::string mapped_param;
};

struct PatchOverrideReport {
  bool touched_modulations = false;
  bool touched_lfos = false;
  bool touched_wavetables = false;
  int modulations_applied = 0;
  int lfos_applied = 0;
  int wavetables_applied = 0;
  int params_applied = 0;
};

std::string toLowerTrim(const std::string& in) {
  size_t a = 0;
  while (a < in.size() && std::isspace(static_cast<unsigned char>(in[a])))
    ++a;
  size_t b = in.size();
  while (b > a && std::isspace(static_cast<unsigned char>(in[b - 1])))
    --b;
  std::string out;
  out.reserve(b - a);
  for (size_t i = a; i < b; ++i)
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(in[i]))));
  return out;
}

File resolvePath(const std::string& p) {
  String sp(p);
  return sp.startsWith("/") ? File(sp) : File::getCurrentWorkingDirectory().getChildFile(sp);
}

String getArgValue(int argc, const char* argv[], const char* short_flag, const char* long_flag) {
  for (int i = 1; i < argc - 1; ++i) {
    std::string a = argv[i];
    if ((short_flag && a == short_flag) || (long_flag && a == long_flag))
      return argv[i + 1];
  }
  return "";
}

bool hasFlag(int argc, const char* argv[], const char* short_flag, const char* long_flag) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if ((short_flag && a == short_flag) || (long_flag && a == long_flag))
      return true;
  }
  return false;
}

bool parseNoteEventsFromJson(const json& arr, double bpm, int sr, std::vector<NoteEvent>& out_events, double& max_end_sec) {
  const json* list = nullptr;
  if (arr.is_array())
    list = &arr;
  else if (arr.is_object() && arr.count("notes") && arr["notes"].is_array())
    list = &arr["notes"];
  else
    return false;

  double sec_per_beat = 60.0 / std::max(10.0, bpm);
  for (const json& ev : *list) {
    if (!ev.is_object())
      continue;
    int note = ev.value("note", ev.value("pitch", ev.value("midi", 48)));
    note = std::clamp(note, 0, 127);

    double start_sec = 0.0;
    if (ev.count("start_sec"))
      start_sec = ev["start_sec"].get<double>();
    else {
      double start_beat = ev.value("start_beat", ev.value("start", ev.value("beat", 0.0)));
      start_sec = start_beat * sec_per_beat;
    }

    double dur_sec = sec_per_beat;
    if (ev.count("dur_sec"))
      dur_sec = ev["dur_sec"].get<double>();
    else {
      double dur_beats = ev.value("dur_beats", ev.value("duration", ev.value("dur", 1.0)));
      dur_sec = dur_beats * sec_per_beat;
    }

    float vel = ev.value("vel", ev.value("velocity", 0.8f));
    if (vel > 1.0f)
      vel = std::clamp(vel / 127.0f, 0.01f, 1.0f);
    else
      vel = std::clamp(vel, 0.01f, 1.0f);

    int channel = std::clamp(ev.value("channel", ev.value("ch", 0)), 0, vital::kNumMidiChannels - 1);
    int on_sample = std::max(0, static_cast<int>(std::llround(start_sec * sr)));
    int off_sample = std::max(on_sample + 64, static_cast<int>(std::llround((start_sec + dur_sec) * sr)));
    out_events.push_back({ on_sample, note, vel, true, channel });
    out_events.push_back({ off_sample, note, 0.5f, false, channel });
    max_end_sec = std::max(max_end_sec, start_sec + dur_sec);
  }
  return !out_events.empty();
}

std::vector<int> parseSimpleNotes(const String& s) {
  std::vector<int> notes;
  if (s.isEmpty())
    return notes;
  StringArray tokens;
  tokens.addTokens(s, ",", "");
  for (const String& tok : tokens) {
    String trimmed = tok.trim();
    if (trimmed.isEmpty())
      continue;
    bool all_digits = true;
    for (int i = 0; i < trimmed.length(); ++i) {
      if (!CharacterFunctions::isDigit(trimmed[i]) && !(i == 0 && trimmed[i] == '-')) {
        all_digits = false;
        break;
      }
    }
    int midi = all_digits ? trimmed.getIntValue() : Tuning::noteToMidiKey(trimmed);
    if (midi >= 0 && midi <= 127)
      notes.push_back(midi);
  }
  return notes;
}

void setControlClamped(HeadlessSynth& synth, const std::string& name, float val) {
  auto& controls = synth.getControls();
  auto it = controls.find(name);
  if (it == controls.end())
    return;
  if (vital::Parameters::isParameter(name)) {
    const vital::ValueDetails& d = vital::Parameters::getDetails(name);
    val = std::clamp(val, d.min, d.max);
  }
  it->second->set(val);
  if (name == "mod_wheel")
    synth.getEngine()->setModWheelAllChannels(val);
  else if (name == "pitch_wheel")
    synth.getEngine()->setZonedPitchWheel(val, 0, vital::kNumMidiChannels - 1);
}

int applyParamOverridesJson(HeadlessSynth& synth, const json& overrides) {
  if (!overrides.is_object())
    return 0;
  auto& controls = synth.getControls();
  int count = 0;
  for (auto it = overrides.begin(); it != overrides.end(); ++it) {
    if (!it.value().is_number())
      continue;
    const std::string name = it.key();
    if (controls.count(name) == 0)
      continue;
    setControlClamped(synth, name, it.value().get<float>());
    ++count;
  }
  return count;
}

void applyParamOverrides(HeadlessSynth& synth, const std::string& params_json_str) {
  if (params_json_str.empty())
    return;
  json overrides = json::parse(params_json_str);
  applyParamOverridesJson(synth, overrides);
}

// ---------- Automation (piecewise-linear parameter curves + pitchbend + CC) ----------

double parsePointTimeSec(const json& pt, double bpm, const std::string& default_units) {
  double sec_per_beat = 60.0 / std::max(10.0, bpm);
  if (pt.is_array() && pt.size() >= 2 && pt[0].is_number()) {
    double x = pt[0].get<double>();
    std::string u = toLowerTrim(default_units);
    if (u == "sec" || u == "secs" || u == "seconds" || u == "s")
      return std::max(0.0, x);
    if (u == "bar" || u == "bars")
      return std::max(0.0, x * 4.0 * sec_per_beat);
    return std::max(0.0, x * sec_per_beat);
  }
  if (pt.is_object()) {
    if (pt.count("sec") && pt["sec"].is_number())
      return std::max(0.0, pt["sec"].get<double>());
    if (pt.count("time") && pt["time"].is_number())
      return std::max(0.0, pt["time"].get<double>());
    if (pt.count("t") && pt["t"].is_number()) {
      double x = pt["t"].get<double>();
      std::string u = toLowerTrim(default_units);
      if (u == "sec" || u == "secs" || u == "seconds" || u == "s")
        return std::max(0.0, x);
      return std::max(0.0, x * sec_per_beat);
    }
    if (pt.count("beat") && pt["beat"].is_number())
      return std::max(0.0, pt["beat"].get<double>() * sec_per_beat);
    if (pt.count("beats") && pt["beats"].is_number())
      return std::max(0.0, pt["beats"].get<double>() * sec_per_beat);
    if (pt.count("bar") && pt["bar"].is_number())
      return std::max(0.0, pt["bar"].get<double>() * 4.0 * sec_per_beat);
    if (pt.count("bars") && pt["bars"].is_number())
      return std::max(0.0, pt["bars"].get<double>() * 4.0 * sec_per_beat);
  }
  return 0.0;
}

float parsePointVal(const json& pt, float def = 0.0f) {
  if (pt.is_array() && pt.size() >= 2 && pt[1].is_number())
    return pt[1].get<float>();
  if (pt.is_object()) {
    if (pt.count("value") && pt["value"].is_number())
      return pt["value"].get<float>();
    if (pt.count("val") && pt["val"].is_number())
      return pt["val"].get<float>();
    if (pt.count("v") && pt["v"].is_number())
      return pt["v"].get<float>();
  }
  return def;
}

float normalizePitchbendVal(const json& pt, float bend_range) {
  if (pt.is_object()) {
    if (pt.count("semitones") && pt["semitones"].is_number()) {
      float br = std::max(0.5f, bend_range);
      return std::clamp(pt["semitones"].get<float>() / br, -1.0f, 1.0f);
    }
    if (pt.count("raw") && pt["raw"].is_number()) {
      float raw = pt["raw"].get<float>();
      return std::clamp((raw - 8192.0f) / 8192.0f, -1.0f, 1.0f);
    }
  }
  float v = parsePointVal(pt, 0.0f);
  if (std::abs(v) > 1.5f)
    return std::clamp((v - 8192.0f) / 8192.0f, -1.0f, 1.0f);
  return std::clamp(v, -1.0f, 1.0f);
}

float normalizeCc01(float raw) {
  if (raw > 1.0f)
    return std::clamp(raw / 127.0f, 0.0f, 1.0f);
  return std::clamp(raw, 0.0f, 1.0f);
}

void applyCcValue(HeadlessSynth& synth, int cc, int channel, float val_01, int sample_offset,
                  const std::string& mapped_param) {
  vital::SoundEngine* engine = synth.getEngine();
  auto& controls = synth.getControls();
  int ch = std::clamp(channel, 0, vital::kNumMidiChannels - 1);
  val_01 = std::clamp(val_01, 0.0f, 1.0f);

  if (!mapped_param.empty() && controls.count(mapped_param)) {
    float v = val_01;
    if (vital::Parameters::isParameter(mapped_param)) {
      const vital::ValueDetails& d = vital::Parameters::getDetails(mapped_param);
      v = d.min + val_01 * (d.max - d.min);
    }
    setControlClamped(synth, mapped_param, v);
  }

  switch (cc) {
    case 1: // Mod wheel
      engine->setModWheelAllChannels(val_01);
      if (controls.count("mod_wheel"))
        controls["mod_wheel"]->set(val_01);
      break;
    case 64: // Sustain pedal
      if (val_01 >= 0.5f)
        engine->sustainOn(ch);
      else
        engine->sustainOff(sample_offset, ch);
      break;
    case 66: // Sostenuto
      if (val_01 >= 0.5f)
        engine->sostenutoOn(ch);
      else
        engine->sostenutoOff(sample_offset, ch);
      break;
    case 74: // Slide / Brightness
      engine->setChannelSlide(ch, val_01, sample_offset);
      break;
    case 123: // All Notes Off
      engine->allNotesOff(sample_offset, ch);
      break;
    default:
      break;
  }
}

struct AutomationSchedule {
  std::vector<AutomationCurve> curves;
  std::vector<AutomationPoint> pitchbend_pts;
  bool pitchbend_step = false;
  std::vector<CcEvent> cc_events;
  std::vector<CcCurve> cc_curves;

  bool empty() const {
    return curves.empty() && pitchbend_pts.empty() && cc_events.empty() && cc_curves.empty();
  }

  static float evalCurve(const std::vector<AutomationPoint>& pts, double t_sec, bool step) {
    if (pts.empty())
      return 0.0f;
    if (pts.size() == 1 || t_sec <= pts.front().t_sec)
      return pts.front().val;
    if (t_sec >= pts.back().t_sec)
      return pts.back().val;

    // Binary search for first point with t_sec > target
    auto it = std::upper_bound(pts.begin(), pts.end(), t_sec,
                               [](double t, const AutomationPoint& p) { return t < p.t_sec; });
    if (it == pts.begin())
      return pts.front().val;
    if (it == pts.end())
      return pts.back().val;
    const AutomationPoint& p1 = *it;
    const AutomationPoint& p0 = *(it - 1);
    if (step)
      return p0.val;
    double dt = p1.t_sec - p0.t_sec;
    if (dt <= 1e-12)
      return p0.val;
    double alpha = std::clamp((t_sec - p0.t_sec) / dt, 0.0, 1.0);
    return static_cast<float>(p0.val + (p1.val - p0.val) * alpha);
  }

  bool parseFromJson(const json& j, double bpm, int sr, float pitch_bend_range, std::string& err) {
    curves.clear();
    pitchbend_pts.clear();
    pitchbend_step = false;
    cc_events.clear();
    cc_curves.clear();

    if (!j.is_object()) {
      err = "automation JSON must be an object";
      return false;
    }

    std::string top_units = j.value("units", std::string("beat"));

    auto addCurveFromSpec = [&](const std::string& param_name, const json& spec) {
      if (param_name.empty())
        return;
      AutomationCurve c;
      c.param = param_name;
      std::string units = top_units;
      const json* pts_arr = nullptr;
      if (spec.is_array()) {
        pts_arr = &spec;
      }
      else if (spec.is_object()) {
        units = spec.value("units", top_units);
        std::string mode = toLowerTrim(spec.value("curve", spec.value("interp", std::string("linear"))));
        c.step = (mode == "step" || mode == "hold");
        if (spec.count("points") && spec["points"].is_array())
          pts_arr = &spec["points"];
      }
      if (!pts_arr || pts_arr->empty())
        return;

      for (const json& pt : *pts_arr) {
        AutomationPoint ap;
        ap.t_sec = parsePointTimeSec(pt, bpm, units);
        ap.val = parsePointVal(pt, 0.0f);
        c.pts.push_back(ap);
      }
      std::stable_sort(c.pts.begin(), c.pts.end(), [](const AutomationPoint& a, const AutomationPoint& b) {
        return a.t_sec < b.t_sec;
      });
      if (vital::Parameters::isParameter(param_name)) {
        const vital::ValueDetails& d = vital::Parameters::getDetails(param_name);
        c.min_v = d.min;
        c.max_v = d.max;
        c.has_bounds = true;
      }
      curves.push_back(std::move(c));
    };

    bool had_explicit_section = false;
    for (const char* key : { "curves", "params", "parameters" }) {
      if (!j.count(key))
        continue;
      had_explicit_section = true;
      const json& sec = j[key];
      if (sec.is_object()) {
        for (auto it = sec.begin(); it != sec.end(); ++it)
          addCurveFromSpec(it.key(), it.value());
      }
      else if (sec.is_array()) {
        for (const json& item : sec) {
          if (item.is_object()) {
            std::string pname = item.value("param", item.value("name", std::string("")));
            addCurveFromSpec(pname, item);
          }
        }
      }
    }

    for (const char* key : { "pitchbend", "pitch_bend" }) {
      if (!j.count(key))
        continue;
      had_explicit_section = true;
      const json& pb = j[key];
      std::string units = top_units;
      const json* pts_arr = nullptr;
      if (pb.is_array()) {
        pts_arr = &pb;
      }
      else if (pb.is_object()) {
        units = pb.value("units", top_units);
        std::string mode = toLowerTrim(pb.value("curve", pb.value("interp", std::string("linear"))));
        pitchbend_step = (mode == "step" || mode == "hold");
        if (pb.count("points") && pb["points"].is_array())
          pts_arr = &pb["points"];
      }
      if (pts_arr) {
        for (const json& pt : *pts_arr) {
          AutomationPoint ap;
          ap.t_sec = parsePointTimeSec(pt, bpm, units);
          ap.val = normalizePitchbendVal(pt, pitch_bend_range);
          pitchbend_pts.push_back(ap);
        }
        std::stable_sort(pitchbend_pts.begin(), pitchbend_pts.end(),
                         [](const AutomationPoint& a, const AutomationPoint& b) { return a.t_sec < b.t_sec; });
      }
    }

    for (const char* key : { "cc", "cc_events" }) {
      if (!j.count(key))
        continue;
      had_explicit_section = true;
      const json& ccj = j[key];
      if (ccj.is_array()) {
        for (const json& item : ccj) {
          if (!item.is_object())
            continue;
          int cc_num = std::clamp(item.value("cc", item.value("controller", 1)), 0, 127);
          int ch = std::clamp(item.value("channel", 0), 0, 15);
          std::string mparam = item.value("param", std::string(""));
          if (item.count("points") && item["points"].is_array()) {
            CcCurve ccv;
            ccv.cc = cc_num;
            ccv.channel = ch;
            ccv.mapped_param = mparam;
            std::string units = item.value("units", top_units);
            std::string mode = toLowerTrim(item.value("curve", item.value("interp", std::string("linear"))));
            ccv.step = (mode == "step" || mode == "hold");
            for (const json& pt : item["points"]) {
              AutomationPoint ap;
              ap.t_sec = parsePointTimeSec(pt, bpm, units);
              ap.val = normalizeCc01(parsePointVal(pt, 0.0f));
              ccv.pts.push_back(ap);
            }
            std::stable_sort(ccv.pts.begin(), ccv.pts.end(),
                             [](const AutomationPoint& a, const AutomationPoint& b) { return a.t_sec < b.t_sec; });
            if (!ccv.pts.empty())
              cc_curves.push_back(std::move(ccv));
          }
          else {
            CcEvent ev;
            double t = parsePointTimeSec(item, bpm, item.value("units", top_units));
            ev.sample = std::max(0, static_cast<int>(std::llround(t * sr)));
            ev.cc = cc_num;
            ev.channel = ch;
            ev.val_01 = normalizeCc01(parsePointVal(item, 0.0f));
            ev.mapped_param = mparam;
            cc_events.push_back(std::move(ev));
          }
        }
      }
      else if (ccj.is_object()) {
        for (auto it = ccj.begin(); it != ccj.end(); ++it) {
          int cc_num = std::clamp(std::atoi(it.key().c_str()), 0, 127);
          CcCurve ccv;
          ccv.cc = cc_num;
          ccv.channel = 0;
          std::string units = top_units;
          const json* pts_arr = nullptr;
          if (it.value().is_array())
            pts_arr = &it.value();
          else if (it.value().is_object() && it.value().count("points") && it.value()["points"].is_array()) {
            units = it.value().value("units", top_units);
            ccv.mapped_param = it.value().value("param", std::string(""));
            pts_arr = &it.value()["points"];
          }
          if (pts_arr) {
            for (const json& pt : *pts_arr) {
              AutomationPoint ap;
              ap.t_sec = parsePointTimeSec(pt, bpm, units);
              ap.val = normalizeCc01(parsePointVal(pt, 0.0f));
              ccv.pts.push_back(ap);
            }
            std::stable_sort(ccv.pts.begin(), ccv.pts.end(),
                             [](const AutomationPoint& a, const AutomationPoint& b) { return a.t_sec < b.t_sec; });
            if (!ccv.pts.empty())
              cc_curves.push_back(std::move(ccv));
          }
        }
      }
    }

    // Shorthand: top-level {"filter_1_cutoff": [[0, 30], [4, 110]]}
    if (!had_explicit_section) {
      for (auto it = j.begin(); it != j.end(); ++it) {
        if (it.key() == "units")
          continue;
        if (it.value().is_array() || (it.value().is_object() && it.value().count("points")))
          addCurveFromSpec(it.key(), it.value());
      }
    }

    std::stable_sort(cc_events.begin(), cc_events.end(), [](const CcEvent& a, const CcEvent& b) {
      return a.sample < b.sample;
    });
    return true;
  }

  void applyAtBlock(HeadlessSynth& synth, double t_sec, int sample_pos, int block_len,
                    size_t& cc_ev_idx, bool apply_discrete) const {
    auto& controls = synth.getControls();
    vital::SoundEngine* engine = synth.getEngine();

    for (const auto& c : curves) {
      auto it = controls.find(c.param);
      if (it == controls.end())
        continue;
      float v = evalCurve(c.pts, t_sec, c.step);
      if (c.has_bounds)
        v = std::clamp(v, c.min_v, c.max_v);
      it->second->set(v);
      if (c.param == "mod_wheel")
        engine->setModWheelAllChannels(v);
      else if (c.param == "pitch_wheel")
        engine->setZonedPitchWheel(v, 0, vital::kNumMidiChannels - 1);
    }

    if (!pitchbend_pts.empty()) {
      float pb = std::clamp(evalCurve(pitchbend_pts, t_sec, pitchbend_step), -1.0f, 1.0f);
      engine->setZonedPitchWheel(pb, 0, vital::kNumMidiChannels - 1);
      if (controls.count("pitch_wheel"))
        controls["pitch_wheel"]->set(pb);
    }

    for (const auto& ccv : cc_curves) {
      float v01 = std::clamp(evalCurve(ccv.pts, t_sec, ccv.step), 0.0f, 1.0f);
      applyCcValue(synth, ccv.cc, ccv.channel, v01, 0, ccv.mapped_param);
    }

    if (apply_discrete) {
      while (cc_ev_idx < cc_events.size() && cc_events[cc_ev_idx].sample < sample_pos + block_len) {
        const CcEvent& ev = cc_events[cc_ev_idx++];
        int off = std::clamp(ev.sample - sample_pos, 0, std::max(0, block_len - 1));
        applyCcValue(synth, ev.cc, ev.channel, ev.val_01, off, ev.mapped_param);
      }
    }
  }
};

// ---------- Patch Overrides (modulations[], LFO shape/tempo, wavetable frames) ----------

int parseTempoValue(const json& v) {
  if (v.is_number())
    return std::clamp(static_cast<int>(std::lround(v.get<double>())), 0, 12);
  if (v.is_string()) {
    std::string s = toLowerTrim(v.get<std::string>());
    static const std::map<std::string, int> kMap = {
      {"freeze", 0}, {"32/1", 1}, {"16/1", 2}, {"8/1", 3}, {"4/1", 4}, {"2/1", 5},
      {"1/1", 6}, {"1/2", 7}, {"1/4", 8}, {"1/8", 9}, {"1/16", 10}, {"1/32", 11}, {"1/64", 12}
    };
    auto it = kMap.find(s);
    if (it != kMap.end())
      return it->second;
  }
  return 7;
}

int parseLfoSyncMode(const json& v) {
  if (v.is_number())
    return std::clamp(static_cast<int>(std::lround(v.get<double>())), 0, 4);
  if (v.is_string()) {
    std::string s = toLowerTrim(v.get<std::string>());
    if (s == "seconds" || s == "sec" || s == "hz" || s == "free") return 0;
    if (s == "tempo" || s == "sync") return 1;
    if (s == "dotted" || s == "tempo dotted" || s == "tempo_dotted") return 2;
    if (s == "triplet" || s == "triplets" || s == "tempo triplets" || s == "tempo_triplets") return 3;
    if (s == "keytrack") return 4;
  }
  return 1;
}

int parseLfoSyncType(const json& v) {
  if (v.is_number())
    return std::clamp(static_cast<int>(std::lround(v.get<double>())), 0, 5);
  if (v.is_string()) {
    std::string s = toLowerTrim(v.get<std::string>());
    if (s == "trigger") return 0;
    if (s == "sync") return 1;
    if (s == "envelope" || s == "env") return 2;
    if (s == "sustain" || s == "sustain envelope" || s == "sustain_envelope") return 3;
    if (s == "loop point" || s == "loop_point") return 4;
    if (s == "loop hold" || s == "loop_hold") return 5;
  }
  return 0;
}

int parseIndexedKey(const std::string& key, const std::string& prefix, int max_count) {
  std::string k = toLowerTrim(key);
  if (k.rfind(prefix, 0) == 0)
    k = k.substr(prefix.size());
  int idx = std::atoi(k.c_str());
  if (idx >= 1 && idx <= max_count)
    return idx - 1;
  return -1;
}

bool applySingleLfoOverride(HeadlessSynth& synth, int idx0, const json& item, PatchOverrideReport& rep) {
  if (idx0 < 0 || idx0 >= vital::kNumLfos || !item.is_object())
    return false;
  LineGenerator* lfo = synth.getLfoSource(idx0);
  if (!lfo)
    return false;

  bool shape_changed = false;
  if (item.count("shape") && item["shape"].is_string()) {
    std::string sh = toLowerTrim(item["shape"].get<std::string>());
    if (sh == "triangle" || sh == "tri") lfo->initTriangle();
    else if (sh == "sin" || sh == "sine") lfo->initSin();
    else if (sh == "square" || sh == "sqr") lfo->initSquare();
    else if (sh == "saw_up" || sh == "saw up" || sh == "ramp_up" || sh == "ramp up") lfo->initSawUp();
    else if (sh == "saw_down" || sh == "saw down" || sh == "ramp_down" || sh == "ramp down" || sh == "pluck") lfo->initSawDown();
    else if (sh == "linear" || sh == "line") lfo->initLinear();
    shape_changed = true;
  }

  if (item.count("points") && item["points"].is_array() && item["points"].size() >= 4) {
    json lg;
    int np = static_cast<int>(item["points"].size()) / 2;
    if (item.count("num_points") && item["num_points"].is_number())
      np = std::clamp(item["num_points"].get<int>(), 2, LineGenerator::kMaxPoints);
    np = std::min(np, static_cast<int>(item["points"].size()) / 2);
    lg["num_points"] = np;
    lg["points"] = item["points"];
    if (item.count("powers") && item["powers"].is_array() && static_cast<int>(item["powers"].size()) >= np) {
      lg["powers"] = item["powers"];
    }
    else {
      json pw = json::array();
      for (int p = 0; p < np; ++p)
        pw.push_back(0.0f);
      lg["powers"] = pw;
    }
    lg["smooth"] = item.value("smooth", false);
    lg["name"] = item.value("name", std::string("Custom"));
    lfo->jsonToState(lg);
    shape_changed = true;
  }
  else {
    if (item.count("smooth") && item["smooth"].is_boolean()) {
      lfo->setSmooth(item["smooth"].get<bool>());
      shape_changed = true;
    }
    if (item.count("name") && item["name"].is_string()) {
      lfo->setName(item["name"].get<std::string>());
      shape_changed = true;
    }
  }
  if (shape_changed)
    lfo->render();

  std::string pfx = "lfo_" + std::to_string(idx0 + 1) + "_";
  if (item.count("tempo")) {
    setControlClamped(synth, pfx + "tempo", static_cast<float>(parseTempoValue(item["tempo"])));
    // If tempo is specified without explicit sync, ensure tempo sync is active
    if (!item.count("sync"))
      setControlClamped(synth, pfx + "sync", 1.0f);
  }
  if (item.count("sync"))
    setControlClamped(synth, pfx + "sync", static_cast<float>(parseLfoSyncMode(item["sync"])));
  if (item.count("sync_type") || item.count("mode")) {
    const json& st = item.count("sync_type") ? item["sync_type"] : item["mode"];
    setControlClamped(synth, pfx + "sync_type", static_cast<float>(parseLfoSyncType(st)));
  }

  for (const char* k : { "frequency", "phase", "stereo", "fade_time", "delay_time",
                         "smooth_mode", "smooth_time", "keytrack_transpose", "keytrack_tune" }) {
    if (item.count(k) && item[k].is_number())
      setControlClamped(synth, pfx + k, item[k].get<float>());
  }

  rep.touched_lfos = true;
  rep.lfos_applied++;
  return true;
}

bool applySingleWavetableOverride(HeadlessSynth& synth, int idx0, const json& item,
                                  PatchOverrideReport& rep, std::string& err) {
  if (idx0 < 0 || idx0 >= vital::kNumOscillators)
    return false;
  std::string pfx = "osc_" + std::to_string(idx0 + 1) + "_";

  if (item.is_number()) {
    setControlClamped(synth, pfx + "wave_frame", item.get<float>());
    rep.params_applied++;
    return true;
  }
  if (!item.is_object())
    return false;

  if (item.count("on") && item["on"].is_number()) {
    setControlClamped(synth, pfx + "on", item["on"].get<float>());
    rep.params_applied++;
  }
  if (item.count("wave_frame") && item["wave_frame"].is_number()) {
    setControlClamped(synth, pfx + "wave_frame", item["wave_frame"].get<float>());
    rep.params_applied++;
  }
  else if (item.count("frame") && item["frame"].is_number()) {
    setControlClamped(synth, pfx + "wave_frame", item["frame"].get<float>());
    rep.params_applied++;
  }
  if (item.count("frame_spread") && item["frame_spread"].is_number()) {
    setControlClamped(synth, pfx + "frame_spread", item["frame_spread"].get<float>());
    rep.params_applied++;
  }

  WavetableCreator* wc = synth.getWavetableCreator(idx0);
  if (!wc)
    return true;

  bool wt_changed = false;

  // 1. Load external .vitaltable JSON file
  std::string file_path;
  if (item.count("file") && item["file"].is_string()) file_path = item["file"].get<std::string>();
  else if (item.count("vitaltable_path") && item["vitaltable_path"].is_string()) file_path = item["vitaltable_path"].get<std::string>();
  else if (item.count("path") && item["path"].is_string()) file_path = item["path"].get<std::string>();

  if (!file_path.empty()) {
    File wf = resolvePath(file_path);
    if (!wf.existsAsFile()) {
      err = "wavetable file not found: " + wf.getFullPathName().toStdString();
      return false;
    }
    json wj = json::parse(wf.loadFileAsString().toStdString());
    wc->jsonToState(wj);
    wc->render();
    wt_changed = true;
  }
  // 2. Full inline Vital wavetable JSON
  else if (item.count("wavetable_json") && item["wavetable_json"].is_object()) {
    wc->jsonToState(item["wavetable_json"]);
    wc->render();
    wt_changed = true;
  }
  else if (item.count("groups") && item["groups"].is_array()) {
    wc->jsonToState(item);
    wc->render();
    wt_changed = true;
  }
  // 3. Predefined shape or basic shapes table
  else if ((item.count("predefined") && item["predefined"].is_string()) ||
           (item.count("shape") && item["shape"].is_string())) {
    std::string sh = toLowerTrim(item.count("predefined") ? item["predefined"].get<std::string>()
                                                          : item["shape"].get<std::string>());
    if (sh == "init") {
      wc->init();
      wt_changed = true;
    }
    else if (sh == "predefined_waves" || sh == "basic_shapes" || sh == "basic") {
      wc->initPredefinedWaves();
      wt_changed = true;
    }
    else {
      vital::PredefinedWaveFrames::Shape shape = vital::PredefinedWaveFrames::kSaw;
      bool valid = true;
      if (sh == "sin" || sh == "sine") shape = vital::PredefinedWaveFrames::kSin;
      else if (sh == "saturated_sin" || sh == "sat_sin") shape = vital::PredefinedWaveFrames::kSaturatedSin;
      else if (sh == "triangle" || sh == "tri") shape = vital::PredefinedWaveFrames::kTriangle;
      else if (sh == "square" || sh == "sqr") shape = vital::PredefinedWaveFrames::kSquare;
      else if (sh == "pulse") shape = vital::PredefinedWaveFrames::kPulse;
      else if (sh == "saw" || sh == "sawtooth") shape = vital::PredefinedWaveFrames::kSaw;
      else valid = false;

      if (valid) {
        wc->clear();
        WavetableGroup* grp = new WavetableGroup();
        WaveSource* ws = new WaveSource();
        ws->insertNewKeyframe(0);
        ws->getKeyframe(0)->wave_frame()->copy(vital::PredefinedWaveFrames::getWaveFrame(shape));
        grp->addComponent(ws);
        wc->addGroup(grp);
        wc->setName(sh);
        wc->render();
        wt_changed = true;
      }
    }
  }
  // 4. Raw float frames: [[2048 floats], ...] or [2048 floats]
  else if (item.count("frames") && item["frames"].is_array() && !item["frames"].empty()) {
    std::vector<std::vector<float>> frame_list;
    if (item["frames"][0].is_array()) {
      for (const json& fr : item["frames"]) {
        if (!fr.is_array() || fr.empty())
          continue;
        std::vector<float> buf(vital::WaveFrame::kWaveformSize, 0.0f);
        const size_t fn = fr.size();
        for (int s = 0; s < vital::WaveFrame::kWaveformSize; ++s) {
          double src_pos = (static_cast<double>(s) * static_cast<double>(fn)) / vital::WaveFrame::kWaveformSize;
          size_t i0 = std::min(fn - 1, static_cast<size_t>(std::floor(src_pos)));
          size_t i1 = (i0 + 1) % fn;
          float frac = static_cast<float>(src_pos - static_cast<double>(i0));
          float v0 = fr[i0].get<float>();
          float v1 = fr[i1].get<float>();
          buf[static_cast<size_t>(s)] = v0 + frac * (v1 - v0);
        }
        frame_list.push_back(std::move(buf));
      }
    }
    else if (item["frames"][0].is_number()) {
      const size_t fn = item["frames"].size();
      std::vector<float> buf(vital::WaveFrame::kWaveformSize, 0.0f);
      for (int s = 0; s < vital::WaveFrame::kWaveformSize; ++s) {
        double src_pos = (static_cast<double>(s) * static_cast<double>(fn)) / vital::WaveFrame::kWaveformSize;
        size_t i0 = std::min(fn - 1, static_cast<size_t>(std::floor(src_pos)));
        size_t i1 = (i0 + 1) % fn;
        float frac = static_cast<float>(src_pos - static_cast<double>(i0));
        float v0 = item["frames"][i0].get<float>();
        float v1 = item["frames"][i1].get<float>();
        buf[static_cast<size_t>(s)] = v0 + frac * (v1 - v0);
      }
      frame_list.push_back(std::move(buf));
    }

    if (!frame_list.empty()) {
      wc->clear();
      WavetableGroup* grp = new WavetableGroup();
      WaveSource* ws = new WaveSource();
      int nf = static_cast<int>(frame_list.size());
      for (int fi = 0; fi < nf; ++fi) {
        int pos = (nf == 1) ? 0 : (fi * (vital::kNumOscillatorWaveFrames - 1)) / (nf - 1);
        ws->insertNewKeyframe(pos);
        ws->getKeyframe(fi)->wave_frame()->loadTimeDomain(frame_list[static_cast<size_t>(fi)].data());
      }
      grp->addComponent(ws);
      wc->addGroup(grp);
      wc->setName(item.value("name", std::string("OverrideWT")));
      wc->render();
      wt_changed = true;
    }
  }

  if (wt_changed) {
    synth.invalidateStateCaches();
    rep.touched_wavetables = true;
    rep.wavetables_applied++;
  }
  return true;
}

bool applyPatchOverridesJson(HeadlessSynth& synth, const json& ov, PatchOverrideReport& rep, std::string& err) {
  if (!ov.is_object()) {
    err = "patch overrides JSON must be an object";
    return false;
  }

  // 1. Control params / settings
  if (ov.count("settings") && ov["settings"].is_object())
    rep.params_applied += applyParamOverridesJson(synth, ov["settings"]);
  if (ov.count("params") && ov["params"].is_object())
    rep.params_applied += applyParamOverridesJson(synth, ov["params"]);

  // Direct numeric top-level control params
  auto& controls = synth.getControls();
  for (auto it = ov.begin(); it != ov.end(); ++it) {
    if (it.value().is_number() && controls.count(it.key())) {
      setControlClamped(synth, it.key(), it.value().get<float>());
      rep.params_applied++;
    }
  }

  // 2. Shorthand wavetable_frames map: {"osc_1": 128, "2": 64}
  if (ov.count("wavetable_frames") && ov["wavetable_frames"].is_object()) {
    for (auto it = ov["wavetable_frames"].begin(); it != ov["wavetable_frames"].end(); ++it) {
      int idx0 = parseIndexedKey(it.key(), "osc_", vital::kNumOscillators);
      if (idx0 >= 0 && it.value().is_number()) {
        setControlClamped(synth, "osc_" + std::to_string(idx0 + 1) + "_wave_frame", it.value().get<float>());
        rep.params_applied++;
      }
    }
  }

  // 3. Wavetables (array or keyed object)
  if (ov.count("wavetables")) {
    const json& wts = ov["wavetables"];
    if (wts.is_array()) {
      for (size_t i = 0; i < wts.size(); ++i) {
        const json& item = wts[i];
        int idx0 = static_cast<int>(i);
        if (item.is_object() && item.count("osc") && item["osc"].is_number())
          idx0 = item["osc"].get<int>() - 1;
        else if (item.is_object() && item.count("index") && item["index"].is_number())
          idx0 = item["index"].get<int>() - 1;
        if (!applySingleWavetableOverride(synth, idx0, item, rep, err))
          return false;
      }
    }
    else if (wts.is_object()) {
      for (auto it = wts.begin(); it != wts.end(); ++it) {
        int idx0 = parseIndexedKey(it.key(), "osc_", vital::kNumOscillators);
        if (idx0 >= 0 && !applySingleWavetableOverride(synth, idx0, it.value(), rep, err))
          return false;
      }
    }
  }

  // Ensure any newly enabled oscillator has a rendered wavetable
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    WavetableCreator* wc = synth.getWavetableCreator(i);
    std::string on_key = "osc_" + std::to_string(i + 1) + "_on";
    if (wc && controls.count(on_key) && controls[on_key]->value() > 0.5f && wc->getWavetable()->numFrames() <= 0)
      wc->render();
  }

  // 4. LFOs (array or keyed object)
  if (ov.count("lfos")) {
    const json& lfos = ov["lfos"];
    if (lfos.is_array()) {
      for (size_t i = 0; i < lfos.size(); ++i) {
        const json& item = lfos[i];
        int idx0 = static_cast<int>(i);
        if (item.is_object() && item.count("index") && item["index"].is_number())
          idx0 = item["index"].get<int>() - 1;
        else if (item.is_object() && item.count("lfo") && item["lfo"].is_number())
          idx0 = item["lfo"].get<int>() - 1;
        applySingleLfoOverride(synth, idx0, item, rep);
      }
    }
    else if (lfos.is_object()) {
      for (auto it = lfos.begin(); it != lfos.end(); ++it) {
        int idx0 = parseIndexedKey(it.key(), "lfo_", vital::kNumLfos);
        if (idx0 >= 0)
          applySingleLfoOverride(synth, idx0, it.value(), rep);
      }
    }
  }

  // 5. Modulations[]
  bool clear_mods = ov.value("replace_modulations", false) || ov.value("clear_modulations", false);
  if (clear_mods) {
    synth.clearModulations();
    for (int m = 1; m <= vital::kMaxModulationConnections; ++m) {
      std::string mp = "modulation_" + std::to_string(m) + "_";
      setControlClamped(synth, mp + "amount", 0.0f);
      setControlClamped(synth, mp + "bipolar", 0.0f);
      setControlClamped(synth, mp + "bypass", 0.0f);
      setControlClamped(synth, mp + "power", 0.0f);
      setControlClamped(synth, mp + "stereo", 0.0f);
    }
    rep.touched_modulations = true;
  }

  if (ov.count("modulations") && ov["modulations"].is_array()) {
    vital::SoundEngine* engine = synth.getEngine();
    vital::ModulationConnectionBank& bank = synth.getModulationBank();
    for (const json& m : ov["modulations"]) {
      if (!m.is_object())
        continue;
      std::string src = m.value("source", std::string(""));
      std::string dst = m.value("destination", std::string(""));
      if (m.value("remove", false) || m.value("disconnect", false)) {
        if (!src.empty() && !dst.empty()) {
          int existing = synth.getConnectionIndex(src, dst);
          synth.disconnectModulation(src, dst);
          synth.flushModulationChanges();
          if (existing >= 0)
            setControlClamped(synth, "modulation_" + std::to_string(existing + 1) + "_amount", 0.0f);
          rep.touched_modulations = true;
          rep.modulations_applied++;
        }
        continue;
      }
      if (src.empty() || dst.empty())
        continue;
      if (engine->getModulationSource(src) == nullptr ||
          engine->getMonoModulationDestination(dst) == nullptr) {
        std::cerr << "Warning: skipping invalid modulation " << src << " -> " << dst << "\n";
        continue;
      }

      int slot0 = -1;
      if (m.count("slot") && m["slot"].is_number())
        slot0 = std::clamp(m["slot"].get<int>() - 1, 0, vital::kMaxModulationConnections - 1);
      else if (m.count("index") && m["index"].is_number())
        slot0 = std::clamp(m["index"].get<int>(), 0, vital::kMaxModulationConnections - 1);
      else {
        slot0 = synth.getConnectionIndex(src, dst);
        if (slot0 < 0) {
          for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
            vital::ModulationConnection* c = bank.atIndex(i);
            if (c->source_name.empty() && c->destination_name.empty()) {
              slot0 = i;
              break;
            }
          }
        }
      }
      if (slot0 < 0)
        continue;

      vital::ModulationConnection* conn = bank.atIndex(slot0);
      bool newly_connected = false;
      if (conn->source_name != src || conn->destination_name != dst) {
        if (!conn->source_name.empty() || !conn->destination_name.empty()) {
          synth.disconnectModulation(conn);
          synth.flushModulationChanges();
        }
        conn->source_name = src;
        conn->destination_name = dst;
        synth.connectModulation(conn);
        newly_connected = true;
      }

      std::string mp = "modulation_" + std::to_string(slot0 + 1) + "_";
      if (m.count("amount") && m["amount"].is_number())
        setControlClamped(synth, mp + "amount", m["amount"].get<float>());
      if (m.count("bipolar") && (m["bipolar"].is_number() || m["bipolar"].is_boolean()))
        setControlClamped(synth, mp + "bipolar", m["bipolar"].is_boolean() ? (m["bipolar"].get<bool>() ? 1.0f : 0.0f) : m["bipolar"].get<float>());
      if (m.count("bypass") && (m["bypass"].is_number() || m["bypass"].is_boolean()))
        setControlClamped(synth, mp + "bypass", m["bypass"].is_boolean() ? (m["bypass"].get<bool>() ? 1.0f : 0.0f) : m["bypass"].get<float>());
      else if (newly_connected)
        setControlClamped(synth, mp + "bypass", 0.0f);
      if (m.count("power") && m["power"].is_number())
        setControlClamped(synth, mp + "power", m["power"].get<float>());
      if (m.count("stereo") && (m["stereo"].is_number() || m["stereo"].is_boolean()))
        setControlClamped(synth, mp + "stereo", m["stereo"].is_boolean() ? (m["stereo"].get<bool>() ? 1.0f : 0.0f) : m["stereo"].get<float>());

      if (m.count("line_mapping") && m["line_mapping"].is_object() && LineGenerator::isValidJson(m["line_mapping"]))
        conn->modulation_processor->lineMapGenerator()->jsonToState(m["line_mapping"]);

      rep.touched_modulations = true;
      rep.modulations_applied++;
    }
  }

  synth.flushModulationChanges();
  synth.checkOversampling();
  synth.getEngine()->updateAllModulationSwitches();
  return true;
}

bool loadMonoAudioAtSr(const String& path_arg, int target_sr, std::vector<float>& out_mono) {
  File f = path_arg.startsWith("/") ? File(path_arg)
                                    : File::getCurrentWorkingDirectory().getChildFile(path_arg);
  if (!f.existsAsFile())
    return false;
  AudioFormatManager fm;
  fm.registerBasicFormats();
  std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(f));
  if (!reader)
    return false;
  int in_sr = std::max(8000, static_cast<int>(std::llround(reader->sampleRate)));
  int raw_len = static_cast<int>(std::min<long long>(reader->lengthInSamples, 120LL * in_sr));
  if (raw_len <= 0)
    return false;
  AudioSampleBuffer buf(static_cast<int>(reader->numChannels), raw_len);
  reader->read(&buf, 0, raw_len, 0, true, true);
  const float* ch0 = buf.getReadPointer(0);
  const float* ch1 = (buf.getNumChannels() > 1) ? buf.getReadPointer(1) : ch0;

  int out_len = (in_sr == target_sr) ? raw_len
      : std::max(1, static_cast<int>(std::llround(static_cast<double>(raw_len) * target_sr / in_sr)));
  out_mono.assign(static_cast<size_t>(out_len), 0.0f);
  if (in_sr == target_sr) {
    for (int i = 0; i < out_len; ++i)
      out_mono[static_cast<size_t>(i)] = 0.5f * (ch0[i] + ch1[i]);
  }
  else {
    double ratio = static_cast<double>(in_sr) / static_cast<double>(target_sr);
    for (int i = 0; i < out_len; ++i) {
      double pos = i * ratio;
      int i0 = std::clamp(static_cast<int>(std::floor(pos)), 0, raw_len - 1);
      int i1 = std::min(i0 + 1, raw_len - 1);
      float frac = static_cast<float>(pos - i0);
      float m0 = 0.5f * (ch0[i0] + ch1[i0]);
      float m1 = 0.5f * (ch0[i1] + ch1[i1]);
      out_mono[static_cast<size_t>(i)] = m0 + frac * (m1 - m0);
    }
  }
  return true;
}

bool loadStereoAudioAtSr(const String& path_arg, int requested_sr, bool sr_explicit,
                         int& out_sr, std::vector<float>& out_l, std::vector<float>& out_r) {
  File in_file = path_arg.startsWith("/") ? File(path_arg)
                                          : File::getCurrentWorkingDirectory().getChildFile(path_arg);
  if (!in_file.existsAsFile())
    return false;
  AudioFormatManager fm;
  fm.registerBasicFormats();
  std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(in_file));
  if (!reader)
    return false;
  int in_sr = std::max(8000, static_cast<int>(std::llround(reader->sampleRate)));
  int target_sr = sr_explicit ? requested_sr : in_sr;
  out_sr = target_sr;
  int raw_len = static_cast<int>(std::min<long long>(reader->lengthInSamples, 120LL * in_sr));
  if (raw_len <= 0)
    return false;
  AudioSampleBuffer raw_buf(static_cast<int>(reader->numChannels), raw_len);
  reader->read(&raw_buf, 0, raw_len, 0, true, true);

  int in_len = (in_sr == target_sr) ? raw_len
      : std::max(1, static_cast<int>(std::llround(static_cast<double>(raw_len) * target_sr / in_sr)));
  out_l.assign(static_cast<size_t>(in_len), 0.0f);
  out_r.assign(static_cast<size_t>(in_len), 0.0f);
  const float* rl = raw_buf.getReadPointer(0);
  const float* rr = (raw_buf.getNumChannels() > 1) ? raw_buf.getReadPointer(1) : rl;
  if (in_sr == target_sr) {
    for (int i = 0; i < in_len; ++i) {
      out_l[static_cast<size_t>(i)] = rl[i];
      out_r[static_cast<size_t>(i)] = rr[i];
    }
  }
  else {
    double ratio = static_cast<double>(in_sr) / static_cast<double>(target_sr);
    for (int i = 0; i < in_len; ++i) {
      double pos = i * ratio;
      int i0 = std::clamp(static_cast<int>(std::floor(pos)), 0, raw_len - 1);
      int i1 = std::min(i0 + 1, raw_len - 1);
      float frac = static_cast<float>(pos - i0);
      out_l[static_cast<size_t>(i)] = rl[i0] + frac * (rl[i1] - rl[i0]);
      out_r[static_cast<size_t>(i)] = rr[i0] + frac * (rr[i1] - rr[i0]);
    }
  }
  return true;
}

static const char* kDryCoreBypassKeys[] = {
  "reverb_on", "delay_on", "chorus_on", "phaser_on", "flanger_on",
  "nova_shimmer_mix", "nova_granular_mix", "nova_stutter_mode", "nova_stutter_mix",
  "nova_pump_depth", "nova_sc_low_db", "nova_vocal_pocket_db", "nova_fx_duck"
};

void applyDryCoreBypass(HeadlessSynth& synth, std::map<std::string, float>* saved = nullptr) {
  auto& controls = synth.getControls();
  for (const char* key : kDryCoreBypassKeys) {
    if (controls.count(key)) {
      if (saved)
        (*saved)[key] = controls[key]->value();
      controls[key]->set(0.0f);
    }
  }
}

void restoreDryCoreBypass(HeadlessSynth& synth, const std::map<std::string, float>& saved) {
  auto& controls = synth.getControls();
  for (const auto& kv : saved) {
    if (controls.count(kv.first))
      controls[kv.first]->set(kv.second);
  }
}

struct Biquad2 {
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  double z1 = 0.0, z2 = 0.0;

  void reset() { z1 = 0.0; z2 = 0.0; }

  void setHpf(double fc, double sr, double q = 0.7071067811865476) {
    double w0 = 2.0 * 3.14159265358979323846 * std::clamp(fc, 10.0, 0.45 * sr) / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * q);
    double a0 = 1.0 + alpha;
    b0 = ((1.0 + cw) * 0.5) / a0;
    b1 = -(1.0 + cw) / a0;
    b2 = ((1.0 + cw) * 0.5) / a0;
    a1 = (-2.0 * cw) / a0;
    a2 = (1.0 - alpha) / a0;
    reset();
  }

  void setLpf(double fc, double sr, double q = 0.7071067811865476) {
    double w0 = 2.0 * 3.14159265358979323846 * std::clamp(fc, 10.0, 0.45 * sr) / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * q);
    double a0 = 1.0 + alpha;
    b0 = ((1.0 - cw) * 0.5) / a0;
    b1 = (1.0 - cw) / a0;
    b2 = ((1.0 - cw) * 0.5) / a0;
    a1 = (-2.0 * cw) / a0;
    a2 = (1.0 - alpha) / a0;
    reset();
  }

  void setBandpass(double fc, double sr, double q = 1.4142135623730951) {
    double w0 = 2.0 * 3.14159265358979323846 * std::clamp(fc, 20.0, 0.45 * sr) / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * q);
    double a0 = 1.0 + alpha;
    b0 = alpha / a0;
    b1 = 0.0;
    b2 = -alpha / a0;
    a1 = (-2.0 * cw) / a0;
    a2 = (1.0 - alpha) / a0;
    reset();
  }

  inline double process(double x) {
    double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
};

double computeTruePeakLin(const std::vector<float>& buf) {
  const size_t n = buf.size();
  double pk = 0.0;
  for (size_t i = 0; i < n; ++i) {
    double a = std::abs(static_cast<double>(buf[i]));
    if (a > pk) pk = a;
    if (i >= 1 && i + 2 < n) {
      double y0 = buf[i - 1], y1 = buf[i], y2 = buf[i + 1], y3 = buf[i + 2];
      for (int k = 1; k <= 3; ++k) {
        double t = 0.25 * k;
        double t2 = t * t;
        double t3 = t2 * t;
        double v = 0.5 * ((2.0 * y1)
                        + (-y0 + y2) * t
                        + (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3) * t2
                        + (-y0 + 3.0 * y1 - 3.0 * y2 + y3) * t3);
        double av = std::abs(v);
        if (av > pk) pk = av;
      }
    }
  }
  return pk;
}

json computeTimbreMetrics(const std::vector<float>& wet_l, const std::vector<float>& wet_r,
                          const std::vector<float>& dry_l, const std::vector<float>& dry_r,
                          int sr) {
  const size_t n = std::min(wet_l.size(), wet_r.size());
  const size_t nd = std::min(dry_l.size(), dry_r.size());
  double wet_sq = 0.0, dry_sq = 0.0;

  Biquad2 hpf_l, hpf_r, lpf_l, lpf_r, bp_l, bp_r;
  hpf_l.setHpf(200.0, sr);
  hpf_r.setHpf(200.0, sr);
  lpf_l.setLpf(120.0, sr);
  lpf_r.setLpf(120.0, sr);
  bp_l.setBandpass(4242.640687119285, sr, 1.4142135623730951);
  bp_r.setBandpass(4242.640687119285, sr, 1.4142135623730951);

  double hi_l_e = 0.0, hi_r_e = 0.0, hi_lr = 0.0, hi_mono_e = 0.0;
  double sub_l_e = 0.0, sub_r_e = 0.0, sub_lr = 0.0, sub_mid_e = 0.0, sub_side_e = 0.0;
  double harsh_sq = 0.0;

  for (size_t i = 0; i < n; ++i) {
    double l = wet_l[i];
    double r = wet_r[i];
    wet_sq += 0.5 * (l * l + r * r);

    double hl = hpf_l.process(l);
    double hr = hpf_r.process(r);
    double hm = 0.5 * (hl + hr);
    hi_l_e += hl * hl;
    hi_r_e += hr * hr;
    hi_lr += hl * hr;
    hi_mono_e += hm * hm;

    double sl = lpf_l.process(l);
    double sr_v = lpf_r.process(r);
    double sm = 0.5 * (sl + sr_v);
    double ss = 0.5 * (sl - sr_v);
    sub_l_e += sl * sl;
    sub_r_e += sr_v * sr_v;
    sub_lr += sl * sr_v;
    sub_mid_e += sm * sm;
    sub_side_e += ss * ss;

    double bl = bp_l.process(l);
    double br = bp_r.process(r);
    harsh_sq += 0.5 * (bl * bl + br * br);
  }

  for (size_t i = 0; i < nd; ++i) {
    double l = dry_l[i];
    double r = dry_r[i];
    dry_sq += 0.5 * (l * l + r * r);
  }

  double wet_rms = std::sqrt(wet_sq / std::max<size_t>(1, n));
  double dry_rms = std::sqrt(dry_sq / std::max<size_t>(1, nd));
  double wet_rms_dbfs = (wet_rms > 1e-9) ? 20.0 * std::log10(wet_rms) : -120.0;
  double dry_rms_dbfs = (dry_rms > 1e-9) ? 20.0 * std::log10(dry_rms) : -120.0;

  double tp_lin = std::max(computeTruePeakLin(wet_l), computeTruePeakLin(wet_r));
  double true_peak_dbfs = (tp_lin > 1e-9) ? 20.0 * std::log10(tp_lin) : -120.0;

  double hi_stereo_e = 0.5 * (hi_l_e + hi_r_e);
  double mono_collapse_loss_db = 0.0;
  if (hi_stereo_e > 1e-12) {
    if (hi_mono_e <= 1e-18)
      mono_collapse_loss_db = 60.0;
    else
      mono_collapse_loss_db = std::clamp(10.0 * std::log10(hi_stereo_e / hi_mono_e), 0.0, 60.0);
  }
  double hi_denom = std::sqrt(hi_l_e * hi_r_e);
  double hi_phase_corr_200hz = (hi_denom > 1e-12) ? std::clamp(hi_lr / hi_denom, -1.0, 1.0) : 1.0;

  double sub_rms = std::sqrt(0.5 * (sub_l_e + sub_r_e) / std::max<size_t>(1, n));
  double sub120_corr = 1.0;
  double sub120_width = 0.0;
  if (sub_rms > 3e-4) {
    double sub_denom = std::sqrt(sub_l_e * sub_r_e);
    sub120_corr = (sub_denom > 1e-12) ? std::clamp(sub_lr / sub_denom, -1.0, 1.0) : 1.0;
    double m_rms = std::sqrt(sub_mid_e / std::max<size_t>(1, n));
    double s_rms = std::sqrt(sub_side_e / std::max<size_t>(1, n));
    sub120_width = (m_rms + s_rms > 1e-12) ? (s_rms / (m_rms + s_rms)) : 0.0;
  }

  double harsh_rms = std::sqrt(harsh_sq / std::max<size_t>(1, n));
  double harsh_3_6khz_db = (wet_rms > 1e-9) ? 20.0 * std::log10((harsh_rms + 1e-12) / (wet_rms + 1e-12)) : -120.0;

  double attack_rise_ms = 0.0;
  {
    const std::vector<float>& al = (dry_rms > 1e-6) ? dry_l : wet_l;
    const std::vector<float>& ar = (dry_rms > 1e-6) ? dry_r : wet_r;
    const size_t an = std::min(al.size(), ar.size());
    const size_t win = std::max<size_t>(1, static_cast<size_t>(std::llround(0.001 * sr)));
    const size_t hop = std::max<size_t>(1, static_cast<size_t>(std::llround(0.00025 * sr)));
    const size_t max_scan = std::min(an, static_cast<size_t>(std::llround(2.0 * sr)));
    std::vector<double> env;
    if (max_scan > win) {
      env.reserve((max_scan - win) / hop + 1);
      for (size_t pos = 0; pos + win <= max_scan; pos += hop) {
        double sq = 0.0;
        for (size_t k = 0; k < win; ++k) {
          double m = 0.5 * (static_cast<double>(al[pos + k]) + static_cast<double>(ar[pos + k]));
          sq += m * m;
        }
        env.push_back(std::sqrt(sq / static_cast<double>(win)));
      }
    }
    double global_pk = 0.0;
    for (double v : env)
      if (v > global_pk) global_pk = v;
    if (global_pk > 1e-4 && !env.empty()) {
      double onset_floor = std::max(1e-4, 0.03 * global_pk);
      size_t first_active = 0;
      while (first_active < env.size() && env[first_active] < onset_floor)
        ++first_active;
      if (first_active < env.size()) {
        size_t peak_horizon = std::min(env.size(), first_active + static_cast<size_t>(std::llround(0.6 * sr / hop)));
        double local_pk = 0.0;
        for (size_t i = first_active; i < peak_horizon; ++i)
          if (env[i] > local_pk) local_pk = env[i];
        double thr10 = 0.10 * local_pk;
        double thr90 = 0.90 * local_pk;
        size_t i10 = first_active;
        while (i10 < peak_horizon && env[i10] < thr10)
          ++i10;
        size_t i90 = i10;
        while (i90 < peak_horizon && env[i90] < thr90)
          ++i90;
        attack_rise_ms = static_cast<double>(i90 - i10) * static_cast<double>(hop) * 1000.0 / static_cast<double>(sr);
      }
    }
  }

  auto r3 = [](double v) { return std::round(v * 1000.0) / 1000.0; };
  auto r4 = [](double v) { return std::round(v * 10000.0) / 10000.0; };
  return json::object({
    {"dry_rms_dbfs", r3(dry_rms_dbfs)},
    {"wet_rms_dbfs", r3(wet_rms_dbfs)},
    {"mono_collapse_loss_db", r3(mono_collapse_loss_db)},
    {"hi_phase_corr_200hz", r4(hi_phase_corr_200hz)},
    {"sub120_corr", r4(sub120_corr)},
    {"sub120_width", r4(sub120_width)},
    {"attack_rise_ms", r3(attack_rise_ms)},
    {"harsh_3_6khz_db", r3(harsh_3_6khz_db)},
    {"true_peak_dbfs", r3(true_peak_dbfs)}
  });
}

int writeStereoWavFile(const File& target, int sr, const std::vector<float>& wl,
                       const std::vector<float>& wr, int total_samples, std::string& err) {
  File f = target;
  if (!f.getParentDirectory().exists())
    f.getParentDirectory().createDirectory();
  f.deleteFile();
  std::unique_ptr<FileOutputStream> stream(f.createOutputStream());
  if (!stream || !stream->openedOk()) {
    err = "failed to open output WAV for writing: " + f.getFullPathName().toStdString();
    return 7;
  }
  WavAudioFormat wav_format;
  std::unique_ptr<AudioFormatWriter> writer(wav_format.createWriterFor(stream.get(), sr, 2, 24, {}, 0));
  if (!writer) {
    err = "failed to create WAV writer";
    return 8;
  }
  stream.release();
  const float* chans[2] = { wl.data(), wr.data() };
  writer->writeFromFloatArrays(chans, 2, total_samples);
  writer->flush();
  return 0;
}

// ---------- Persistent Worker State Cache (for <15ms/job overhead) ----------

struct CachedPatch {
  int64 mtime_ms = 0;
  json parsed;
};

struct CachedAudioStereo {
  int64 mtime_ms = 0;
  int sr = 48000;
  std::vector<float> l;
  std::vector<float> r;
};

struct CachedAudioMono {
  int64 mtime_ms = 0;
  int sr = 48000;
  std::vector<float> mono;
};

struct WorkerState {
  HeadlessSynth synth;
  std::unordered_map<std::string, CachedPatch> patch_cache;
  std::unordered_map<std::string, CachedAudioStereo> stereo_audio_cache;
  std::unordered_map<std::string, CachedAudioMono> mono_audio_cache;

  std::string loaded_key;
  json loaded_base_json;
  std::map<std::string, float> loaded_base_controls;
  bool loaded_valid = false;
  bool dirty_structural = false;
  bool dirty_wavetables = false;

  void captureBaseControls() {
    loaded_base_controls.clear();
    for (auto& kv : synth.getControls())
      loaded_base_controls[kv.first] = kv.second->value();
  }

  void restoreBaseControls() {
    auto& controls = synth.getControls();
    for (const auto& kv : loaded_base_controls) {
      auto it = controls.find(kv.first);
      if (it != controls.end() && it->second->value() != kv.second)
        it->second->set(kv.second);
    }
    synth.getEngine()->setZonedPitchWheel(
        controls.count("pitch_wheel") ? controls["pitch_wheel"]->value() : 0.0f,
        0, vital::kNumMidiChannels - 1);
    synth.getEngine()->setModWheelAllChannels(
        controls.count("mod_wheel") ? controls["mod_wheel"]->value() : 0.0f);
  }

  bool loadPatchForJob(const std::string& patch_path, const json* inline_patch_json,
                       bool& out_cache_hit, std::string& err) {
    out_cache_hit = false;

    if (inline_patch_json && inline_patch_json->is_object()) {
      loaded_valid = false;
      loaded_key.clear();
      if (!synth.loadPatchJson(*inline_patch_json)) {
        err = "failed to load inline patch_json";
        return false;
      }
      loaded_base_json = *inline_patch_json;
      captureBaseControls();
      loaded_valid = true;
      dirty_structural = false;
      dirty_wavetables = false;
      return true;
    }

    if (patch_path.empty()) {
      const std::string key = "__init__";
      if (loaded_valid && loaded_key == key && !dirty_structural && !dirty_wavetables) {
        restoreBaseControls();
        out_cache_hit = true;
        return true;
      }
      synth.loadInitPreset();
      loaded_key = key;
      loaded_base_json = synth.savePatchJson();
      captureBaseControls();
      loaded_valid = true;
      dirty_structural = false;
      dirty_wavetables = false;
      return true;
    }

    File pf = resolvePath(patch_path);
    if (!pf.existsAsFile()) {
      err = "patch file not found: " + pf.getFullPathName().toStdString();
      return false;
    }
    std::string full_path = pf.getFullPathName().toStdString();
    int64 mtime = pf.getLastModificationTime().toMilliseconds();
    std::string key = full_path + ":" + std::to_string(mtime);

    if (loaded_valid && loaded_key == key) {
      if (!dirty_structural && !dirty_wavetables) {
        restoreBaseControls();
        out_cache_hit = true;
        return true;
      }
      if (!dirty_wavetables && loaded_base_json.is_object() && loaded_base_json.count("settings")) {
        // Fast structural reset without re-rendering wavetables!
        const json& settings = loaded_base_json["settings"];
        synth.getEngine()->allSoundsOff();
        LoadSave::loadControls(&synth, settings);
        if (settings.count("modulations") && settings["modulations"].is_array())
          LoadSave::loadModulations(&synth, settings["modulations"]);
        else
          synth.clearModulations();
        if (settings.count("lfos") && settings["lfos"].is_array())
          LoadSave::loadLfos(&synth, settings["lfos"]);
        synth.flushModulationChanges();
        synth.checkOversampling();
        synth.getEngine()->updateAllModulationSwitches();
        dirty_structural = false;
        out_cache_hit = true;
        return true;
      }
    }

    // Check parsed JSON cache
    auto it = patch_cache.find(full_path);
    if (it == patch_cache.end() || it->second.mtime_ms != mtime) {
      if (patch_cache.size() >= 64)
        patch_cache.clear();
      try {
        CachedPatch cp;
        cp.mtime_ms = mtime;
        cp.parsed = json::parse(pf.loadFileAsString().toStdString());
        patch_cache[full_path] = std::move(cp);
      }
      catch (const std::exception& e) {
        err = std::string("failed to parse patch JSON: ") + e.what();
        return false;
      }
    }

    const json& pj = patch_cache[full_path].parsed;
    if (!synth.loadPatchJson(pj)) {
      err = "failed to load patch state: " + full_path;
      return false;
    }
    if (synth.getPresetName().isEmpty())
      synth.setPresetName(pf.getFileNameWithoutExtension());

    loaded_key = key;
    loaded_base_json = pj;
    captureBaseControls();
    loaded_valid = true;
    dirty_structural = false;
    dirty_wavetables = false;
    return true;
  }

  bool getMonoSidechain(const std::string& path_s, int target_sr, std::vector<float>& out, std::string& err) {
    if (path_s.empty())
      return true;
    File f = resolvePath(path_s);
    if (!f.existsAsFile()) {
      err = "sidechain audio file not found: " + f.getFullPathName().toStdString();
      return false;
    }
    std::string key = f.getFullPathName().toStdString() + "@" + std::to_string(target_sr);
    int64 mtime = f.getLastModificationTime().toMilliseconds();
    auto it = mono_audio_cache.find(key);
    if (it != mono_audio_cache.end() && it->second.mtime_ms == mtime) {
      out = it->second.mono;
      return true;
    }
    if (!loadMonoAudioAtSr(String(f.getFullPathName()), target_sr, out)) {
      err = "failed to decode sidechain audio: " + f.getFullPathName().toStdString();
      return false;
    }
    if (mono_audio_cache.size() >= 16)
      mono_audio_cache.clear();
    mono_audio_cache[key] = { mtime, target_sr, out };
    return true;
  }

  bool getStereoAudioIn(const std::string& path_s, int requested_sr, bool sr_explicit,
                        int& out_sr, std::vector<float>& out_l, std::vector<float>& out_r, std::string& err) {
    File f = resolvePath(path_s);
    if (!f.existsAsFile()) {
      err = "--audio-in file not found: " + f.getFullPathName().toStdString();
      return false;
    }
    std::string key = f.getFullPathName().toStdString() + "@" + (sr_explicit ? std::to_string(requested_sr) : "native");
    int64 mtime = f.getLastModificationTime().toMilliseconds();
    auto it = stereo_audio_cache.find(key);
    if (it != stereo_audio_cache.end() && it->second.mtime_ms == mtime) {
      out_sr = it->second.sr;
      out_l = it->second.l;
      out_r = it->second.r;
      return true;
    }
    if (!loadStereoAudioAtSr(String(f.getFullPathName()), requested_sr, sr_explicit, out_sr, out_l, out_r)) {
      err = "unable to decode --audio-in file: " + f.getFullPathName().toStdString();
      return false;
    }
    if (stereo_audio_cache.size() >= 16)
      stereo_audio_cache.clear();
    stereo_audio_cache[key] = { mtime, out_sr, out_l, out_r };
    return true;
  }
};

// ---------- Unified Render Execution (used by both one-shot CLI and --worker) ----------

struct RenderJobSpec {
  std::string patch_path;
  bool has_inline_patch = false;
  json inline_patch_json;
  std::string snapshot;
  bool has_params = false;
  json params_json;
  bool has_patch_overrides = false;
  json patch_overrides_json;
  bool has_automation = false;
  json automation_json;

  std::string output_path;
  std::string dump_patch_path;
  std::string audio_in_path;
  std::string kick_audio_path;
  std::string vocal_audio_path;
  std::string morph_guide_path;
  std::string neural_model_path;

  bool sr_explicit = false;
  int sr = 48000;
  double bpm = 128.0;
  double bars = 0.0;
  double length_sec = 0.0;
  double transport_stop_sec = -1.0;
  double transport_resume_sec = -1.0;
  double tail_sec = 0.0;
  int oversampling = -1;

  bool has_midi_json = false;
  json midi_json;
  std::string notes_str;

  bool dry_core = false;
  bool timbre_report = false;
  bool verify_macros = false;
  bool metrics_only = false;
};

int executeRenderJob(WorkerState& ws, const RenderJobSpec& spec, json& out_report, std::string& err) {
  auto t_job_start = std::chrono::steady_clock::now();
  HeadlessSynth& synth = ws.synth;

  bool cache_hit = false;
  if (!ws.loadPatchForJob(spec.patch_path, spec.has_inline_patch ? &spec.inline_patch_json : nullptr,
                          cache_hit, err)) {
    return 3;
  }

  if (!spec.snapshot.empty()) {
    std::string slot = String(spec.snapshot).trim().toUpperCase().toStdString();
    if (!synth.recallSnapshot(slot)) {
      err = "snapshot slot not found in patch: " + slot;
      return 16;
    }
    ws.dirty_structural = true;
    ws.dirty_wavetables = true;
  }

  PatchOverrideReport ov_rep;
  if (spec.has_patch_overrides) {
    if (!applyPatchOverridesJson(synth, spec.patch_overrides_json, ov_rep, err))
      return 17;
    if (ov_rep.touched_modulations || ov_rep.touched_lfos)
      ws.dirty_structural = true;
    if (ov_rep.touched_wavetables)
      ws.dirty_wavetables = true;
  }

  if (spec.has_params) {
    applyParamOverridesJson(synth, spec.params_json);
  }

  if (spec.oversampling >= 0) {
    int os_idx = std::clamp(spec.oversampling, 0, 2);
    if (synth.getControls().count("oversampling"))
      synth.getControls()["oversampling"]->set(static_cast<float>(os_idx));
  }

  if (!spec.dump_patch_path.empty()) {
    File df = resolvePath(spec.dump_patch_path);
    if (!df.getParentDirectory().exists())
      df.getParentDirectory().createDirectory();
    json j = synth.savePatchJson();
    df.replaceWithText(j.dump(2));
    if (spec.output_path.empty() && !spec.timbre_report && !spec.verify_macros && !spec.metrics_only) {
      auto t_end = std::chrono::steady_clock::now();
      double ms = std::chrono::duration<double, std::milli>(t_end - t_job_start).count();
      out_report = {
        {"ok", true},
        {"dumped_patch", df.getFullPathName().toStdString()},
        {"cache_hit", cache_hit},
        {"render_ms", std::round(ms * 100.0) / 100.0}
      };
      return 0;
    }
  }

  if (spec.output_path.empty() && !spec.timbre_report && !spec.verify_macros && !spec.metrics_only) {
    err = "--output / -o (or --verify-macros / --timbre-report) is required";
    return 1;
  }

  int sr = std::clamp(spec.sr, 22050, 192000);
  double bpm = std::clamp(spec.bpm, 20.0, 400.0);

  // Parse automation schedule
  AutomationSchedule automation;
  float pb_range = synth.getControls().count("pitch_bend_range")
      ? synth.getControls()["pitch_bend_range"]->value() : 2.0f;
  if (spec.has_automation) {
    if (!automation.parseFromJson(spec.automation_json, bpm, sr, pb_range, err))
      return 18;
  }

  std::vector<float> kick_mono, vocal_mono, morph_guide_l, morph_guide_r;
  bool has_kick_audio = !spec.kick_audio_path.empty();
  bool has_vocal_audio = !spec.vocal_audio_path.empty();
  bool has_morph_guide = false;
  auto loadMorphGuide = [&](int target_sr) -> int {
    int mg_sr = target_sr;
    if (!spec.morph_guide_path.empty()) {
      if (!ws.getStereoAudioIn(spec.morph_guide_path, target_sr, true, mg_sr, morph_guide_l, morph_guide_r, err))
        return 16;
      has_morph_guide = true;
    }
    else if (has_vocal_audio) {
      std::string dummy_err;
      if (ws.getStereoAudioIn(spec.vocal_audio_path, target_sr, true, mg_sr, morph_guide_l, morph_guide_r, dummy_err))
        has_morph_guide = true;
    }
    return 0;
  };

#if NOVA_FX_PLUGIN
  if (spec.audio_in_path.empty()) {
    err = "--audio-in <wav> is required in FX mode";
    return 1;
  }
  std::vector<float> in_l, in_r;
  if (!ws.getStereoAudioIn(spec.audio_in_path, sr, spec.sr_explicit, sr, in_l, in_r, err))
    return 2;
  int in_len = static_cast<int>(in_l.size());

  // Re-parse automation if sample rate changed from requested to audio-in native sr
  if (spec.has_automation && sr != spec.sr) {
    if (!automation.parseFromJson(spec.automation_json, bpm, sr, pb_range, err))
      return 18;
  }

  if (has_kick_audio && !ws.getMonoSidechain(spec.kick_audio_path, sr, kick_mono, err))
    return 14;
  if (has_vocal_audio && !ws.getMonoSidechain(spec.vocal_audio_path, sr, vocal_mono, err))
    return 15;
  if (int mg_rc = loadMorphGuide(sr))
    return mg_rc;

  double tail_sec_fx = std::clamp(spec.tail_sec, 0.0, 10.0);

  vital::SoundEngine* engine = synth.getEngine();
  engine->setSampleRate(sr);
  engine->setBpm(static_cast<float>(bpm));
  synth.flushModulationChanges();
  synth.checkOversampling();
  engine->updateAllModulationSwitches();

  // Optional RTNeural/causal JSON model for NovaNeuralTimbreProcessor
  vital::NovaNeuralTimbreProcessor* nova_neural = engine->getNovaNeuralTimbre();
  std::string loaded_neural_name;
  int loaded_neural_layers = 0;
  if (nova_neural) {
    if (!spec.neural_model_path.empty()) {
      File nmf = resolvePath(spec.neural_model_path);
      std::string nerr;
      if (!nova_neural->loadModelFile(nmf.getFullPathName().toStdString(), &nerr)) {
        err = nerr;
        return 19;
      }
      auto ninfo = nova_neural->getModelInfo();
      loaded_neural_name = ninfo.name;
      loaded_neural_layers = ninfo.num_layers;
    }
    else {
      nova_neural->clearModel();
    }
  }

  // Optional MIDI events driving held-note bitmask for Vocoder Mode 0 & MIDI-Gated Vocal Formant Synth
  std::vector<NoteEvent> fx_events;
  double fx_max_midi_end = 0.0;
  if (spec.has_midi_json)
    parseNoteEventsFromJson(spec.midi_json, bpm, sr, fx_events, fx_max_midi_end);
  if (fx_events.empty() && !spec.notes_str.empty()) {
    std::vector<int> notes = parseSimpleNotes(String(spec.notes_str));
    for (int n : notes) {
      fx_events.push_back({ 0, n, 0.85f, true, 0 });
      fx_events.push_back({ in_len + static_cast<int>(std::llround(tail_sec_fx * sr)), n, 0.0f, false, 0 });
    }
  }
  std::stable_sort(fx_events.begin(), fx_events.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.sample != b.sample)
      return a.sample < b.sample;
    return (!a.is_on && b.is_on);
  });
  std::atomic<uint64_t> fx_held_lo{0ULL};
  std::atomic<uint64_t> fx_held_hi{0ULL};
  vital::NovaPitchProcessor* nova_pitch_fx = engine->getNovaPitchProcessor();
  if (nova_pitch_fx)
    nova_pitch_fx->setHeldNoteMaskPtr(&fx_held_lo, &fx_held_hi);
  struct FxHeldPtrGuard {
    vital::NovaPitchProcessor* p;
    ~FxHeldPtrGuard() { if (p) p->setHeldNoteMaskPtr(nullptr, nullptr); }
  } fx_held_guard{nova_pitch_fx};

  double dsp_ms_acc = 0.0;
  auto renderFxBuf = [&](int max_samples, std::vector<float>& out_l, std::vector<float>& out_r,
                         double& rms_db, double& peak_db) {
    auto t_dsp_a = std::chrono::steady_clock::now();
    static constexpr int kBlk = 128;
    int total = std::max(kBlk, max_samples);
    out_l.assign(static_cast<size_t>(total), 0.0f);
    out_r.assign(static_cast<size_t>(total), 0.0f);
    engine->allSoundsOff();
    synth.flushModulationChanges();
    synth.checkOversampling();
    engine->updateAllModulationSwitches();

    vital::poly_float zero_blk[kBlk];
    float zero_mono[kBlk] = {};
    for (int i = 0; i < kBlk; ++i) zero_blk[i] = 0.0f;
    vital::NovaOutputBus* nova_bus = engine->getNovaOutputBus();
    vital::NovaSpectralMorphProcessor* nova_morph = engine->getNovaSpectralMorph();
    if (nova_bus)
      nova_bus->setOfflineSidechainMode(has_kick_audio || has_vocal_audio);
    if (nova_morph && !has_morph_guide)
      nova_morph->clearSidechainActive();

    size_t cc_idx = 0;
    size_t fx_ev_idx = 0;
    uint64_t cur_lo = 0ULL;
    uint64_t cur_hi = 0ULL;
    fx_held_lo.store(0ULL, std::memory_order_relaxed);
    fx_held_hi.store(0ULL, std::memory_order_relaxed);
    if (!automation.empty())
      automation.applyAtBlock(synth, 0.0, 0, 0, cc_idx, false);

    double inv_sr = 1.0 / static_cast<double>(sr);
    for (int s = -256; s < 0; s += kBlk) {
      if (nova_bus && has_kick_audio)
        nova_bus->feedOfflineKickBlock(zero_mono, kBlk, static_cast<double>(sr));
      if (nova_bus && has_vocal_audio)
        nova_bus->feedOfflineVocalBlock(zero_mono, kBlk, static_cast<double>(sr));
      if (nova_morph && has_morph_guide)
        nova_morph->feedSidechainBlock(zero_mono, zero_mono, kBlk);
      engine->correctToTime(s * inv_sr);
      engine->processWithInput(zero_blk, kBlk);
    }

    vital::poly_float in_blk[kBlk];
    float side_blk[kBlk];
    float morph_l_blk[kBlk];
    float morph_r_blk[kBlk];
    const vital::mono_float* eout = reinterpret_cast<const vital::mono_float*>(engine->output(0)->buffer);
    double sum_sq = 0.0;
    float pk = 0.0f;
    for (int pos = 0; pos < total; pos += kBlk) {
      int n = std::min(kBlk, total - pos);
      while (fx_ev_idx < fx_events.size() && fx_events[fx_ev_idx].sample < pos + n) {
        const auto& ev = fx_events[fx_ev_idx++];
        int note = std::clamp(ev.note, 0, 127);
        if (ev.is_on && ev.velocity > 0.0f) {
          if (note < 64) cur_lo |= (1ULL << note);
          else cur_hi |= (1ULL << (note - 64));
        }
        else {
          if (note < 64) cur_lo &= ~(1ULL << note);
          else cur_hi &= ~(1ULL << (note - 64));
        }
      }
      fx_held_lo.store(cur_lo, std::memory_order_relaxed);
      fx_held_hi.store(cur_hi, std::memory_order_relaxed);
      if (!automation.empty())
        automation.applyAtBlock(synth, pos * inv_sr, pos, n, cc_idx, true);

      for (int i = 0; i < n; ++i) {
        int idx = pos + i;
        float l = (idx < in_len) ? in_l[static_cast<size_t>(idx)] : 0.0f;
        float r = (idx < in_len) ? in_r[static_cast<size_t>(idx)] : 0.0f;
        in_blk[i] = vital::poly_float(l, r, 0.0f, 0.0f);
      }
      if (nova_bus && has_kick_audio) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          side_blk[i] = (idx < kick_mono.size()) ? kick_mono[idx] : 0.0f;
        }
        nova_bus->feedOfflineKickBlock(side_blk, n, static_cast<double>(sr));
      }
      if (nova_bus && has_vocal_audio) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          side_blk[i] = (idx < vocal_mono.size()) ? vocal_mono[idx] : 0.0f;
        }
        nova_bus->feedOfflineVocalBlock(side_blk, n, static_cast<double>(sr));
      }
      if (nova_morph && has_morph_guide) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          morph_l_blk[i] = (idx < morph_guide_l.size()) ? morph_guide_l[idx] : 0.0f;
          morph_r_blk[i] = (idx < morph_guide_r.size()) ? morph_guide_r[idx] : 0.0f;
        }
        nova_morph->feedSidechainBlock(morph_l_blk, morph_r_blk, n);
      }
      double cur_sec = static_cast<double>(pos) * inv_sr;
      bool is_playing = true;
      if (spec.transport_stop_sec >= 0.0 && cur_sec >= spec.transport_stop_sec &&
          (spec.transport_resume_sec < 0.0 || cur_sec < spec.transport_resume_sec)) {
        is_playing = false;
      }
      engine->correctToTime(cur_sec);
      engine->setTransport(cur_sec * (bpm / 60.0), is_playing);
      engine->processWithInput(in_blk, n);
      for (int i = 0; i < n; ++i) {
        float l = eout[vital::poly_float::kSize * i];
        float r = eout[vital::poly_float::kSize * i + 1];
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        out_l[static_cast<size_t>(pos + i)] = l;
        out_r[static_cast<size_t>(pos + i)] = r;
        pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
        sum_sq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
      }
    }
    double rms = std::sqrt(sum_sq / std::max(1, total));
    rms_db = (rms > 1e-9) ? 20.0 * std::log10(rms) : -120.0;
    peak_db = (pk > 1e-9f) ? 20.0 * std::log10(static_cast<double>(pk)) : -120.0;
    auto t_dsp_b = std::chrono::steady_clock::now();
    dsp_ms_acc += std::chrono::duration<double, std::milli>(t_dsp_b - t_dsp_a).count();
  };

  if (spec.verify_macros) {
    int eval_samples = std::min(in_len, static_cast<int>(std::llround(2.5 * sr)));
    auto& controls = synth.getControls();
    float saved_macros[vital::kNumTotalMacros];
    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      saved_macros[m] = controls.count(key) ? controls[key]->value() : 0.0f;
      if (controls.count(key))
        controls[key]->set(0.0f);
    }

    std::vector<float> base_l, base_r;
    double base_rms_db = -120.0, base_peak_db = -120.0;
    renderFxBuf(eval_samples, base_l, base_r, base_rms_db, base_peak_db);
    double base_rms_lin = std::pow(10.0, base_rms_db / 20.0);

    json m_results = json::array();
    int passed = 0;
    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      if (controls.count(key))
        controls[key]->set(0.85f);

      std::vector<float> cur_l, cur_r;
      double cur_rms_db = -120.0, cur_peak_db = -120.0;
      renderFxBuf(eval_samples, cur_l, cur_r, cur_rms_db, cur_peak_db);

      if (controls.count(key))
        controls[key]->set(0.0f);

      double diff_sq = 0.0;
      for (size_t i = 0; i < base_l.size(); ++i) {
        double dl = static_cast<double>(cur_l[i]) - static_cast<double>(base_l[i]);
        double dr = static_cast<double>(cur_r[i]) - static_cast<double>(base_r[i]);
        diff_sq += 0.5 * (dl * dl + dr * dr);
      }
      double diff_rms = std::sqrt(diff_sq / std::max<size_t>(1, base_l.size()));
      double rel_diff = diff_rms / std::max(base_rms_lin, 1e-6);
      double jump_db = cur_rms_db - base_rms_db;
      bool audible = (rel_diff >= 0.015);
      bool no_clip = (cur_peak_db <= 0.1);
      bool no_jump = (jump_db < 12.0);
      bool ok_m = audible && no_clip && no_jump;
      if (ok_m) passed++;

      m_results.push_back({
        {"index", m + 1},
        {"name", synth.getMacroName(m).toStdString()},
        {"param", key},
        {"rel_diff", std::round(rel_diff * 10000.0) / 10000.0},
        {"rms_db", std::round(cur_rms_db * 10.0) / 10.0},
        {"peak_db", std::round(cur_peak_db * 10.0) / 10.0},
        {"jump_db", std::round(jump_db * 10.0) / 10.0},
        {"ok", ok_m}
      });
    }
    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      if (controls.count(key))
        controls[key]->set(saved_macros[m]);
    }
    auto t_end = std::chrono::steady_clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_job_start).count();
    out_report = {
      {"ok", passed == vital::kNumTotalMacros},
      {"mode", "fx"},
      {"preset_name", synth.getPresetName().toStdString()},
      {"base_rms_db", std::round(base_rms_db * 10.0) / 10.0},
      {"base_peak_db", std::round(base_peak_db * 10.0) / 10.0},
      {"macros_passed", passed},
      {"macros_total", vital::kNumTotalMacros},
      {"elapsed_ms", std::round(elapsed_ms * 10.0) / 10.0},
      {"macros", m_results}
    };
    return (passed == vital::kNumTotalMacros) ? 0 : 10;
  }

  int total_fx = in_len + static_cast<int>(std::llround(tail_sec_fx * sr));

  if (spec.timbre_report) {
    std::vector<float> wet_l, wet_r, dry_l, dry_r;
    double wet_rms_db = -120.0, wet_pk_db = -120.0;
    double dry_rms_db = -120.0, dry_pk_db = -120.0;
    renderFxBuf(total_fx, wet_l, wet_r, wet_rms_db, wet_pk_db);
    std::map<std::string, float> saved_fx;
    applyDryCoreBypass(synth, &saved_fx);
    renderFxBuf(total_fx, dry_l, dry_r, dry_rms_db, dry_pk_db);
    restoreDryCoreBypass(synth, saved_fx);

    if (!spec.output_path.empty()) {
      File out_file_fx = resolvePath(spec.output_path);
      const auto& wl = spec.dry_core ? dry_l : wet_l;
      const auto& wr = spec.dry_core ? dry_r : wet_r;
      if (int werr = writeStereoWavFile(out_file_fx, sr, wl, wr, total_fx, err))
        return werr;
    }

    auto t_end_fx = std::chrono::steady_clock::now();
    double elapsed_ms_fx = std::chrono::duration<double, std::milli>(t_end_fx - t_job_start).count();
    out_report = computeTimbreMetrics(wet_l, wet_r, dry_l, dry_r, sr);
    out_report["ok"] = true;
    out_report["mode"] = "fx";
    out_report["dry_core_mode"] = spec.dry_core;
    out_report["preset_name"] = synth.getPresetName().toStdString();
    out_report["role"] = synth.inferRole();
    out_report["sample_rate"] = sr;
    out_report["bpm"] = bpm;
    out_report["duration_sec"] = static_cast<double>(total_fx) / sr;
    out_report["render_ms"] = std::round(elapsed_ms_fx * 10.0) / 10.0;
    out_report["dsp_ms"] = std::round(dsp_ms_acc * 100.0) / 100.0;
    out_report["overhead_ms"] = std::round(std::max(0.0, elapsed_ms_fx - dsp_ms_acc) * 100.0) / 100.0;
    out_report["cache_hit"] = cache_hit;
    out_report["automation_active"] = !automation.empty();
    if (!spec.output_path.empty())
      out_report["output"] = resolvePath(spec.output_path).getFullPathName().toStdString();
    return 0;
  }

  if (spec.dry_core)
    applyDryCoreBypass(synth);

  std::vector<float> fx_l, fx_r;
  double fx_rms_db = -120.0, fx_peak_db = -120.0;
  renderFxBuf(total_fx, fx_l, fx_r, fx_rms_db, fx_peak_db);

  File out_file_fx;
  if (!spec.output_path.empty()) {
    out_file_fx = resolvePath(spec.output_path);
    if (int werr = writeStereoWavFile(out_file_fx, sr, fx_l, fx_r, total_fx, err))
      return werr;
  }

  auto t_end_fx = std::chrono::steady_clock::now();
  double elapsed_ms_fx = std::chrono::duration<double, std::milli>(t_end_fx - t_job_start).count();
  out_report = {
    {"ok", true},
    {"mode", "fx"},
    {"dry_core", spec.dry_core},
    {"audio_in", resolvePath(spec.audio_in_path).getFullPathName().toStdString()},
    {"output", spec.output_path.empty() ? std::string("") : out_file_fx.getFullPathName().toStdString()},
    {"sample_rate", sr},
    {"bpm", bpm},
    {"duration_sec", static_cast<double>(total_fx) / sr},
    {"render_ms", elapsed_ms_fx},
    {"dsp_ms", dsp_ms_acc},
    {"overhead_ms", std::max(0.0, elapsed_ms_fx - dsp_ms_acc)},
    {"realtime_x", (static_cast<double>(total_fx) / sr) / std::max(1e-6, elapsed_ms_fx / 1000.0)},
    {"rms_db", fx_rms_db},
    {"peak_db", fx_peak_db},
    {"cache_hit", cache_hit},
    {"automation_active", !automation.empty()}
  };
  return 0;

#else
  // -------- SYNTH ENGINE PATH --------
  if (spec.verify_macros) {
    std::vector<int> notes = parseSimpleNotes(String(spec.notes_str));
    if (notes.empty())
      notes = { 48, 55, 60 };

    vital::SoundEngine* engine = synth.getEngine();
    engine->setSampleRate(sr);
    engine->setBpm(static_cast<float>(bpm));
    synth.flushModulationChanges();
    synth.checkOversampling();
    engine->updateAllModulationSwitches();

    static constexpr int kBlk = 128;
    const int total = static_cast<int>(std::llround(2.0 * sr));
    const int off_at = static_cast<int>(std::llround(1.15 * sr));
    const double inv_sr = 1.0 / static_cast<double>(sr);

    auto renderBuf = [&](std::vector<float>& out_l, std::vector<float>& out_r, double& rms_db, double& peak_db) {
      out_l.assign(static_cast<size_t>(total), 0.0f);
      out_r.assign(static_cast<size_t>(total), 0.0f);
      engine->allSoundsOff();
      synth.flushModulationChanges();
      synth.checkOversampling();
      engine->updateAllModulationSwitches();
      for (int s = -256; s < 0; s += kBlk) {
        engine->correctToTime(s * inv_sr);
        engine->process(kBlk);
      }
      for (int n : notes)
        engine->noteOn(n, 0.82f, 0, 0);
      bool sent_off = false;
      const vital::mono_float* eout = reinterpret_cast<const vital::mono_float*>(engine->output(0)->buffer);
      double sum_sq = 0.0;
      float pk = 0.0f;
      for (int pos = 0; pos < total; pos += kBlk) {
        int n = std::min(kBlk, total - pos);
        if (!sent_off && pos + n >= off_at) {
          int off = std::clamp(off_at - pos, 0, n - 1);
          for (int nt : notes)
            engine->noteOff(nt, 0.5f, off, 0);
          sent_off = true;
        }
        engine->correctToTime(pos * inv_sr);
        engine->process(n);
        for (int i = 0; i < n; ++i) {
          float l = eout[vital::poly_float::kSize * i];
          float r = eout[vital::poly_float::kSize * i + 1];
          if (!std::isfinite(l)) l = 0.0f;
          if (!std::isfinite(r)) r = 0.0f;
          out_l[static_cast<size_t>(pos + i)] = l;
          out_r[static_cast<size_t>(pos + i)] = r;
          pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
          sum_sq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
        }
      }
      double rms = std::sqrt(sum_sq / std::max(1, total));
      rms_db = (rms > 1e-9) ? 20.0 * std::log10(rms) : -120.0;
      peak_db = (pk > 1e-9f) ? 20.0 * std::log10(static_cast<double>(pk)) : -120.0;
    };

    auto& controls = synth.getControls();
    float saved_macros[vital::kNumTotalMacros];
    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      saved_macros[m] = controls.count(key) ? controls[key]->value() : 0.0f;
      if (controls.count(key))
        controls[key]->set(0.0f);
    }

    std::vector<float> base_l, base_r;
    double base_rms_db = -120.0, base_peak_db = -120.0;
    renderBuf(base_l, base_r, base_rms_db, base_peak_db);
    double base_rms_lin = std::pow(10.0, base_rms_db / 20.0);

    json m_results = json::array();
    int passed = 0;
    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      if (controls.count(key))
        controls[key]->set(0.85f);

      std::vector<float> cur_l, cur_r;
      double cur_rms_db = -120.0, cur_peak_db = -120.0;
      renderBuf(cur_l, cur_r, cur_rms_db, cur_peak_db);

      if (controls.count(key))
        controls[key]->set(0.0f);

      double diff_sq = 0.0;
      for (size_t i = 0; i < base_l.size(); ++i) {
        double dl = static_cast<double>(cur_l[i]) - static_cast<double>(base_l[i]);
        double dr = static_cast<double>(cur_r[i]) - static_cast<double>(base_r[i]);
        diff_sq += 0.5 * (dl * dl + dr * dr);
      }
      double diff_rms = std::sqrt(diff_sq / std::max<size_t>(1, base_l.size()));
      double rel_diff = diff_rms / std::max(base_rms_lin, 1e-6);
      double jump_db = cur_rms_db - base_rms_db;
      bool audible = (rel_diff >= 0.015);
      bool no_clip = (cur_peak_db <= 0.1);
      bool no_jump = (jump_db < 12.0);
      bool ok_m = audible && no_clip && no_jump;
      if (ok_m)
        passed++;

      m_results.push_back({
        {"index", m + 1},
        {"name", synth.getMacroName(m).toStdString()},
        {"param", key},
        {"rel_diff", std::round(rel_diff * 10000.0) / 10000.0},
        {"rms_db", std::round(cur_rms_db * 10.0) / 10.0},
        {"peak_db", std::round(cur_peak_db * 10.0) / 10.0},
        {"jump_db", std::round(jump_db * 10.0) / 10.0},
        {"ok", ok_m}
      });
    }

    for (int m = 0; m < vital::kNumTotalMacros; ++m) {
      std::string key = "macro_control_" + std::to_string(m + 1);
      if (controls.count(key))
        controls[key]->set(saved_macros[m]);
    }

    auto t_end = std::chrono::steady_clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_job_start).count();
    out_report = {
      {"ok", passed == vital::kNumTotalMacros},
      {"preset_name", synth.getPresetName().toStdString()},
      {"base_rms_db", std::round(base_rms_db * 10.0) / 10.0},
      {"base_peak_db", std::round(base_peak_db * 10.0) / 10.0},
      {"macros_passed", passed},
      {"macros_total", vital::kNumTotalMacros},
      {"elapsed_ms", std::round(elapsed_ms * 10.0) / 10.0},
      {"macros", m_results}
    };
    return (passed == vital::kNumTotalMacros) ? 0 : 10;
  }

  std::vector<NoteEvent> events;
  double max_midi_end = 0.0;
  if (spec.has_midi_json)
    parseNoteEventsFromJson(spec.midi_json, bpm, sr, events, max_midi_end);

  double length_sec = spec.length_sec;
  if (length_sec <= 0.0) {
    if (spec.bars > 0.0)
      length_sec = spec.bars * 4.0 * 60.0 / bpm;
    else if (max_midi_end > 0.0)
      length_sec = max_midi_end;
    else
      length_sec = 4.0 * 4.0 * 60.0 / bpm;
  }
  double tail_sec = std::clamp(spec.tail_sec, 0.0, 10.0);

  if (events.empty()) {
    std::vector<int> notes = parseSimpleNotes(String(spec.notes_str));
    if (notes.empty())
      notes.push_back(48);

    int off_sample = std::max(64, static_cast<int>(std::llround(length_sec * 0.88 * sr)));
    for (int n : notes) {
      events.push_back({ 0, n, 0.82f, true });
      events.push_back({ off_sample, n, 0.5f, false });
    }
  }

  std::stable_sort(events.begin(), events.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.sample != b.sample)
      return a.sample < b.sample;
    return (!a.is_on && b.is_on);
  });

  if (has_kick_audio && !ws.getMonoSidechain(spec.kick_audio_path, sr, kick_mono, err))
    return 14;
  if (has_vocal_audio && !ws.getMonoSidechain(spec.vocal_audio_path, sr, vocal_mono, err))
    return 15;
  if (int mg_rc = loadMorphGuide(sr))
    return mg_rc;

  vital::SoundEngine* engine = synth.getEngine();
  engine->setSampleRate(sr);
  engine->setBpm(static_cast<float>(bpm));
  synth.flushModulationChanges();
  synth.checkOversampling();
  engine->updateAllModulationSwitches();

  // Optional RTNeural/causal JSON model for NovaNeuralTimbreProcessor
  vital::NovaNeuralTimbreProcessor* nova_neural = engine->getNovaNeuralTimbre();
  std::string loaded_neural_name;
  int loaded_neural_layers = 0;
  if (nova_neural) {
    if (!spec.neural_model_path.empty()) {
      File nmf = resolvePath(spec.neural_model_path);
      std::string nerr;
      if (!nova_neural->loadModelFile(nmf.getFullPathName().toStdString(), &nerr)) {
        err = nerr;
        return 19;
      }
      auto ninfo = nova_neural->getModelInfo();
      loaded_neural_name = ninfo.name;
      loaded_neural_layers = ninfo.num_layers;
    }
    else {
      nova_neural->clearModel();
    }
  }

  // Optional MIDI events driving held-note bitmask for Vocoder Mode 0 & MIDI-Gated Vocal Formant Synth
  std::vector<NoteEvent> fx_events;
  double fx_max_midi_end = 0.0;
  if (spec.has_midi_json)
    parseNoteEventsFromJson(spec.midi_json, bpm, sr, fx_events, fx_max_midi_end);
  if (fx_events.empty() && !spec.notes_str.empty()) {
    std::vector<int> notes = parseSimpleNotes(String(spec.notes_str));
    for (int n : notes) {
      fx_events.push_back({ 0, n, 0.85f, true, 0 });
      fx_events.push_back({ in_len + static_cast<int>(std::llround(tail_sec_fx * sr)), n, 0.0f, false, 0 });
    }
  }
  std::stable_sort(fx_events.begin(), fx_events.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.sample != b.sample)
      return a.sample < b.sample;
    return (!a.is_on && b.is_on);
  });
  std::atomic<uint64_t> fx_held_lo{0ULL};
  std::atomic<uint64_t> fx_held_hi{0ULL};
  vital::NovaPitchProcessor* nova_pitch_fx = engine->getNovaPitchProcessor();
  if (nova_pitch_fx)
    nova_pitch_fx->setHeldNoteMaskPtr(&fx_held_lo, &fx_held_hi);
  struct FxHeldPtrGuard {
    vital::NovaPitchProcessor* p;
    ~FxHeldPtrGuard() { if (p) p->setHeldNoteMaskPtr(nullptr, nullptr); }
  } fx_held_guard{nova_pitch_fx};

  static constexpr int kBlockSize = 128;
  static constexpr int kPreRollSamples = 256;
  double inv_sr = 1.0 / static_cast<double>(sr);
  vital::NovaOutputBus* nova_bus = engine->getNovaOutputBus();
  vital::NovaSpectralMorphProcessor* nova_morph = engine->getNovaSpectralMorph();
  float zero_mono[kBlockSize] = {};
  float side_blk[kBlockSize];
  float morph_l_blk[kBlockSize];
  float morph_r_blk[kBlockSize];
  if (nova_bus && (has_kick_audio || has_vocal_audio))
    nova_bus->setOfflineSidechainMode(true);
  if (nova_morph && !has_morph_guide)
    nova_morph->clearSidechainActive();

  int total_samples = std::max(kBlockSize, static_cast<int>(std::llround((length_sec + tail_sec) * sr)));
  double dsp_ms_acc = 0.0;

  auto renderSynthPass = [&](std::vector<float>& out_l, std::vector<float>& out_r,
                             double& out_rms_db, double& out_peak_db) {
    auto t_dsp_a = std::chrono::steady_clock::now();
    out_l.assign(static_cast<size_t>(total_samples), 0.0f);
    out_r.assign(static_cast<size_t>(total_samples), 0.0f);
    engine->sustainOffRange(0, 0, vital::kNumMidiChannels - 1);
    engine->sostenutoOffRange(0, 0, vital::kNumMidiChannels - 1);
    engine->allSoundsOff();
    synth.flushModulationChanges();
    synth.checkOversampling();
    engine->updateAllModulationSwitches();

    if (nova_bus)
      nova_bus->setOfflineSidechainMode(has_kick_audio || has_vocal_audio);
    if (nova_morph && !has_morph_guide)
      nova_morph->clearSidechainActive();

    size_t cc_idx = 0;
    size_t fx_ev_idx = 0;
    uint64_t cur_lo = 0ULL;
    uint64_t cur_hi = 0ULL;
    fx_held_lo.store(0ULL, std::memory_order_relaxed);
    fx_held_hi.store(0ULL, std::memory_order_relaxed);
    if (!automation.empty())
      automation.applyAtBlock(synth, 0.0, 0, 0, cc_idx, false);

    double t_s = -kPreRollSamples * inv_sr;
    for (int s = 0; s < kPreRollSamples; s += kBlockSize) {
      if (nova_bus && has_kick_audio)
        nova_bus->feedOfflineKickBlock(zero_mono, kBlockSize, static_cast<double>(sr));
      if (nova_bus && has_vocal_audio)
        nova_bus->feedOfflineVocalBlock(zero_mono, kBlockSize, static_cast<double>(sr));
      if (nova_morph && has_morph_guide)
        nova_morph->feedSidechainBlock(zero_mono, zero_mono, kBlockSize);
      engine->correctToTime(t_s);
      engine->process(kBlockSize);
      t_s += kBlockSize * inv_sr;
    }

    const vital::mono_float* eout = reinterpret_cast<const vital::mono_float*>(engine->output(0)->buffer);
    size_t ev_i = 0;
    double sq = 0.0;
    float pk = 0.0f;
    for (int pos = 0; pos < total_samples; pos += kBlockSize) {
      int n = std::min(kBlockSize, total_samples - pos);
      if (!automation.empty())
        automation.applyAtBlock(synth, static_cast<double>(pos) * inv_sr, pos, n, cc_idx, true);

      while (ev_i < events.size() && events[ev_i].sample < pos + n) {
        const NoteEvent& ev = events[ev_i++];
        int offset = std::clamp(ev.sample - pos, 0, n - 1);
        if (ev.is_on)
          engine->noteOn(ev.note, ev.velocity, offset, ev.channel);
        else
          engine->noteOff(ev.note, ev.velocity, offset, ev.channel);
      }

      if (nova_bus && has_kick_audio) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          side_blk[i] = (idx < kick_mono.size()) ? kick_mono[idx] : 0.0f;
        }
        nova_bus->feedOfflineKickBlock(side_blk, n, static_cast<double>(sr));
      }
      if (nova_bus && has_vocal_audio) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          side_blk[i] = (idx < vocal_mono.size()) ? vocal_mono[idx] : 0.0f;
        }
        nova_bus->feedOfflineVocalBlock(side_blk, n, static_cast<double>(sr));
      }
      if (nova_morph && has_morph_guide) {
        for (int i = 0; i < n; ++i) {
          size_t idx = static_cast<size_t>(pos + i);
          morph_l_blk[i] = (idx < morph_guide_l.size()) ? morph_guide_l[idx] : 0.0f;
          morph_r_blk[i] = (idx < morph_guide_r.size()) ? morph_guide_r[idx] : 0.0f;
        }
        nova_morph->feedSidechainBlock(morph_l_blk, morph_r_blk, n);
      }

      double cur_sec = static_cast<double>(pos) * inv_sr;
      bool is_playing = true;
      if (spec.transport_stop_sec >= 0.0 && cur_sec >= spec.transport_stop_sec &&
          (spec.transport_resume_sec < 0.0 || cur_sec < spec.transport_resume_sec)) {
        is_playing = false;
      }
      engine->correctToTime(cur_sec);
      engine->setTransport(cur_sec * (bpm / 60.0), is_playing);
      engine->process(n);

      for (int i = 0; i < n; ++i) {
        float l = eout[vital::poly_float::kSize * i];
        float r = eout[vital::poly_float::kSize * i + 1];
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        out_l[static_cast<size_t>(pos + i)] = l;
        out_r[static_cast<size_t>(pos + i)] = r;
        pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
        sq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
      }
    }
    double rms = std::sqrt(sq / std::max(1, total_samples));
    out_rms_db = (rms > 1e-9) ? 20.0 * std::log10(rms) : -120.0;
    out_peak_db = (pk > 1e-9f) ? 20.0 * std::log10(static_cast<double>(pk)) : -120.0;
    auto t_dsp_b = std::chrono::steady_clock::now();
    dsp_ms_acc += std::chrono::duration<double, std::milli>(t_dsp_b - t_dsp_a).count();
  };

  if (spec.timbre_report) {
    std::vector<float> wet_l, wet_r, dry_l, dry_r;
    double wet_rms_db = -120.0, wet_peak_db = -120.0;
    double dry_rms_db = -120.0, dry_peak_db = -120.0;
    renderSynthPass(wet_l, wet_r, wet_rms_db, wet_peak_db);

    std::map<std::string, float> saved_fx;
    applyDryCoreBypass(synth, &saved_fx);
    renderSynthPass(dry_l, dry_r, dry_rms_db, dry_peak_db);
    restoreDryCoreBypass(synth, saved_fx);

    File out_file;
    if (!spec.output_path.empty()) {
      out_file = resolvePath(spec.output_path);
      if (int werr = writeStereoWavFile(out_file, sr, spec.dry_core ? dry_l : wet_l,
                                        spec.dry_core ? dry_r : wet_r, total_samples, err))
        return werr;
    }

    auto t_end = std::chrono::steady_clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_job_start).count();
    out_report = computeTimbreMetrics(wet_l, wet_r, dry_l, dry_r, sr);
    out_report["ok"] = true;
    out_report["mode"] = "synth";
    out_report["dry_core_mode"] = spec.dry_core;
    out_report["preset_name"] = synth.getPresetName().toStdString();
    out_report["role"] = synth.inferRole();
    out_report["sample_rate"] = sr;
    out_report["bpm"] = bpm;
    out_report["duration_sec"] = static_cast<double>(total_samples) / sr;
    out_report["render_ms"] = std::round(elapsed_ms * 10.0) / 10.0;
    out_report["dsp_ms"] = std::round(dsp_ms_acc * 100.0) / 100.0;
    out_report["overhead_ms"] = std::round(std::max(0.0, elapsed_ms - dsp_ms_acc) * 100.0) / 100.0;
    out_report["cache_hit"] = cache_hit;
    out_report["automation_active"] = !automation.empty();
    if (!spec.output_path.empty())
      out_report["output"] = out_file.getFullPathName().toStdString();
    return 0;
  }

  if (spec.dry_core)
    applyDryCoreBypass(synth);

  std::vector<float> left_all, right_all;
  double rms_db = -120.0, peak_db = -120.0;
  renderSynthPass(left_all, right_all, rms_db, peak_db);

  File out_file;
  if (!spec.output_path.empty()) {
    out_file = resolvePath(spec.output_path);
    if (int werr = writeStereoWavFile(out_file, sr, left_all, right_all, total_samples, err))
      return werr;
  }

  auto t_end = std::chrono::steady_clock::now();
  double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_job_start).count();
  out_report = {
    {"ok", true},
    {"mode", "synth"},
    {"dry_core", spec.dry_core},
    {"output", spec.output_path.empty() ? std::string("") : out_file.getFullPathName().toStdString()},
    {"sample_rate", sr},
    {"bpm", bpm},
    {"duration_sec", static_cast<double>(total_samples) / sr},
    {"render_ms", elapsed_ms},
    {"dsp_ms", dsp_ms_acc},
    {"overhead_ms", std::max(0.0, elapsed_ms - dsp_ms_acc)},
    {"realtime_x", (static_cast<double>(total_samples) / sr) / std::max(1e-6, elapsed_ms / 1000.0)},
    {"rms_db", rms_db},
    {"peak_db", peak_db},
    {"cache_hit", cache_hit},
    {"automation_active", !automation.empty()}
  };
  if (spec.has_patch_overrides) {
    out_report["overrides_applied"] = {
      {"modulations", ov_rep.modulations_applied},
      {"lfos", ov_rep.lfos_applied},
      {"wavetables", ov_rep.wavetables_applied},
      {"params", ov_rep.params_applied}
    };
  }
  return 0;
#endif
}

bool parseJobFromNdjson(const json& req, const std::string& default_patch, RenderJobSpec& spec, std::string& err) {
  if (!req.is_object()) {
    err = "request must be a JSON object";
    return false;
  }

  if (req.count("patch") && req["patch"].is_string())
    spec.patch_path = req["patch"].get<std::string>();
  else if (!req.count("patch") && !req.count("patch_json"))
    spec.patch_path = default_patch;

  if (req.count("patch_json") && req["patch_json"].is_object()) {
    spec.has_inline_patch = true;
    spec.inline_patch_json = req["patch_json"];
  }

  if (req.count("snapshot") && req["snapshot"].is_string())
    spec.snapshot = req["snapshot"].get<std::string>();

  if (req.count("params") && req["params"].is_object()) {
    spec.has_params = true;
    spec.params_json = req["params"];
  }
  else if (req.count("params") && req["params"].is_string() && !req["params"].get<std::string>().empty()) {
    spec.has_params = true;
    spec.params_json = json::parse(req["params"].get<std::string>());
  }

  if (req.count("patch_overrides") && req["patch_overrides"].is_object()) {
    spec.has_patch_overrides = true;
    spec.patch_overrides_json = req["patch_overrides"];
  }
  else if (req.count("patch_overrides_json") && req["patch_overrides_json"].is_string() &&
           !req["patch_overrides_json"].get<std::string>().empty()) {
    File f = resolvePath(req["patch_overrides_json"].get<std::string>());
    if (!f.existsAsFile()) {
      err = "patch_overrides_json file not found: " + f.getFullPathName().toStdString();
      return false;
    }
    spec.has_patch_overrides = true;
    spec.patch_overrides_json = json::parse(f.loadFileAsString().toStdString());
  }

  if (req.count("automation") && req["automation"].is_object()) {
    spec.has_automation = true;
    spec.automation_json = req["automation"];
  }
  else if (req.count("automation_json") && req["automation_json"].is_string() &&
           !req["automation_json"].get<std::string>().empty()) {
    File f = resolvePath(req["automation_json"].get<std::string>());
    if (!f.existsAsFile()) {
      err = "automation_json file not found: " + f.getFullPathName().toStdString();
      return false;
    }
    spec.has_automation = true;
    spec.automation_json = json::parse(f.loadFileAsString().toStdString());
  }

  if (req.count("output") && req["output"].is_string())
    spec.output_path = req["output"].get<std::string>();
  else if (req.count("out") && req["out"].is_string())
    spec.output_path = req["out"].get<std::string>();

  if (req.count("dump_patch") && req["dump_patch"].is_string())
    spec.dump_patch_path = req["dump_patch"].get<std::string>();
  if (req.count("audio_in") && req["audio_in"].is_string())
    spec.audio_in_path = req["audio_in"].get<std::string>();
  if (req.count("kick_audio") && req["kick_audio"].is_string())
    spec.kick_audio_path = req["kick_audio"].get<std::string>();
  if (req.count("vocal_audio") && req["vocal_audio"].is_string())
    spec.vocal_audio_path = req["vocal_audio"].get<std::string>();
  if (req.count("morph_guide") && req["morph_guide"].is_string())
    spec.morph_guide_path = req["morph_guide"].get<std::string>();
  if (req.count("neural_model") && req["neural_model"].is_string())
    spec.neural_model_path = req["neural_model"].get<std::string>();

  if (req.count("sr") && req["sr"].is_number()) {
    spec.sr_explicit = true;
    spec.sr = req["sr"].get<int>();
  }
  else if (req.count("sample_rate") && req["sample_rate"].is_number()) {
    spec.sr_explicit = true;
    spec.sr = req["sample_rate"].get<int>();
  }

  if (req.count("bpm") && req["bpm"].is_number())
    spec.bpm = req["bpm"].get<double>();
  if (req.count("bars") && req["bars"].is_number())
    spec.bars = std::max(0.25, req["bars"].get<double>());
  if (req.count("length") && req["length"].is_number())
    spec.length_sec = std::clamp(req["length"].get<double>(), 0.05, 60.0);
  else if (req.count("length_sec") && req["length_sec"].is_number())
    spec.length_sec = std::clamp(req["length_sec"].get<double>(), 0.05, 60.0);
  if (req.count("tail") && req["tail"].is_number())
    spec.tail_sec = std::clamp(req["tail"].get<double>(), 0.0, 10.0);
  else if (req.count("tail_sec") && req["tail_sec"].is_number())
    spec.tail_sec = std::clamp(req["tail_sec"].get<double>(), 0.0, 10.0);
  if (req.count("oversampling") && req["oversampling"].is_number())
    spec.oversampling = req["oversampling"].get<int>();

  if (req.count("midi") && (req["midi"].is_array() || req["midi"].is_object())) {
    spec.has_midi_json = true;
    spec.midi_json = req["midi"];
  }
  else if (req.count("midi_json") && req["midi_json"].is_string() && !req["midi_json"].get<std::string>().empty()) {
    File f = resolvePath(req["midi_json"].get<std::string>());
    if (!f.existsAsFile()) {
      err = "midi_json file not found: " + f.getFullPathName().toStdString();
      return false;
    }
    spec.has_midi_json = true;
    spec.midi_json = json::parse(f.loadFileAsString().toStdString());
  }

  if (req.count("notes") && req["notes"].is_string()) {
    spec.notes_str = req["notes"].get<std::string>();
  }
  else if (req.count("notes") && req["notes"].is_array()) {
    std::string joined;
    for (size_t i = 0; i < req["notes"].size(); ++i) {
      if (i > 0) joined += ",";
      if (req["notes"][i].is_number())
        joined += std::to_string(req["notes"][i].get<int>());
      else if (req["notes"][i].is_string())
        joined += req["notes"][i].get<std::string>();
    }
    spec.notes_str = joined;
  }

  spec.dry_core = req.value("dry_core", false);
  spec.timbre_report = req.value("timbre_report", false);
  spec.verify_macros = req.value("verify_macros", false);
  spec.metrics_only = req.value("metrics_only", false);
  return true;
}

int runWorkerLoop(WorkerState& ws, const std::string& default_patch) {
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);

  // Pre-load default patch if provided on CLI
  if (!default_patch.empty()) {
    bool ch = false;
    std::string err;
    ws.loadPatchForJob(default_patch, nullptr, ch, err);
  }

  std::string line;
  while (std::getline(std::cin, line)) {
    size_t first = line.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      continue;

    json req;
    try {
      req = json::parse(line);
    }
    catch (const std::exception& e) {
      json resp = { {"ok", false}, {"error", std::string("invalid JSON: ") + e.what()} };
      std::cout << resp.dump() << "\n" << std::flush;
      continue;
    }

    if (!req.is_object()) {
      json resp = { {"ok", false}, {"error", "request must be a JSON object"} };
      std::cout << resp.dump() << "\n" << std::flush;
      continue;
    }

    bool has_id = req.count("id") > 0;
    json req_id = has_id ? req["id"] : json();

    std::string cmd = toLowerTrim(req.value("cmd", std::string("render")));
    if (cmd == "quit" || cmd == "exit" || cmd == "shutdown") {
      json resp = { {"ok", true}, {"cmd", "quit"} };
      if (has_id) resp["id"] = req_id;
      std::cout << resp.dump() << "\n" << std::flush;
      break;
    }
    if (cmd == "ping") {
      json resp = {
        {"ok", true},
        {"cmd", "ping"},
        {"ready", true},
#if NOVA_FX_PLUGIN
        {"mode", "fx"}
#else
        {"mode", "synth"}
#endif
      };
      if (has_id) resp["id"] = req_id;
      std::cout << resp.dump() << "\n" << std::flush;
      continue;
    }

    RenderJobSpec spec;
    std::string err;
    json report;
    try {
      if (!parseJobFromNdjson(req, default_patch, spec, err)) {
        json resp = { {"ok", false}, {"error", err} };
        if (has_id) resp["id"] = req_id;
        std::cout << resp.dump() << "\n" << std::flush;
        continue;
      }
      int rc = executeRenderJob(ws, spec, report, err);
      if (rc != 0 && !report.is_object()) {
        report = { {"ok", false}, {"code", rc}, {"error", err} };
      }
      else if (rc != 0 && !err.empty()) {
        report["ok"] = false;
        report["code"] = rc;
        report["error"] = err;
      }
    }
    catch (const std::exception& e) {
      report = { {"ok", false}, {"error", std::string("exception: ") + e.what()} };
    }

    if (has_id)
      report["id"] = req_id;
    std::cout << report.dump() << "\n" << std::flush;
  }
  return 0;
}

} // namespace

int main(int argc, const char* argv[]) {
  auto t_start = std::chrono::steady_clock::now();

  if (hasFlag(argc, argv, "-h", "--help")) {
    std::cout << "Usage: nova-synth-headless [--worker] [--patch FILE] [--audio-in WAV] [--kick-audio WAV] [--vocal-audio WAV] "
              << "[--morph-guide WAV] [-o OUT.wav] [--bpm 128] [--bars 4 | -l SEC] "
              << "[--sr 48000] [--tail 0.0] [-m 48,55 | --midi-json FILE | --midi-inline JSON] "
              << "[--params JSON] [--automation-json FILE] [--patch-overrides-json FILE] "
              << "[--snapshot A|B|C] [--dry-core] [--timbre-report] [--oversampling 0|1|2] "
              << "[--verify-macros] [--dump-init FILE] [--dump-patch FILE] [--json]\n";
    return 0;
  }

  bool worker_mode = hasFlag(argc, argv, nullptr, "--worker");
  String audio_in_arg = getArgValue(argc, argv, nullptr, "--audio-in");
  bool bench_v131 = hasFlag(argc, argv, nullptr, "--bench-v131");
  bool bench_perf = hasFlag(argc, argv, nullptr, "--bench");

  if (bench_perf) {
    auto readProcKb = [](const char* key) -> long {
      std::ifstream f("/proc/self/status");
      std::string line;
      while (std::getline(f, line)) {
        if (line.rfind(key, 0) == 0) {
          size_t pos = line.find_first_of("0123456789");
          if (pos != std::string::npos)
            return std::strtol(line.c_str() + pos, nullptr, 10);
        }
      }
      return -1;
    };

    const long base_rss_kb = readProcKb("VmRSS:");
    const long base_anon_kb = readProcKb("RssAnon:");
    const long base_data_kb = readProcKb("VmData:");

    constexpr int kSr = 48000;
    constexpr int kBlk = vital::kMaxBufferSize; // 128 (matches SynthPlugin sub-block size)
    constexpr int kBlocks = (10 * kSr) / kBlk; // 10 seconds of stopped-transport silence
    constexpr int kN = 8;

    auto initOne = [&](HeadlessSynth& s) {
      s.loadInitPreset();
      vital::SoundEngine* e = s.getEngine();
      e->setSampleRate(kSr);
      e->setBpm(128.0f);
      e->setTransport(0.0, false);
      e->setStatusUpdatesEnabled(false);
    };

    std::vector<std::unique_ptr<HeadlessSynth>> synths;
    synths.reserve(kN);
    synths.push_back(std::make_unique<HeadlessSynth>());
    initOne(*synths[0]);

    const long one_rss_kb = readProcKb("VmRSS:");
    const long one_anon_kb = readProcKb("RssAnon:");
    const long one_data_kb = readProcKb("VmData:");

    // Measure idle silence CPU across 10s of 256-sample blocks on instance 0
    std::vector<vital::poly_float> sil_in(kBlk, 0.0f);
    double engine_idle_ms = 0.0;
    double gate_idle_ms = 0.0;
    {
      vital::SoundEngine* e = synths[0]->getEngine();
      auto t0 = std::chrono::steady_clock::now();
      for (int b = 0; b < kBlocks; ++b) {
        e->setTransport(0.0, false);
#if NOVA_FX_PLUGIN
        e->processWithInput(sil_in.data(), kBlk);
#else
        e->process(kBlk);
#endif
      }
      auto t1 = std::chrono::steady_clock::now();
      engine_idle_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

      // Also simulate SynthPlugin stopped-transport -96 dBFS scan + early return gate
      constexpr float kGateThr = 1.584893e-5f;
      volatile float sink = 0.0f;
      auto t2 = std::chrono::steady_clock::now();
      for (int b = 0; b < kBlocks; ++b) {
        float pk = 0.0f;
        for (int i = 0; i < kBlk; ++i) {
          float al = std::abs(sil_in[static_cast<size_t>(i)][0]);
          float ar = std::abs(sil_in[static_cast<size_t>(i)][1]);
          if (al > pk) pk = al;
          if (ar > pk) pk = ar;
        }
        if (pk <= kGateThr) {
          sink = pk;
        }
      }
      auto t3 = std::chrono::steady_clock::now();
      gate_idle_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
      (void)sink;
    }

    for (int i = 1; i < kN; ++i) {
      synths.push_back(std::make_unique<HeadlessSynth>());
      initOne(*synths[static_cast<size_t>(i)]);
    }

    const long n_rss_kb = readProcKb("VmRSS:");
    const long n_anon_kb = readProcKb("RssAnon:");
    const long n_data_kb = readProcKb("VmData:");

    const double per_inst_rss_mb = static_cast<double>(n_rss_kb - one_rss_kb) / ((kN - 1) * 1024.0);
    const double per_inst_anon_mb = static_cast<double>(n_anon_kb - one_anon_kb) / ((kN - 1) * 1024.0);
    const double per_inst_data_mb = static_cast<double>(n_data_kb - one_data_kb) / ((kN - 1) * 1024.0);

    json out = {
      {"ok", true},
#if NOVA_FX_PLUGIN
      {"plugin", "NOVASynthFX"},
#else
      {"plugin", "NOVASynth"},
#endif
      {"sample_rate", kSr},
      {"block_size", kBlk},
      {"instances", kN},
      {"sizeof_bytes", {
        {"SoundEngine", sizeof(vital::SoundEngine)},
        {"SynthOscillator", sizeof(vital::SynthOscillator)},
        {"NovaPitchProcessor", sizeof(vital::NovaPitchProcessor)},
        {"NovaSpectralMorphProcessor", sizeof(vital::NovaSpectralMorphProcessor)},
        {"NovaStudioFxProcessor", sizeof(vital::NovaStudioFxProcessor)},
        {"NovaOutputBus", sizeof(vital::NovaOutputBus)},
        {"CombFilter", sizeof(vital::CombFilter)},
        {"Reverb", sizeof(vital::Reverb)},
        {"StereoDelay", sizeof(vital::StereoDelay)}
      }},
      {"mem_mb", {
        {"base_rss", std::round(base_rss_kb / 1024.0 * 100.0) / 100.0},
        {"one_rss", std::round(one_rss_kb / 1024.0 * 100.0) / 100.0},
        {"one_anon", std::round(one_anon_kb / 1024.0 * 100.0) / 100.0},
        {"one_data", std::round(one_data_kb / 1024.0 * 100.0) / 100.0},
        {"n_rss", std::round(n_rss_kb / 1024.0 * 100.0) / 100.0},
        {"n_anon", std::round(n_anon_kb / 1024.0 * 100.0) / 100.0},
        {"n_data", std::round(n_data_kb / 1024.0 * 100.0) / 100.0},
        {"delta_1_rss", std::round((one_rss_kb - base_rss_kb) / 1024.0 * 100.0) / 100.0},
        {"delta_1_anon", std::round((one_anon_kb - base_anon_kb) / 1024.0 * 100.0) / 100.0},
        {"per_inst_rss_2_to_8", std::round(per_inst_rss_mb * 100.0) / 100.0},
        {"per_inst_anon_2_to_8", std::round(per_inst_anon_mb * 100.0) / 100.0},
        {"per_inst_data_2_to_8", std::round(per_inst_data_mb * 100.0) / 100.0}
      }},
      {"idle_10s_silence", {
        {"engine_ms", std::round(engine_idle_ms * 1000.0) / 1000.0},
        {"engine_cpu_pct", std::round((engine_idle_ms / 10000.0) * 100.0 * 1000.0) / 1000.0},
        {"gate_ms", std::round(gate_idle_ms * 1000.0) / 1000.0},
        {"gate_cpu_pct", std::round((gate_idle_ms / 10000.0) * 100.0 * 1000.0) / 1000.0}
      }}
    };
    std::cout << out.dump(2) << "\n";
    return 0;
  }

#if !NOVA_FX_PLUGIN
  if (!audio_in_arg.isEmpty() && !worker_mode) {
    File self_exe = File::getSpecialLocation(File::currentExecutableFile);
    File fx_exe = self_exe.getSiblingFile("nova-synth-fx-headless");
    if (!fx_exe.existsAsFile()) {
      std::cerr << "Error: nova-synth-fx-headless not found next to " << self_exe.getFullPathName() << "\n";
      return 12;
    }
    std::string fx_path = fx_exe.getFullPathName().toStdString();
    std::vector<char*> cargs;
    cargs.reserve(static_cast<size_t>(argc) + 1);
    cargs.push_back(const_cast<char*>(fx_path.c_str()));
    for (int i = 1; i < argc; ++i)
      cargs.push_back(const_cast<char*>(argv[i]));
    cargs.push_back(nullptr);
    execv(fx_path.c_str(), cargs.data());
    std::cerr << "Error: execv nova-synth-fx-headless failed\n";
    return 13;
  }
#endif

  WorkerState ws;

  // Locate patch file (either --patch or first non-option positional arg)
  String patch_arg = getArgValue(argc, argv, "-p", "--patch");
  if (patch_arg.isEmpty()) {
    bool skip_next = false;
    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      if (skip_next) {
        skip_next = false;
        continue;
      }
      if (!a.empty() && a[0] == '-') {
        if (a != "--headless" && a != "--json" && a != "--verify-macros" && a != "--bench-v131" &&
            a != "--dry-core" && a != "--timbre-report" && a != "--worker" && a != "-h" && a != "--help")
          skip_next = true;
        continue;
      }
      patch_arg = a;
      break;
    }
  }

  if (worker_mode)
    return runWorkerLoop(ws, patch_arg.toStdString());

  // Dump init preset JSON utility (for seeding templates)
  String dump_init = getArgValue(argc, argv, nullptr, "--dump-init");
  if (!dump_init.isEmpty()) {
    ws.synth.loadInitPreset();
    File f = resolvePath(dump_init.toStdString());
    json j = ws.synth.savePatchJson();
    f.replaceWithText(j.dump(2));
    if (getArgValue(argc, argv, "-o", "--output").isEmpty())
      return 0;
  }

#if NOVA_FX_PLUGIN
  if (bench_v131) {
    static constexpr int kSr = 48000;
    static constexpr int kBlk = 128;
    static constexpr int kTotal = 10 * kSr;
    static constexpr int kBlocks = kTotal / kBlk;
    const double inv_sr = 1.0 / kSr;
    HeadlessSynth& synth = ws.synth;
    vital::SoundEngine* engine = synth.getEngine();
    engine->setSampleRate(kSr);
    engine->setBpm(133.0f);
    engine->setStatusUpdatesEnabled(false);

    std::vector<float> idle_l(kBlk, 0.0f), idle_r(kBlk, 0.0f);
    double idle_max_out = 0.0;
    auto t1a = std::chrono::steady_clock::now();
    for (int b = 0; b < kBlocks; ++b) {
      float max_in = 0.0f;
      for (int i = 0; i < kBlk; ++i) {
        float al = std::abs(idle_l[static_cast<size_t>(i)]);
        float ar = std::abs(idle_r[static_cast<size_t>(i)]);
        if (al > max_in) max_in = al;
        if (ar > max_in) max_in = ar;
      }
      if (max_in <= 1e-6f) {
        std::fill(idle_l.begin(), idle_l.end(), 0.0f);
        std::fill(idle_r.begin(), idle_r.end(), 0.0f);
      }
      idle_max_out = std::max(idle_max_out, static_cast<double>(std::abs(idle_l[0])));
    }
    auto t1b = std::chrono::steady_clock::now();
    double idle_ms = std::chrono::duration<double, std::milli>(t1b - t1a).count();
    double idle_us_blk = (idle_ms * 1000.0) / kBlocks;
    double idle_rt = 10.0 / std::max(1e-9, idle_ms / 1000.0);

    synth.loadInitPreset();
    auto& ctrls = synth.getControls();
    if (ctrls.count("volume")) ctrls["volume"]->set(6400.0f);
    if (ctrls.count("oversampling")) ctrls["oversampling"]->set(0.0f);
    engine->setSampleRate(kSr);
    engine->setBpm(133.0f);
    engine->setStatusUpdatesEnabled(false);
    engine->allSoundsOff();

    std::vector<vital::poly_float> sine18(kTotal);
    for (int i = 0; i < kTotal; ++i) {
      float v = 0.5f * std::sin(2.0f * 3.14159265358979323846f * 18000.0f * (static_cast<float>(i) / kSr));
      sine18[static_cast<size_t>(i)] = vital::poly_float(v, v, 0.0f, 0.0f);
    }
    float max_err = 0.0f;
    double in_sq = 0.0, out_sq = 0.0;
    const vital::mono_float* eout = reinterpret_cast<const vital::mono_float*>(engine->output(0)->buffer);
    auto t2a = std::chrono::steady_clock::now();
    for (int pos = 0; pos < kTotal; pos += kBlk) {
      engine->correctToTime(pos * inv_sr);
      engine->processWithInput(&sine18[static_cast<size_t>(pos)], kBlk);
      for (int i = 0; i < kBlk; ++i) {
        float il = sine18[static_cast<size_t>(pos + i)][0];
        float ol = eout[vital::poly_float::kSize * i];
        max_err = std::max(max_err, std::abs(ol - il));
        in_sq += static_cast<double>(il) * il;
        out_sq += static_cast<double>(ol) * ol;
      }
    }
    auto t2b = std::chrono::steady_clock::now();
    double dry_ms = std::chrono::duration<double, std::milli>(t2b - t2a).count();
    double dry_rt = 10.0 / std::max(1e-9, dry_ms / 1000.0);
    double db_18k = 10.0 * std::log10((out_sq + 1e-18) / (in_sq + 1e-18));

    if (ctrls.count("nova_pitch_snap")) ctrls["nova_pitch_snap"]->set(1.0f);
    if (ctrls.count("nova_pitch_speed")) ctrls["nova_pitch_speed"]->set(0.95f);
    if (ctrls.count("nova_formant_shift")) ctrls["nova_formant_shift"]->set(2.0f);
    if (ctrls.count("nova_vocal_double")) ctrls["nova_vocal_double"]->set(0.45f);
    if (ctrls.count("nova_key_root")) ctrls["nova_key_root"]->set(1.0f);
    if (ctrls.count("nova_key_scale")) ctrls["nova_key_scale"]->set(2.0f);
    if (ctrls.count("compressor_on")) ctrls["compressor_on"]->set(1.0f);
    if (ctrls.count("compressor_mix")) ctrls["compressor_mix"]->set(0.5f);
    if (ctrls.count("reverb_on")) ctrls["reverb_on"]->set(1.0f);
    if (ctrls.count("reverb_dry_wet")) ctrls["reverb_dry_wet"]->set(0.25f);
    if (ctrls.count("nova_pocket_hpf_hz")) ctrls["nova_pocket_hpf_hz"]->set(240.0f);
    if (ctrls.count("nova_pump_depth")) ctrls["nova_pump_depth"]->set(0.35f);
    if (ctrls.count("nova_pump_rate")) ctrls["nova_pump_rate"]->set(1.0f);
    engine->allSoundsOff();

    std::vector<vital::poly_float> vox_in(kTotal);
    double f_off = 440.0 * std::pow(2.0, 45.0 / 1200.0);
    for (int i = 0; i < kTotal; ++i) {
      double tt = static_cast<double>(i) / kSr;
      float v = static_cast<float>((0.55 * std::sin(2.0 * 3.14159265358979323846 * f_off * tt)
                                  + 0.28 * std::sin(4.0 * 3.14159265358979323846 * f_off * tt)
                                  + 0.14 * std::sin(6.0 * 3.14159265358979323846 * f_off * tt)) * 0.4);
      vox_in[static_cast<size_t>(i)] = vital::poly_float(v, v, 0.0f, 0.0f);
    }

    auto t3a = std::chrono::steady_clock::now();
    for (int pos = 0; pos < kTotal; pos += kBlk) {
      engine->correctToTime(pos * inv_sr);
      engine->processWithInput(&vox_in[static_cast<size_t>(pos)], kBlk);
    }
    auto t3b = std::chrono::steady_clock::now();
    double vox_ms = std::chrono::duration<double, std::milli>(t3b - t3a).count();
    double vox_rt = 10.0 / std::max(1e-9, vox_ms / 1000.0);

    json out = {
      {"ok", true},
      {"duration_sec", 10.0},
      {"sample_rate", kSr},
      {"block_size", kBlk},
      {"mode1_idle", {
        {"elapsed_ms", std::round(idle_ms * 1000.0) / 1000.0},
        {"us_per_block", std::round(idle_us_blk * 1000.0) / 1000.0},
        {"realtime_x", std::round(idle_rt * 10.0) / 10.0},
        {"max_out", idle_max_out}
      }},
      {"mode2_dry_passthrough", {
        {"elapsed_ms", std::round(dry_ms * 1000.0) / 1000.0},
        {"realtime_x", std::round(dry_rt * 10.0) / 10.0},
        {"max_err", max_err},
        {"db_at_18khz", std::round(db_18k * 10000.0) / 10000.0}
      }},
      {"mode3_active_vocal_fx_1x", {
        {"elapsed_ms", std::round(vox_ms * 1000.0) / 1000.0},
        {"realtime_x", std::round(vox_rt * 10.0) / 10.0}
      }}
    };
    std::cout << out.dump(2) << "\n";
    return 0;
  }
#endif

  // Build one-shot RenderJobSpec from CLI args
  RenderJobSpec spec;
  spec.patch_path = patch_arg.toStdString();
  spec.snapshot = getArgValue(argc, argv, nullptr, "--snapshot").toStdString();
  spec.output_path = getArgValue(argc, argv, "-o", "--output").toStdString();
  spec.dump_patch_path = getArgValue(argc, argv, nullptr, "--dump-patch").toStdString();
  spec.audio_in_path = audio_in_arg.toStdString();
  spec.kick_audio_path = getArgValue(argc, argv, nullptr, "--kick-audio").toStdString();
  spec.vocal_audio_path = getArgValue(argc, argv, nullptr, "--vocal-audio").toStdString();
  spec.morph_guide_path = getArgValue(argc, argv, nullptr, "--morph-guide").toStdString();
  spec.neural_model_path = getArgValue(argc, argv, nullptr, "--neural-model").toStdString();

  String params_arg = getArgValue(argc, argv, nullptr, "--params");
  if (!params_arg.isEmpty()) {
    try {
      spec.params_json = json::parse(params_arg.toStdString());
      spec.has_params = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --params JSON: " << e.what() << "\n";
      return 4;
    }
  }

  String ov_file_arg = getArgValue(argc, argv, nullptr, "--patch-overrides-json");
  String ov_inline_arg = getArgValue(argc, argv, nullptr, "--patch-overrides-inline");
  if (!ov_file_arg.isEmpty()) {
    File f = resolvePath(ov_file_arg.toStdString());
    if (!f.existsAsFile()) {
      std::cerr << "Error: --patch-overrides-json file not found: " << f.getFullPathName() << "\n";
      return 17;
    }
    try {
      spec.patch_overrides_json = json::parse(f.loadFileAsString().toStdString());
      spec.has_patch_overrides = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --patch-overrides-json: " << e.what() << "\n";
      return 17;
    }
  }
  else if (!ov_inline_arg.isEmpty()) {
    try {
      spec.patch_overrides_json = json::parse(ov_inline_arg.toStdString());
      spec.has_patch_overrides = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --patch-overrides-inline: " << e.what() << "\n";
      return 17;
    }
  }

  String auto_file_arg = getArgValue(argc, argv, nullptr, "--automation-json");
  String auto_inline_arg = getArgValue(argc, argv, nullptr, "--automation-inline");
  if (!auto_file_arg.isEmpty()) {
    File f = resolvePath(auto_file_arg.toStdString());
    if (!f.existsAsFile()) {
      std::cerr << "Error: --automation-json file not found: " << f.getFullPathName() << "\n";
      return 18;
    }
    try {
      spec.automation_json = json::parse(f.loadFileAsString().toStdString());
      spec.has_automation = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --automation-json: " << e.what() << "\n";
      return 18;
    }
  }
  else if (!auto_inline_arg.isEmpty()) {
    try {
      spec.automation_json = json::parse(auto_inline_arg.toStdString());
      spec.has_automation = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --automation-inline: " << e.what() << "\n";
      return 18;
    }
  }

  String os_arg = getArgValue(argc, argv, nullptr, "--oversampling");
  if (!os_arg.isEmpty())
    spec.oversampling = std::clamp(os_arg.getIntValue(), 0, 2);

  String sr_arg = getArgValue(argc, argv, nullptr, "--sr");
  if (!sr_arg.isEmpty()) {
    spec.sr_explicit = true;
    spec.sr = std::clamp(sr_arg.getIntValue(), 22050, 192000);
  }

  String bpm_arg = getArgValue(argc, argv, "-b", "--bpm");
  if (!bpm_arg.isEmpty())
    spec.bpm = std::clamp(bpm_arg.getDoubleValue(), 20.0, 400.0);

  String bars_arg = getArgValue(argc, argv, nullptr, "--bars");
  if (!bars_arg.isEmpty())
    spec.bars = std::max(0.25, bars_arg.getDoubleValue());

  String len_arg = getArgValue(argc, argv, "-l", "--length");
  if (!len_arg.isEmpty())
    spec.length_sec = std::clamp(len_arg.getDoubleValue(), 0.05, 60.0);

  String stop_arg = getArgValue(argc, argv, nullptr, "--transport-stop-sec");
  if (!stop_arg.isEmpty())
    spec.transport_stop_sec = std::max(0.0, stop_arg.getDoubleValue());

  String resume_arg = getArgValue(argc, argv, nullptr, "--transport-resume-sec");
  if (!resume_arg.isEmpty())
    spec.transport_resume_sec = std::max(0.0, resume_arg.getDoubleValue());

  String tail_arg = getArgValue(argc, argv, nullptr, "--tail");
  if (!tail_arg.isEmpty())
    spec.tail_sec = std::clamp(tail_arg.getDoubleValue(), 0.0, 10.0);

  String midi_json_arg = getArgValue(argc, argv, nullptr, "--midi-json");
  String midi_inline_arg = getArgValue(argc, argv, nullptr, "--midi-inline");
  if (!midi_json_arg.isEmpty()) {
    File mf = resolvePath(midi_json_arg.toStdString());
    if (!mf.existsAsFile()) {
      std::cerr << "Error: midi JSON file not found: " << mf.getFullPathName() << "\n";
      return 5;
    }
    try {
      spec.midi_json = json::parse(mf.loadFileAsString().toStdString());
      spec.has_midi_json = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --midi-json: " << e.what() << "\n";
      return 6;
    }
  }
  else if (!midi_inline_arg.isEmpty()) {
    try {
      spec.midi_json = json::parse(midi_inline_arg.toStdString());
      spec.has_midi_json = true;
    }
    catch (const std::exception& e) {
      std::cerr << "Error parsing --midi-inline: " << e.what() << "\n";
      return 6;
    }
  }

  String notes_arg = getArgValue(argc, argv, "-m", "--notes");
  if (notes_arg.isEmpty())
    notes_arg = getArgValue(argc, argv, nullptr, "--midi");
  spec.notes_str = notes_arg.toStdString();

  spec.dry_core = hasFlag(argc, argv, nullptr, "--dry-core");
  spec.timbre_report = hasFlag(argc, argv, nullptr, "--timbre-report");
  spec.verify_macros = hasFlag(argc, argv, nullptr, "--verify-macros");

  json report;
  std::string err;
  int rc = executeRenderJob(ws, spec, report, err);
  if (rc != 0) {
    if (spec.verify_macros && report.is_object()) {
      std::cout << report.dump(2) << "\n";
      return rc;
    }
    std::cerr << "Error: " << err << "\n";
    return rc;
  }

  auto t_end = std::chrono::steady_clock::now();
  double total_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
  if (spec.verify_macros) {
    report["elapsed_ms"] = std::round(total_ms * 10.0) / 10.0;
    std::cout << report.dump(2) << "\n";
    return 0;
  }
  if (spec.timbre_report) {
    report["render_ms"] = std::round(total_ms * 10.0) / 10.0;
    std::cout << report.dump(2) << "\n";
    return 0;
  }
  if (hasFlag(argc, argv, nullptr, "--json")) {
    report["render_ms"] = total_ms;
    std::cout << report.dump() << "\n";
  }
  return 0;
}
