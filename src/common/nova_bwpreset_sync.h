/* Copyright 2026 NOVA Synth (GPLv3)
 * Native <2.5ms zero-subprocess Bitwig Studio 6.1.x VST3 .bwpreset binary compiler & same-inode library sync.
 * 100% -DHEADLESS=1 safe (uses juce_core + nlohmann::json only, zero GUI/OpenGL headers).
 */

#pragma once

#include "JuceHeader.h"
#include "json/json.h"

#include <string>

using json = nlohmann::json;

class NovaBwpresetSync {
  public:
    struct SyncResult {
      bool ok = false;
      double elapsed_ms = 0.0;
      std::string path;
      std::string preset_name;
      std::string preset_style;
      std::string write_mode;
      std::string error;
      size_t size_bytes = 0;
    };

    // Compile a .novasynth / .novasynthfx JSON patch directly into Bitwig Studio's
    // ~/Bitwig Studio/Library/Presets/00-NOVA-Caleb/<category>/ library folder in-place on the same inode.
    static SyncResult syncPatchToBitwigLibrary(const json& patch_data,
                                               const String& clean_display_name,
                                               const String& canonical_style,
                                               bool is_fx,
                                               bool allow_bass_hpf = true,
                                               const File& explicit_out_file = File());

    // Build complete Bitwig 6.1.x .bwpreset binary image in memory (for unit/QA verification).
    static bool buildBwpresetBytes(const json& patch_data,
                                   const String& clean_display_name,
                                   const String& canonical_style,
                                   bool is_fx,
                                   bool allow_bass_hpf,
                                   std::string& out_bytes,
                                   std::string& out_star_name,
                                   std::string& out_error);
};
