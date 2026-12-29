/* Copyright 2026 NOVA Synth (GPLv3)
 * Deterministic 7-bit printable ASCII destination chip label formatter and
 * real-unit modulation delta formatter (100% tofu-free for embedded Lato/Montserrat).
 */

#pragma once

#include "JuceHeader.h"

#include <string>

class SynthSlider;

enum class ModTargetPage {
  kPlay = 0,
  kPrimary = 1,        // Synth (Instrument) or Vocal & Pitch (FX Rack)
  kFxChain = 2,        // FX Chain
  kMod = 3,            // Mod Matrix / Modulators
  kSetup = 4,          // Setup / Advanced
  kPersistentDock = -1 // Always-visible bottom dock (NOVA Bus / Macros)
};

struct FormattedChipLabel {
  std::string wide_tag;    // <= 10 chars, e.g. "FLT1 CUT" (Macro trays >= 94px & popover)
  std::string narrow_tag;  // <= 6 chars, e.g. "F1 CUT" (76px ENV/LFO/RND rails)
  ModTargetPage page = ModTargetPage::kPrimary;
  bool is_fx_tab = false;  // true if target parameter resides on FX Chain tab
  std::string page_tag;    // Short 2-3 char ASCII page code ("FX", "SYN", "VOX", "MOD", "SET", "")
};

class ModulationLabelFormatter {
  public:
    static FormattedChipLabel formatChipLabel(const std::string& destination_name);
    static std::string getPageShortTag(ModTargetPage page);
    static std::string getPageDisplayName(ModTargetPage page);
    static std::string formatFullParamName(const std::string& destination_name);

    // Compact signed percentage for inline chips: "+42%", "-25%", "+/-28%".
    static std::string formatCompactPercent(float amount, bool bipolar, bool include_sign = true);

    // Real-unit delta readout for Spotlight & Drag Preview pills:
    // "+2.8 kHz", "-420 Hz", "+12 st", "-15 ct", "+6.0 dB", "+240 ms", "+/-30%".
    static std::string formatUnitDelta(const SynthSlider* slider,
                                       const std::string& destination_name,
                                       float amount,
                                       bool bipolar);

    // Sanitizes any std::string strictly to printable 7-bit ASCII (0x20..0x7E).
    static std::string sanitizeAscii(const std::string& raw);
};
