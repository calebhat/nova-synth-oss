/* Copyright 2026 NOVA Synth (GPLv3) */

#include "modulation_palette.h"

#include <algorithm>
#include <cctype>

namespace {

  bool startsWith(const std::string& s, const char* prefix) {
    size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
  }

  char trailingDigitOrDefault(const std::string& s, char fallback) {
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
      if (*it >= '0' && *it <= '9')
        return *it;
    }
    return fallback;
  }

} // namespace

ModFamily ModulationPalette::getFamilyForSource(const std::string& source_name) {
  if (startsWith(source_name, "macro_control_"))
    return ModFamily::kMacro;
  if (startsWith(source_name, "env_"))
    return ModFamily::kEnvelope;
  if (startsWith(source_name, "lfo_"))
    return ModFamily::kLfo;
  if (startsWith(source_name, "random_"))
    return ModFamily::kRandom;
  return ModFamily::kMpeWheel;
}

const ModFamilyPalette& ModulationPalette::getPaletteForFamily(ModFamily family) {
  static const ModFamilyPalette kMacroPal = {
    Colour(0xffffb340),
    Colour(0xffffd485),
    Colour(0x5cffb340),
    Colour(0xff3a3125),
    Colour(0xff5a462a),
    Colour(0xffff7a33),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };
  static const ModFamilyPalette kEnvPal = {
    Colour(0xff2ee696),
    Colour(0xff8cf5c6),
    Colour(0x5c2ee696),
    Colour(0xff183933),
    Colour(0xff1c5643),
    Colour(0xff7af55b),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };
  static const ModFamilyPalette kLfoPal = {
    Colour(0xff33c2ff),
    Colour(0xff9ce4ff),
    Colour(0x5c33c2ff),
    Colour(0xff193344),
    Colour(0xff1d4b63),
    Colour(0xff6c8cff),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };
  static const ModFamilyPalette kRandomPal = {
    Colour(0xffc774ff),
    Colour(0xffe4b3ff),
    Colour(0x5cc774ff),
    Colour(0xff312744),
    Colour(0xff4a3463),
    Colour(0xffff5fd2),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };
  static const ModFamilyPalette kMpePal = {
    Colour(0xffe66bff),
    Colour(0xfff4b8ff),
    Colour(0x5ce66bff),
    Colour(0xff362544),
    Colour(0xff533163),
    Colour(0xffb57cff),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };

  switch (family) {
    case ModFamily::kMacro:    return kMacroPal;
    case ModFamily::kEnvelope: return kEnvPal;
    case ModFamily::kLfo:      return kLfoPal;
    case ModFamily::kRandom:   return kRandomPal;
    case ModFamily::kMpeWheel: return kMpePal;
  }
  return kMpePal;
}

const ModFamilyPalette& ModulationPalette::getPaletteForSource(const std::string& source_name) {
  return getPaletteForFamily(getFamilyForSource(source_name));
}

const ModFamilyPalette& ModulationPalette::getBypassedPalette() {
  static const ModFamilyPalette kBypassedPal = {
    Colour(0xa66e7687),
    Colour(0xff9aa3b5),
    Colour(0x386e7687),
    Colour(0xff1f232c),
    Colour(0xff2b303c),
    Colour(0xa66e7687),
    Colour(0xa66e7687),
    Colour(0xff0b0e14)
  };
  return kBypassedPal;
}

std::string ModulationPalette::getShortCode(const std::string& source_name) {
  if (startsWith(source_name, "macro_control_"))
    return std::string("M") + trailingDigitOrDefault(source_name, '1');
  if (startsWith(source_name, "env_"))
    return std::string("E") + trailingDigitOrDefault(source_name, '1');
  if (startsWith(source_name, "lfo_"))
    return std::string("L") + trailingDigitOrDefault(source_name, '1');
  if (startsWith(source_name, "random_"))
    return std::string("R") + trailingDigitOrDefault(source_name, '1');

  if (source_name == "note")           return "NT";
  if (source_name == "velocity")       return "VL";
  if (source_name == "lift")           return "LF";
  if (source_name == "note_in_octave") return "OC";
  if (source_name == "aftertouch")     return "PR";
  if (source_name == "slide")          return "SL";
  if (source_name == "stereo")         return "ST";
  if (source_name == "random")         return "RN";
  if (source_name == "pitch_wheel")    return "PW";
  if (source_name == "mod_wheel")      return "MW";
  return "MD";
}

Path ModulationPalette::createFamilyIconPath(ModFamily family) {
  Path p;
  switch (family) {
    case ModFamily::kMacro: {
      // Open 270 deg rotary dial arc + center dot inside 0..7
      constexpr float kStart = MathConstants<float>::pi * 1.25f;
      constexpr float kEnd = MathConstants<float>::pi * 2.75f;
      p.addCentredArc(3.5f, 3.5f, 2.7f, 2.7f, 0.0f, kStart, kEnd, true);
      p.addEllipse(2.6f, 2.6f, 1.8f, 1.8f);
      break;
    }
    case ModFamily::kEnvelope: {
      // 3-segment ADSR polyline inside 0..7
      p.startNewSubPath(0.5f, 6.3f);
      p.lineTo(2.2f, 0.9f);
      p.lineTo(4.5f, 3.6f);
      p.lineTo(6.5f, 6.3f);
      break;
    }
    case ModFamily::kLfo: {
      // Single smooth cubic sine cycle inside 0..7
      p.startNewSubPath(0.5f, 3.5f);
      p.cubicTo(1.7f, 0.3f, 2.8f, 0.3f, 3.5f, 3.5f);
      p.cubicTo(4.2f, 6.7f, 5.3f, 6.7f, 6.5f, 3.5f);
      break;
    }
    case ModFamily::kRandom: {
      // 3-step sample-and-hold staircase inside 0..7
      p.startNewSubPath(0.5f, 5.5f);
      p.lineTo(2.4f, 5.5f);
      p.lineTo(2.4f, 1.4f);
      p.lineTo(4.6f, 1.4f);
      p.lineTo(4.6f, 4.0f);
      p.lineTo(6.5f, 4.0f);
      break;
    }
    case ModFamily::kMpeWheel: {
      // Crisp 4-point diamond outline inside 0..7
      p.startNewSubPath(3.5f, 0.6f);
      p.lineTo(6.4f, 3.5f);
      p.lineTo(3.5f, 6.4f);
      p.lineTo(0.6f, 3.5f);
      p.closeSubPath();
      break;
    }
  }
  return p;
}
