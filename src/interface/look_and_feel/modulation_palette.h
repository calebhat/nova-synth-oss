/* Copyright 2026 NOVA Synth (GPLv3)
 * Canonical 5-family semantic modulation palette, 2-char ASCII codes,
 * and 7x7px vector juce::Path icons (100% colorblind-safe, 100% tofu-free).
 */

#pragma once

#include "JuceHeader.h"

#include <string>

enum class ModFamily {
  kMacro,
  kEnvelope,
  kLfo,
  kRandom,
  kMpeWheel
};

struct ModFamilyPalette {
  Colour primary;       // Arc / Ray / Border / Active
  Colour highlight;     // Bright Core / Live Dot / Text Accent
  Colour static_arc;    // 36% alpha static range arc
  Colour glass_bg;      // Dark-glass chip fill
  Colour fill_bar;      // Active inline depth bar fill
  Colour stereo_right;  // Stereo right-channel hue
  Colour bypassed;      // Bypassed state neutral grey
  Colour dark_ink;      // High-contrast ink on solid badges
};

class ModulationPalette {
  public:
    static ModFamily getFamilyForSource(const std::string& source_name);
    static const ModFamilyPalette& getPaletteForFamily(ModFamily family);
    static const ModFamilyPalette& getPaletteForSource(const std::string& source_name);
    static const ModFamilyPalette& getBypassedPalette();

    // Deterministic 2-character printable 7-bit ASCII source code ("M1".."M8", "E1".."E6",
    // "L1".."L8", "R1".."R4", "NT", "VL", "LF", "OC", "PR", "SL", "ST", "RN", "PW", "MW").
    static std::string getShortCode(const std::string& source_name);

    // 7x7px normalized vector juce::Path icon for each modulator family (0..7 coordinate space).
    static Path createFamilyIconPath(ModFamily family);
};
