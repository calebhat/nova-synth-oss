/* NOVA Synth Global Auto-Key Session Context Sync (GPLv3)
 *
 * Shared contract with ~/.local/state/nova/session-context.json:
 *   {"key_root": 1, "key_name": "C#", "scale": "minor", "scale_id": 2,
 *    "bpm": 133.0, "project": "outer-dimensions", "updated_by": "...", "updated_at": 1766500000.0}
 *
 * scale_id mapping:
 *   0=Chromatic, 1=Major, 2=Minor, 3=Dorian, 4=PentMaj, 5=PentMin, 6=HarmMin, 7=Mixolydian
 */

#pragma once

#include <string>

namespace nova_key {

  static constexpr int kNumRoots = 12;
  static constexpr int kNumScales = 8;

  struct SessionContext {
    int key_root = 0;
    int scale_id = 0;
    double bpm = 0.0;
    std::string project;
    std::string updated_by;
    double updated_at = 0.0;
    bool valid = false;
  };

  const char* rootName(int key_root);
  const char* scaleJsonName(int scale_id);
  const char* scaleDisplayName(int scale_id);
  const char* scaleShortName(int scale_id);
  int parseScaleId(const std::string& scale_str);
  int parseRootName(const std::string& root_str);

  // 12-bit pitch-class mask (bit 0 = C .. bit 11 = B) for (key_root, scale_id)
  int scaleBitmask(int key_root, int scale_id);

  // Vital transpose_quantize control integer (0 for Chromatic, else (1<<12) | scaleBitmask)
  int vitalTransposeQuantizeMask(int key_root, int scale_id);

  // Compact HUD label, e.g. "KEY: C# MIN" or "KEY: CHR"
  std::string formatKeyBadge(int key_root, int scale_id);

  std::string sessionContextPath();
  bool readSessionContext(SessionContext& out);
  bool writeSessionContextAtomic(int key_root, int scale_id, const std::string& updated_by,
                                 double bpm_override = 0.0);

} // namespace nova_key
