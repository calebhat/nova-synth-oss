/* Copyright 2026 NOVA Synth (GPLv3)
 * Native <2.5ms zero-subprocess Bitwig Studio 6.1.x VST3 .bwpreset binary compiler & same-inode library sync.
 */

#include "nova_bwpreset_sync.h"
#include "load_save.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#if JUCE_LINUX || JUCE_MAC || JUCE_BSD
#include <unistd.h>
#endif

namespace {

  constexpr const char* kNovaSynthUid = "ABCDEF019182FAEB4E4F56414E565359";
  constexpr const char* kNovaSynthFxUid = "ABCDEF019182FAEB4E4F56414E564658";

  constexpr const char* kSynthBodyB64 =
      "AAAFYQAAFCMFAAAAFQoFAQAAFCEJAAAHKAAAArkIAAAAAAAAEt4IAAAAEk5vdmFTYXZlS3lyYnF2c3ZqcgAAAJoIAAAACk5PVkEg"
      "U3ludGgAABVZCAAAAAAAAACbCAAAAApOT1ZBIEF1ZGlvAAAAnAgAAAAFU3ludGgAAACeCAAAAAZoYXRhamMAAACfCAAAAAAAAACh"
      "CAAAAAAAAACiCAAAAAAAAACjBQEAADVQAQEAAACdAQIAABN+BQEAABj1CQAAB18AAAK5CAAAAApNT0RVTEFUT1JTAAAaRhIAAAAD"
      "AAAAAAAAGoUJAAAHfQAAGn4SAAAAAwAAAAAAABt1CgAAOjwSAAAAAwAAF80KAAAZRRIAAAADAAAajAUBAAAajQUAAAAaqQUAAAAM"
      "WgkAAAK0AAAMWxIAAAAqAAAAOAgAAAALb21hcmNoeWhvbWUAAATNCAAAACQ5MWNmM2NhOS01MGZkLTM0NGItYjgwYS1mMjJhYjNh"
      "ZmNlNWIAAAA6CAAAAAZoYXRhamMAAAA7CAAAACAvaG9tZS9jYWxlYi8udnN0My9OT1ZBU3ludGgudnN0MwAAAAAAAAADAAAAAAAA"
      "C+UIAAAALmM3M2Q3YWRmLWI4YmEtNGEwNy05OTVlLWFiYjQ5YmU0Y2IyMS52c3RwcmVzZXQAABMYEgAAAAMAABN6CQAAA3wAAAK5"
      "CAAAAAAAABD/CgAAAAAAABN8CQAABPMAAAK5CAAAAA1PVVRQVVRfQ0hBSU5TAAAI4BIAAAADAAAAAAAAFPoJAAACTgAAArkIAAAA"
      "Bk9VVF9GWAAACOEJAAABjwAAArkIAAAABUNoYWluAAAquBViZvJ3fN5LJ5lO05rW21jxAAAI3wgAAAAAAAADSQkAAAAzAAACuQgA"
      "AAAAAAAAhxIAAAADAAAAAAAACCUKAAATgQUBAAAVBRYAAAAAAAAAAAAAAAAAAAAAAAA1PwgAAAAAAAAm2gH/AAAm2wH/AAA6MwFV"
      "AAAAAAAAAAAAABUzAQIAABgJBQAAACdcATAAAAzkCAAAACBBQkNERUYwMTkxODJGQUVCNEU0RjU2NDE0RTU2NTM1OQAADF4IAAAA"
      "BTEuNS41AAAAAAAAFCISAAAAAwAAAAA=";

  constexpr const char* kFxBodyB64 =
      "AAAFYQAAFCMFAAAAFQoFAQAAFCEJAAAHKAAAArkIAAAAAAAAEt4IAAAAEk5vdmFTYXZlSm9haGJrc2hkZwAAAJoIAAAADU5PVkEg"
      "U3ludGggRlgAABVZCAAAAAAAAACbCAAAAApOT1ZBIEF1ZGlvAAAAnAgAAAAIQXVkaW8gRlgAAACeCAAAAAZoYXRhamMAAACfCAAA"
      "AAAAAAChCAAAAAAAAACiCAAAAAAAAACjBQEAADVQAQEAAACdAQAAABN+BQEAABj1CQAAB18AAAK5CAAAAApNT0RVTEFUT1JTAAAa"
      "RhIAAAADAAAAAAAAGoUJAAAHfQAAGn4SAAAAAwAAAAAAABt1CgAAOjwSAAAAAwAAF80KAAAZRRIAAAADAAAajAUBAAAajQUAAAAa"
      "qQUAAAAMWgkAAAK0AAAMWxIAAAAqAAAAOAgAAAALb21hcmNoeWhvbWUAAATNCAAAACQ5MWNmM2NhOS01MGZkLTM0NGItYjgwYS1m"
      "MjJhYjNhZmNlNWIAAAA6CAAAAAZoYXRhamMAAAA7CAAAACIvaG9tZS9jYWxlYi8udnN0My9OT1ZBU3ludGhGWC52c3QzAAAAAAAA"
      "AAMAAAAAAAAL5QgAAAAuNDBiMjFjZDMtYmMzYi00ZmY1LWE5ZmEtMjhiYTMzZDAzYWM0LnZzdHByZXNldAAAExgSAAAAAwAAE3oJ"
      "AAADfAAAArkIAAAAAAAAEP8KAAAAAAAAE3wJAAAE8wAAArkIAAAADU9VVFBVVF9DSEFJTlMAAAjgEgAAAAMAAAAAAAAU+gkAAAJO"
      "AAACuQgAAAAGT1VUX0ZYAAAI4QkAAAGPAAACuQgAAAAFQ2hhaW4AACq4FW1elaUzK0sLqyAVBvc9+YUAAAjfCAAAAAAAAANJCQAA"
      "ADMAAAK5CAAAAAAAAACHEgAAAAMAAAAAAAAIJQoAABOBBQEAABUFFgAAAAAAAAAAAAAAAAAAAAAAADU/CAAAAAAAACbaAf8AACbb"
      "Af8AADozAVUAAAAAAAAAAAAAFTMBAgAAGAkFAAAAJ1wBMAAADOQIAAAAIEFCQ0RFRjAxOTE4MkZBRUI0RTRGNTY0MTRFNTY0NjU4"
      "AAAMXggAAAAFMS41LjUAAAAAAAAUIhIAAAADAAAAAA==";

  inline void appendU8(std::string& buf, uint8_t v) {
    buf.push_back(static_cast<char>(v));
  }

  inline void appendU32BE(std::string& buf, uint32_t v) {
    buf.push_back(static_cast<char>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<char>(v & 0xFFu));
  }

  inline void appendI32BE(std::string& buf, int32_t v) {
    appendU32BE(buf, static_cast<uint32_t>(v));
  }

  inline void appendF64BE(std::string& buf, double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    for (int shift = 56; shift >= 0; shift -= 8)
      buf.push_back(static_cast<char>((bits >> shift) & 0xFFu));
  }

  inline void appendU32LE(std::string& buf, uint32_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 24) & 0xFFu));
  }

  inline void appendI64LE(std::string& buf, int64_t v) {
    uint64_t u = static_cast<uint64_t>(v);
    for (int shift = 0; shift < 64; shift += 8)
      buf.push_back(static_cast<char>((u >> shift) & 0xFFu));
  }

  inline uint32_t readU32BE(const std::string& buf, size_t off) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(buf[off])) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(buf[off + 1])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(buf[off + 2])) << 8) |
           static_cast<uint32_t>(static_cast<uint8_t>(buf[off + 3]));
  }

  std::string encodeBwStr(const std::string& s) {
    bool all_ascii = true;
    for (unsigned char ch : s) {
      if (ch >= 0x80u) {
        all_ascii = false;
        break;
      }
    }
    std::string out;
    if (all_ascii) {
      out.reserve(4 + s.size());
      appendU32BE(out, static_cast<uint32_t>(s.size()));
      out.append(s);
      return out;
    }

    String jstr = String::fromUTF8(s.c_str(), static_cast<int>(s.size()));
    const auto* u16 = jstr.toUTF16().getAddress();
    uint32_t count = 0;
    while (u16[count] != 0)
      ++count;

    out.reserve(4 + static_cast<size_t>(count) * 2);
    appendU32BE(out, 0x80000000u | count);
    for (uint32_t i = 0; i < count; ++i) {
      uint16_t unit = static_cast<uint16_t>(u16[i]);
      out.push_back(static_cast<char>((unit >> 8) & 0xFFu));
      out.push_back(static_cast<char>(unit & 0xFFu));
    }
    return out;
  }

  std::string sanitizeCleanName(const String& raw_name) {
    String s = LoadSave::stripStarPrefix(raw_name).trim();
    if (s.endsWithIgnoreCase(".bwpreset"))
      s = s.dropLastCharacters(9).trim();
    while (s.startsWithChar('*') || s.startsWithChar(' '))
      s = s.substring(1).trim();

    String out;
    bool prev_dash = false;
    for (auto p = s.getCharPointer(); !p.isEmpty(); ++p) {
      juce_wchar ch = *p;
      bool illegal = (ch == '<' || ch == '>' || ch == ':' || ch == '"' ||
                      ch == '/' || ch == '\\' || ch == '|' || ch == '?' || ch == '*');
      if (illegal) {
        if (!prev_dash) {
          out += "-";
          prev_dash = true;
        }
      }
      else {
        out += String::charToString(ch);
        prev_dash = false;
      }
    }
    while (out.startsWithChar('.') || out.startsWithChar(' '))
      out = out.substring(1);
    while (out.endsWithChar('.') || out.endsWithChar(' '))
      out = out.dropLastCharacters(1);
    return out.trim().toStdString();
  }

  std::string encodeNovaRemoteControlsObj() {
    auto buildRange07b = []() -> std::string {
      std::string r;
      r.reserve(96);
      appendU32BE(r, 0x007Bu);
      appendU32BE(r, 0x411Au); appendU8(r, 0x05u); appendU8(r, 0x00u);
      appendU32BE(r, 0x0124u); appendU8(r, 0x07u); appendF64BE(r, 0.0);
      appendU32BE(r, 0x0125u); appendU8(r, 0x07u); appendF64BE(r, 1.0);
      appendU32BE(r, 0x037Bu); appendU8(r, 0x07u); appendF64BE(r, 0.0);
      appendU32BE(r, 0x0126u); appendU8(r, 0x01u); appendU8(r, 0u);
      appendU32BE(r, 0x0127u); appendU8(r, 0x01u); appendU8(r, 0u);
      appendU32BE(r, 0x0BC6u); appendU8(r, 0x01u); appendU8(r, 0u);
      appendU32BE(r, 0x07C4u); appendU8(r, 0x07u); appendF64BE(r, -1.0);
      appendU32BE(r, 0x0128u); appendU8(r, 0x01u); appendU8(r, 1u);
      appendU32BE(r, 0x1151u); appendU8(r, 0x05u); appendU8(r, 1u);
      appendU32BE(r, 0x1152u); appendU8(r, 0x05u); appendU8(r, 1u);
      appendU32BE(r, 0u);
      return r;
    };

    static const std::pair<const char*, const char*> kSlots[8] = {
      { "CUTOFF", "CONTENTS/PID30" },
      { "GRIT",   "CONTENTS/PID31" },
      { "ATTACK", "CONTENTS/PID32" },
      { "DECAY",  "CONTENTS/PID33" },
      { "WIDTH",  "CONTENTS/PID34" },
      { "SPACE",  "CONTENTS/PID35" },
      { "PUMP",   "CONTENTS/PID36" },
      { "AIR",    "CONTENTS/PID37" },
    };

    const std::string range_bytes = buildRange07b();
    std::string slots_buf;
    slots_buf.reserve(1280);
    for (uint8_t idx = 0; idx < 8; ++idx) {
      appendU32BE(slots_buf, 0x077Cu);
      appendU32BE(slots_buf, 0x1A7Bu); appendU8(slots_buf, 0x08u); slots_buf.append(encodeBwStr(kSlots[idx].first));
      appendU32BE(slots_buf, 0x1A7Cu); appendU8(slots_buf, 0x08u); slots_buf.append(encodeBwStr(kSlots[idx].second));
      appendU32BE(slots_buf, 0x1A7Du); appendU8(slots_buf, 0x09u); slots_buf.append(range_bytes);
      appendU32BE(slots_buf, 0x1A88u); appendU8(slots_buf, 0x01u); appendU8(slots_buf, idx);
      appendU32BE(slots_buf, 0u);
    }
    appendU32BE(slots_buf, 3u);

    std::string page_buf;
    page_buf.reserve(slots_buf.size() + 64);
    appendU32BE(page_buf, 0x077Bu);
    appendU32BE(page_buf, 0x1B69u); appendU8(page_buf, 0x08u); page_buf.append(encodeBwStr("NOVA Macros"));
    appendU32BE(page_buf, 0x1B79u); appendU8(page_buf, 0x08u); page_buf.append(encodeBwStr("perform"));
    appendU32BE(page_buf, 0x1A7Au); appendU8(page_buf, 0x12u); page_buf.append(slots_buf);
    appendU32BE(page_buf, 0u);

    std::string rc_buf;
    rc_buf.reserve(page_buf.size() + 24);
    appendU32BE(rc_buf, 0x077Du);
    appendU32BE(rc_buf, 0x1A7Eu); appendU8(rc_buf, 0x12u); rc_buf.append(page_buf); appendU32BE(rc_buf, 3u);
    appendU32BE(rc_buf, 0u);
    return rc_buf;
  }

  std::string buildSteinbergVstpresetBytes(const json& patch_dict, const std::string& class_uid) {
    std::string json_bytes = patch_dict.dump();
    const int64_t comp_offset = 48;
    const int64_t comp_size = static_cast<int64_t>(json_bytes.size() + 32);
    const int64_t list_offset = comp_offset + comp_size;

    std::string out;
    out.reserve(static_cast<size_t>(list_offset + 48));
    out.append("VST3", 4);
    appendU32LE(out, 1u);
    out.append(class_uid.data(), 32);
    appendI64LE(out, list_offset);

    out.append(json_bytes);
    out.append(17, '\0');
    out.append("JUCEPrivateData", 15);

    out.append("List", 4);
    appendU32LE(out, 2u);
    out.append("Comp", 4);
    appendI64LE(out, comp_offset);
    appendI64LE(out, comp_size);
    out.append("Cont", 4);
    appendI64LE(out, list_offset);
    appendI64LE(out, 0);
    return out;
  }

  bool patchBodyTemplate(std::string& body,
                         const std::string& star_name,
                         const std::string& dev_title,
                         const std::string& vstpreset_filename,
                         const std::string& tags,
                         const std::string& comment,
                         std::string& out_error) {
    const std::string dev_marker("\x00\x00\x14\x21\x09", 5);
    size_t dev_off = body.find(dev_marker);
    if (dev_off == std::string::npos) {
      out_error = "missing_0x1421_device_marker";
      return false;
    }

    size_t p = dev_off + 9;
    for (int iter = 0; iter < 12; ++iter) {
      if (p + 9 > body.size())
        break;
      uint32_t fid = readU32BE(body, p);
      if (fid == 0 || static_cast<uint8_t>(body[p + 4]) != 0x08u)
        break;
      uint32_t slen = readU32BE(body, p + 5);
      size_t blen = (slen & 0x80000000u) ? (static_cast<size_t>(slen & 0x7FFFFFFFu) * 2u)
                                         : static_cast<size_t>(slen);
      size_t val_end = p + 9 + blen;
      if (val_end > body.size())
        break;

      const std::string* repl = nullptr;
      if (fid == 0x12DEu)
        repl = &dev_title;
      else if (fid == 0x1559u)
        repl = &star_name;
      else if (fid == 0x009Fu)
        repl = &comment;
      else if (fid == 0x00A2u)
        repl = &tags;

      if (repl != nullptr) {
        std::string enc = encodeBwStr(*repl);
        body.replace(p + 5, val_end - (p + 5), enc);
        val_end = p + 5 + enc.size();
      }
      p = val_end;
    }

    static const uint8_t kEmptyRcBytes[22] = {
      0x00, 0x00, 0x1a, 0x85, 0x09, 0x00, 0x00, 0x07, 0x7d, 0x00, 0x00,
      0x1a, 0x7e, 0x12, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00
    };
    const std::string empty_rc(reinterpret_cast<const char*>(kEmptyRcBytes), sizeof(kEmptyRcBytes));
    size_t rc_off = body.find(empty_rc);
    if (rc_off == std::string::npos) {
      out_error = "missing_0x1a85_remote_controls_marker";
      return false;
    }
    const std::string rc_obj = encodeNovaRemoteControlsObj();
    body.replace(rc_off + 5, empty_rc.size() - 5, rc_obj);

    const std::string rc_vis_marker("\x00\x00\x1a\x8d\x05", 5);
    size_t rc_vis_off = body.find(rc_vis_marker);
    if (rc_vis_off == std::string::npos || rc_vis_off + 5 >= body.size()) {
      out_error = "missing_0x1a8d_rc_visible_marker";
      return false;
    }
    body[rc_vis_off + 5] = '\x01';

    const std::string vp_marker("\x00\x00\x0b\xe5\x08", 5);
    size_t vp_off = body.find(vp_marker);
    if (vp_off == std::string::npos || vp_off + 9 > body.size()) {
      out_error = "missing_0x0be5_vstpreset_marker";
      return false;
    }
    uint32_t old_len = readU32BE(body, vp_off + 5);
    size_t old_blen = (old_len & 0x80000000u) ? (static_cast<size_t>(old_len & 0x7FFFFFFFu) * 2u)
                                              : static_cast<size_t>(old_len);
    if (vp_off + 9 + old_blen > body.size()) {
      out_error = "corrupt_0x0be5_vstpreset_length";
      return false;
    }
    std::string enc_vp = encodeBwStr(vstpreset_filename);
    body.replace(vp_off + 5, 4 + old_blen, enc_vp);
    return true;
  }

  std::string encodeMetaChunk(bool is_fx,
                              const std::string& class_uid,
                              const std::string& tags,
                              const std::string& comment,
                              const std::string& preset_category) {
    std::string m;
    m.reserve(768);
    appendU32BE(m, 4u);
    m.append(encodeBwStr("meta"));

    auto addStr = [&](const char* key, const std::string& val) {
      appendU32BE(m, 1u);
      m.append(encodeBwStr(key));
      appendU8(m, 0x08u);
      m.append(encodeBwStr(val));
    };
    auto addInt = [&](const char* key, int32_t val) {
      appendU32BE(m, 1u);
      m.append(encodeBwStr(key));
      appendU8(m, 0x03u);
      appendI32BE(m, val);
    };
    auto addEmptyStrArray = [&](const char* key) {
      appendU32BE(m, 1u);
      m.append(encodeBwStr(key));
      appendU8(m, 0x19u);
      appendU32BE(m, 0u);
    };

    addStr("application_version_name", "6.1.10");
    addStr("branch", "releases");
    addStr("comment", comment);
    addStr("creator", "NOVA Audio");
    addStr("device_category", is_fx ? "Audio FX" : "Synth");
    addStr("device_creator", "NOVA Audio");
    addStr("device_id", "vst3:" + class_uid + ":1.5.5");
    addStr("device_name", is_fx ? "NOVA Synth FX" : "NOVA Synth");
    addStr("device_type", is_fx ? "audio_to_audio" : "note_to_audio");
    addStr("preset_category", preset_category);
    addEmptyStrArray("referenced_device_ids");
    addEmptyStrArray("referenced_modulator_ids");
    addEmptyStrArray("referenced_module_ids");
    addEmptyStrArray("referenced_packaged_file_ids");
    addStr("revision_id", "cbeae014e98837276fda94e175f5c63e66770d79");
    addInt("revision_no", 165070);
    addStr("tags", tags);
    addStr("type", "application/bitwig-preset");

    appendU32BE(m, 0u);
    return m;
  }

  String formatUuidDashed() {
    String hex = Uuid().toString().removeCharacters("-").toLowerCase();
    if (hex.length() < 32)
      hex = hex.paddedRight('0', 32);
    return hex.substring(0, 8) + "-" +
           hex.substring(8, 12) + "-" +
           hex.substring(12, 16) + "-" +
           hex.substring(16, 20) + "-" +
           hex.substring(20, 32);
  }

  File resolveTargetBwpresetFile(const String& clean_name, const String& canonical_style, bool is_fx) {
    File vault_root = File::getSpecialLocation(File::userHomeDirectory)
                          .getChildFile("Bitwig Studio/Library/Presets/00-NOVA-Caleb");
    static const char* kCategories[] = {
      "02-Basses-and-Subs",
      "03-Pads-and-Supersaws",
      "04-Guitar-Walls-and-Live-Rigs",
      "05-Plucks-and-Leads",
      "06-Vocal-Chains-and-Chops",
      "07-FX-and-Sidechain-Racks"
    };

    for (const char* cat : kCategories) {
      File dir = vault_root.getChildFile(cat);
      if (!dir.isDirectory())
        continue;
      Array<File> files;
      dir.findChildFiles(files, File::findFiles, false, "*.bwpreset");
      for (int i = 0; i < files.size(); ++i) {
        String stem = LoadSave::stripStarPrefix(files[i].getFileNameWithoutExtension()).trim();
        if (stem.equalsIgnoreCase(clean_name))
          return files[i];
      }
    }

    String cat = is_fx ? "06-Vocal-Chains-and-Chops" : "05-Plucks-and-Leads";
    if (canonical_style == "Bass / Sub")
      cat = "02-Basses-and-Subs";
    else if (canonical_style == "Supersaw" || canonical_style == "Pad")
      cat = "03-Pads-and-Supersaws";
    else if (canonical_style == "Vocal Chop" || canonical_style == "Vocal FX")
      cat = "06-Vocal-Chains-and-Chops";
    else if (canonical_style == "Wub / FX Hit" || canonical_style == "Bus / Pump FX")
      cat = "07-FX-and-Sidechain-Racks";

    std::string safe_clean = sanitizeCleanName(clean_name);
    String star_filename = String::fromUTF8("\xe2\x98\x85 ") + String::fromUTF8(safe_clean.c_str()) + ".bwpreset";
    return vault_root.getChildFile(cat).getChildFile(star_filename);
  }

} // namespace

bool NovaBwpresetSync::buildBwpresetBytes(const json& patch_data,
                                          const String& clean_display_name,
                                          const String& canonical_style,
                                          bool is_fx,
                                          bool allow_bass_hpf,
                                          std::string& out_bytes,
                                          std::string& out_star_name,
                                          std::string& out_error) {
  std::string clean_std = sanitizeCleanName(clean_display_name);
  if (clean_std.empty()) {
    out_error = "empty_preset_name";
    return false;
  }

  out_star_name = std::string("\xe2\x98\x85 ") + clean_std;
  String canon_style = LoadSave::normalizeStyleName(
      canonical_style,
      String::fromUTF8(clean_std.c_str()) + (is_fx ? " .novasynthfx" : ""));
  if (is_fx && canon_style != "Vocal FX" && canon_style != "Bus / Pump FX") {
    String lower_hint = String::fromUTF8(clean_std.c_str()).toLowerCase();
    canon_style = (lower_hint.contains("pump") || lower_hint.contains("bus") || lower_hint.contains("sidechain"))
                      ? "Bus / Pump FX"
                      : "Vocal FX";
  }

  json patch_copy = patch_data.is_object() ? patch_data : json::object();
  patch_copy["preset_name"] = out_star_name;
  patch_copy["preset_style"] = canon_style.toStdString();
  patch_copy.erase("track_name");
  patch_copy.erase("track_color");

  if (!patch_copy.count("settings") || !patch_copy["settings"].is_object())
    patch_copy["settings"] = json::object();

  if (!is_fx && canon_style == "Bass / Sub" && !allow_bass_hpf) {
    double hpf_hz = patch_copy["settings"].value("nova_pocket_hpf_hz", 0.0);
    if (hpf_hz > 35.0) {
      out_error = "bass_hpf_invariant_violation";
      return false;
    }
  }

  std::string eff_tags;
  if (patch_copy.count("tags") && patch_copy["tags"].is_array()) {
    for (const auto& t : patch_copy["tags"]) {
      if (t.is_string() && !t.get<std::string>().empty()) {
        if (!eff_tags.empty())
          eff_tags.push_back(' ');
        eff_tags.append(t.get<std::string>());
      }
    }
  }
  else if (patch_copy.count("tags") && patch_copy["tags"].is_string()) {
    eff_tags = patch_copy["tags"].get<std::string>();
  }
  if (eff_tags.empty())
    eff_tags = is_fx ? "novasynthfx caleb" : "novasynth caleb";

  std::string eff_comment;
  if (patch_copy.count("comments") && patch_copy["comments"].is_string())
    eff_comment = patch_copy["comments"].get<std::string>();

  const std::string class_uid = is_fx ? kNovaSynthFxUid : kNovaSynthUid;
  const std::string vstpreset_fname = formatUuidDashed().toStdString() + ".vstpreset";
  const std::string vstpreset_bytes = buildSteinbergVstpresetBytes(patch_copy, class_uid);

  MemoryOutputStream zip_stream;
  {
    ZipFile::Builder zip_builder;
    int comp_level = (vstpreset_bytes.size() <= 65536u) ? 1 : 0;
    zip_builder.addEntry(new MemoryInputStream(vstpreset_bytes.data(), vstpreset_bytes.size(), true),
                         comp_level,
                         "plugin-states/" + String(vstpreset_fname),
                         Time::getCurrentTime());
    if (!zip_builder.writeToStream(zip_stream, nullptr)) {
      out_error = "zip_encode_failed";
      return false;
    }
  }

  MemoryOutputStream tmpl_decoded;
  if (!Base64::convertFromBase64(tmpl_decoded, is_fx ? kFxBodyB64 : kSynthBodyB64)) {
    out_error = "base64_template_decode_failed";
    return false;
  }

  std::string body_bytes(static_cast<const char*>(tmpl_decoded.getData()), tmpl_decoded.getDataSize());
  if (!patchBodyTemplate(body_bytes,
                         out_star_name,
                         is_fx ? "NOVA Synth FX" : "NOVA Synth",
                         vstpreset_fname,
                         eff_tags,
                         eff_comment,
                         out_error)) {
    return false;
  }

  const std::string meta_bytes = encodeMetaChunk(is_fx, class_uid, eff_tags, eff_comment, canon_style.toStdString());
  const size_t pad_len = 5001u;
  const uint32_t off1 = static_cast<uint32_t>(42u + meta_bytes.size() + pad_len);
  const uint32_t off2 = static_cast<uint32_t>(off1 + body_bytes.size());

  char hdr[43];
  std::snprintf(hdr, sizeof(hdr), "BtWg0003000200c6%08x00000000%08x00", off1, off2);

  out_bytes.clear();
  out_bytes.reserve(static_cast<size_t>(off2) + zip_stream.getDataSize());
  out_bytes.append(hdr, 42);
  out_bytes.append(meta_bytes);
  out_bytes.append(5000, ' ');
  out_bytes.push_back('\n');
  out_bytes.append(body_bytes);
  out_bytes.append(static_cast<const char*>(zip_stream.getData()), zip_stream.getDataSize());
  return true;
}

NovaBwpresetSync::SyncResult NovaBwpresetSync::syncPatchToBitwigLibrary(const json& patch_data,
                                                                        const String& clean_display_name,
                                                                        const String& canonical_style,
                                                                        bool is_fx,
                                                                        bool allow_bass_hpf,
                                                                        const File& explicit_out_file) {
  const auto t0 = std::chrono::steady_clock::now();
  SyncResult res;

  std::string full_bytes;
  std::string star_name;
  if (!buildBwpresetBytes(patch_data, clean_display_name, canonical_style, is_fx,
                          allow_bass_hpf, full_bytes, star_name, res.error)) {
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
  }

  File target_bw = (explicit_out_file != File())
                       ? explicit_out_file
                       : resolveTargetBwpresetFile(clean_display_name, canonical_style, is_fx);

  File parent = target_bw.getParentDirectory();
  if (!parent.exists() && !parent.createDirectory().wasOk()) {
    res.error = "cannot_create_target_dir";
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
  }

  const std::string out_path_str = target_bw.getFullPathName().toStdString();
  res.path = out_path_str;
  res.preset_name = star_name;
  res.preset_style = LoadSave::normalizeStyleName(canonical_style, clean_display_name).toStdString();
  res.size_bytes = full_bytes.size();

  if (target_bw.existsAsFile()) {
    MemoryBlock existing;
    if (target_bw.loadFileAsData(existing) &&
        existing.getSize() == full_bytes.size() &&
        std::memcmp(existing.getData(), full_bytes.data(), full_bytes.size()) == 0) {
      res.ok = true;
      res.write_mode = "unchanged_noop";
      res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      return res;
    }

    // Same-inode in-place overwrite: zero .tmp file in Bitwig's watched folder, zero ghost rows!
    FILE* fp = std::fopen(out_path_str.c_str(), "r+b");
    if (fp != nullptr) {
      std::fseek(fp, 0, SEEK_SET);
      size_t written = std::fwrite(full_bytes.data(), 1, full_bytes.size(), fp);
      std::fflush(fp);
#if JUCE_LINUX || JUCE_MAC || JUCE_BSD
      int trunc_rc = ::ftruncate(fileno(fp), static_cast<off_t>(full_bytes.size()));
      (void)trunc_rc;
#endif
      std::fclose(fp);
      if (written == full_bytes.size()) {
        res.ok = true;
        res.write_mode = "in_place_same_inode";
        res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return res;
      }
    }
  }

  FILE* fp = std::fopen(out_path_str.c_str(), "wb");
  if (fp == nullptr) {
    res.error = "fopen_write_failed";
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
  }
  size_t written = std::fwrite(full_bytes.data(), 1, full_bytes.size(), fp);
  std::fflush(fp);
  std::fclose(fp);
  if (written != full_bytes.size()) {
    res.error = "short_write";
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
  }

  res.ok = true;
  res.write_mode = "created";
  res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  return res;
}
