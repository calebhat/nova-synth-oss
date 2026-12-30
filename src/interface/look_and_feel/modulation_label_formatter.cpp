/* Copyright 2026 NOVA Synth (GPLv3) */

#include "modulation_label_formatter.h"

#include "nova_type.h"
#include "synth_parameters.h"
#include "synth_section.h"
#include "synth_slider.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace modulation_label_detail {

  bool hasPrefix(const std::string& s, const char* prefix) {
    size_t len = std::char_traits<char>::length(prefix);
    return s.size() >= len && s.compare(0, len, prefix) == 0;
  }

  std::string toUpperAscii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
      if (ch >= 0x20 && ch <= 0x7E)
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
  }

  std::string abbreviateParamSuffix(const std::string& suffix, bool narrow) {
    if (suffix == "cutoff")                return "CUT";
    if (suffix == "resonance")             return "RES";
    if (suffix == "drive")                 return "DRV";
    if (suffix == "mix" || suffix == "dry_wet") return "MIX";
    if (suffix == "level")                 return "LVL";
    if (suffix == "pan")                   return "PAN";
    if (suffix == "wave_frame")            return "WT";
    if (suffix == "spectral_morph_amount") return narrow ? "MRP" : "MRPH";
    if (suffix == "distortion_amount")     return narrow ? "WRP" : "WARP";
    if (suffix == "unison_detune")         return "DET";
    if (suffix == "unison_blend")          return "BLD";
    if (suffix == "detune_range")          return "DET";
    if (suffix == "detune_power")          return "DPW";
    if (suffix == "stereo_spread")         return "SPR";
    if (suffix == "stack_style")           return "STK";
    if (suffix == "transpose")             return narrow ? "ST" : "SEMI";
    if (suffix == "tune")                  return "TUN";
    if (suffix == "phase")                 return "PHS";
    if (suffix == "random_phase")          return "RPH";
    if (suffix == "blend")                 return "BLD";
    if (suffix == "blend_transpose")       return "BTR";
    if (suffix == "formant_x")             return "FMX";
    if (suffix == "formant_y")             return "FMY";
    if (suffix == "formant_transpose")     return "FMT";
    if (suffix == "formant_resonance")     return "FMR";
    if (suffix == "keytrack")              return "KEY";
    if (suffix == "delay")                 return "DLY";
    if (suffix == "attack")                return "ATK";
    if (suffix == "hold")                  return "HLD";
    if (suffix == "decay")                 return "DEC";
    if (suffix == "sustain")               return "SUS";
    if (suffix == "release")               return "REL";
    if (suffix == "frequency")             return "FRQ";
    if (suffix == "tempo")                 return "RAT";
    if (suffix == "smooth_time")           return "SMT";
    if (suffix == "delay_time")            return "DLY";
    if (suffix == "fade_time")             return "FAD";
    if (suffix == "stereo")                return "STR";
    if (suffix == "feedback")              return "FBK";
    if (suffix == "filter_cutoff")         return "CUT";
    if (suffix == "filter_spread")         return "SPR";
    if (suffix == "filter_resonance")      return "RES";
    if (suffix == "filter_blend")          return "BLD";
    if (suffix == "decay_time")            return "DEC";
    if (suffix == "size")                  return "SIZ";
    if (suffix == "pre_low_cutoff")        return "LCU";
    if (suffix == "pre_high_cutoff")       return "HCU";
    if (suffix == "low_shelf_cutoff")      return "LSH";
    if (suffix == "low_shelf_gain")        return "LGN";
    if (suffix == "high_shelf_cutoff")     return "HSH";
    if (suffix == "high_shelf_gain")       return "HGN";
    if (suffix == "chorus_amount")         return "MOD";
    if (suffix == "chorus_frequency")      return "FRQ";
    if (suffix == "depth")                 return "DEP";
    if (suffix == "center")                return "CTR";
    if (suffix == "offset")                return "OFS";
    if (suffix == "mod_depth")             return "DEP";
    if (suffix == "delay_1")               return "DL1";
    if (suffix == "delay_2")               return "DL2";
    if (suffix == "spread")                return "SPR";
    if (suffix == "low_gain")              return "LGN";
    if (suffix == "band_gain")             return "MGN";
    if (suffix == "high_gain")             return "HGN";
    if (suffix == "low_cutoff")            return "LCU";
    if (suffix == "band_cutoff")           return "MCU";
    if (suffix == "high_cutoff")           return "HCU";
    if (suffix == "low_resonance")         return "LRS";
    if (suffix == "band_resonance")        return "MRS";
    if (suffix == "high_resonance")        return "HRS";
    if (suffix == "pump_depth")            return "PMP";
    if (suffix == "pump_shape")            return "SHP";
    if (suffix == "comp_sc_hpf_hz" || suffix == "sc_hpf_hz") return "SCH";
    if (suffix == "pocket_hpf_hz")         return "HPF";
    if (suffix == "sub_mono_hz")           return "SUB";
    if (suffix == "vocal_pocket_db")       return "VPK";
    if (suffix == "output_trim_db")        return "TRM";
    if (suffix == "sc_low_db")             return "SCL";
    if (suffix == "pitch_snap")            return "SNP";
    if (suffix == "pitch_speed")           return "SPD";
    if (suffix == "pitch_smooth")          return "VIB";
    if (suffix == "pitch_humanize")        return "HUM";
    if (suffix == "pitch_mix")             return "MIX";
    if (suffix == "formant_shift")         return "FRM";
    if (suffix == "vocal_double")          return "DBL";
    if (suffix == "harmony_mix")           return "HRM";
    if (suffix == "vocoder_mix")           return "VOC";
    if (suffix == "dyn_mud_db")            return "MUD";
    if (suffix == "dyn_deess_db")          return "DES";
    if (suffix == "fx_duck")               return "DCK";
    if (suffix == "shimmer_mix")           return "SHM";
    if (suffix == "granular_mix")          return "GRN";
    if (suffix == "tape_sat" || suffix == "tape_warmth") return "TAP";
    if (suffix == "air_db" || suffix == "air_exciter")   return "AIR";
    if (suffix == "soft_clip")             return "CLP";
    if (suffix == "stutter_mix")           return "STT";
    if (suffix == "morph_amount")          return "AMT";
    if (suffix == "morph_bandwidth")       return "BW";
    if (suffix == "morph_transient")       return "TRN";
    if (suffix == "morph_dynamics")        return "DYN";
    if (suffix == "flip_random")           return "RND";
    if (suffix == "flip_swing")            return "SWG";
    if (suffix == "flip_choke")            return "CHK";

    // Generic fallback: strip underscores, take up to 3 or 4 chars
    std::string compact;
    for (char c : suffix) {
      if (c != '_')
        compact.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    size_t max_len = narrow ? 3 : 4;
    if (compact.size() > max_len)
      compact.resize(max_len);
    return compact;
  }

  struct ModulePrefixRule {
    const char* raw_prefix;
    const char* wide_mod;
    const char* narrow_mod;
    ModTargetPage page;
  };

#if NOVA_FX_PLUGIN
  constexpr ModTargetPage kNovaConsoleOrFxPage = ModTargetPage::kPrimary;
  constexpr ModTargetPage kModSourcePage = ModTargetPage::kMod;
#else
  constexpr ModTargetPage kNovaConsoleOrFxPage = ModTargetPage::kFxChain;
  constexpr ModTargetPage kModSourcePage = ModTargetPage::kPrimary;
#endif

  static const ModulePrefixRule kModuleRules[] = {
    { "osc_1_",             "OSC1", "O1", ModTargetPage::kPrimary },
    { "osc_2_",             "OSC2", "O2", ModTargetPage::kPrimary },
    { "osc_3_",             "OSC3", "O3", ModTargetPage::kPrimary },
    { "sample_",            "SMP",  "SM", ModTargetPage::kPrimary },
    { "filter_1_",          "FLT1", "F1", ModTargetPage::kPrimary },
    { "filter_2_",          "FLT2", "F2", ModTargetPage::kPrimary },
    { "filter_fx_",         "FXF",  "FF", ModTargetPage::kFxChain },
    { "env_1_",             "E1",   "E1", kModSourcePage },
    { "env_2_",             "E2",   "E2", kModSourcePage },
    { "env_3_",             "E3",   "E3", kModSourcePage },
    { "env_4_",             "E4",   "E4", kModSourcePage },
    { "env_5_",             "E5",   "E5", kModSourcePage },
    { "env_6_",             "E6",   "E6", kModSourcePage },
    { "lfo_1_",             "L1",   "L1", kModSourcePage },
    { "lfo_2_",             "L2",   "L2", kModSourcePage },
    { "lfo_3_",             "L3",   "L3", kModSourcePage },
    { "lfo_4_",             "L4",   "L4", kModSourcePage },
    { "lfo_5_",             "L5",   "L5", kModSourcePage },
    { "lfo_6_",             "L6",   "L6", kModSourcePage },
    { "lfo_7_",             "L7",   "L7", kModSourcePage },
    { "lfo_8_",             "L8",   "L8", kModSourcePage },
    { "random_1_",          "R1",   "R1", kModSourcePage },
    { "random_2_",          "R2",   "R2", kModSourcePage },
    { "random_3_",          "R3",   "R3", kModSourcePage },
    { "random_4_",          "R4",   "R4", kModSourcePage },
    { "reverb_",            "RVB",  "RV", ModTargetPage::kFxChain },
    { "delay_",             "DLY",  "DL", ModTargetPage::kFxChain },
    { "distortion_",        "DST",  "DS", ModTargetPage::kFxChain },
    { "chorus_",            "CHR",  "CH", ModTargetPage::kFxChain },
    { "flanger_",           "FLG",  "FL", ModTargetPage::kFxChain },
    { "phaser_",            "PHS",  "PH", ModTargetPage::kFxChain },
    { "compressor_",        "CMP",  "CM", ModTargetPage::kFxChain },
    { "eq_",                "EQ",   "EQ", ModTargetPage::kFxChain },
    // NOVA Pitch / Harmony / Vocoder / Vocal Dynamics
    { "nova_pitch_",        "PIT",  "PT", kNovaConsoleOrFxPage },
    { "nova_formant_",      "FMT",  "FM", kNovaConsoleOrFxPage },
    { "nova_vocal_double",  "DBL",  "DB", kNovaConsoleOrFxPage },
    { "nova_harmony_",      "HRM",  "HR", kNovaConsoleOrFxPage },
    { "nova_vocoder_",      "VOC",  "VC", kNovaConsoleOrFxPage },
    { "nova_dyn_",          "DYN",  "DY", kNovaConsoleOrFxPage },
    { "nova_fx_duck",       "DCK",  "DK", kNovaConsoleOrFxPage },
    // NOVA Studio FX / Spectral Morph / Beat Flip
    { "nova_shimmer_",      "SHM",  "SH", kNovaConsoleOrFxPage },
    { "nova_granular_",     "GRN",  "GR", kNovaConsoleOrFxPage },
    { "nova_stutter_",      "STT",  "ST", kNovaConsoleOrFxPage },
    { "nova_morph_",        "MRP",  "MR", kNovaConsoleOrFxPage },
    { "nova_flip_",         "FLP",  "FL", kNovaConsoleOrFxPage },
    { "nova_tape_",         "TAP",  "TP", kNovaConsoleOrFxPage },
    { "nova_air_",          "AIR",  "AR", kNovaConsoleOrFxPage },
    { "nova_soft_clip",     "CLP",  "CL", kNovaConsoleOrFxPage },
    // NOVA Compressor Extensions
    { "nova_comp_",         "CMP",  "CM", ModTargetPage::kFxChain },
    // NOVA Persistent Output Bus
    { "nova_",              "BUS",  "BS", ModTargetPage::kPersistentDock },
  };

  bool isOscSetupSuffix(const std::string& suffix) {
    return suffix == "unison_blend" || suffix == "detune_range" || suffix == "detune_power" ||
           suffix == "stereo_spread" || suffix == "stack_style" || suffix == "spectral_morph_spread";
  }

  bool isMidiCutoffParam(const std::string& dest_name) {
    return dest_name == "filter_1_cutoff" || dest_name == "filter_2_cutoff" ||
           dest_name == "filter_fx_cutoff" || dest_name == "distortion_filter_cutoff" ||
           dest_name == "delay_filter_cutoff" || dest_name == "reverb_pre_low_cutoff" ||
           dest_name == "reverb_pre_high_cutoff" || dest_name == "reverb_low_shelf_cutoff" ||
           dest_name == "reverb_high_shelf_cutoff" || dest_name == "eq_low_cutoff" ||
           dest_name == "eq_band_cutoff" || dest_name == "eq_high_cutoff";
  }

  float midiNoteToHz(float midi_note) {
    return 8.1757989156f * std::pow(2.0f, midi_note / 12.0f);
  }

  std::string formatSignedFloat(float val, bool bipolar, int decimals, const char* unit) {
    char buf[48];
    const char* prefix = bipolar ? "+/-" : (val >= 0.0f ? "+" : "-");
    float mag = std::fabs(val);
    if (decimals <= 0)
      std::snprintf(buf, sizeof(buf), "%s%.0f%s", prefix, mag, unit);
    else if (decimals == 1)
      std::snprintf(buf, sizeof(buf), "%s%.1f%s", prefix, mag, unit);
    else
      std::snprintf(buf, sizeof(buf), "%s%.2f%s", prefix, mag, unit);
    return std::string(buf);
  }

} // namespace modulation_label_detail

std::string ModulationLabelFormatter::sanitizeAscii(const std::string& raw) {
  return NovaType::ascii(String(raw)).toStdString();
}

std::string ModulationLabelFormatter::getPageShortTag(ModTargetPage page) {
  switch (page) {
    case ModTargetPage::kPlay:           return "PLY";
#if NOVA_FX_PLUGIN
    case ModTargetPage::kPrimary:        return "VOX";
#else
    case ModTargetPage::kPrimary:        return "SYN";
#endif
    case ModTargetPage::kFxChain:        return "FX";
    case ModTargetPage::kMod:            return "MOD";
    case ModTargetPage::kSetup:          return "SET";
    case ModTargetPage::kPersistentDock: return "";
  }
  return "";
}

std::string ModulationLabelFormatter::getPageDisplayName(ModTargetPage page) {
  switch (page) {
    case ModTargetPage::kPlay:           return "PLAY";
#if NOVA_FX_PLUGIN
    case ModTargetPage::kPrimary:        return "VOCAL";
#else
    case ModTargetPage::kPrimary:        return "SYNTH";
#endif
    case ModTargetPage::kFxChain:        return "FX CHAIN";
    case ModTargetPage::kMod:            return "MOD";
    case ModTargetPage::kSetup:          return "SETUP";
    case ModTargetPage::kPersistentDock: return "DOCK";
  }
  return "";
}

std::string ModulationLabelFormatter::formatFullParamName(const std::string& destination_name) {
  if (destination_name.empty())
    return "---";
  if (vital::Parameters::isParameter(destination_name)) {
    std::string dn = sanitizeAscii(vital::Parameters::getDisplayName(destination_name));
    if (!dn.empty())
      return dn;
  }
  return formatChipLabel(destination_name).wide_tag;
}

FormattedChipLabel ModulationLabelFormatter::formatChipLabel(const std::string& destination_name) {
  FormattedChipLabel result;
  if (destination_name.empty()) {
    result.wide_tag = "---";
    result.narrow_tag = "---";
    return result;
  }

  // Handle aux modulation slots: modulation_N_amount -> "MOD N"
  if (modulation_label_detail::hasPrefix(destination_name, "modulation_")) {
    std::string digits;
    for (char c : destination_name) {
      if (c >= '0' && c <= '9')
        digits.push_back(c);
    }
    if (digits.empty())
      digits = "1";
    result.wide_tag = "MOD " + digits + " AMT";
    result.narrow_tag = "M" + digits + " AMT";
    result.page = ModTargetPage::kMod;
    result.is_fx_tab = false;
    result.page_tag = getPageShortTag(result.page);
    return result;
  }

  for (const auto& rule : modulation_label_detail::kModuleRules) {
    if (modulation_label_detail::hasPrefix(destination_name, rule.raw_prefix)) {
      std::string suffix = destination_name.substr(std::char_traits<char>::length(rule.raw_prefix));
      if (suffix.empty()) {
        // Exact-match nova_* rule (e.g. nova_vocal_double, nova_fx_duck, nova_soft_clip)
        result.wide_tag = sanitizeAscii(rule.wide_mod);
        result.narrow_tag = sanitizeAscii(rule.narrow_mod);
      }
      else {
        std::string wide_p = modulation_label_detail::abbreviateParamSuffix(suffix, false);
        std::string narrow_p = modulation_label_detail::abbreviateParamSuffix(suffix, true);
        result.wide_tag = sanitizeAscii(std::string(rule.wide_mod) + " " + wide_p);
        result.narrow_tag = sanitizeAscii(std::string(rule.narrow_mod) + " " + narrow_p);
      }
      if (result.wide_tag.size() > 10)
        result.wide_tag.resize(10);
      if (result.narrow_tag.size() > 6)
        result.narrow_tag.resize(6);

      ModTargetPage page = rule.page;
      if (modulation_label_detail::hasPrefix(destination_name, "osc_") &&
          modulation_label_detail::isOscSetupSuffix(suffix)) {
        page = ModTargetPage::kSetup;
      }
      result.page = page;
      result.is_fx_tab = (page == ModTargetPage::kFxChain);
      result.page_tag = getPageShortTag(page);
      return result;
    }
  }

  // Global/voice parameters
  if (destination_name == "volume") {
    result.wide_tag = "VOLUME";
    result.narrow_tag = "VOL";
    result.page = ModTargetPage::kPersistentDock;
    return result;
  }
  if (destination_name == "voice_tune") {
    result.wide_tag = "TUNE";
    result.narrow_tag = "TUN";
    result.page = ModTargetPage::kPrimary;
    result.page_tag = getPageShortTag(result.page);
    return result;
  }
  if (destination_name == "voice_transpose") {
    result.wide_tag = "TRANSPOSE";
    result.narrow_tag = "TRP";
    result.page = ModTargetPage::kPrimary;
    result.page_tag = getPageShortTag(result.page);
    return result;
  }
  if (destination_name == "portamento_time") {
    result.wide_tag = "GLIDE";
    result.narrow_tag = "GLD";
    result.page = ModTargetPage::kPrimary;
    result.page_tag = getPageShortTag(result.page);
    return result;
  }
  if (destination_name == "stereo_mode" || destination_name == "stereo_routing") {
    result.wide_tag = "STEREO";
    result.narrow_tag = "STR";
    result.page = ModTargetPage::kSetup;
    result.page_tag = getPageShortTag(result.page);
    return result;
  }

  std::string upper = modulation_label_detail::toUpperAscii(destination_name);
  std::replace(upper.begin(), upper.end(), '_', ' ');
  result.wide_tag = upper.substr(0, std::min<size_t>(10, upper.size()));
  result.narrow_tag = upper.substr(0, std::min<size_t>(6, upper.size()));
  result.page = ModTargetPage::kPrimary;
  result.page_tag = getPageShortTag(result.page);
  return result;
}

std::string ModulationLabelFormatter::formatCompactPercent(float amount, bool bipolar, bool include_sign) {
  int pct = static_cast<int>(std::round(std::fabs(amount) * 100.0f));
  char buf[24];
  if (bipolar && include_sign)
    std::snprintf(buf, sizeof(buf), "+/-%d%%", pct);
  else if (!include_sign) {
    if (!bipolar && amount < -0.004f)
      std::snprintf(buf, sizeof(buf), "-%d%%", pct);
    else
      std::snprintf(buf, sizeof(buf), "%d%%", pct);
  }
  else if (amount < -0.004f)
    std::snprintf(buf, sizeof(buf), "-%d%%", pct);
  else
    std::snprintf(buf, sizeof(buf), "+%d%%", pct);
  return std::string(buf);
}

std::string ModulationLabelFormatter::formatUnitDelta(const SynthSlider* slider,
                                                      const std::string& destination_name,
                                                      float amount,
                                                      bool bipolar) {
  if (slider == nullptr || !vital::Parameters::isParameter(destination_name))
    return formatCompactPercent(amount, bipolar, true);

  const vital::ValueDetails& details = vital::Parameters::getDetails(destination_name);
  float range = details.max - details.min;
  if (range <= 1e-6f)
    return formatCompactPercent(amount, bipolar, true);

  float base_val = static_cast<float>(slider->getValue());
  float signed_delta = bipolar ? (amount * 0.5f * range) : (amount * range);
  float peak_val = std::clamp(base_val + signed_delta, details.min, details.max);

  // 1. Filter / EQ MIDI-note cutoffs -> real Hz / kHz delta!
  if (modulation_label_detail::isMidiCutoffParam(destination_name)) {
    float f0 = modulation_label_detail::midiNoteToHz(base_val);
    float f1 = modulation_label_detail::midiNoteToHz(peak_val);
    float df = f1 - f0;
    if (std::fabs(df) >= 1000.0f)
      return modulation_label_detail::formatSignedFloat(df / 1000.0f, bipolar, 1, " kHz");
    return modulation_label_detail::formatSignedFloat(df, bipolar, 0, " Hz");
  }

  // 2. Pitch semitones / cents
  if (destination_name.find("_transpose") != std::string::npos || details.display_units == " semitones" ||
      details.display_units == " st") {
    float d_st = peak_val - base_val;
    return modulation_label_detail::formatSignedFloat(d_st, bipolar, std::fabs(d_st) < 10.0f ? 1 : 0, " st");
  }
  if (destination_name.find("_tune") != std::string::npos || details.display_units == " cents" ||
      details.display_units == " ct") {
    // Vital osc_N_tune spans [-1, +1] -> [-100, +100] cents via display_multiply
    float mult = (details.display_multiply > 0.0f) ? details.display_multiply : 100.0f;
    float d_ct = (peak_val - base_val) * mult;
    return modulation_label_detail::formatSignedFloat(d_ct, bipolar, 0, " ct");
  }

  // 3. Decibels
  if (details.display_units == " dB" || details.display_units == "dB") {
    float d_db = (peak_val - base_val) * (details.display_multiply > 0.0f ? details.display_multiply : 1.0f);
    return modulation_label_detail::formatSignedFloat(d_db, bipolar, 1, " dB");
  }

  // 4. Direct Hz parameters (e.g. nova_pocket_hpf_hz, nova_sub_mono_hz)
  if (details.display_units == " Hz" || details.display_units == "Hz") {
    float d_hz = (peak_val - base_val) * (details.display_multiply > 0.0f ? details.display_multiply : 1.0f);
    if (std::fabs(d_hz) >= 1000.0f)
      return modulation_label_detail::formatSignedFloat(d_hz / 1000.0f, bipolar, 1, " kHz");
    return modulation_label_detail::formatSignedFloat(d_hz, bipolar, 0, " Hz");
  }

  // 5. Time parameters (seconds / milliseconds) via SynthSlider nonlinear adjusted value
  if (details.display_units == " secs" || details.display_units == " s" || details.display_units == "s") {
    auto* non_const_slider = const_cast<SynthSlider*>(slider);
    float t0 = static_cast<float>(non_const_slider->getAdjustedValue(base_val));
    float t1 = static_cast<float>(non_const_slider->getAdjustedValue(peak_val));
    float dt = t1 - t0;
    if (std::fabs(dt) < 1.0f)
      return modulation_label_detail::formatSignedFloat(dt * 1000.0f, bipolar, 0, " ms");
    return modulation_label_detail::formatSignedFloat(dt, bipolar, 2, " s");
  }

  // 6. Percent & normalized parameters
  return formatCompactPercent(amount, bipolar, true);
}
