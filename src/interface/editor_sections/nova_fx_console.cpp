/* Copyright 2026 NOVA Synth (GPLv3)
 * Dedicated 1120x680 Apple Spatial Channel-Strip UI for NOVA Synth FX (NOVASynthFX.vst3).
 * Pure 7-bit ASCII string literals; 60 FPS lock-free NovaFxTelemetry visualizers.
 */

#include "nova_fx_console.h"

#include "fonts.h"
#include "nova_session_key.h"
#include "nova_spectral_morph.h"
#include "nova_studio_fx.h"
#include "nova_type.h"
#include "paths.h"
#include "skin.h"
#include "sound_engine.h"
#include "synth_base.h"
#include "synth_button.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"
#include "tab_selector.h"

#include <algorithm>
#include <cmath>

namespace {
  Path bufferIconPath(const Path& path) {
    static constexpr float kBuffer = 0.3f;
    Rectangle<float> bounds = path.getBounds();
    Path result = path;
    float top = bounds.getY() - kBuffer;
    float bottom = bounds.getBottom() + kBuffer;
    result.addLineSegment(Line<float>(bounds.getX(), top, bounds.getX(), top), 0.1f);
    result.addLineSegment(Line<float>(bounds.getX(), bottom, bounds.getX(), bottom), 0.1f);
    return result;
  }

  String midiFloatToNoteName(float midi_f) {
    if (midi_f < 12.0f || midi_f > 118.0f)
      return "--";
    static const char* kNotes[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    int nearest = static_cast<int>(std::lround(midi_f));
    int oct = (nearest / 12) - 1;
    return String(kNotes[((nearest % 12) + 12) % 12]) + String(oct);
  }
} // namespace

// ============================================================================
// Card 1 Well: Pitch-Cent Deviation Needle & Detected Note Well
// ============================================================================

NovaFxConsole::PitchTelemetryWell::PitchTelemetryWell()
    : OpenGlImageComponent("PitchTelemetryWell") {
  setInterceptsMouseClicks(true, false);
}

bool NovaFxConsole::PitchTelemetryWell::updateFromTelemetry(float detected_midi, float target_midi,
                                                            float raw_error_cents, float error_cents,
                                                            uint32_t choir_voices, float snap_amt,
                                                            int key_root, int key_scale, int note_mask,
                                                            float harmony_mix, float vocoder_mix,
                                                            int vocoder_mode, uint32_t midi_held_notes) {
  int vmode = std::clamp(vocoder_mode, 0, 3);
  int nmask = note_mask & 0x0FFF;
  bool voiced = detected_midi >= 20.0f;
  bool changed = voiced || ribbon_has_voiced_ ||
                 (std::abs(detected_midi - detected_midi_) >= 0.08f) ||
                 (std::abs(target_midi - target_midi_) >= 0.08f) ||
                 (std::abs(raw_error_cents - raw_error_cents_) >= 0.35f) ||
                 (std::abs(error_cents - error_cents_) >= 0.35f) ||
                 (choir_voices != choir_voices_) ||
                 (std::abs(snap_amt - snap_amt_) >= 0.01f) ||
                 (key_root != key_root_) ||
                 (key_scale != key_scale_) ||
                 (nmask != note_mask_) ||
                 ((harmony_mix >= 0.01f) != (harmony_mix_ >= 0.01f)) ||
                 (std::abs(vocoder_mix - vocoder_mix_) >= 0.01f) ||
                 (vmode != vocoder_mode_) ||
                 ((midi_held_notes > 0u) != (midi_held_notes_ > 0u));
  if (!changed)
    return false;

  detected_midi_ = detected_midi;
  target_midi_ = target_midi;
  raw_error_cents_ = raw_error_cents;
  error_cents_ = error_cents;
  choir_voices_ = choir_voices;
  snap_amt_ = snap_amt;
  key_root_ = key_root;
  key_scale_ = key_scale;
  note_mask_ = nmask;
  harmony_mix_ = harmony_mix;
  vocoder_mix_ = vocoder_mix;
  vocoder_mode_ = vmode;
  midi_held_notes_ = midi_held_notes;

  ribbon_[static_cast<size_t>(ribbon_head_)] = {
    voiced,
    std::clamp(raw_error_cents, -65.0f, 65.0f),
    std::clamp(error_cents, -65.0f, 65.0f)
  };
  ribbon_head_ = (ribbon_head_ + 1) % kRibbonLen;
  bool any_v = false;
  for (const auto& s : ribbon_) {
    if (s.voiced) {
      any_v = true;
      break;
    }
  }
  ribbon_has_voiced_ = any_v;

  redrawImage(true);
  return true;
}

void NovaFxConsole::PitchTelemetryWell::mouseDown(const MouseEvent& e) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 24.0f || h <= 24.0f)
    return;
  float strip_top = h - std::max(17.0f, h * 0.21f);
  if (static_cast<float>(e.y) < strip_top - 2.0f)
    return;
  float pad_x = 4.0f;
  float avail = std::max(12.0f, w - 2.0f * pad_x);
  int pc = std::clamp(static_cast<int>(std::floor((static_cast<float>(e.x) - pad_x) / (avail / 12.0f))), 0, 11);
  if (on_toggle_note_)
    on_toggle_note_(pc);
}

void NovaFxConsole::PitchTelemetryWell::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 8.0f || h <= 8.0f)
    return;

  float scale = std::clamp(w / 236.0f, 0.52f, 3.0f);
  bool voiced = detected_midi_ >= 20.0f;
  float cx = w * 0.5f;

  // --- 1. Live Scrolling Dual-Trace Pitch Ribbon (upper well behind note readout) ---
  float rib_top = 8.0f * scale;
  float rib_bot = h * 0.44f;
  float rib_mid = 0.5f * (rib_top + rib_bot);
  float rib_half = std::max(6.0f, 0.46f * (rib_bot - rib_top));
  float rib_x0 = 6.0f;
  float rib_w = std::max(16.0f, w - 12.0f);

  g.setColour(Colour(0x16ffffff));
  g.drawHorizontalLine(static_cast<int>(std::round(rib_mid)), rib_x0, rib_x0 + rib_w);

  if (ribbon_has_voiced_) {
    Path raw_path;
    Path out_path;
    bool raw_started = false;
    bool out_started = false;
    for (int i = 0; i < kRibbonLen; ++i) {
      int idx = (ribbon_head_ + i) % kRibbonLen;
      const auto& s = ribbon_[static_cast<size_t>(idx)];
      if (!s.voiced) {
        raw_started = false;
        out_started = false;
        continue;
      }
      float px = rib_x0 + (static_cast<float>(i) / static_cast<float>(kRibbonLen - 1)) * rib_w;
      float py_raw = rib_mid - (std::clamp(s.raw_ct, -60.0f, 60.0f) / 60.0f) * rib_half;
      float py_out = rib_mid - (std::clamp(s.out_ct, -60.0f, 60.0f) / 60.0f) * rib_half;
      if (!raw_started) {
        raw_path.startNewSubPath(px, py_raw);
        raw_started = true;
      }
      else {
        raw_path.lineTo(px, py_raw);
      }
      if (!out_started) {
        out_path.startNewSubPath(px, py_out);
        out_started = true;
      }
      else {
        out_path.lineTo(px, py_out);
      }
    }
    g.setColour(Colour(0x70ffb340));
    g.strokePath(raw_path, PathStrokeType(1.3f, PathStrokeType::curved, PathStrokeType::rounded));
    g.setColour(Colour(0xcc10f5b5));
    g.strokePath(out_path, PathStrokeType(1.8f, PathStrokeType::curved, PathStrokeType::rounded));
  }

  // --- 2. Dual-Needle Scale Tick Ruler (-50 .. 0 .. +50 ct) ---
  float meter_y = h * 0.56f;
  float meter_half_w = w * 0.40f;
  g.setColour(Colour(0x22ffffff));
  g.fillRoundedRectangle(cx - meter_half_w, meter_y - 1.5f, meter_half_w * 2.0f, 3.0f, 1.5f);

  for (int tick = -50; tick <= 50; tick += 10) {
    float tx = cx + (static_cast<float>(tick) / 50.0f) * meter_half_w;
    float th = ((tick == 0) ? 10.0f : ((tick % 25 == 0) ? 6.0f : 3.5f)) * scale;
    g.setColour(tick == 0 ? Colour(0x9900e5ff) : Colour(0x36ffffff));
    g.drawVerticalLine(static_cast<int>(std::round(tx)), meter_y - th * 0.5f, meter_y + th * 0.5f);
  }

  g.setFont(NovaType::paramLabel(8.2f * scale));
  g.setColour(Colour(0xff5c6169));
  int lbl_y = static_cast<int>(std::round(meter_y + 5.0f * scale));
  int lbl_h = std::max(7, static_cast<int>(std::round(11.0f * scale)));
  int side_w = std::max(16, static_cast<int>(std::round(28.0f * scale)));
  int mid_w = std::max(18, static_cast<int>(std::round(36.0f * scale)));
  g.drawText("-50", static_cast<int>(cx - meter_half_w - 8.0f * scale), lbl_y, side_w, lbl_h,
             Justification::centredLeft, false);
  g.drawText("0 ct", static_cast<int>(cx - mid_w * 0.5f), lbl_y, mid_w, lbl_h,
             Justification::centred, false);
  g.drawText("+50", static_cast<int>(cx + meter_half_w - side_w + 8.0f * scale), lbl_y, side_w, lbl_h,
             Justification::centredRight, false);

  // Dual needles: warm amber ghost marker for raw incoming pitch + bright green/cyan needle for corrected pitch
  if (voiced) {
    float clamped_raw = std::clamp(raw_error_cents_, -50.0f, 50.0f);
    float clamped_ct = std::clamp(error_cents_, -50.0f, 50.0f);
    float rx = cx + (clamped_raw / 50.0f) * meter_half_w;
    float nx = cx + (clamped_ct / 50.0f) * meter_half_w;
    bool locked_in = std::abs(clamped_ct) <= 8.5f;
    Colour needle_col = locked_in ? Colour(0xff30d158) : Colour(0xff00e5ff);

    // Subtle correction-pull ribbon connecting raw incoming pitch -> corrected pitch
    float px0 = std::min(rx, nx);
    float pw = std::abs(rx - nx);
    if (pw > 1.5f) {
      g.setColour(Colour(0x38ffb340));
      g.fillRoundedRectangle(px0, meter_y - 2.5f, pw, 5.0f, 2.0f);
    }

    // Center deviation glow for corrected pitch
    float bx0 = std::min(cx, nx);
    float bw = std::max(2.0f, std::abs(nx - cx));
    g.setColour(needle_col.withAlpha(0.32f));
    g.fillRoundedRectangle(bx0, meter_y - 3.0f, bw, 6.0f, 2.0f);

    // Raw incoming pitch ghost diamond (amber)
    float dr = 3.5f * scale;
    Path raw_diamond;
    raw_diamond.startNewSubPath(rx, meter_y - dr);
    raw_diamond.lineTo(rx + dr, meter_y);
    raw_diamond.lineTo(rx, meter_y + dr);
    raw_diamond.lineTo(rx - dr, meter_y);
    raw_diamond.closeSubPath();
    g.setColour(Colour(0xd8ffb340));
    g.fillPath(raw_diamond);

    // Corrected output pitch needle
    g.setColour(needle_col);
    g.fillRoundedRectangle(nx - 1.5f, meter_y - 7.5f * scale, 3.0f, 15.0f * scale, 1.5f);
  }

  // --- 3. Locked Target Note Display (top-center; uses locked target when SNAP active -> zero flicker!) ---
  float disp_midi = (snap_amt_ >= 0.05f && target_midi_ >= 20.0f) ? target_midi_ : detected_midi_;
  String note_str = voiced ? midiFloatToNoteName(disp_midi) : String("--");
  bool in_tune = voiced && std::abs(error_cents_) <= 8.5f;
  g.setFont(NovaType::display(19.0f * scale));
  g.setColour(voiced ? (in_tune ? Colour(0xff30d158) : Colour(0xfff2f4f7)) : Colour(0xff5c6169));
  g.drawText(note_str, 0, static_cast<int>(std::round(3.0f * scale)), getWidth(),
             std::max(18, static_cast<int>(std::round(24.0f * scale))), Justification::centred, false);

  // Top-left scale target (* suffix when custom 12-note override active)
  String key_lbl = NovaType::ascii(String(nova_key::rootName(key_root_)) + " " + String(nova_key::scaleShortName(key_scale_)));
  if (note_mask_ > 0)
    key_lbl += "*";
  g.setFont(NovaType::paramLabel(8.8f * scale));
  g.setColour(note_mask_ > 0 ? Colour(0xff10f5b5) : (snap_amt_ >= 0.05f ? Colour(0xff00e5ff) : Colour(0xff8e939b)));
  g.drawText(key_lbl, static_cast<int>(std::round(6.0f * scale)), static_cast<int>(std::round(5.0f * scale)),
             static_cast<int>(std::round(78.0f * scale)), std::max(11, static_cast<int>(std::round(13.0f * scale))),
             Justification::centredLeft, false);

  // Top-right Choir & Vocoder / MIDI chord-lock badges (stacked cleanly, zero overlap)
  int badge_w = std::max(32, static_cast<int>(std::round(60.0f * scale)));
  int badge_h = std::max(8, static_cast<int>(std::round(14.0f * scale)));
  int badge_x = getWidth() - badge_w - std::max(3, static_cast<int>(std::round(6.0f * scale)));
  int badge_y = std::max(2, static_cast<int>(std::round(5.0f * scale)));
  int badge_gap = std::max(1, static_cast<int>(std::round(3.0f * scale)));

  bool show_choir = (harmony_mix_ >= 0.01f && choir_voices_ > 0u);
  if (show_choir) {
    String cstr = String(choir_voices_) + "V CHOIR";
    g.setColour(Colour(0x2830d158));
    g.fillRoundedRectangle(static_cast<float>(badge_x), static_cast<float>(badge_y),
                           static_cast<float>(badge_w), static_cast<float>(badge_h), 4.0f);
    g.setColour(Colour(0xff30d158));
    g.drawText(cstr, badge_x, badge_y, badge_w, badge_h, Justification::centred, false);
    badge_y += badge_h + badge_gap;
  }

  if (vocoder_mix_ >= 0.02f) {
    static const char* kVocBadges[4] = { "VOC CHRD", "VOC TKBX", "VOC SAW5", "VOC WHSP" };
    bool midi_locked = (midi_held_notes_ > 0u);
    String vstr = midi_locked ? String("VOC MIDI")
                              : String(kVocBadges[std::clamp(vocoder_mode_, 0, 3)]);
    Colour bg_col = midi_locked ? Colour(0x2c00e5ff) : Colour(0x30a855f7);
    Colour br_col = midi_locked ? Colour(0x6600e5ff) : Colour(0x66c084fc);
    Colour fg_col = midi_locked ? Colour(0xff00e5ff) : Colour(0xffc084fc);
    Rectangle<float> vr(static_cast<float>(badge_x), static_cast<float>(badge_y),
                        static_cast<float>(badge_w), static_cast<float>(badge_h));
    g.setColour(bg_col);
    g.fillRoundedRectangle(vr, 4.0f);
    g.setColour(br_col);
    g.drawRoundedRectangle(vr, 4.0f, 0.8f);
    g.setColour(fg_col);
    g.drawText(vstr, badge_x, badge_y, badge_w, badge_h, Justification::centred, false);
  }

  // --- 4. Clickable 12-Note Mini Piano Strip (bottom of well; toggle borrowed notes on the fly) ---
  static const char* kNoteLabels[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
  static const bool kIsSharp[12] = { false, true, false, true, false, false, true, false, true, false, true, false };
  int eff_mask = (note_mask_ > 0) ? note_mask_ : nova_key::scaleBitmask(key_root_, key_scale_);
  if (eff_mask == 0)
    eff_mask = 0x0FFF;
  int active_pc = voiced ? (((static_cast<int>(std::lround(disp_midi)) % 12) + 12) % 12) : -1;

  float strip_h = std::clamp(h * 0.20f, 9.0f, std::max(18.0f, 20.0f * scale));
  float strip_y = h - strip_h - std::max(1.5f, 2.5f * scale);
  float pad_x = std::max(2.0f, 4.0f * scale);
  float cell_w = (w - 2.0f * pad_x) / 12.0f;
  float pill_gap = std::max(0.75f, 1.5f * scale);

  g.setFont(NovaType::paramLabel(std::clamp(7.8f * scale, 5.5f, 16.0f)));
  for (int pc = 0; pc < 12; ++pc) {
    bool on = (eff_mask & (1 << pc)) != 0;
    bool sung = (pc == active_pc);
    Rectangle<float> pr(pad_x + static_cast<float>(pc) * cell_w + pill_gap * 0.5f,
                        strip_y,
                        std::max(4.0f, cell_w - pill_gap),
                        strip_h);
    Colour fill_col;
    Colour border_col;
    Colour text_col;
    if (sung && on) {
      fill_col = Colour(0x6630d158);
      border_col = Colour(0xff30d158);
      text_col = Colour(0xffffffff);
    }
    else if (on) {
      fill_col = (note_mask_ > 0) ? Colour(0x2810f5b5) : Colour(0x2200e5ff);
      border_col = (note_mask_ > 0) ? Colour(0x6610f5b5) : Colour(0x5500e5ff);
      text_col = Colour(0xffd8f4ff);
    }
    else {
      fill_col = kIsSharp[pc] ? Colour(0x440b0d10) : Colour(0x2814171d);
      border_col = Colour(0x22ffffff);
      text_col = Colour(0xff4a5058);
    }
    g.setColour(fill_col);
    g.fillRoundedRectangle(pr, 2.5f);
    g.setColour(border_col);
    g.drawRoundedRectangle(pr, 2.5f, 0.7f);
    g.setColour(text_col);
    g.drawFittedText(kNoteLabels[pc], pr.toNearestInt(), Justification::centred, 1, 0.55f);
  }
}

// ============================================================================
// Card 2 Overlay: Dynamic 240 Hz Mud & 6.5 kHz De-Esser Gain Reduction Bars
// ============================================================================

NovaFxConsole::VocalDynamicsOverlay::VocalDynamicsOverlay()
    : OpenGlImageComponent("VocalDynamicsOverlay") {
  setInterceptsMouseClicks(false, false);
}

bool NovaFxConsole::VocalDynamicsOverlay::updateFromTelemetry(float exp_gr_db, float mud_gr_db, float deess_gr_db) {
  if (std::abs(exp_gr_db - exp_gr_db_) < 0.08f &&
      std::abs(mud_gr_db - mud_gr_db_) < 0.08f &&
      std::abs(deess_gr_db - deess_gr_db_) < 0.08f)
    return false;
  exp_gr_db_ = exp_gr_db;
  mud_gr_db_ = mud_gr_db;
  deess_gr_db_ = deess_gr_db;
  redrawImage(true);
  return true;
}

void NovaFxConsole::VocalDynamicsOverlay::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 8.0f || h <= 8.0f)
    return;

  float scale = std::clamp(w / 280.0f, 0.52f, 3.0f);
  Font f = NovaType::paramLabel(8.2f * scale);
  g.setFont(f);

  String legend_str = (w < 240.0f) ? "MUD | DE-ESS" : "MUD 240 | DE-ESS 6.5K";
  int max_legend_w = std::max(36, static_cast<int>(std::round(w * 0.44f)));
  int legend_w = std::min(max_legend_w, static_cast<int>(std::ceil(f.getStringWidthFloat(legend_str))) + 4);
  int legend_h = std::max(8, static_cast<int>(std::round(12.0f * scale)));
  int pad_x = std::max(3, static_cast<int>(std::round(5.0f * scale)));
  int pad_y = std::max(3, static_cast<int>(std::round(5.0f * scale)));
  g.setColour(Colour(0x998e939b));
  g.drawFittedText(legend_str,
                   getWidth() - legend_w - pad_x,
                   pad_y,
                   legend_w, legend_h, Justification::centredRight, 1, 0.72f);

  float mud_top = std::max(16.0f, 32.0f * scale);
  float ds_top = std::max(12.0f, 22.0f * scale);
  float bottom_clear = std::max(11.0f, 22.0f * scale);
  float mud_max_h = std::max(8.0f, h - mud_top - bottom_clear);
  float ds_max_h = std::max(8.0f, h - ds_top - bottom_clear);
  int val_w = std::max(18, static_cast<int>(std::round(36.0f * scale)));
  int val_h = std::max(7, static_cast<int>(std::round(11.0f * scale)));

  // 240 Hz Mud attenuation bar (~31% across log frequency axis)
  float mud_x = w * 0.31f;
  float mud_norm = std::clamp(mud_gr_db_ / 6.0f, 0.0f, 1.0f);
  if (mud_norm > 0.01f) {
    float bh = mud_norm * mud_max_h;
    float bw = 12.0f * scale;
    float cw = 3.5f * scale;
    g.setColour(Colour(0x44ffb340));
    g.fillRoundedRectangle(mud_x - bw * 0.5f, mud_top, bw, bh, 3.0f);
    g.setColour(Colour(0xffffb340));
    g.fillRoundedRectangle(mud_x - cw * 0.5f, mud_top, cw, bh, 2.0f);
    g.drawText("-" + String(mud_gr_db_, 1),
               static_cast<int>(mud_x - val_w * 0.5f),
               static_cast<int>(mud_top + bh + 2.0f),
               val_w, val_h, Justification::centred, false);
  }

  // 6.5 kHz De-Ess attenuation bar (~79% across log frequency axis)
  float ds_x = w * 0.79f;
  float ds_norm = std::clamp(deess_gr_db_ / 8.0f, 0.0f, 1.0f);
  if (ds_norm > 0.01f) {
    float bh = ds_norm * ds_max_h;
    float bw = 12.0f * scale;
    float cw = 3.5f * scale;
    g.setColour(Colour(0x44ff453a));
    g.fillRoundedRectangle(ds_x - bw * 0.5f, ds_top, bw, bh, 3.0f);
    g.setColour(Colour(0xffff453a));
    g.fillRoundedRectangle(ds_x - cw * 0.5f, ds_top, cw, bh, 2.0f);
    g.drawText("-" + String(deess_gr_db_, 1),
               static_cast<int>(ds_x - val_w * 0.5f),
               static_cast<int>(ds_top + bh + 2.0f),
               val_w, val_h, Justification::centred, false);
  }

  // Live Soft Noise Expander GR pill parked below EqualizerResponse top-left readout_badge_ (zero overlap!)
  if (exp_gr_db_ >= 0.1f) {
    float exp_y = std::max(32.0f, 34.0f * scale);
    float exp_w = std::max(54.0f, 62.0f * scale);
    float exp_h = std::max(13.0f, 15.0f * scale);
    Rectangle<float> er(6.0f * scale, exp_y, exp_w, exp_h);
    g.setColour(Colour(0x3030d158));
    g.fillRoundedRectangle(er, 3.5f);
    g.setColour(Colour(0x6630d158));
    g.drawRoundedRectangle(er, 3.5f, 0.8f);
    g.setColour(Colour(0xff30d158));
    g.drawText("EXP -" + String(exp_gr_db_, 1), er.toNearestInt(), Justification::centred, false);
  }
}

// ============================================================================
// Card 3 Well: Shimmer / Granular Halo, Self-Duck Tail Meter & Stutter Step
// ============================================================================

NovaFxConsole::SpaceTelemetryWell::SpaceTelemetryWell()
    : OpenGlImageComponent("SpaceTelemetryWell") {
  setInterceptsMouseClicks(false, false);
}

bool NovaFxConsole::SpaceTelemetryWell::updateFromTelemetry(float shimmer, float granular, float duck_gr_db,
                                                            uint32_t stutter_step, float tape, float air,
                                                            int morph_source, float morph_amount) {
  int msrc = std::clamp(morph_source, 0, 3);
  bool changed = (std::abs(shimmer - shimmer_) >= 0.01f) ||
                 (std::abs(granular - granular_) >= 0.01f) ||
                 (std::abs(duck_gr_db - duck_gr_db_) >= 0.08f) ||
                 (stutter_step != stutter_step_) ||
                 (std::abs(tape - tape_) >= 0.01f) ||
                 (std::abs(air - air_) >= 0.01f) ||
                 (msrc != morph_source_) ||
                 (std::abs(morph_amount - morph_amount_) >= 0.01f);
  if (!changed)
    return false;
  shimmer_ = shimmer;
  granular_ = granular;
  duck_gr_db_ = duck_gr_db;
  stutter_step_ = stutter_step;
  tape_ = tape;
  air_ = air;
  morph_source_ = msrc;
  morph_amount_ = morph_amount;
  redrawImage(true);
  return true;
}

void NovaFxConsole::SpaceTelemetryWell::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 8.0f || h <= 8.0f)
    return;

  float scale = std::clamp(w / 280.0f, 0.52f, 3.0f);
  float cx = w * 0.44f;
  float cy = h * 0.50f;
  float duck_scale = 1.0f - 0.35f * std::clamp(duck_gr_db_ / 7.0f, 0.0f, 1.0f);

  // Concentric stereo halo rings (Spectral Morph emerald/violet + Granular violet + Shimmer cyan + Air core)
  float base_r = std::min(w, h) * 0.24f;
  g.setColour(Colour(0x18ffffff));
  g.drawEllipse(cx - base_r, cy - base_r, base_r * 2.0f, base_r * 2.0f, 1.0f);

  bool morph_active = (morph_source_ > 0 && morph_amount_ > 0.01f);
  if (morph_active) {
    float rx = base_r * (1.35f + 0.90f * morph_amount_);
    float ry = base_r * (1.05f + 0.55f * morph_amount_);
    Colour mc = (morph_source_ == 3) ? Colour(0xffc084fc) : Colour(0xff10f5b5);
    g.setColour(mc.withAlpha(0.18f + 0.46f * morph_amount_));
    g.drawEllipse(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f, 1.8f);
  }
  if (granular_ > 0.01f) {
    float rx = base_r * (1.05f + 0.75f * granular_) * duck_scale;
    float ry = base_r * (0.85f + 0.40f * granular_) * duck_scale;
    g.setColour(Colour(0xffa855f7).withAlpha(0.18f + 0.42f * granular_));
    g.drawEllipse(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f, 2.0f);
  }
  if (shimmer_ > 0.01f) {
    float rx = base_r * (1.20f + 0.95f * shimmer_) * duck_scale;
    float ry = base_r * (0.95f + 0.50f * shimmer_) * duck_scale;
    g.setColour(Colour(0xff00e5ff).withAlpha(0.20f + 0.48f * shimmer_));
    g.drawEllipse(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f, 2.0f);
  }
  if (air_ > 0.01f || tape_ > 0.01f) {
    float cr = 5.0f * scale;
    g.setColour(Colour(0xffffb340).withAlpha(0.18f + 0.35f * std::max(air_, tape_)));
    g.fillEllipse(cx - cr, cy - cr, cr * 2.0f, cr * 2.0f);
  }

  // Right-side FX DUCK dynamic tail reduction meter
  float bar_w = std::max(4.0f, 8.0f * scale);
  float mx = w - std::max(13.0f, 26.0f * scale);
  float my = std::max(9.0f, 18.0f * scale);
  float mh = std::max(10.0f, h - my - std::max(9.0f, 17.0f * scale));
  g.setColour(Colour(0x1fffffff));
  g.fillRoundedRectangle(mx, my, bar_w, mh, 3.0f);
  float duck_norm = std::clamp(duck_gr_db_ / 7.0f, 0.0f, 1.0f);
  if (duck_norm > 0.01f) {
    float dh = duck_norm * mh;
    g.setColour(Colour(0xff30d158));
    g.fillRoundedRectangle(mx, my, bar_w, dh, 3.0f);
  }

  g.setFont(NovaType::paramLabel(8.8f * scale));
  g.setColour(Colour(0xff8e939b));
  int duck_lbl_w = std::max(18, static_cast<int>(std::round(36.0f * scale)));
  int duck_lbl_h = std::max(8, static_cast<int>(std::round(13.0f * scale)));
  g.drawText("DUCK", static_cast<int>(mx + bar_w * 0.5f - duck_lbl_w * 0.5f),
             getHeight() - duck_lbl_h - 1, duck_lbl_w, duck_lbl_h, Justification::centred, false);

  static const char* kStutNames[8] = { "CLEAN HALO", "WARP 1/16", "ROLL 1/32", "TRIPLET ROLL", "REVERSE", "TAPE STOP", "BEAT FLIP", "WARP 1/8" };
  int sidx = std::clamp(static_cast<int>(stutter_step_ & 0x0Fu), 0, 7);
  g.setColour(sidx == 6 ? Colour(0xff30d158) : (sidx > 0 ? Colour(0xffffb340) : Colour(0xff8e939b)));
  g.drawText(kStutNames[sidx],
             static_cast<int>(std::round(8.0f * scale)),
             static_cast<int>(std::round(5.0f * scale)),
             static_cast<int>(std::round(130.0f * scale)),
             std::max(8, static_cast<int>(std::round(14.0f * scale))),
             Justification::centredLeft, false);

  if (morph_active) {
    static const char* kMorphTag[4] = { "", "MORPH SC", "MORPH SMP", "MORPH FRZ" };
    int pct = static_cast<int>(std::lround(morph_amount_ * 100.0f));
    String mstr = String(kMorphTag[morph_source_]) + " " + String(pct) + "%";
    Colour mc = (morph_source_ == 3) ? Colour(0xffc084fc) : Colour(0xff10f5b5);
    float mw = std::max(44.0f, 84.0f * scale);
    float mh_pill = std::max(9.0f, 15.0f * scale);
    Rectangle<float> mr(8.0f * scale, h - mh_pill - 4.0f * scale, mw, mh_pill);
    g.setColour(mc.withAlpha(0.18f));
    g.fillRoundedRectangle(mr, 3.5f);
    g.setColour(mc.withAlpha(0.55f));
    g.drawRoundedRectangle(mr, 3.5f, 0.8f);
    g.setColour(mc);
    g.drawText(mstr, mr.toNearestInt(), Justification::centred, false);
  }

  if (duck_gr_db_ >= 0.15f) {
    g.setColour(Colour(0xff30d158));
    int gr_w = std::max(32, static_cast<int>(std::round(64.0f * scale)));
    g.drawText("-" + String(duck_gr_db_, 1) + " dB",
               getWidth() - gr_w - static_cast<int>(std::round(6.0f * scale)),
               static_cast<int>(std::round(4.0f * scale)),
               gr_w, std::max(8, static_cast<int>(std::round(13.0f * scale))),
               Justification::centredRight, false);
  }
}

// ============================================================================
// Card 3 Beat Flip Interactive 16-Pad Sequencer Well (Shown in FLIP Mode)
// ============================================================================

NovaFxConsole::FlipPadWell::FlipPadWell()
    : OpenGlImageComponent("FlipPadWell") {
  setInterceptsMouseClicks(true, false);
  slice_map_ = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask_, random01_);
}

Rectangle<float> NovaFxConsole::FlipPadWell::getBarsPillBounds() const {
  float w = static_cast<float>(getWidth());
  float s = std::clamp(w / 280.0f, 0.52f, 3.0f);
  return Rectangle<float>(w - 102.0f * s, 3.0f * s, 38.0f * s, 16.0f * s);
}

Rectangle<float> NovaFxConsole::FlipPadWell::getAllPillBounds() const {
  float w = static_cast<float>(getWidth());
  float s = std::clamp(w / 280.0f, 0.52f, 3.0f);
  return Rectangle<float>(w - 61.0f * s, 3.0f * s, 28.0f * s, 16.0f * s);
}

Rectangle<float> NovaFxConsole::FlipPadWell::getClrPillBounds() const {
  float w = static_cast<float>(getWidth());
  float s = std::clamp(w / 280.0f, 0.52f, 3.0f);
  return Rectangle<float>(w - 30.0f * s, 3.0f * s, 25.0f * s, 16.0f * s);
}

Rectangle<float> NovaFxConsole::FlipPadWell::getPadBounds(int idx) const {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  float s = std::clamp(w / 280.0f, 0.52f, 3.0f);
  float pad_x = 5.0f * s;
  float top_y = 22.0f * s;
  float bot_pad = 5.0f * s;
  float gap = 3.0f * s;
  float grid_w = std::max(24.0f, w - 2.0f * pad_x);
  float grid_h = std::max(16.0f, h - top_y - bot_pad);
  float cell_w = (grid_w - 7.0f * gap) / 8.0f;
  float cell_h = (grid_h - gap) / 2.0f;
  int col = idx & 7;
  int row = idx >> 3;
  return Rectangle<float>(pad_x + col * (cell_w + gap), top_y + row * (cell_h + gap), cell_w, cell_h);
}

bool NovaFxConsole::FlipPadWell::updateState(uint16_t mask, float random01, int loop_bars_idx,
                                             int play_step, int active_slice) {
  int old_notch = std::clamp(static_cast<int>(std::lround(random01_ * 100.0f)), 0, 100);
  int new_notch = std::clamp(static_cast<int>(std::lround(random01 * 100.0f)), 0, 100);
  bool map_dirty = (mask != mask_) || (new_notch != old_notch);
  bool changed = map_dirty || (loop_bars_idx != loop_bars_idx_) ||
                 (play_step != play_step_) || (active_slice != active_slice_);
  if (!changed)
    return false;
  mask_ = mask;
  random01_ = random01;
  loop_bars_idx_ = std::clamp(loop_bars_idx, 0, 2);
  play_step_ = std::clamp(play_step, 0, 15);
  active_slice_ = std::clamp(active_slice, 0, 16);
  if (map_dirty)
    slice_map_ = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask_, random01_);
  redrawImage(true);
  return true;
}

void NovaFxConsole::FlipPadWell::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 16.0f || h <= 16.0f)
    return;

  // Top strip: BEAT FLIP status + Loop Window (1B/2B/4B) + ALL / CLR pills
  float s = std::clamp(w / 280.0f, 0.52f, 3.0f);
  g.setFont(NovaType::paramLabel(9.0f * s));
  g.setColour(Colour(0xff30d158));
  String slice_str = (active_slice_ < 16) ? String(active_slice_ + 1) : String("--");
  String hdr = "FLIP S" + String(play_step_ + 1) + "->" + slice_str;
  g.drawText(hdr, static_cast<int>(std::round(6.0f * s)), static_cast<int>(std::round(3.0f * s)),
             std::max(16, static_cast<int>(w - 108.0f * s)), std::max(8, static_cast<int>(std::round(15.0f * s))),
             Justification::centredLeft, false);

  static const char* kBarLabels[3] = { "1B", "2B", "4B" };
  auto drawMiniPill = [&](Rectangle<float> r, const char* txt, Colour bg, Colour fg) {
    g.setColour(bg);
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(fg);
    g.drawText(txt, r.toNearestInt(), Justification::centred, false);
  };
  // Bars dropdown Select pill (with crisp chevron -- zero click-to-cycle!)
  {
    Rectangle<float> br = getBarsPillBounds();
    g.setColour(Colour(0xff1e2a38));
    g.fillRoundedRectangle(br, 3.5f);
    g.setColour(Colour(0x4400e5ff));
    g.drawRoundedRectangle(br.reduced(0.5f), 3.5f, 0.8f);
    g.setColour(Colour(0xff00e5ff));
    g.drawText(kBarLabels[std::clamp(loop_bars_idx_, 0, 2)],
               Rectangle<float>(br.getX() + 3.0f, br.getY(), br.getWidth() - 13.0f, br.getHeight()).toNearestInt(),
               Justification::centredLeft, false);
    float cx = br.getRight() - 6.5f;
    float cy = br.getCentreY() + 0.5f;
    Path chev;
    chev.startNewSubPath(cx - 2.4f, cy - 1.2f);
    chev.lineTo(cx, cy + 1.4f);
    chev.lineTo(cx + 2.4f, cy - 1.2f);
    g.strokePath(chev, PathStrokeType(1.2f, PathStrokeType::curved, PathStrokeType::rounded));
  }
  drawMiniPill(getAllPillBounds(), "ALL", Colour(0xff1a2029), Colour(0xffcfd6e0));
  drawMiniPill(getClrPillBounds(), "CLR", Colour(0xff1a2029), Colour(0xff8e939b));

  // 16 backlit Beat Flip step pads (8 cols x 2 rows)
  Font num_font = NovaType::paramLabel(10.0f * s);
  g.setFont(num_font);
  for (int i = 0; i < 16; ++i) {
    Rectangle<float> r = getPadBounds(i);
    bool engaged = ((mask_ & static_cast<uint16_t>(1u << i)) != 0u);
    bool playing = (i == play_step_);
    int mapped = slice_map_[static_cast<size_t>(i)];
    bool rearranged = engaged && (mapped != i);

    if (playing && engaged) {
      g.setColour(Colour(0xff30d158));
      g.fillRoundedRectangle(r, 4.0f);
      g.setColour(Colour(0xff0a0b0d));
    }
    else if (engaged) {
      g.setColour(rearranged ? Colour(0xff1a2c2b) : Colour(0xff1b212b));
      g.fillRoundedRectangle(r, 4.0f);
      g.setColour(rearranged ? Colour(0xaa30d158) : Colour(0x4400e5ff));
      g.drawRoundedRectangle(r.reduced(0.5f), 4.0f, 1.0f);
      g.setColour(rearranged ? Colour(0xff7ef7b4) : Colour(0xffd8dee9));
    }
    else {
      g.setColour(Colour(0xff101216));
      g.fillRoundedRectangle(r, 4.0f);
      g.setColour(playing ? Colour(0x99ffb340) : Colour(0x22ffffff));
      g.drawRoundedRectangle(r.reduced(0.5f), 4.0f, 1.0f);
      g.setColour(Colour(0xff4a4f59));
    }

    String label = engaged ? String(mapped + 1) : String("-");
    g.drawText(label, r.toNearestInt(), Justification::centred, false);
  }
}

void NovaFxConsole::FlipPadWell::mouseDown(const MouseEvent& e) {
  Point<float> pt = e.position;
  if (getBarsPillBounds().contains(pt)) {
    if (onBarsMenuRequested)
      onBarsMenuRequested(getBarsPillBounds());
    return;
  }
  if (getAllPillBounds().contains(pt)) {
    mask_ = 0xFFFFu;
    slice_map_ = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask_, random01_);
    redrawImage(true);
    if (onMaskChanged)
      onMaskChanged(mask_);
    return;
  }
  if (getClrPillBounds().contains(pt)) {
    mask_ = 0u;
    slice_map_ = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask_, random01_);
    redrawImage(true);
    if (onMaskChanged)
      onMaskChanged(mask_);
    return;
  }
  for (int i = 0; i < 16; ++i) {
    if (getPadBounds(i).contains(pt)) {
      mask_ ^= static_cast<uint16_t>(1u << i);
      slice_map_ = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask_, random01_);
      redrawImage(true);
      if (onMaskChanged)
        onMaskChanged(mask_);
      return;
    }
  }
}

// ============================================================================
// Card 4 Well: 128-Vertex Scrolling Sidechain Scope & Bus Telemetry Overlay
// ============================================================================

NovaFxConsole::PumpScopeRenderer::PumpScopeRenderer()
    : OpenGlLineRenderer(kScopePoints) {
  history_db_.fill(0.0f);
  setInterceptsMouseClicks(false, false);
  setFill(true);
  setLineWidth(2.0f);
}

void NovaFxConsole::PumpScopeRenderer::pushTelemetrySample(float combined_gr_db) {
  history_db_[static_cast<size_t>(write_head_)] = std::clamp(combined_gr_db, -24.0f, 0.0f);
  write_head_ = (write_head_ + 1) % kScopePoints;
  syncVertices();
}

void NovaFxConsole::PumpScopeRenderer::syncVertices() {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 4.0f || h <= 4.0f)
    return;

  float scale = std::clamp(w / 280.0f, 0.52f, 3.0f);
  float top_pad = 20.0f * scale;
  float bot_pad = 18.0f * scale;
  float usable_h = std::max(8.0f, h - top_pad - bot_pad);

  for (int i = 0; i < kScopePoints; ++i) {
    int idx = (write_head_ + i) % kScopePoints;
    float db = history_db_[static_cast<size_t>(idx)]; // 0.0 (unity) .. -24.0 (full duck)
    float norm_duck = std::clamp(-db / 24.0f, 0.0f, 1.0f);
    float x = (static_cast<float>(i) / static_cast<float>(kScopePoints - 1)) * w;
    float y = top_pad + norm_duck * usable_h;
    setXAt(i, x);
    setYAt(i, y);
  }
}

NovaFxConsole::BusTelemetryOverlay::BusTelemetryOverlay()
    : OpenGlImageComponent("BusTelemetryOverlay") {
  setInterceptsMouseClicks(false, false);
}

bool NovaFxConsole::BusTelemetryOverlay::updateFromTelemetry(float in_peak_db, float out_peak_db, float pump_db,
                                                             float sc_low_db, float vox_pkt_db, float clip_gr_db,
                                                             uint32_t sc_source_mode, bool bypassed) {
  bool changed = (std::abs(in_peak_db - in_peak_db_) >= 0.4f) ||
                 (std::abs(out_peak_db - out_peak_db_) >= 0.4f) ||
                 (std::abs(pump_db - pump_db_) >= 0.15f) ||
                 (std::abs(sc_low_db - sc_low_db_) >= 0.15f) ||
                 (std::abs(vox_pkt_db - vox_pkt_db_) >= 0.15f) ||
                 (std::abs(clip_gr_db - clip_gr_db_) >= 0.10f) ||
                 (sc_source_mode != sc_source_mode_) ||
                 (bypassed != bypassed_);
  if (!changed)
    return false;
  in_peak_db_ = in_peak_db;
  out_peak_db_ = out_peak_db;
  pump_db_ = pump_db;
  sc_low_db_ = sc_low_db;
  vox_pkt_db_ = vox_pkt_db;
  clip_gr_db_ = clip_gr_db;
  sc_source_mode_ = sc_source_mode;
  bypassed_ = bypassed;
  redrawImage(true);
  return true;
}

void NovaFxConsole::BusTelemetryOverlay::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w <= 8.0f || h <= 8.0f)
    return;

  float scale = std::clamp(w / 280.0f, 0.52f, 3.0f);
  int top_line_y = static_cast<int>(std::round(20.0f * scale));

  // 0 dB unity reference hairline
  g.setColour(Colour(0x24ffffff));
  g.drawHorizontalLine(top_line_y, 4.0f, w - 4.0f);

  static const char* kSrcLabels[3] = { "SRC: PPQ", "SRC: SHM", "SRC: AUX 1/2" };
  int sidx = std::clamp(static_cast<int>(sc_source_mode_), 0, 2);
  g.setFont(NovaType::paramLabel(8.8f * scale));
  g.setColour(bypassed_ ? Colour(0xffffb340) : (sidx > 0 ? Colour(0xff30d158) : Colour(0xff00e5ff)));
  int hdr_h = std::max(8, static_cast<int>(std::round(13.0f * scale)));
  int hdr_y = std::max(2, static_cast<int>(std::round(4.0f * scale)));
  g.drawText(bypassed_ ? "DRY BYPASS" : kSrcLabels[sidx],
             static_cast<int>(std::round(8.0f * scale)), hdr_y,
             static_cast<int>(std::round(96.0f * scale)), hdr_h, Justification::centredLeft, false);

  float pump_mag = std::abs(pump_db_);
  float total_duck = bypassed_ ? 0.0f : std::max({ pump_mag, sc_low_db_, vox_pkt_db_ });
  String gr_txt = (total_duck >= 0.1f) ? ("-" + String(total_duck, 1) + " dB") : String("0.0 dB");
  g.setColour(total_duck >= 0.1f ? Colour(0xff00e5ff) : Colour(0xff8e939b));
  int gr_w = std::max(32, static_cast<int>(std::round(64.0f * scale)));
  g.drawText(gr_txt, getWidth() - gr_w - static_cast<int>(std::round(8.0f * scale)), hdr_y, gr_w, hdr_h,
             Justification::centredRight, false);

  // Compact active per-source GR chips below 0 dB hairline (shown only when > 0.2 dB, zero idle clutter)
  if (!bypassed_) {
    float chip_x = 8.0f * scale;
    float chip_y = static_cast<float>(top_line_y) + 4.0f * scale;
    float chip_h = std::max(8.0f, 14.0f * scale);
    float chip_gap = 4.0f * scale;
    g.setFont(NovaType::paramLabel(7.8f * scale));
    auto drawChip = [&](const char* prefix, float db_val, Colour col) {
      if (db_val < 0.2f)
        return;
      String txt = String(prefix) + " -" + String(db_val, 1);
      float cw = std::max(28.0f, 52.0f * scale);
      if (chip_x + cw > w - 6.0f * scale)
        return;
      Rectangle<float> r(chip_x, chip_y, cw, chip_h);
      g.setColour(col.withAlpha(0.18f));
      g.fillRoundedRectangle(r, 3.0f);
      g.setColour(col.withAlpha(0.55f));
      g.drawRoundedRectangle(r, 3.0f, 0.7f);
      g.setColour(col);
      g.drawText(txt, r.toNearestInt(), Justification::centred, false);
      chip_x += cw + chip_gap;
    };
    drawChip("PMP", pump_mag, Colour(0xff00e5ff));
    drawChip("LOW", sc_low_db_, Colour(0xff30d158));
    drawChip("PKT", vox_pkt_db_, Colour(0xffc084fc));
  }

  // Bottom IN / OUT / CLIP status strip with red peak alert when out_peak_db_ >= -0.1 dB
  auto fmtDb = [](float db) -> String {
    return (db <= -72.0f) ? String("-inf") : (String(db, 1) + "dB");
  };
  g.setFont(NovaType::paramLabel(8.6f * scale));
  int bot_h = std::max(8, static_cast<int>(std::round(13.0f * scale)));
  int bot_y = getHeight() - bot_h - static_cast<int>(std::round(3.0f * scale));
  int pad_x = std::max(3, static_cast<int>(std::round(8.0f * scale)));
  int in_w = std::max(36, static_cast<int>(std::round(78.0f * scale)));
  int out_w = std::max(40, static_cast<int>(std::round(88.0f * scale)));

  g.setColour(Colour(0xff8e939b));
  g.drawText("IN " + fmtDb(in_peak_db_), pad_x, bot_y, in_w, bot_h, Justification::centredLeft, false);

  bool out_clip = (out_peak_db_ >= -0.1f);
  bool out_hot = (out_peak_db_ >= -3.0f);
  g.setColour(out_clip ? Colour(0xffff453a) : (out_hot ? Colour(0xffffb340) : Colour(0xffcfd5df)));
  g.drawText("OUT " + fmtDb(out_peak_db_), pad_x + in_w, bot_y, out_w, bot_h, Justification::centredLeft, false);

  if (clip_gr_db_ >= 0.08f) {
    int clip_w = std::max(52, static_cast<int>(std::round(64.0f * scale)));
    g.setColour(clip_gr_db_ >= 1.5f ? Colour(0xffff453a) : Colour(0xffffb340));
    g.drawText("CLIP -" + String(clip_gr_db_, 1),
               getWidth() - clip_w - pad_x, bot_y, clip_w, bot_h,
               Justification::centredRight, false);
  }
}

// ============================================================================
// NovaFxConsole Main Implementation
// ============================================================================

NovaFxConsole::NovaFxConsole(const vital::output_map& mono_modulations)
    : SynthSection("nova_fx_console") {
  auto makeSegBtn = [&](const String& label, bool dropdown = false) {
    auto btn = std::make_unique<OpenGlToggleButton>(label);
    btn->setDropdownArrow(dropdown);
    btn->setUiButton(false);
    btn->setColour(Skin::kUiButton, Colour(0xff15171b));
    btn->setColour(Skin::kUiButtonHover, Colour(0xff252932));
    btn->setColour(Skin::kUiButtonPressed, Colour(0xff0e1013));
    btn->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
    btn->addListener(this);
    addAndMakeVisible(btn.get());
    addOpenGlComponent(btn->getGlComponent());
    return btn;
  };

  auto makeRotary = [&](const char* param_name, bool bipolar = false, bool hz_alt = false) {
    auto sl = std::make_unique<SynthSlider>(param_name);
    addSlider(sl.get());
    sl->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
    sl->setKnobSizeScale(1.28f);
    if (bipolar)
      sl->setBipolar();
    if (hz_alt)
      setSliderHasHzAlternateDisplay(sl.get());
    return sl;
  };

  // --- Card 1: Pitch, Stack & Vocoder ---
  key_pill_btn_ = makeSegBtn("C CHR", true);
  pitch_well_ = std::make_unique<PitchTelemetryWell>();
  addAndMakeVisible(pitch_well_.get());
  addOpenGlComponent(pitch_well_.get());
  pitch_well_->setToggleNoteCallback([this](int pc) {
    if (pc < 0 || pc >= 12)
      return;
    int cur = pitch_note_mask_;
    if (cur <= 0) {
      cur = nova_key::scaleBitmask(key_root_, key_scale_);
      if (cur == 0)
        cur = 0x0FFF;
    }
    int next = cur ^ (1 << pc);
    if (next == 0)
      return; // always keep at least 1 pitch class enabled
    pitch_note_mask_ = next & 0x0FFF;
    if (parent_gui_ && parent_gui_->getSynth()) {
      SynthBase* s = parent_gui_->getSynth();
      s->beginChangeGesture("nova_pitch_note_mask");
      s->valueChangedInternal("nova_pitch_note_mask", static_cast<vital::mono_float>(pitch_note_mask_));
      s->endChangeGesture("nova_pitch_note_mask");
    }
  });

  harmony_select_btn_ = makeSegBtn("HARM: 3RD", true);
  vocoder_select_btn_ = makeSegBtn("VOC: CHORD", true);

  pitch_snap_ = makeRotary("nova_pitch_snap");
  pitch_speed_ = makeRotary("nova_pitch_speed");
  pitch_smooth_ = makeRotary("nova_pitch_smooth");
  pitch_humanize_ = makeRotary("nova_pitch_humanize");
  formant_shift_ = makeRotary("nova_formant_shift", true);
  pitch_mix_ = makeRotary("nova_pitch_mix");
  for (SynthSlider* k : { pitch_snap_.get(), pitch_speed_.get(), pitch_smooth_.get(),
                          pitch_humanize_.get(), pitch_mix_.get() }) {
    if (k)
      k->setKnobSizeScale(1.06f);
  }
  vocal_double_ = makeRotary("nova_vocal_double");
  harmony_mix_ = makeRotary("nova_harmony_mix");
  vocoder_mix_ = makeRotary("nova_vocoder_mix");

  // --- Card 2: Vocal Pocket & EQ ---
  eq_on_ = std::make_unique<SynthButton>("eq_on");
  addButton(eq_on_.get());
  eq_on_->setPowerButton();

  eq_low_mode_ = std::make_unique<OpenGlShapeButton>("eq_low_mode");
  eq_low_mode_->useOnColors(true);
  eq_low_mode_->setClickingTogglesState(false);
  eq_low_mode_->setTriggeredOnMouseDown(true);
  addButton(eq_low_mode_.get());
  eq_low_mode_->setShape(bufferIconPath(Paths::highPass()));

  eq_band_mode_ = std::make_unique<OpenGlShapeButton>("eq_band_mode");
  eq_band_mode_->useOnColors(true);
  eq_band_mode_->setClickingTogglesState(false);
  eq_band_mode_->setTriggeredOnMouseDown(true);
  addButton(eq_band_mode_.get());
  eq_band_mode_->setShape(bufferIconPath(Paths::notch()));

  eq_high_mode_ = std::make_unique<OpenGlShapeButton>("eq_high_mode");
  eq_high_mode_->useOnColors(true);
  eq_high_mode_->setClickingTogglesState(false);
  eq_high_mode_->setTriggeredOnMouseDown(true);
  addButton(eq_high_mode_.get());
  eq_high_mode_->setShape(bufferIconPath(Paths::lowPass()));

  dyn_expander_ = makeRotary("nova_expander_thresh_db");
  dyn_mud_ = makeRotary("nova_dyn_mud_db");
  dyn_deess_ = makeRotary("nova_dyn_deess_db");
  eq_low_cutoff_ = makeRotary("eq_low_cutoff", false, true);
  eq_low_resonance_ = makeRotary("eq_low_resonance");
  eq_low_gain_ = makeRotary("eq_low_gain", true);
  eq_band_cutoff_ = makeRotary("eq_band_cutoff", false, true);
  eq_band_resonance_ = makeRotary("eq_band_resonance");
  eq_band_gain_ = makeRotary("eq_band_gain", true);
  eq_high_cutoff_ = makeRotary("eq_high_cutoff", false, true);
  eq_high_resonance_ = makeRotary("eq_high_resonance");
  eq_high_gain_ = makeRotary("eq_high_gain", true);

  spectrogram_ = std::make_unique<Spectrogram>();
  addOpenGlComponent(spectrogram_.get());
  spectrogram_->setMinFrequency(vital::utils::midiNoteToFrequency(eq_low_cutoff_->getMinimum()));
  spectrogram_->setMaxFrequency(vital::utils::midiNoteToFrequency(eq_low_cutoff_->getMaximum()));
  spectrogram_->setInterceptsMouseClicks(false, false);
  spectrogram_->setFill(true);

  eq_response_ = std::make_unique<EqualizerResponse>();
  eq_response_->initEq(mono_modulations);
  addAndMakeVisible(eq_response_.get());
  addOpenGlComponent(eq_response_.get());
  eq_response_->setLowSliders(eq_low_cutoff_.get(), eq_low_resonance_.get(), eq_low_gain_.get());
  eq_response_->setBandSliders(eq_band_cutoff_.get(), eq_band_resonance_.get(), eq_band_gain_.get());
  eq_response_->setHighSliders(eq_high_cutoff_.get(), eq_high_resonance_.get(), eq_high_gain_.get());
  eq_response_->addListener(this);

  dyn_overlay_ = std::make_unique<VocalDynamicsOverlay>();
  addAndMakeVisible(dyn_overlay_.get());
  addOpenGlComponent(dyn_overlay_.get());

  eq_band_selector_ = std::make_unique<TabSelector>("fx_console_eq_band");
  addAndMakeVisible(eq_band_selector_.get());
  addOpenGlComponent(eq_band_selector_->getImageComponent());
  eq_band_selector_->setSliderStyle(Slider::LinearBar);
  eq_band_selector_->setRange(0, 2);
  eq_band_selector_->addListener(this);
  eq_band_selector_->setNames({ "LOW", "MID", "AIR" });
  eq_band_selector_->setFontHeightPercent(0.45f);
  eq_band_selector_->setScrollWheelEnabled(false);

  // --- Card 3: Space & Beat Stutter / Beat Flip ---
  chain_fx_btn_ = makeSegBtn("FX CHAIN");
  morph_mode_btn_ = makeSegBtn("MORPH", true);
  space_well_ = std::make_unique<SpaceTelemetryWell>();
  addAndMakeVisible(space_well_.get());
  addOpenGlComponent(space_well_.get());

  flip_pad_well_ = std::make_unique<FlipPadWell>();
  addAndMakeVisible(flip_pad_well_.get());
  addOpenGlComponent(flip_pad_well_.get());
  flip_pad_well_->setVisible(false);
  flip_pad_well_->onMaskChanged = [this](uint16_t new_mask) {
    flip_mask_ = new_mask;
    if (parent_gui_ && parent_gui_->getSynth()) {
      SynthBase* s = parent_gui_->getSynth();
      s->beginChangeGesture("nova_flip_mask");
      s->valueChangedInternal("nova_flip_mask", static_cast<vital::mono_float>(flip_mask_));
      s->endChangeGesture("nova_flip_mask");
    }
  };
  flip_pad_well_->onBarsMenuRequested = [this](Rectangle<float> pill_bounds) {
    PopupItems options;
    options.addItem(1, "1 Bar Loop", flip_bars_idx_ == 0);
    options.addItem(2, "2 Bar Loop", flip_bars_idx_ == 1);
    options.addItem(3, "4 Bar Loop", flip_bars_idx_ == 2);
    Point<int> pos(flip_pad_well_->getX() + static_cast<int>(pill_bounds.getX()),
                   flip_pad_well_->getY() + static_cast<int>(pill_bounds.getBottom()) + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 3)
        return;
      flip_bars_idx_ = selection - 1;
      flip_pad_well_->updateState(flip_mask_, static_cast<float>(flip_random_->getValue()),
                                  flip_bars_idx_, 0, 0);
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_flip_bars");
        s->valueChangedInternal("nova_flip_bars", static_cast<vital::mono_float>(flip_bars_idx_));
        s->endChangeGesture("nova_flip_bars");
      }
    });
  };

  stutter_select_btn_ = makeSegBtn("STUTTER: OFF", true);
  flip_toggle_btn_ = makeSegBtn("BEAT FLIP", false);

  shimmer_mix_ = makeRotary("nova_shimmer_mix");
  granular_mix_ = makeRotary("nova_granular_mix");
  morph_amount_ = makeRotary("nova_morph_amount");
  fx_duck_ = makeRotary("nova_fx_duck");
  flip_random_ = makeRotary("nova_flip_random");
  flip_swing_ = makeRotary("nova_flip_swing");
  flip_choke_ = makeRotary("nova_flip_choke");
  flip_random_->setVisible(false);
  flip_swing_->setVisible(false);
  flip_choke_->setVisible(false);
  stutter_mix_ = makeRotary("nova_stutter_mix");
  tape_warmth_ = makeRotary("nova_tape_warmth");
  air_exciter_ = makeRotary("nova_air_exciter");
  morph_bandwidth_ = makeRotary("nova_morph_bandwidth");

  // --- Card 4: Output Bus & Pump ---
  dry_ab_btn_ = makeSegBtn("DRY A/B");
  bus_role_btn_ = makeSegBtn("AUTO", true);

  pump_scope_ = std::make_unique<PumpScopeRenderer>();
  addAndMakeVisible(pump_scope_.get());
  addOpenGlComponent(pump_scope_.get());

  bus_overlay_ = std::make_unique<BusTelemetryOverlay>();
  addAndMakeVisible(bus_overlay_.get());
  addOpenGlComponent(bus_overlay_.get());

  pump_rate_select_btn_ = makeSegBtn("PUMP: 1/4 Note", true);

  pump_depth_ = makeRotary("nova_pump_depth");
  sc_low_db_ = makeRotary("nova_sc_low_db");
  vocal_pocket_db_ = makeRotary("nova_vocal_pocket_db");
  sub_mono_hz_ = makeRotary("nova_sub_mono_hz");
  pocket_hpf_hz_ = makeRotary("nova_pocket_hpf_hz");
  pump_shape_ = makeRotary("nova_pump_shape");
  soft_clip_ = makeRotary("nova_soft_clip");
  output_trim_db_ = makeRotary("nova_output_trim_db", true);

  lowBandSelected();
}

NovaFxConsole::~NovaFxConsole() = default;

void NovaFxConsole::parentHierarchyChanged() {
  SynthSection::parentHierarchyChanged();
  if (!parent_gui_) {
    parent_gui_ = findParentComponentOfClass<SynthGuiInterface>();
    if (parent_gui_ && parent_gui_->getSynth()) {
      spectrogram_->setAudioMemory(parent_gui_->getSynth()->getEqualizerMemory());
      refreshKeyAndSnapshotPills();
    }
  }
}

void NovaFxConsole::setAudioMemory(const vital::StereoMemory* memory) {
  if (spectrogram_)
    spectrogram_->setAudioMemory(memory);
}

Rectangle<int> NovaFxConsole::getCardBounds(int card_index) const {
  int pad = std::max(3, static_cast<int>(std::round(10.0f * size_ratio_)));
  int gap = std::max(3, static_cast<int>(std::round(10.0f * size_ratio_)));
  int avail_w = std::max(4, getWidth() - 2 * pad - 3 * gap);
  int card_w = avail_w / 4;
  int x = pad + card_index * (card_w + gap);
  if (card_index == 3)
    card_w = std::max(1, getWidth() - pad - x);
  return Rectangle<int>(x, pad, card_w, std::max(1, getHeight() - 2 * pad));
}

Rectangle<int> NovaFxConsole::getWellBounds(const Rectangle<int>& card) const {
  int inner = std::max(4, static_cast<int>(std::round(10.0f * size_ratio_)));
  int header_h = std::max(14, static_cast<int>(std::round(32.0f * size_ratio_)));
  int well_h = std::clamp(static_cast<int>(std::round(card.getHeight() * 0.25f)),
                          std::max(16, static_cast<int>(std::round(92.0f * size_ratio_))),
                          std::max(16, static_cast<int>(std::round(162.0f * size_ratio_))));
  return Rectangle<int>(card.getX() + inner, card.getY() + header_h,
                        std::max(8, card.getWidth() - 2 * inner), well_h);
}

bool NovaFxConsole::computeCard1Active() const {
  return (pitch_snap_ && pitch_snap_->getValue() > 0.01) ||
         (pitch_smooth_ && pitch_smooth_->getValue() > 0.01) ||
         (formant_shift_ && std::abs(formant_shift_->getValue()) > 0.05) ||
         (vocal_double_ && vocal_double_->getValue() > 0.01) ||
         (harmony_mix_ && harmony_mix_->getValue() > 0.01) ||
         (vocoder_mix_ && vocoder_mix_->getValue() > 0.01);
}

bool NovaFxConsole::computeCard2Active() const {
  return (eq_on_ && eq_on_->getToggleState()) ||
         (dyn_expander_ && dyn_expander_->getValue() > -79.5) ||
         (dyn_mud_ && dyn_mud_->getValue() > 0.05) ||
         (dyn_deess_ && dyn_deess_->getValue() > 0.05);
}

bool NovaFxConsole::computeCard3Active() const {
  return (shimmer_mix_ && shimmer_mix_->getValue() > 0.01) ||
         (granular_mix_ && granular_mix_->getValue() > 0.01) ||
         (morph_source_ > 0 && morph_amount_ && morph_amount_->getValue() > 0.01) ||
         (stutter_mode_ > 0) ||
         (tape_warmth_ && tape_warmth_->getValue() > 0.01) ||
         (air_exciter_ && air_exciter_->getValue() > 0.01);
}

void NovaFxConsole::paintBackground(Graphics& g) {
  if (getWidth() <= 0 || getHeight() <= 0)
    return;

  g.fillAll(findColour(Skin::kBackground, true));

  static const char* kCardTitles[4] = {
    "Pitch, Stack & Vocoder",
    "Vocal Pocket & EQ",
    "Space & Stutter",
    "Output Bus & Pump"
  };

  float card_rounding = findValue(Skin::kBodyRounding);
  float well_rounding = findValue(Skin::kWellRounding);
  Colour card_bg = findColour(Skin::kBody, true);
  Colour top_hi = findColour(Skin::kCardTopHighlight, true);
  Colour well_bg = findColour(Skin::kWellBackground, true);
  Colour well_hi = findColour(Skin::kWellHighlight, true);
  Colour title_col = findColour(Skin::kHeadingText, true);

  for (int c = 0; c < 4; ++c) {
    Rectangle<int> card = getCardBounds(c);
    Rectangle<float> cf = card.toFloat();
    g.setColour(card_bg);
    g.fillRoundedRectangle(cf, card_rounding);

    // 1px top specular Apple hairline + subtle bottom contact shadow
    g.setColour(top_hi);
    g.fillRect(cf.getX() + card_rounding * 0.5f, cf.getY(),
               std::max(4.0f, cf.getWidth() - card_rounding), 1.0f);
    g.setColour(Colour(0x44000000));
    g.fillRect(cf.getX() + card_rounding * 0.5f, cf.getBottom() - 1.0f,
               std::max(4.0f, cf.getWidth() - card_rounding), 1.0f);

    // Title Case header + active module LED dot (dims to muted amber across all cards when DRY A/B bypassed)
    int inner = std::max(8, static_cast<int>(std::round(10.0f * size_ratio_)));
    int header_h = std::max(24, static_cast<int>(std::round(32.0f * size_ratio_)));
    bool card_active = true;
    if (c == 0)
      card_active = computeCard1Active();
    else if (c == 1)
      card_active = computeCard2Active();
    else if (c == 2)
      card_active = computeCard3Active();
    else
      card_active = !bypassed_;

    int title_x = card.getX() + inner + static_cast<int>(std::round(11.0f * size_ratio_));
    if (c == 1) {
      // Card 2 uses the clickable eq_on_ power button as its LED indicator.
      title_x = card.getX() + inner + static_cast<int>(std::round(22.0f * size_ratio_));
    }
    else {
      float dot_r = 3.0f * size_ratio_;
      float dot_x = static_cast<float>(card.getX() + inner);
      float dot_y = static_cast<float>(card.getY()) + header_h * 0.5f - dot_r;
      Colour dot_col = bypassed_ ? Colour(0x66ffb340)
                     : (card_active ? Colour(0xff00e5ff) : Colour(0xff5c6169));
      g.setColour(dot_col);
      g.fillEllipse(dot_x, dot_y, dot_r * 2.0f, dot_r * 2.0f);
    }
    g.setFont(NovaType::moduleTitle(size_ratio_));
    g.setColour(bypassed_ ? title_col.withAlpha(0.58f) : title_col);
    int title_right = card.getRight() - inner;
    if (c == 0 && key_pill_btn_ && key_pill_btn_->getX() > title_x)
      title_right = key_pill_btn_->getX() - 6;
    else if (c == 2 && morph_mode_btn_ && morph_mode_btn_->getX() > title_x)
      title_right = morph_mode_btn_->getX() - 6;
    else if (c == 3 && bus_role_btn_ && bus_role_btn_->getX() > title_x)
      title_right = bus_role_btn_->getX() - 6;
    int title_w = std::max(24, title_right - title_x);
    g.drawText(kCardTitles[c], title_x, card.getY(), title_w, header_h,
               Justification::centredLeft, true);

    // T3 Recessed Visualizer Well
    Rectangle<float> wf = getWellBounds(card).toFloat();
    g.setColour(well_bg);
    g.fillRoundedRectangle(wf, well_rounding);
    g.setColour(well_hi);
    g.drawRoundedRectangle(wf, well_rounding, 1.0f);
  }

  // Spectrogram tint styling
  Colour spec_col = findColour(Skin::kWidgetPrimary1, true).withAlpha(0.55f);
  spectrogram_->setColour(Skin::kWidgetPrimary1, spec_col);
  spectrogram_->setColour(Skin::kWidgetPrimary2, spec_col);
  spectrogram_->setColour(Skin::kWidgetSecondary1, spec_col.withAlpha(0.18f));
  spectrogram_->setColour(Skin::kWidgetSecondary2, spec_col.withAlpha(0.18f));
  spectrogram_->setLineWidth(2.0f);

  paintKnobShadows(g);
  setLabelFont(g);

  // Card 1 labels
  drawLabelForComponent(g, "SNAP", pitch_snap_.get());
  drawLabelForComponent(g, "SPEED", pitch_speed_.get());
  drawLabelForComponent(g, "SMOOTH", pitch_smooth_.get());
  drawLabelForComponent(g, "HUMAN", pitch_humanize_.get());
  drawLabelForComponent(g, "MIX", pitch_mix_.get());
  drawLabelForComponent(g, "FORMANT", formant_shift_.get());
  drawLabelForComponent(g, "DOUBLE", vocal_double_.get());
  drawLabelForComponent(g, "HARMONY", harmony_mix_.get());
  drawLabelForComponent(g, "VOCODER", vocoder_mix_.get());

  // Card 2 labels
  drawLabelForComponent(g, "NOISE EXP", dyn_expander_.get());
  drawLabelForComponent(g, "MUD 240", dyn_mud_.get());
  drawLabelForComponent(g, "DE-ESS", dyn_deess_.get());
  drawLabelForComponent(g, "GAIN", eq_low_gain_.get());
  drawLabelForComponent(g, "FREQ", eq_low_cutoff_.get());
  drawLabelForComponent(g, "Q", eq_low_resonance_.get());

  // Card 3 labels (progressive disclosure: Beat Flip knobs vs Space knobs on top row)
  if (stutter_mode_ == vital::NovaStudioFxProcessor::kModeBeatFlip) {
    drawLabelForComponent(g, "SHUFFLE", flip_random_.get());
    drawLabelForComponent(g, "SWING", flip_swing_.get());
    drawLabelForComponent(g, "MORPH", morph_amount_.get());
    drawLabelForComponent(g, "GATE", flip_choke_.get());
    drawLabelForComponent(g, "FLIP MIX", stutter_mix_.get());
  }
  else {
    drawLabelForComponent(g, "SHIMMER", shimmer_mix_.get());
    drawLabelForComponent(g, "GRANULAR", granular_mix_.get());
    drawLabelForComponent(g, "MORPH", morph_amount_.get());
    drawLabelForComponent(g, "FX DUCK", fx_duck_.get());
    drawLabelForComponent(g, "STUT MIX", stutter_mix_.get());
  }
  drawLabelForComponent(g, "TAPE", tape_warmth_.get());
  drawLabelForComponent(g, "AIR", air_exciter_.get());
  drawLabelForComponent(g, "MORPH BW", morph_bandwidth_.get());

  // Card 4 labels
  drawLabelForComponent(g, "PUMP", pump_depth_.get());
  drawLabelForComponent(g, "LOW SC", sc_low_db_.get());
  drawLabelForComponent(g, "VOX PKT", vocal_pocket_db_.get());
  Rectangle<int> sub_lbl_bounds = sub_mono_hz_->getBounds();
  int sub_pad = std::max(2, static_cast<int>(std::round(6.0f * size_ratio_)));
  drawLabel(g, "SUB MONO", Rectangle<int>(sub_lbl_bounds.getX() - sub_pad, sub_lbl_bounds.getY(),
                                          sub_lbl_bounds.getWidth() + 2 * sub_pad, sub_lbl_bounds.getHeight()));
  drawLabelForComponent(g, "HPF", pocket_hpf_hz_.get());
  drawLabelForComponent(g, "SHAPE", pump_shape_.get());
  drawLabelForComponent(g, "CLIP", soft_clip_.get());
  drawLabelForComponent(g, "TRIM", output_trim_db_.get());

  paintChildrenBackgrounds(g);
}

void NovaFxConsole::resized() {
  SynthSection::resized();
  if (getWidth() <= 0 || getHeight() <= 0)
    return;

  float r = size_ratio_;
  int inner = std::max(4, static_cast<int>(std::round(10.0f * r)));
  int header_h = std::max(14, static_cast<int>(std::round(32.0f * r)));
  int seg_h = std::max(11, static_cast<int>(std::round(23.0f * r)));
  int seg_gap = std::max(1, static_cast<int>(std::round(3.0f * r)));
  int pill_h = std::max(10, static_cast<int>(std::round(21.0f * r)));

  // --- Card 1: Pitch, Stack & Vocoder ---
  {
    Rectangle<int> card = getCardBounds(0);
    Rectangle<int> well = getWellBounds(card);
    int pill_w = std::max(24, static_cast<int>(std::round(74.0f * r)));
    key_pill_btn_->setBounds(card.getRight() - inner - pill_w,
                             card.getY() + (header_h - pill_h) / 2, pill_w, pill_h);
    pitch_well_->setBounds(well);

    int sel_h = std::max(12, static_cast<int>(std::round(26.0f * r)));
    int sel_y = well.getBottom() + std::max(3, inner / 2);
    int sel_gap = std::max(2, seg_gap * 2);
    int half_w = std::max(1, (well.getWidth() - sel_gap) / 2);
    harmony_select_btn_->setBounds(well.getX(), sel_y, half_w, sel_h);
    vocoder_select_btn_->setBounds(well.getX() + half_w + sel_gap, sel_y,
                                   std::max(1, well.getWidth() - half_w - sel_gap), sel_h);

    int knobs_top = sel_y + sel_h + std::max(3, inner / 2);
    int knobs_h = std::max(2, card.getBottom() - knobs_top - inner / 2);
    int row_h = knobs_h / 2;
    int cell_h = std::min(row_h, std::max(1, static_cast<int>(std::round(96.0f * r))));
    int r1_y = knobs_top + (row_h - cell_h) / 2;
    int r2_y = knobs_top + row_h + (row_h - cell_h) / 2;
    for (SynthSlider* k : { pitch_snap_.get(), pitch_speed_.get(), pitch_smooth_.get(),
                            pitch_humanize_.get(), pitch_mix_.get() }) {
      if (k)
        k->setKnobSizeScale(0.92f);
    }
    placeKnobsInArea(Rectangle<int>(card.getX(), r1_y, card.getWidth(), cell_h),
                     { pitch_snap_.get(), pitch_speed_.get(), pitch_smooth_.get(), pitch_humanize_.get(), pitch_mix_.get() });
    placeKnobsInArea(Rectangle<int>(card.getX(), r2_y, card.getWidth(), cell_h),
                     { formant_shift_.get(), vocal_double_.get(), harmony_mix_.get(), vocoder_mix_.get() });
  }

  // --- Card 2: Vocal Pocket & EQ ---
  {
    Rectangle<int> card = getCardBounds(1);
    Rectangle<int> well = getWellBounds(card);
    int pwr_sz = std::max(9, static_cast<int>(std::round(18.0f * r)));
    eq_on_->setBounds(card.getX() + inner - std::max(1, static_cast<int>(std::round(2.0f * r))),
                      card.getY() + (header_h - pwr_sz) / 2, pwr_sz, pwr_sz);

    spectrogram_->setBounds(well);
    eq_response_->setBounds(well);
    dyn_overlay_->setBounds(well);

    int seg_y = well.getBottom() + std::max(3, inner / 2);
    int mode_btn_w = std::max(12, static_cast<int>(std::round(26.0f * r)));
    int modes_total = 3 * mode_btn_w + 2 * seg_gap;
    int tab_w = std::max(24, well.getWidth() - modes_total - seg_gap * 2);
    eq_band_selector_->setBounds(well.getX(), seg_y, tab_w, seg_h);

    int mx = well.getRight() - modes_total;
    eq_low_mode_->setBounds(mx, seg_y, mode_btn_w, seg_h);
    eq_band_mode_->setBounds(mx + mode_btn_w + seg_gap, seg_y, mode_btn_w, seg_h);
    eq_high_mode_->setBounds(mx + 2 * (mode_btn_w + seg_gap), seg_y, mode_btn_w, seg_h);

    int knobs_top = seg_y + seg_h + std::max(3, inner / 2);
    int knobs_h = std::max(2, card.getBottom() - knobs_top - inner / 2);
    int row_h = knobs_h / 2;
    int cell_h = std::min(row_h, std::max(1, static_cast<int>(std::round(96.0f * r))));
    int r1_y = knobs_top + (row_h - cell_h) / 2;
    int r2_y = knobs_top + row_h + (row_h - cell_h) / 2;
    placeKnobsInArea(Rectangle<int>(card.getX() + 2, r1_y, card.getWidth() - 4, cell_h),
                     { dyn_expander_.get(), dyn_mud_.get(), dyn_deess_.get() });
    placeKnobsInArea(Rectangle<int>(card.getX() + 2, r2_y, card.getWidth() - 4, cell_h),
                     { eq_low_gain_.get(), eq_low_cutoff_.get(), eq_low_resonance_.get() });

    eq_band_gain_->setBounds(eq_low_gain_->getBounds());
    eq_band_cutoff_->setBounds(eq_low_cutoff_->getBounds());
    eq_band_resonance_->setBounds(eq_low_resonance_->getBounds());
    eq_high_gain_->setBounds(eq_low_gain_->getBounds());
    eq_high_cutoff_->setBounds(eq_low_cutoff_->getBounds());
    eq_high_resonance_->setBounds(eq_low_resonance_->getBounds());
  }

  // --- Card 3: Space & Beat Stutter / Beat Flip ---
  {
    Rectangle<int> card = getCardBounds(2);
    Rectangle<int> well = getWellBounds(card);
    int chain_w = std::max(28, static_cast<int>(std::round(64.0f * r)));
    int morph_w = std::max(32, static_cast<int>(std::round(82.0f * r)));
    int py = card.getY() + (header_h - pill_h) / 2;
    chain_fx_btn_->setBounds(card.getRight() - inner - chain_w, py, chain_w, pill_h);
    morph_mode_btn_->setBounds(chain_fx_btn_->getX() - seg_gap - morph_w, py, morph_w, pill_h);
    space_well_->setBounds(well);
    flip_pad_well_->setBounds(well);

    int sel_h = std::max(12, static_cast<int>(std::round(26.0f * r)));
    int seg_y = well.getBottom() + std::max(3, inner / 2);
    int sel_gap = std::max(2, seg_gap * 2);
    int flip_w = std::clamp(static_cast<int>(std::round(84.0f * r)), 28, std::max(28, well.getWidth() / 3 + 4));
    int stut_w = std::max(28, well.getWidth() - flip_w - sel_gap);
    stutter_select_btn_->setBounds(well.getX(), seg_y, stut_w, sel_h);
    flip_toggle_btn_->setBounds(well.getX() + stut_w + sel_gap, seg_y, flip_w, sel_h);

    int knobs_top = seg_y + sel_h + std::max(3, inner / 2);
    int knobs_h = std::max(2, card.getBottom() - knobs_top - inner / 2);
    int row_h = knobs_h / 2;
    int cell_h = std::min(row_h, std::max(1, static_cast<int>(std::round(96.0f * r))));
    int r1_y = knobs_top + (row_h - cell_h) / 2;
    int r2_y = knobs_top + row_h + (row_h - cell_h) / 2;
    placeKnobsInArea(Rectangle<int>(card.getX(), r1_y, card.getWidth(), cell_h),
                     { shimmer_mix_.get(), granular_mix_.get(), morph_amount_.get(), fx_duck_.get() });
    flip_random_->setBounds(shimmer_mix_->getBounds());
    flip_swing_->setBounds(granular_mix_->getBounds());
    flip_choke_->setBounds(fx_duck_->getBounds());
    placeKnobsInArea(Rectangle<int>(card.getX(), r2_y, card.getWidth(), cell_h),
                     { stutter_mix_.get(), tape_warmth_.get(), air_exciter_.get(), morph_bandwidth_.get() });
  }

  // --- Card 4: Output Bus & Pump ---
  {
    Rectangle<int> card = getCardBounds(3);
    Rectangle<int> well = getWellBounds(card);
    int role_w = std::max(22, static_cast<int>(std::round(52.0f * r)));
    int dry_w = std::max(26, static_cast<int>(std::round(56.0f * r)));
    int py = card.getY() + (header_h - pill_h) / 2;
    dry_ab_btn_->setBounds(card.getRight() - inner - dry_w, py, dry_w, pill_h);
    bus_role_btn_->setBounds(dry_ab_btn_->getX() - seg_gap - role_w, py, role_w, pill_h);

    pump_scope_->setBounds(well);
    pump_scope_->syncVertices();
    bus_overlay_->setBounds(well);

    int sel_h = std::max(12, static_cast<int>(std::round(26.0f * r)));
    int seg_y = well.getBottom() + std::max(3, inner / 2);
    pump_rate_select_btn_->setBounds(well.getX(), seg_y, well.getWidth(), sel_h);

    int knobs_top = seg_y + sel_h + std::max(3, inner / 2);
    int knobs_h = std::max(2, card.getBottom() - knobs_top - inner / 2);
    int row_h = knobs_h / 2;
    int cell_h = std::min(row_h, std::max(1, static_cast<int>(std::round(96.0f * r))));
    int r1_y = knobs_top + (row_h - cell_h) / 2;
    int r2_y = knobs_top + row_h + (row_h - cell_h) / 2;
    placeKnobsInArea(Rectangle<int>(card.getX(), r1_y, card.getWidth(), cell_h),
                     { pump_depth_.get(), sc_low_db_.get(), vocal_pocket_db_.get(), sub_mono_hz_.get() });
    placeKnobsInArea(Rectangle<int>(card.getX(), r2_y, card.getWidth(), cell_h),
                     { pocket_hpf_hz_.get(), pump_shape_.get(), soft_clip_.get(), output_trim_db_.get() });
  }

  updateHarmonySelect();
  updateVocoderSelect();
  updateStutterSelect();
  updateMorphButton();
  updateCard3FlipVisibility();
  updatePumpRateSelect();
  updateRoleAndBypassButtons();
  refreshKeyAndSnapshotPills();
  updateEqBandVisibility();
}

void NovaFxConsole::reset() {
  if (parent_gui_ && parent_gui_->getSynth()) {
    auto& controls = parent_gui_->getSynth()->getControls();
    if (controls.count("nova_harmony_mode"))
      harmony_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_harmony_mode"]->value())), 0, 3);
    if (controls.count("nova_vocoder_mode"))
      vocoder_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_vocoder_mode"]->value())), 0, 3);
    if (controls.count("nova_pitch_note_mask"))
      pitch_note_mask_ = static_cast<int>(std::lround(controls["nova_pitch_note_mask"]->value())) & 0x0FFF;
    if (controls.count("nova_stutter_clean"))
      stutter_clean_ = controls["nova_stutter_clean"]->value() >= 0.5f;
  }
  SynthSection::reset();
  card1_active_ = computeCard1Active();
  card2_active_ = computeCard2Active();
  card3_active_ = computeCard3Active();
  refreshKeyAndSnapshotPills();
  updateHarmonySelect();
  updateVocoderSelect();
  updateStutterSelect();
  updateMorphButton();
  updateCard3FlipVisibility();
  updatePumpRateSelect();
  updateRoleAndBypassButtons();
  updateEqBandVisibility();
}

void NovaFxConsole::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_harmony_mode"))
    harmony_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_harmony_mode"]->value())), 0, 3);
  if (controls.count("nova_vocoder_mode"))
    vocoder_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_vocoder_mode"]->value())), 0, 3);
  if (controls.count("nova_stutter_mode"))
    stutter_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_stutter_mode"]->value())), 0, kNumStutterModes - 1);
  if (controls.count("nova_stutter_clean"))
    stutter_clean_ = controls["nova_stutter_clean"]->value() >= 0.5f;
  if (controls.count("nova_flip_bars"))
    flip_bars_idx_ = std::clamp(static_cast<int>(std::lround(controls["nova_flip_bars"]->value())), 0, 2);
  if (controls.count("nova_flip_mask"))
    flip_mask_ = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(controls["nova_flip_mask"]->value())), 0, 65535));
  if (controls.count("nova_pump_rate"))
    pump_rate_ = std::clamp(static_cast<int>(std::lround(controls["nova_pump_rate"]->value())), 0, 4);
  if (controls.count("nova_bus_role"))
    bus_role_ = std::clamp(static_cast<int>(std::lround(controls["nova_bus_role"]->value())), 0, 2);
  if (controls.count("nova_morph_source"))
    morph_source_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_source"]->value())), 0, 3);
  if (controls.count("nova_morph_direction"))
    morph_dir_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_direction"]->value())), 0, 1);
  if (controls.count("nova_morph_resolution"))
    morph_res_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_resolution"]->value())), 0, 1);
  if (controls.count("nova_key_root"))
    key_root_ = ((static_cast<int>(std::lround(controls["nova_key_root"]->value())) % 12) + 12) % 12;
  if (controls.count("nova_key_scale"))
    key_scale_ = std::clamp(static_cast<int>(std::lround(controls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1);
  if (controls.count("nova_pitch_note_mask"))
    pitch_note_mask_ = static_cast<int>(std::lround(controls["nova_pitch_note_mask"]->value())) & 0x0FFF;
  if (controls.count("bypass"))
    bypassed_ = controls["bypass"]->value() >= 0.5f;

  card1_active_ = computeCard1Active();
  card2_active_ = computeCard2Active();
  card3_active_ = computeCard3Active();

  bool eq_active = eq_on_->getToggleState();
  eq_response_->setActive(eq_active);
  eq_response_->setHighPass(eq_low_mode_->getToggleState());
  eq_response_->setNotch(eq_band_mode_->getToggleState());
  eq_response_->setLowPass(eq_high_mode_->getToggleState());
  setEqGainActive();

  updateHarmonySelect();
  updateVocoderSelect();
  updateStutterSelect();
  updateMorphButton();
  updateCard3FlipVisibility();
  updatePumpRateSelect();
  updateRoleAndBypassButtons();
  refreshKeyAndSnapshotPills();
}

void NovaFxConsole::lowBandSelected() {
  eq_band_selector_->setValue(0.0, dontSendNotification);
  eq_band_selector_->redoImage();
  eq_response_->setSelectedBand(0);
  updateEqBandVisibility();
}

void NovaFxConsole::midBandSelected() {
  eq_band_selector_->setValue(1.0, dontSendNotification);
  eq_band_selector_->redoImage();
  eq_response_->setSelectedBand(1);
  updateEqBandVisibility();
}

void NovaFxConsole::highBandSelected() {
  eq_band_selector_->setValue(2.0, dontSendNotification);
  eq_band_selector_->redoImage();
  eq_response_->setSelectedBand(2);
  updateEqBandVisibility();
}

void NovaFxConsole::updateEqBandVisibility() {
  int band = static_cast<int>(std::lround(eq_band_selector_->getValue()));
  bool low = (band == 0);
  bool mid = (band == 1);
  bool high = (band == 2);

  eq_low_cutoff_->setVisible(low);
  eq_low_resonance_->setVisible(low);
  eq_low_gain_->setVisible(low);

  eq_band_cutoff_->setVisible(mid);
  eq_band_resonance_->setVisible(mid);
  eq_band_gain_->setVisible(mid);

  eq_high_cutoff_->setVisible(high);
  eq_high_resonance_->setVisible(high);
  eq_high_gain_->setVisible(high);

  setEqGainActive();
}

void NovaFxConsole::setEqGainActive() {
  bool eq_active = eq_on_->getToggleState();
  eq_response_->setActive(eq_active);
  eq_low_gain_->setActive(eq_active && !eq_low_mode_->getToggleState());
  eq_band_gain_->setActive(eq_active && !eq_band_mode_->getToggleState());
  eq_high_gain_->setActive(eq_active && !eq_high_mode_->getToggleState());
}

void NovaFxConsole::ensureEqEnabledOnEdit() {
  if (eq_on_->getToggleState())
    return;
  eq_on_->setToggleState(true, dontSendNotification);
  setEqGainActive();
  if (parent_gui_ && parent_gui_->getSynth()) {
    SynthBase* s = parent_gui_->getSynth();
    s->beginChangeGesture("eq_on");
    s->valueChangedInternal("eq_on", 1.0f);
    s->endChangeGesture("eq_on");
  }
  repaintBackground();
}

void NovaFxConsole::sliderValueChanged(Slider* moved_slider) {
  if (moved_slider == eq_band_selector_.get()) {
    int band = static_cast<int>(std::lround(eq_band_selector_->getValue()));
    if (band == 0)
      lowBandSelected();
    else if (band == 1)
      midBandSelected();
    else
      highBandSelected();
    return;
  }

  if (moved_slider == eq_low_gain_.get() || moved_slider == eq_low_cutoff_.get() || moved_slider == eq_low_resonance_.get() ||
      moved_slider == eq_band_gain_.get() || moved_slider == eq_band_cutoff_.get() || moved_slider == eq_band_resonance_.get() ||
      moved_slider == eq_high_gain_.get() || moved_slider == eq_high_cutoff_.get() || moved_slider == eq_high_resonance_.get()) {
    ensureEqEnabledOnEdit();
  }

  SynthSection::sliderValueChanged(moved_slider);

  if (moved_slider == harmony_mix_.get())
    updateHarmonySelect();
  else if (moved_slider == vocoder_mix_.get())
    updateVocoderSelect();

  bool c1 = computeCard1Active();
  bool c2 = computeCard2Active();
  bool c3 = computeCard3Active();
  if (c1 != card1_active_ || c2 != card2_active_ || c3 != card3_active_) {
    card1_active_ = c1;
    card2_active_ = c2;
    card3_active_ = c3;
    repaintBackground();
  }
}

void NovaFxConsole::buttonClicked(Button* clicked_button) {
  SynthBase* synth = (parent_gui_ && parent_gui_->getSynth()) ? parent_gui_->getSynth() : nullptr;

  if (clicked_button == eq_on_.get()) {
    SynthSection::buttonClicked(clicked_button);
    setEqGainActive();
    repaintBackground();
    return;
  }
  if (clicked_button == eq_low_mode_.get()) {
    bool cur_hp = eq_low_mode_->getToggleState();
    PopupItems options;
    options.addItem(1, "Low Shelf", !cur_hp);
    options.addItem(2, "High Pass Cut", cur_hp);
    Point<int> pos(eq_low_mode_->getX(), eq_low_mode_->getBottom() + 2);
    auto applyLow = [this](bool hp, bool gesture) {
      ensureEqEnabledOnEdit();
      eq_low_mode_->setToggleState(hp, dontSendNotification);
      eq_response_->setHighPass(hp);
      lowBandSelected();
      setEqGainActive();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        if (gesture) s->beginChangeGesture("eq_low_mode");
        s->valueChangedInternal("eq_low_mode", hp ? 1.0f : 0.0f);
        if (gesture) s->endChangeGesture("eq_low_mode");
      }
    };
    showPopupSelector(this, pos, options,
                      [applyLow](int sel) { if (sel == 1 || sel == 2) applyLow(sel == 2, true); },
                      [this, cur_hp, applyLow]() { if (eq_low_mode_->getToggleState() != cur_hp) applyLow(cur_hp, false); },
                      [this, applyLow](int sel) { if ((sel == 1 || sel == 2) && eq_low_mode_->getToggleState() != (sel == 2)) applyLow(sel == 2, false); });
    return;
  }
  if (clicked_button == eq_band_mode_.get()) {
    bool cur_notch = eq_band_mode_->getToggleState();
    PopupItems options;
    options.addItem(1, "Bell Peak", !cur_notch);
    options.addItem(2, "Notch Cut", cur_notch);
    Point<int> pos(eq_band_mode_->getX(), eq_band_mode_->getBottom() + 2);
    auto applyBand = [this](bool notch, bool gesture) {
      ensureEqEnabledOnEdit();
      eq_band_mode_->setToggleState(notch, dontSendNotification);
      eq_response_->setNotch(notch);
      midBandSelected();
      setEqGainActive();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        if (gesture) s->beginChangeGesture("eq_band_mode");
        s->valueChangedInternal("eq_band_mode", notch ? 1.0f : 0.0f);
        if (gesture) s->endChangeGesture("eq_band_mode");
      }
    };
    showPopupSelector(this, pos, options,
                      [applyBand](int sel) { if (sel == 1 || sel == 2) applyBand(sel == 2, true); },
                      [this, cur_notch, applyBand]() { if (eq_band_mode_->getToggleState() != cur_notch) applyBand(cur_notch, false); },
                      [this, applyBand](int sel) { if ((sel == 1 || sel == 2) && eq_band_mode_->getToggleState() != (sel == 2)) applyBand(sel == 2, false); });
    return;
  }
  if (clicked_button == eq_high_mode_.get()) {
    bool cur_lp = eq_high_mode_->getToggleState();
    PopupItems options;
    options.addItem(1, "High Shelf", !cur_lp);
    options.addItem(2, "Low Pass Cut", cur_lp);
    Point<int> pos(eq_high_mode_->getX(), eq_high_mode_->getBottom() + 2);
    auto applyHigh = [this](bool lp, bool gesture) {
      ensureEqEnabledOnEdit();
      eq_high_mode_->setToggleState(lp, dontSendNotification);
      eq_response_->setLowPass(lp);
      highBandSelected();
      setEqGainActive();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        if (gesture) s->beginChangeGesture("eq_high_mode");
        s->valueChangedInternal("eq_high_mode", lp ? 1.0f : 0.0f);
        if (gesture) s->endChangeGesture("eq_high_mode");
      }
    };
    showPopupSelector(this, pos, options,
                      [applyHigh](int sel) { if (sel == 1 || sel == 2) applyHigh(sel == 2, true); },
                      [this, cur_lp, applyHigh]() { if (eq_high_mode_->getToggleState() != cur_lp) applyHigh(cur_lp, false); },
                      [this, applyHigh](int sel) { if ((sel == 1 || sel == 2) && eq_high_mode_->getToggleState() != (sel == 2)) applyHigh(sel == 2, false); });
    return;
  }

  if (clicked_button == harmony_select_btn_.get()) {
    static const char* kHarmonyMenu[kNumHarmonyModes] = {
      "Diatonic 3rd",
      "3rd + 5th Triad",
      "Octave Double",
      "4-Voice Choir"
    };
    PopupItems options;
    for (int i = 0; i < kNumHarmonyModes; ++i)
      options.addItem(i + 1, kHarmonyMenu[i], i == harmony_mode_);
    Point<int> pos(harmony_select_btn_->getX(), harmony_select_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > kNumHarmonyModes)
        return;
      harmony_mode_ = selection - 1;
      updateHarmonySelect();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_harmony_mode");
        s->valueChangedInternal("nova_harmony_mode", static_cast<vital::mono_float>(harmony_mode_));
        s->endChangeGesture("nova_harmony_mode");
      }
    });
    harmony_select_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == vocoder_select_btn_.get()) {
    static const char* kVocoderMenu[kNumVocoderModes] = {
      "Smart Chord (MIDI / Key)",
      "Talkbox Saw",
      "Supersaw 5ths",
      "Air Whisper"
    };
    PopupItems options;
    for (int i = 0; i < kNumVocoderModes; ++i)
      options.addItem(i + 1, kVocoderMenu[i], i == vocoder_mode_);
    Point<int> pos(vocoder_select_btn_->getX(), vocoder_select_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > kNumVocoderModes)
        return;
      vocoder_mode_ = selection - 1;
      updateVocoderSelect();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_vocoder_mode");
        s->valueChangedInternal("nova_vocoder_mode", static_cast<vital::mono_float>(vocoder_mode_));
        s->endChangeGesture("nova_vocoder_mode");
      }
    });
    vocoder_select_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == stutter_select_btn_.get()) {
    static const char* kStutterMenu[kNumStutterModes] = {
      "Off",
      "1/16 Warp Stutter",
      "1/32 Fast Roll",
      "Triplet Roll",
      "Reverse Throw",
      "Tape Stop",
      "Beat Flip (16-Step)",
      "1/8 Warp Stutter"
    };
    PopupItems options;
    for (int i = 0; i < kNumStutterModes; ++i)
      options.addItem(i + 1, kStutterMenu[i], i == stutter_mode_);
    options.addItem(9, stutter_clean_ ? "[x] Clean Stereo (Full-Range)" : "[ ] Clean Stereo (Full-Range)", stutter_clean_);
    Point<int> pos(stutter_select_btn_->getX(), stutter_select_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection == 9) {
        stutter_clean_ = !stutter_clean_;
        updateStutterSelect();
        if (parent_gui_ && parent_gui_->getSynth()) {
          SynthBase* s = parent_gui_->getSynth();
          s->beginChangeGesture("nova_stutter_clean");
          s->valueChangedInternal("nova_stutter_clean", stutter_clean_ ? 1.0f : 0.0f);
          s->endChangeGesture("nova_stutter_clean");
        }
        return;
      }
      if (selection < 1 || selection > kNumStutterModes)
        return;
      stutter_mode_ = selection - 1;
      updateStutterSelect();
      updateCard3FlipVisibility();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_stutter_mode");
        s->valueChangedInternal("nova_stutter_mode", static_cast<vital::mono_float>(stutter_mode_));
        s->endChangeGesture("nova_stutter_mode");
      }
      card3_active_ = computeCard3Active();
      repaintBackground();
    });
    stutter_select_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == flip_toggle_btn_.get()) {
    bool is_flip = (stutter_mode_ == vital::NovaStudioFxProcessor::kModeBeatFlip);
    stutter_mode_ = is_flip ? 0 : vital::NovaStudioFxProcessor::kModeBeatFlip;
    updateStutterSelect();
    updateCard3FlipVisibility();
    if (synth) {
      synth->beginChangeGesture("nova_stutter_mode");
      synth->valueChangedInternal("nova_stutter_mode", static_cast<vital::mono_float>(stutter_mode_));
      synth->endChangeGesture("nova_stutter_mode");
    }
    repaintBackground();
    return;
  }

  if (clicked_button == pump_rate_select_btn_.get()) {
    static const char* kPumpMenu[kNumPumpRates] = {
      "1/4 Note Pump",
      "1/2 Note Pump",
      "1 Bar Pump",
      "1/8 Note Pump",
      "Kick Sidechain (SHM / Aux)"
    };
    PopupItems options;
    for (int i = 0; i < kNumPumpRates; ++i)
      options.addItem(i + 1, kPumpMenu[i], i == pump_rate_);
    Point<int> pos(pump_rate_select_btn_->getX(), pump_rate_select_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > kNumPumpRates)
        return;
      pump_rate_ = selection - 1;
      updatePumpRateSelect();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_pump_rate");
        s->valueChangedInternal("nova_pump_rate", static_cast<vital::mono_float>(pump_rate_));
        s->endChangeGesture("nova_pump_rate");
      }
    });
    pump_rate_select_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == chain_fx_btn_.get()) {
    chain_fx_btn_->setToggleState(false, dontSendNotification);
    for (Listener* listener : listeners_)
      listener->fxConsoleChainRequested();
    return;
  }

  if (clicked_button == morph_mode_btn_.get()) {
    static const char* kFxMorphMenu[5] = {
      "Off",
      "Sidechain Live 512 (A>B)",
      "Sidechain Silky 2048 (A>B)",
      "Sidechain Swap (B>A)",
      "Spectral Freeze Capture"
    };
    int cur = 1;
    if (morph_source_ == 1 && morph_dir_ == 0 && morph_res_ == 0) cur = 2;
    else if (morph_source_ == 1 && morph_dir_ == 0 && morph_res_ == 1) cur = 3;
    else if (morph_source_ == 1 && morph_dir_ == 1) cur = 4;
    else if (morph_source_ == 3) cur = 5;

    PopupItems options;
    for (int i = 0; i < 5; ++i)
      options.addItem(i + 1, kFxMorphMenu[i], (i + 1) == cur);
    Point<int> pos(morph_mode_btn_->getX(), morph_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 5)
        return;
      int src = 0, dir = 0, res = 0;
      if (selection == 2) { src = 1; dir = 0; res = 0; }
      else if (selection == 3) { src = 1; dir = 0; res = 1; }
      else if (selection == 4) { src = 1; dir = 1; res = 0; }
      else if (selection == 5) { src = 3; dir = 0; res = 1; }
      morph_source_ = src;
      morph_dir_ = dir;
      morph_res_ = res;
      updateMorphButton();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_morph_source");
        s->valueChangedInternal("nova_morph_source", static_cast<vital::mono_float>(src));
        s->endChangeGesture("nova_morph_source");
        s->beginChangeGesture("nova_morph_direction");
        s->valueChangedInternal("nova_morph_direction", static_cast<vital::mono_float>(dir));
        s->endChangeGesture("nova_morph_direction");
        s->beginChangeGesture("nova_morph_resolution");
        s->valueChangedInternal("nova_morph_resolution", static_cast<vital::mono_float>(res));
        s->endChangeGesture("nova_morph_resolution");
        if (src == 3 && s->getEngine() && s->getEngine()->getNovaSpectralMorph())
          s->getEngine()->getNovaSpectralMorph()->triggerFreezeCapture();
      }
      card3_active_ = computeCard3Active();
      repaintBackground();
    });
    morph_mode_btn_->setToggleState(morph_source_ > 0, dontSendNotification);
    return;
  }

  if (clicked_button == dry_ab_btn_.get()) {
    bypassed_ = !bypassed_;
    updateRoleAndBypassButtons();
    if (synth) {
      synth->beginChangeGesture("bypass");
      synth->valueChangedInternal("bypass", bypassed_ ? 1.0f : 0.0f);
      synth->endChangeGesture("bypass");
    }
    repaintBackground();
    return;
  }

  if (clicked_button == bus_role_btn_.get()) {
    static const char* kRoleMenu[3] = {
      "Auto / Sidechain Receiver",
      "Vocal Pocket Source (SHM)",
      "Kick Trigger Source (SHM)"
    };
    PopupItems options;
    for (int i = 0; i < 3; ++i)
      options.addItem(i + 1, kRoleMenu[i], bus_role_ == i);
    Point<int> pos(bus_role_btn_->getX(), bus_role_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 3)
        return;
      bus_role_ = selection - 1;
      updateRoleAndBypassButtons();
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->beginChangeGesture("nova_bus_role");
        s->valueChangedInternal("nova_bus_role", static_cast<vital::mono_float>(bus_role_));
        s->endChangeGesture("nova_bus_role");
      }
    });
    bus_role_btn_->setToggleState(bus_role_ > 0, dontSendNotification);
    return;
  }

  if (clicked_button == key_pill_btn_.get()) {
    PopupItems root_items;
    for (int r = 0; r < 12; ++r) {
      PopupItems scale_sub;
      for (int sc = 0; sc < nova_key::kNumScales; ++sc) {
        int id = 100 + r * 16 + sc;
        scale_sub.addItem(id, nova_key::scaleDisplayName(sc), r == key_root_ && sc == key_scale_);
      }
      scale_sub.name = nova_key::rootName(r);
      scale_sub.selected = (r == key_root_);
      root_items.addItem(scale_sub);
    }
    Point<int> pos(key_pill_btn_->getX(), key_pill_btn_->getBottom() + 2);
    showDualPopupSelector(this, pos, static_cast<int>(250 * size_ratio_), root_items, [this](int selection) {
      if (selection < 100)
        return;
      int code = selection - 100;
      key_root_ = std::clamp(code / 16, 0, 11);
      key_scale_ = std::clamp(code % 16, 0, nova_key::kNumScales - 1);
      pitch_note_mask_ = 0; // reset custom 12-note override when selecting a preset Key/Scale
      if (parent_gui_ && parent_gui_->getSynth()) {
        SynthBase* s = parent_gui_->getSynth();
        s->valueChangedInternal("nova_key_root", static_cast<vital::mono_float>(key_root_));
        s->valueChangedInternal("nova_key_scale", static_cast<vital::mono_float>(key_scale_));
        s->valueChangedInternal("nova_pitch_note_mask", 0.0f);
        nova_key::writeSessionContextAtomic(key_root_, key_scale_, "nova-fx-console");
      }
      refreshKeyAndSnapshotPills();
      if (parent_gui_)
        parent_gui_->updateFullGui();
    });
    key_pill_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  SynthSection::buttonClicked(clicked_button);
}

void NovaFxConsole::updateHarmonySelect() {
  static const char* kHarmonyShort[kNumHarmonyModes] = { "HARM: 3RD", "HARM: 3+5", "HARM: OCT", "HARM: CHOIR" };
  int idx = std::clamp(harmony_mode_, 0, kNumHarmonyModes - 1);
  bool engaged = harmony_mix_ && harmony_mix_->getValue() > 0.01;
  harmony_select_btn_->setText(kHarmonyShort[idx]);
  harmony_select_btn_->setUiButton(false);
  harmony_select_btn_->setColour(Skin::kUiButton, engaged ? Colour(0xff142c33) : Colour(0xff181b21));
  harmony_select_btn_->setColour(Skin::kUiButtonHover, engaged ? Colour(0xff1d3d47) : Colour(0xff252a33));
  harmony_select_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff101318));
  harmony_select_btn_->setColour(Skin::kUiButtonText, engaged ? Colour(0xff64d2ff) : Colour(0xffd2d7e0));
  harmony_select_btn_->setToggleState(false, dontSendNotification);
  harmony_select_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::updateVocoderSelect() {
  static const char* kVocoderShort[kNumVocoderModes] = { "VOC: CHORD", "VOC: TALK", "VOC: SAW5", "VOC: WHISP" };
  int idx = std::clamp(vocoder_mode_, 0, kNumVocoderModes - 1);
  bool engaged = vocoder_mix_ && vocoder_mix_->getValue() > 0.01;
  vocoder_select_btn_->setText(kVocoderShort[idx]);
  vocoder_select_btn_->setUiButton(false);
  vocoder_select_btn_->setColour(Skin::kUiButton, engaged ? Colour(0xff23193b) : Colour(0xff181b21));
  vocoder_select_btn_->setColour(Skin::kUiButtonHover, engaged ? Colour(0xff312352) : Colour(0xff252a33));
  vocoder_select_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff101318));
  vocoder_select_btn_->setColour(Skin::kUiButtonText, engaged ? Colour(0xffc084fc) : Colour(0xffd2d7e0));
  vocoder_select_btn_->setToggleState(false, dontSendNotification);
  vocoder_select_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::updateStutterSelect() {
  static const char* kStutShort[kNumStutterModes] = {
    "STUTTER: OFF", "STUTTER: 1/16", "STUTTER: 1/32", "STUTTER: ROLL",
    "STUTTER: REV", "STUTTER: STOP", "STUTTER: FLIP", "STUTTER: 1/8"
  };
  int idx = std::clamp(stutter_mode_, 0, kNumStutterModes - 1);
  bool active = (idx > 0);
  bool is_flip = (idx == vital::NovaStudioFxProcessor::kModeBeatFlip);

  String stut_lbl(kStutShort[idx]);
  if (stutter_clean_ && (idx == 1 || idx == 2 || idx == 7))
    stut_lbl += " CLN";
  stutter_select_btn_->setText(stut_lbl);
  stutter_select_btn_->setUiButton(false);
  if (active) {
    Colour bg = is_flip ? Colour(0xff143023) : Colour(0xff332612);
    Colour fg = is_flip ? Colour(0xff30d158) : Colour(0xffffb340);
    stutter_select_btn_->setColour(Skin::kUiButton, bg);
    stutter_select_btn_->setColour(Skin::kUiButtonHover, bg.brighter(0.18f));
    stutter_select_btn_->setColour(Skin::kUiButtonText, fg);
  }
  else {
    stutter_select_btn_->setColour(Skin::kUiButton, Colour(0xff181b21));
    stutter_select_btn_->setColour(Skin::kUiButtonHover, Colour(0xff252a33));
    stutter_select_btn_->setColour(Skin::kUiButtonText, Colour(0xffcfd5df));
  }
  stutter_select_btn_->setToggleState(false, dontSendNotification);
  stutter_select_btn_->getGlComponent()->setColors();

  flip_toggle_btn_->setText(is_flip ? "FLIP ON" : "BEAT FLIP");
  flip_toggle_btn_->setUiButton(is_flip);
  if (is_flip) {
    flip_toggle_btn_->setColour(Skin::kUiActionButton, Colour(0xff30d158));
    flip_toggle_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff4ce072));
    flip_toggle_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    flip_toggle_btn_->setColour(Skin::kUiButton, Colour(0xff181b21));
    flip_toggle_btn_->setColour(Skin::kUiButtonHover, Colour(0xff252a33));
    flip_toggle_btn_->setColour(Skin::kUiButtonText, Colour(0xff9aa1ab));
  }
  flip_toggle_btn_->setToggleState(is_flip, dontSendNotification);
  flip_toggle_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::updateMorphButton() {
  String lbl = "MORPH";
  if (morph_source_ == 1)
    lbl = (morph_dir_ >= 1) ? "SC B>A" : (morph_res_ >= 1 ? "SC 2K" : "SC 512");
  else if (morph_source_ == 2)
    lbl = "SMP";
  else if (morph_source_ == 3)
    lbl = "FRZ";
  morph_mode_btn_->setText(lbl);
  bool active = (morph_source_ > 0);
  morph_mode_btn_->setUiButton(active);
  if (active) {
    Colour ac = (morph_source_ == 3) ? Colour(0xffa855f7) : Colour(0xff00e5ff);
    morph_mode_btn_->setColour(Skin::kUiActionButton, ac);
    morph_mode_btn_->setColour(Skin::kUiActionButtonHover, ac.brighter(0.15f));
    morph_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    morph_mode_btn_->setColour(Skin::kUiButton, Colour(0xff15171b));
    morph_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff252932));
    morph_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  morph_mode_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::updateCard3FlipVisibility() {
  bool flip = (stutter_mode_ == vital::NovaStudioFxProcessor::kModeBeatFlip);
  space_well_->setVisible(!flip);
  flip_pad_well_->setVisible(flip);
  shimmer_mix_->setVisible(!flip);
  granular_mix_->setVisible(!flip);
  fx_duck_->setVisible(!flip);
  flip_random_->setVisible(flip);
  flip_swing_->setVisible(flip);
  flip_choke_->setVisible(flip);
  if (flip) {
    flip_pad_well_->updateState(flip_mask_, static_cast<float>(flip_random_->getValue()),
                                flip_bars_idx_, 0, 0);
  }
}

void NovaFxConsole::updatePumpRateSelect() {
  static const char* kRateShort[kNumPumpRates] = {
    "PUMP RATE: 1/4 Note",
    "PUMP RATE: 1/2 Note",
    "PUMP RATE: 1 Bar",
    "PUMP RATE: 1/8 Note",
    "PUMP RATE: Kick SC"
  };
  int idx = std::clamp(pump_rate_, 0, kNumPumpRates - 1);
  bool is_kick = (idx == 4);
  pump_rate_select_btn_->setText(kRateShort[idx]);
  pump_rate_select_btn_->setUiButton(false);
  pump_rate_select_btn_->setColour(Skin::kUiButton, is_kick ? Colour(0xff143023) : Colour(0xff181b21));
  pump_rate_select_btn_->setColour(Skin::kUiButtonHover, is_kick ? Colour(0xff1d4230) : Colour(0xff252a33));
  pump_rate_select_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff101318));
  pump_rate_select_btn_->setColour(Skin::kUiButtonText, is_kick ? Colour(0xff30d158) : Colour(0xffd8dee9));
  pump_rate_select_btn_->setToggleState(false, dontSendNotification);
  pump_rate_select_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::updateRoleAndBypassButtons() {
  static const char* kRoleShort[3] = { "AUTO", "VOX", "KICK" };
  int r = std::clamp(bus_role_, 0, 2);
  bus_role_btn_->setText(kRoleShort[r]);
  bus_role_btn_->setUiButton(r > 0);
  if (r > 0) {
    Colour rc = (r == 1) ? Colour(0xff00e5ff) : Colour(0xff30d158);
    bus_role_btn_->setColour(Skin::kUiActionButton, rc);
    bus_role_btn_->setColour(Skin::kUiActionButtonHover, rc.brighter(0.15f));
    bus_role_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    bus_role_btn_->setColour(Skin::kUiButton, Colour(0xff15171b));
    bus_role_btn_->setColour(Skin::kUiButtonHover, Colour(0xff252932));
    bus_role_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  bus_role_btn_->setToggleState(r > 0, dontSendNotification);
  bus_role_btn_->getGlComponent()->setColors();

  dry_ab_btn_->setText(bypassed_ ? "DRY ON" : "DRY A/B");
  dry_ab_btn_->setUiButton(bypassed_);
  if (bypassed_) {
    dry_ab_btn_->setColour(Skin::kUiActionButton, Colour(0xffffb340));
    dry_ab_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xffffca70));
    dry_ab_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    dry_ab_btn_->setColour(Skin::kUiButton, Colour(0xff15171b));
    dry_ab_btn_->setColour(Skin::kUiButtonHover, Colour(0xff252932));
    dry_ab_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  dry_ab_btn_->setToggleState(bypassed_, dontSendNotification);
  dry_ab_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::refreshKeyAndSnapshotPills() {
  if (parent_gui_ && parent_gui_->getSynth()) {
    auto& ctrls = parent_gui_->getSynth()->getControls();
    if (ctrls.count("nova_key_root"))
      key_root_ = ((static_cast<int>(std::lround(ctrls["nova_key_root"]->value())) % 12) + 12) % 12;
    if (ctrls.count("nova_key_scale"))
      key_scale_ = std::clamp(static_cast<int>(std::lround(ctrls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1);
  }
  String kstr = NovaType::ascii(String(nova_key::rootName(key_root_)) + " " + String(nova_key::scaleShortName(key_scale_)));
  key_pill_btn_->setText(kstr);
  key_pill_btn_->setToggleState(false, dontSendNotification);
  key_pill_btn_->getGlComponent()->setColors();
}

void NovaFxConsole::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  if (parent_gui_ && parent_gui_->getSynth()) {
    SynthBase* synth = parent_gui_->getSynth();
    if (synth->getEngine()) {
      int os = synth->getEngine()->getOversamplingAmount();
      if (os >= 1)
        spectrogram_->setOversampleAmount(os);
    }

    const vital::NovaFxTelemetry& tel = synth->getFxTelemetry();
    float pump_db = tel.pump_gain_db.load(std::memory_order_relaxed);
    float sc_low = tel.sc_low_gr_db.load(std::memory_order_relaxed);
    float vox_pkt = tel.vox_pocket_gr_db.load(std::memory_order_relaxed);
    float combined_gr = std::min(pump_db, -std::max(sc_low, vox_pkt));

    pump_scope_->pushTelemetrySample(bypassed_ ? 0.0f : combined_gr);
    Colour scope_col = bypassed_ ? Colour(0xff5c6169) : Colour(0xff00e5ff);
    pump_scope_->setColor(scope_col);
    pump_scope_->setFillColors(scope_col.withAlpha(0.05f), scope_col.withAlpha(0.24f));

    // Throttle CPU-side 2D text/meter texture updates to ~30 Hz (and 0 redraws when unchanged!)
    // Any JUCE component/background mutations are marshalled to the message thread (never on GL thread).
    if ((++telemetry_frame_div_ & 1) == 0) {
      int tel_vmode = std::clamp(static_cast<int>(tel.vocoder_mode.load(std::memory_order_relaxed)), 0, 3);
      auto& ctrls_tel = synth->getControls();
      int live_kr = ctrls_tel.count("nova_key_root")
                        ? (((static_cast<int>(std::lround(ctrls_tel["nova_key_root"]->value())) % 12) + 12) % 12)
                        : key_root_;
      int live_ks = ctrls_tel.count("nova_key_scale")
                        ? std::clamp(static_cast<int>(std::lround(ctrls_tel["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1)
                        : key_scale_;
      if (ctrls_tel.count("nova_pitch_note_mask"))
        pitch_note_mask_ = static_cast<int>(std::lround(ctrls_tel["nova_pitch_note_mask"]->value())) & 0x0FFF;

      int live_mode = ctrls_tel.count("nova_stutter_mode")
                          ? std::clamp(static_cast<int>(std::lround(ctrls_tel["nova_stutter_mode"]->value())), 0, kNumStutterModes - 1)
                          : stutter_mode_;
      bool live_clean = ctrls_tel.count("nova_stutter_clean")
                            ? (ctrls_tel["nova_stutter_clean"]->value() >= 0.5f)
                            : stutter_clean_;
      bool need_ui_sync = (tel_vmode != vocoder_mode_) ||
                          (live_mode != stutter_mode_) ||
                          (live_clean != stutter_clean_) ||
                          (live_kr != key_root_) ||
                          (live_ks != key_scale_);
      if (need_ui_sync) {
        Component::SafePointer<NovaFxConsole> safe(this);
        MessageManager::callAsync([safe, tel_vmode, live_mode, live_clean, live_kr, live_ks]() {
          NovaFxConsole* p = safe.getComponent();
          if (p == nullptr)
            return;
          if (tel_vmode != p->vocoder_mode_) {
            p->vocoder_mode_ = tel_vmode;
            p->updateVocoderSelect();
          }
          if (live_kr != p->key_root_ || live_ks != p->key_scale_) {
            p->key_root_ = live_kr;
            p->key_scale_ = live_ks;
            p->refreshKeyAndSnapshotPills();
          }
          bool mode_changed = (live_mode != p->stutter_mode_);
          bool clean_changed = (live_clean != p->stutter_clean_);
          if (mode_changed || clean_changed) {
            p->stutter_mode_ = live_mode;
            p->stutter_clean_ = live_clean;
            p->updateStutterSelect();
            if (mode_changed) {
              p->updateCard3FlipVisibility();
              p->card3_active_ = p->computeCard3Active();
              p->repaintBackground();
            }
          }
        });
      }

      pitch_well_->updateFromTelemetry(
          tel.pitch_detected_midi.load(std::memory_order_relaxed),
          tel.pitch_target_midi.load(std::memory_order_relaxed),
          tel.pitch_raw_error_cents.load(std::memory_order_relaxed),
          tel.pitch_error_cents.load(std::memory_order_relaxed),
          tel.harmony_active_voices.load(std::memory_order_relaxed),
          static_cast<float>(pitch_snap_->getValue()),
          live_kr,
          live_ks,
          pitch_note_mask_,
          static_cast<float>(harmony_mix_->getValue()),
          static_cast<float>(vocoder_mix_->getValue()),
          tel_vmode,
          tel.vocoder_midi_held.load(std::memory_order_relaxed));

      dyn_overlay_->updateFromTelemetry(
          tel.expander_gr_db.load(std::memory_order_relaxed),
          tel.mud_gr_db.load(std::memory_order_relaxed),
          tel.deess_gr_db.load(std::memory_order_relaxed));

      uint32_t raw_stut = tel.active_stutter_step.load(std::memory_order_relaxed);
      if (ctrls_tel.count("nova_flip_bars"))
        flip_bars_idx_ = std::clamp(static_cast<int>(std::lround(ctrls_tel["nova_flip_bars"]->value())), 0, 2);
      if (ctrls_tel.count("nova_flip_mask"))
        flip_mask_ = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(ctrls_tel["nova_flip_mask"]->value())), 0, 65535));

      if (stutter_mode_ == vital::NovaStudioFxProcessor::kModeBeatFlip) {
        int play_step = static_cast<int>((raw_stut >> 8) & 0x0Fu);
        int active_slice = static_cast<int>((raw_stut >> 12) & 0x1Fu);
        flip_pad_well_->updateState(flip_mask_, static_cast<float>(flip_random_->getValue()),
                                    flip_bars_idx_, play_step, active_slice);
      }
      else {
        space_well_->updateFromTelemetry(
            static_cast<float>(shimmer_mix_->getValue()),
            static_cast<float>(granular_mix_->getValue()),
            tel.fx_duck_gr_db.load(std::memory_order_relaxed),
            raw_stut,
            static_cast<float>(tape_warmth_->getValue()),
            static_cast<float>(air_exciter_->getValue()),
            morph_source_,
            static_cast<float>(morph_amount_->getValue()));
      }

      bus_overlay_->updateFromTelemetry(
          tel.in_peak_db.load(std::memory_order_relaxed),
          tel.out_peak_db.load(std::memory_order_relaxed),
          pump_db,
          sc_low,
          vox_pkt,
          tel.soft_clip_gr_db.load(std::memory_order_relaxed),
          tel.sc_source_mode.load(std::memory_order_relaxed),
          bypassed_);
    }
  }

  SynthSection::renderOpenGlComponents(open_gl, animate);
}
