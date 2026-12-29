/* NOVA Synth Global Auto-Key Session Context Sync (GPLv3) */

#include "nova_session_key.h"

#include "json/json.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

using json = nlohmann::json;

namespace nova_key {

  namespace {
    const char* kRootNames[kNumRoots] = {
      "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };

    const char* kScaleJsonNames[kNumScales] = {
      "chromatic", "major", "minor", "dorian", "pent_maj", "pent_min", "harm_min", "mixolydian"
    };

    const char* kScaleDisplayNames[kNumScales] = {
      "Chromatic", "Major", "Minor", "Dorian", "Pent Major", "Pent Minor", "Harm Minor", "Mixolydian"
    };

    const char* kScaleShortNames[kNumScales] = {
      "CHR", "MAJ", "MIN", "DOR", "PMJ", "PMN", "HMN", "MIX"
    };

    // Base C-root 12-bit scale masks (bit 0 = C, bit 1 = C#, ..., bit 11 = B)
    const int kBaseScaleMasks[kNumScales] = {
      0xFFF, // 0: Chromatic (all 12)
      0xAB5, // 1: Major      {0,2,4,5,7,9,11}
      0x5AD, // 2: Minor      {0,2,3,5,7,8,10}
      0x6AD, // 3: Dorian     {0,2,3,5,7,9,10}
      0x295, // 4: PentMaj    {0,2,4,7,9}
      0x4A9, // 5: PentMin    {0,3,5,7,10}
      0x9AD, // 6: HarmMin    {0,2,3,5,7,8,11}
      0x6B5  // 7: Mixolydian {0,2,4,5,7,9,10}
    };

    std::atomic<int> gTmpCounter{0};

    void ensureParentDirs(const std::string& path) {
      size_t pos = 1;
      while ((pos = path.find('/', pos)) != std::string::npos) {
        std::string dir = path.substr(0, pos);
        if (!dir.empty())
          mkdir(dir.c_str(), 0755);
        ++pos;
      }
    }

    std::string toLowerTrim(const std::string& s) {
      std::string out;
      out.reserve(s.size());
      for (char c : s) {
        if (!std::isspace(static_cast<unsigned char>(c)))
          out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
      }
      return out;
    }
  } // namespace

  const char* rootName(int key_root) {
    int r = ((key_root % kNumRoots) + kNumRoots) % kNumRoots;
    return kRootNames[r];
  }

  const char* scaleJsonName(int scale_id) {
    return kScaleJsonNames[std::clamp(scale_id, 0, kNumScales - 1)];
  }

  const char* scaleDisplayName(int scale_id) {
    return kScaleDisplayNames[std::clamp(scale_id, 0, kNumScales - 1)];
  }

  const char* scaleShortName(int scale_id) {
    return kScaleShortNames[std::clamp(scale_id, 0, kNumScales - 1)];
  }

  int parseScaleId(const std::string& scale_str) {
    std::string s = toLowerTrim(scale_str);
    if (s == "major" || s == "maj" || s == "ionian") return 1;
    if (s == "minor" || s == "min" || s == "aeolian" || s == "natural_minor" || s == "m") return 2;
    if (s == "dorian" || s == "dor") return 3;
    if (s == "pent_maj" || s == "pentmaj" || s == "major_pentatonic" || s == "pmj") return 4;
    if (s == "pent_min" || s == "pentmin" || s == "minor_pentatonic" || s == "pmn") return 5;
    if (s == "harm_min" || s == "harmmin" || s == "harmonic_minor" || s == "hmn") return 6;
    if (s == "mixolydian" || s == "mix") return 7;
    return 0;
  }

  int parseRootName(const std::string& root_str) {
    std::string s = toLowerTrim(root_str);
    if (s == "c") return 0;
    if (s == "c#" || s == "db") return 1;
    if (s == "d") return 2;
    if (s == "d#" || s == "eb") return 3;
    if (s == "e" || s == "fb") return 4;
    if (s == "f" || s == "e#") return 5;
    if (s == "f#" || s == "gb") return 6;
    if (s == "g") return 7;
    if (s == "g#" || s == "ab") return 8;
    if (s == "a") return 9;
    if (s == "a#" || s == "bb") return 10;
    if (s == "b" || s == "cb") return 11;
    return 0;
  }

  int scaleBitmask(int key_root, int scale_id) {
    int r = ((key_root % kNumRoots) + kNumRoots) % kNumRoots;
    int base = kBaseScaleMasks[std::clamp(scale_id, 0, kNumScales - 1)];
    int rotated = ((base << r) | (base >> (12 - r))) & 0xFFF;
    return rotated;
  }

  int vitalTransposeQuantizeMask(int key_root, int scale_id) {
    int sid = std::clamp(scale_id, 0, kNumScales - 1);
    if (sid == 0)
      return 0;
    return (1 << 12) | scaleBitmask(key_root, sid);
  }

  std::string formatKeyBadge(int key_root, int scale_id) {
    int sid = std::clamp(scale_id, 0, kNumScales - 1);
    if (sid == 0)
      return "KEY: CHR";
    return std::string("KEY: ") + rootName(key_root) + " " + scaleShortName(sid);
  }

  std::string sessionContextPath() {
    const char* home = std::getenv("HOME");
    if (!home || !home[0])
      home = "/tmp";
    return std::string(home) + "/.local/state/nova/session-context.json";
  }

  bool readSessionContext(SessionContext& out) {
    out = SessionContext{};
    std::string path = sessionContextPath();
    std::ifstream in(path);
    if (!in.good())
      return false;
    try {
      json j = json::parse(in);
      if (!j.is_object())
        return false;
      if (j.count("key_root") && j["key_root"].is_number())
        out.key_root = ((j["key_root"].get<int>() % 12) + 12) % 12;
      else if (j.count("key_name") && j["key_name"].is_string())
        out.key_root = parseRootName(j["key_name"].get<std::string>());

      if (j.count("scale_id") && j["scale_id"].is_number())
        out.scale_id = std::clamp(j["scale_id"].get<int>(), 0, kNumScales - 1);
      else if (j.count("scale") && j["scale"].is_string())
        out.scale_id = parseScaleId(j["scale"].get<std::string>());

      if (j.count("bpm") && j["bpm"].is_number())
        out.bpm = j["bpm"].get<double>();
      if (j.count("project") && j["project"].is_string())
        out.project = j["project"].get<std::string>();
      if (j.count("updated_by") && j["updated_by"].is_string())
        out.updated_by = j["updated_by"].get<std::string>();
      if (j.count("updated_at") && j["updated_at"].is_number())
        out.updated_at = j["updated_at"].get<double>();
      out.valid = true;
      return true;
    }
    catch (...) {
      return false;
    }
  }

  bool writeSessionContextAtomic(int key_root, int scale_id, const std::string& updated_by,
                                 double bpm_override) {
    std::string path = sessionContextPath();
    ensureParentDirs(path);

    json j = json::object();
    {
      std::ifstream in(path);
      if (in.good()) {
        try {
          json existing = json::parse(in);
          if (existing.is_object())
            j = existing;
        }
        catch (...) {
        }
      }
    }

    int r = ((key_root % kNumRoots) + kNumRoots) % kNumRoots;
    int s = std::clamp(scale_id, 0, kNumScales - 1);
    auto now = std::chrono::system_clock::now();
    double ts = std::chrono::duration<double>(now.time_since_epoch()).count();

    j["key_root"] = r;
    j["key_name"] = rootName(r);
    j["scale"] = scaleJsonName(s);
    j["scale_id"] = s;
    if (bpm_override > 10.0)
      j["bpm"] = bpm_override;
    else if (!j.count("bpm"))
      j["bpm"] = 128.0;
    if (!j.count("project"))
      j["project"] = "";
    j["updated_by"] = updated_by;
    j["updated_at"] = ts;

    int seq = ++gTmpCounter;
    std::string tmp_path = path + ".tmp." + std::to_string(getpid()) + "." + std::to_string(seq);
    {
      std::ofstream out(tmp_path, std::ios::trunc);
      if (!out.good())
        return false;
      out << j.dump(2) << "\n";
      out.flush();
      if (!out.good())
        return false;
    }
    if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
      std::remove(tmp_path.c_str());
      return false;
    }
    return true;
  }

} // namespace nova_key
