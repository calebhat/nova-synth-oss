/* Copyright 2026 NOVA Synth (GPLv3)
 * Apple Pro Audio 3-tier typography helpers, printable 7-bit ASCII sanitizer,
 * and two-tone prefix-first preset title fitter.
 */

#pragma once

#include "JuceHeader.h"
#include "fonts.h"

namespace NovaType {

  inline Font moduleTitle(float ratio) {
    return Fonts::instance()->proportional_regular()
        .withPointHeight(12.5f * ratio)
        .withExtraKerningFactor(0.01f);
  }

  inline Font railTitle(float ratio) {
    return Fonts::instance()->proportional_regular()
        .withPointHeight(10.0f * ratio)
        .withExtraKerningFactor(0.10f);
  }

  inline Font paramLabel(float pt) {
    return Fonts::instance()->proportional_regular()
        .withPointHeight(pt)
        .withExtraKerningFactor(0.06f);
  }

  inline Font value(float pt) {
    return Fonts::instance()->proportional_regular().withPointHeight(pt);
  }

  inline Font display(float pt) {
    return Fonts::instance()->proportional_light().withPointHeight(pt);
  }

  // Strictly sanitize any string to printable 7-bit ASCII (0x20..0x7E) so embedded
  // Lato/Montserrat never render boxed '?' tofu glyphs.
  inline String ascii(const String& s) {
    String out;
    for (auto p = s.getCharPointer(); !p.isEmpty(); ++p) {
      juce_wchar c = *p;
      if (c >= 0x20 && c <= 0x7E) {
        out += String::charToString(c);
        continue;
      }
      if (c == '\n' || c == '\r' || c == '\t') {
        out += String::charToString(c);
        continue;
      }
      if (c < 0x20)
        continue;

      switch (c) {
        case 0x00A0: out += " "; break;
        case 0x2018:
        case 0x2019: out += "'"; break;
        case 0x201C:
        case 0x201D: out += "\""; break;
        case 0x2013:
        case 0x2014: out += "-"; break;
        case 0x2026: out += "..."; break;
        case 0x2022:
        case 0x00B7: out += "|"; break;
        case 0x2192: out += "->"; break;
        case 0x2190: out += "<-"; break;
        case 0x2194: out += "<->"; break;
        case 0x00B1: out += "+/-"; break;
        case 0x00D7: out += "x"; break;
        case 0x00B0: out += " deg"; break;
        case 0x25B2: out += "^"; break;
        case 0x25BC: out += "v"; break;
        case 0x2605:
        case 0x2606: out += "*"; break;
        case 0x266F: out += "#"; break;
        case 0x266D: out += "b"; break;
        default: out += "?"; break;
      }
    }
    return out;
  }

  struct FittedTitle {
    String prefix;        // e.g. "Shallou Truth - " (drawn in kLabelText)
    String main;          // e.g. "Porter Floating Piano" (drawn in kPresetText)
    float point_height = 14.5f;
    bool has_prefix = false;
  };

  inline String truncateRightAscii(const String& s, const Font& font, float max_width) {
    if (max_width <= 0.0f)
      return "";
    if (font.getStringWidthFloat(s) <= max_width)
      return s;
    const String dots = "...";
    if (font.getStringWidthFloat(dots) >= max_width)
      return "";
    int lo = 0;
    int hi = s.length();
    while (lo < hi) {
      int mid = (lo + hi + 1) / 2;
      String cand = s.substring(0, mid).trimEnd() + dots;
      if (font.getStringWidthFloat(cand) <= max_width)
        lo = mid;
      else
        hi = mid - 1;
    }
    return (lo > 0) ? (s.substring(0, lo).trimEnd() + dots) : dots;
  }

  // Two-tone prefix-first title fitter (14.5pt -> 13.0pt -> 12.0pt -> trim prefix >= 6 chars -> trim main).
  inline FittedTitle fitTitle(const String& raw_name, float max_width, float ratio = 1.0f) {
    FittedTitle res;
    String clean = ascii(raw_name).trim();
    while (clean.startsWithChar('*'))
      clean = clean.substring(1).trimStart();

    String ref_part;
    String patch_part = clean;
    int sep = clean.indexOf(" - ");
    if (sep > 0 && sep + 3 < clean.length()) {
      ref_part = clean.substring(0, sep).trim();
      patch_part = clean.substring(sep + 3).trim();
      res.has_prefix = ref_part.isNotEmpty() && patch_part.isNotEmpty();
    }

    const float sizes[3] = { 14.5f * ratio, 13.0f * ratio, 12.0f * ratio };
    for (float sz : sizes) {
      Font f = value(sz);
      String full = res.has_prefix ? (ref_part + " - " + patch_part) : patch_part;
      if (f.getStringWidthFloat(full) <= max_width) {
        res.prefix = res.has_prefix ? (ref_part + " - ") : String();
        res.main = patch_part;
        res.point_height = sz;
        return res;
      }
    }

    res.point_height = sizes[2];
    Font f = value(res.point_height);
    if (res.has_prefix) {
      const String sep_str = " - ";
      float patch_w = f.getStringWidthFloat(patch_part);
      float sep_w = f.getStringWidthFloat(sep_str);
      float avail_ref = max_width - patch_w - sep_w;
      float min_ref_w = f.getStringWidthFloat(ref_part.substring(0, std::min(6, ref_part.length())) + "...");
      if (avail_ref >= min_ref_w) {
        res.prefix = truncateRightAscii(ref_part, f, avail_ref) + sep_str;
        res.main = patch_part;
        return res;
      }
      String short_ref = ref_part.substring(0, std::min(6, ref_part.length())).trimEnd() + "...";
      float used_prefix_w = f.getStringWidthFloat(short_ref + sep_str);
      if (used_prefix_w < max_width * 0.55f) {
        res.prefix = short_ref + sep_str;
        res.main = truncateRightAscii(patch_part, f, max_width - used_prefix_w);
        return res;
      }
      res.has_prefix = false;
      res.prefix = "";
      res.main = truncateRightAscii(patch_part, f, max_width);
      return res;
    }

    res.prefix = "";
    res.main = truncateRightAscii(patch_part, f, max_width);
    return res;
  }

} // namespace NovaType
