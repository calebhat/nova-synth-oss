/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth (GPLv3): Expandable Logic Quick Sampler Workspace,
 * 1024-Vertex Peak/Zero-Crossing Waveform, Minimap Viewport Bar, On-Slice Piano-Roll
 * Audition Ribbon, and Magnetic Transient Grab Flags (pure 7-bit ASCII).
 */

#include "sample_viewer.h"

#include "fonts.h"
#include "nova_type.h"
#include "skin.h"
#include "synth_gui_interface.h"
#include "synth_section.h"

#include <algorithm>
#include <cmath>

namespace {
  String midiToNoteLabel(int midi) {
    static const char* kNotes[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    int oct = (midi / 12) - 1;
    return String(kNotes[((midi % 12) + 12) % 12]) + String(oct);
  }

  bool isBlackMidiKey(int midi) {
    int pc = ((midi % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
  }
} // namespace

void SampleViewer::SliceMarkerOverlay::paint(Graphics& g) {
  if (sample_ == nullptr)
    return;
  int orig_len = sample_->originalLength();
  int sr = std::max(8000, sample_->sampleRate());
  if (orig_len <= 0 || getWidth() <= 4 || getHeight() <= 4)
    return;

  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  float r = 1.0f;
  if (SynthSection* sec = findParentComponentOfClass<SynthSection>())
    r = std::clamp(sec->getSizeRatio(), 0.52f, 3.0f);
  double span = std::max(1.0 / SampleViewer::kMaxZoom, view_end_ - view_start_);
  bool is_zoomed = span < 0.998;

  int minimap_h = drawer_expanded_ ? std::max(12, static_cast<int>(std::round(SampleViewer::kMinimapHeight * r))) : 0;
  int ribbon_h = (drawer_expanded_ && chop_mode_ > 0)
                     ? std::max(11, static_cast<int>(std::round(SampleViewer::kKeyRibbonHeight * r))) : 0;
  float draw_h = drawer_expanded_
                     ? std::max(16.0f, h - static_cast<float>(minimap_h + ribbon_h))
                     : (is_zoomed ? std::max(12.0f, h - 7.0f * r) : h);

  auto toX = [&](int samp) -> float {
    double norm = static_cast<double>(samp) / static_cast<double>(orig_len);
    return static_cast<float>(((norm - view_start_) / span) * w);
  };

  // Zero-crossing center reference hairline when zoomed in (>= 4x) or in expanded drawer
  if (span <= 0.25 || drawer_expanded_) {
    g.setColour(Colour(drawer_expanded_ ? 0x1affffff : 0x26ffffff));
    g.drawHorizontalLine(static_cast<int>(std::round(draw_h * 0.5f)), 0.0f, w);
  }

  std::vector<vital::Sample::Slice> slices;
  if (chop_mode_ > 0) {
    slices = sample_->getSlices();
    if (slices.empty() || chop_mode_ == 2) {
      int n_grid = slices.empty() ? 16 : std::max(1, static_cast<int>(slices.size()));
      int root = slices.empty() ? 36 : slices.front().midi_note;
      if (slices.empty()) {
        for (int i = 0; i < n_grid; ++i) {
          vital::Sample::Slice sl;
          sl.midi_note = root + i;
          sl.start_sample = static_cast<int>((static_cast<int64_t>(i) * orig_len) / n_grid);
          sl.end_sample = static_cast<int>((static_cast<int64_t>(i + 1) * orig_len) / n_grid);
          slices.push_back(sl);
        }
      }
    }

    // 1. Subtle gold transient tick marks along top edge
    auto transients = sample_->getTransients();
    g.setColour(Colour(0xaaefb020));
    for (int t_samp : transients) {
      float tx = toX(t_samp);
      if (tx >= -1.0f && tx <= w + 1.0f)
        g.drawVerticalLine(static_cast<int>(std::round(tx)), 0.0f, drawer_expanded_ ? 8.0f : 6.0f);
    }

    // 2. Active slice boundaries, selected slice tint, and top grab flags
    Font label_font = NovaType::paramLabel((drawer_expanded_ ? 10.0f : 9.5f) * r);
    g.setFont(label_font);

    float last_label_x = -1000.0f;
    float last_label_right = -1000.0f;
    int hot_idx = -1;

    for (size_t i = 0; i < slices.size(); ++i) {
      const auto& sl = slices[i];
      float x = toX(sl.start_sample);
      float x_end = toX(sl.end_sample);
      if (x_end < -2.0f || x > w + 2.0f)
        continue;

      bool is_hot = (static_cast<int>(i) == hovered_idx_ || static_cast<int>(i) == dragging_idx_);
      bool is_sel = (static_cast<int>(i) == selected_idx_);
      if (is_hot)
        hot_idx = static_cast<int>(i);

      float rx0 = std::max(0.0f, x);
      float rx1 = std::min(w, x_end);
      if (rx1 > rx0) {
        if (sl.reverse) {
          g.setColour(Colour(0x28ffb020));
          g.fillRect(rx0, 0.0f, rx1 - rx0, draw_h);
        }
        else if (drawer_expanded_ && is_sel) {
          g.setColour(Colour(0x1600e5ff));
          g.fillRect(rx0, 0.0f, rx1 - rx0, draw_h);
        }
      }

      if (x >= -2.0f && x <= w + 2.0f) {
        bool flash_emerald = (static_cast<int>(i) == dragging_idx_) && snapped_transient_;
        Colour stem_col = flash_emerald
                              ? Colour(0xff2ee696)
                              : (is_hot ? Colour(0xffffffff)
                                        : (sl.reverse ? Colour(0xd8ffb020)
                                                      : (is_sel ? Colour(0xf000e5ff) : Colour(0xb800e5ff))));

        if (is_hot || flash_emerald) {
          g.setColour(stem_col);
          g.fillRect(x - 1.0f, 0.0f, 2.5f, draw_h);
        }
        else {
          g.setColour(stem_col);
          g.drawVerticalLine(static_cast<int>(std::round(x)), 0.0f, draw_h);
        }

        // Top triangular grab flag
        Path flag;
        float flag_sz = (drawer_expanded_ ? 9.5f : 7.0f) * r;
        flag.addTriangle(x, 0.0f, x + flag_sz, 0.0f, x, flag_sz);
        g.setColour(stem_col);
        g.fillPath(flag);

        // Compact mode draws floating MIDI badges at top; expanded mode uses the dedicated Key Ribbon below!
        if (!drawer_expanded_ && !is_hot) {
          float slice_w = x_end - x;
          bool prefer_next = false;
          if (slice_w < 16.0f && (i + 1) < slices.size()) {
            float next_w = toX(slices[i + 1].end_sample) - toX(slices[i + 1].start_sample);
            if (next_w >= 20.0f)
              prefer_next = true;
          }

          String lbl = midiToNoteLabel(sl.midi_note) + (sl.reverse ? "R" : "");
          float pill_w = std::max(18.0f, std::ceil(label_font.getStringWidthFloat(lbl)) + 6.0f);
          float lx = x + 2.0f;

          if (!prefer_next &&
              lx >= last_label_right + 4.0f &&
              (x - last_label_x) >= 24.0f &&
              (lx + pill_w) <= w - 2.0f) {
            g.setColour(Colour(0xc80b0e14));
            g.fillRoundedRectangle(lx, 7.0f, pill_w, 12.0f, 2.5f);
            g.setColour(sl.reverse ? Colour(0xffffb020) : Colour(0xff00e5ff));
            g.drawText(lbl, static_cast<int>(std::round(lx)), 7, static_cast<int>(std::round(pill_w)), 12,
                       Justification::centred, false);
            last_label_x = x;
            last_label_right = lx + pill_w;
          }
        }
      }
    }

    // Hovered / dragging slice readout pill on top
    if (hot_idx >= 0 && hot_idx < static_cast<int>(slices.size())) {
      const auto& sl = slices[static_cast<size_t>(hot_idx)];
      float x = toX(sl.start_sample);
      if (x >= -2.0f && x <= w + 2.0f) {
        float sec = static_cast<float>(sl.start_sample) / static_cast<float>(sr);
        bool flash_emerald = (hot_idx == dragging_idx_) && snapped_transient_;
        String readout = midiToNoteLabel(sl.midi_note) + (sl.reverse ? " REV" : "")
                       + " | " + String(sec, 2) + "s" + (flash_emerald ? " SNAP" : "");
        int pill_w = std::max(68, static_cast<int>(std::ceil(label_font.getStringWidthFloat(readout))) + 12);
        int pill_x = std::clamp(static_cast<int>(std::round(x)) + 6, 2, std::max(2, getWidth() - pill_w - 2));
        Colour border_c = flash_emerald ? Colour(0xff2ee696) : Colour(0xff00e5ff);
        g.setColour(Colour(0xf00a0b0d));
        g.fillRoundedRectangle(static_cast<float>(pill_x), 8.0f, static_cast<float>(pill_w), 15.0f, 3.5f);
        g.setColour(border_c);
        g.drawRoundedRectangle(static_cast<float>(pill_x), 8.0f, static_cast<float>(pill_w), 15.0f, 3.5f, 1.0f);
        g.setColour(Colour(0xfff2f4f7));
        g.drawText(readout, pill_x + 4, 8, pill_w - 8, 15, Justification::centredLeft, false);
      }
    }
  }

  // 3. Expanded Drawer: On-Slice Piano-Roll Audition Key Ribbon (22px)
  if (drawer_expanded_ && ribbon_h > 0 && !slices.empty()) {
    float ry = draw_h;
    float rh = static_cast<float>(ribbon_h);
    g.setColour(Colour(0xff0d0f13));
    g.fillRect(0.0f, ry, w, rh);
    g.setColour(Colour(0x22ffffff));
    g.drawHorizontalLine(static_cast<int>(std::round(ry)), 0.0f, w);

    Font key_font = NovaType::paramLabel(9.5f * r);
    g.setFont(key_font);

    for (size_t i = 0; i < slices.size(); ++i) {
      const auto& sl = slices[i];
      float x0 = std::max(0.0f, toX(sl.start_sample));
      float x1 = std::min(w, toX(sl.end_sample));
      float kw = x1 - x0;
      if (kw < 3.0f)
        continue;

      bool is_sel = (static_cast<int>(i) == selected_idx_);
      bool is_aud = (static_cast<int>(i) == audition_idx_);
      bool black_key = isBlackMidiKey(sl.midi_note);

      Colour cell_bg = is_aud ? Colour(0xff00b8d4)
                              : (is_sel ? Colour(0x3800e5ff)
                                        : (black_key ? Colour(0xff11141a) : Colour(0xff191d25)));
      g.setColour(cell_bg);
      g.fillRect(x0 + 0.5f, ry + 1.0f, std::max(1.0f, kw - 1.0f), rh - 2.0f);

      if (is_sel || is_aud) {
        g.setColour(Colour(0xff00e5ff));
        g.drawRect(x0 + 0.5f, ry + 1.0f, std::max(1.0f, kw - 1.0f), rh - 2.0f, 1.0f);
      }
      else {
        g.setColour(Colour(0x24ffffff));
        g.drawVerticalLine(static_cast<int>(std::round(x0)), ry + 1.0f, ry + rh - 1.0f);
      }

      if (kw >= 18.0f) {
        String note_lbl = midiToNoteLabel(sl.midi_note);
        String txt = (kw >= 36.0f) ? ("> " + note_lbl + (sl.reverse ? " R" : "")) : note_lbl;
        g.setColour(is_aud ? Colour(0xff0a0b0d)
                           : (sl.reverse ? Colour(0xffffb340)
                                         : (is_sel ? Colour(0xfff2f4f7) : Colour(0xffb4bac4))));
        g.drawText(txt, static_cast<int>(std::round(x0)) + 2, static_cast<int>(std::round(ry)),
                   std::max(4, static_cast<int>(std::round(kw)) - 4), ribbon_h,
                   Justification::centred, false);
      }
    }
  }

  // 4. Expanded Drawer: Full-Sample Minimap Overview & Zoom/Pan Viewport Bar (24px)
  if (drawer_expanded_ && minimap_h > 0) {
    float my = h - static_cast<float>(minimap_h);
    float mh = static_cast<float>(minimap_h);
    g.setColour(Colour(0xff0a0b0d));
    g.fillRect(0.0f, my, w, mh);
    g.setColour(Colour(0x26ffffff));
    g.drawHorizontalLine(static_cast<int>(std::round(my)), 0.0f, w);

    // 160-column peak mini-waveform across the entire sample
    const vital::mono_float* buf = sample_->buffer();
    if (buf != nullptr && orig_len > 4) {
      int bins = std::clamp(static_cast<int>(w / 3.0f), 48, 220);
      float bin_w = w / static_cast<float>(bins);
      float cy = my + mh * 0.5f;
      float half_amp = (mh - 6.0f) * 0.5f;
      g.setColour(Colour(0x558e939b));
      for (int b = 0; b < bins; ++b) {
        int s0 = static_cast<int>((static_cast<int64_t>(b) * orig_len) / bins);
        int s1 = std::max(s0 + 1, static_cast<int>((static_cast<int64_t>(b + 1) * orig_len) / bins));
        int step = std::max(1, (s1 - s0) / 24);
        float pk = 0.0f;
        for (int s = s0; s < s1; s += step)
          pk = std::max(pk, std::min(1.0f, std::abs(buf[s])));
        float bh = std::max(1.0f, pk * half_amp);
        g.fillRect(static_cast<float>(b) * bin_w, cy - bh, std::max(1.0f, bin_w - 0.8f), bh * 2.0f);
      }
    }

    // Mini slice ticks inside minimap
    if (chop_mode_ > 0 && !slices.empty()) {
      g.setColour(Colour(0x5500e5ff));
      for (const auto& sl : slices) {
        float mx = static_cast<float>(static_cast<double>(sl.start_sample) / static_cast<double>(orig_len)) * w;
        g.drawVerticalLine(static_cast<int>(std::round(mx)), my + 2.0f, my + mh - 2.0f);
      }
    }

    // Glowing viewport window box + left/right resize handles
    float vx = static_cast<float>(view_start_ * w);
    float vw = std::max(16.0f, static_cast<float>(span * w));
    if (vx + vw > w)
      vx = w - vw;
    Rectangle<float> vrect(vx, my + 2.0f, vw, mh - 4.0f);
    g.setColour(Colour(0x1f00e5ff));
    g.fillRoundedRectangle(vrect, 3.0f);
    g.setColour(Colour(0xd800e5ff));
    g.drawRoundedRectangle(vrect, 3.0f, 1.2f);
    // Left & right edge resize grip bars
    g.fillRoundedRectangle(vx + 1.5f, my + 6.0f, 2.5f, mh - 12.0f, 1.0f);
    g.fillRoundedRectangle(vx + vw - 4.0f, my + 6.0f, 2.5f, mh - 12.0f, 1.0f);
  }
  else if (is_zoomed) {
    // Compact mode: 6px cyan bottom viewport scrollbar + 1:1 reset pill when zoomed
    float sb_y = h - 6.5f;
    g.setColour(Colour(0xcc0b0e14));
    g.fillRect(0.0f, sb_y, w, 6.5f);

    float thumb_x = static_cast<float>(view_start_ * w);
    float thumb_w = std::max(14.0f, static_cast<float>(span * w));
    if (thumb_x + thumb_w > w)
      thumb_x = w - thumb_w;
    g.setColour(Colour(0xd800e5ff));
    g.fillRoundedRectangle(thumb_x, sb_y + 1.0f, thumb_w, 4.5f, 2.0f);

    int bw = std::max(20, static_cast<int>(std::round(34.0f * r)));
    int bh = std::max(9, static_cast<int>(std::round(13.0f * r)));
    int bx = getWidth() - bw - std::max(2, static_cast<int>(std::round(3.0f * r)));
    int by = getHeight() - bh - std::max(5, static_cast<int>(std::round(9.0f * r)));
    double zoom_x = 1.0 / span;
    String ztxt = (zoom_x >= 10.0) ? (String(static_cast<int>(std::round(zoom_x))) + "x") : (String(zoom_x, 1) + "x");
    g.setColour(Colour(0xdd0b0e14));
    g.fillRoundedRectangle(static_cast<float>(bx), static_cast<float>(by), static_cast<float>(bw), static_cast<float>(bh), 3.0f * r);
    g.setColour(Colour(0xaa00e5ff));
    g.drawRoundedRectangle(static_cast<float>(bx), static_cast<float>(by), static_cast<float>(bw), static_cast<float>(bh), 3.0f * r, 1.0f);
    g.setFont(NovaType::paramLabel(9.0f * r));
    g.setColour(Colour(0xff00e5ff));
    g.drawText(ztxt, bx, by, bw, bh, Justification::centred, false);
  }
}

SampleViewer::SampleViewer() : OpenGlLineRenderer(kResolution), bottom_(kResolution),
                               dragging_overlay_(Shaders::kColorFragment),
                               chop_mode_(0), snap_enabled_(true),
                               drawer_expanded_(false), snapped_to_transient_(false),
                               hovered_slice_(-1), dragging_slice_(-1),
                               selected_slice_(0), audition_slice_(-1), audition_midi_note_(-1),
                               drag_mode_(kDragNone), drag_start_x_(0),
                               drag_start_v0_(0.0), drag_start_v1_(1.0),
                               view_start_(0.0), view_end_(1.0) {
  addAndMakeVisible(bottom_);
  addAndMakeVisible(slice_overlay_);
  bottom_.setInterceptsMouseClicks(false, false);
  slice_overlay_.setInterceptsMouseClicks(false, false);
  setInterceptsMouseClicks(true, false);
  animate_ = false;
  active_ = true;
  sample_phase_output_ = nullptr;
  last_phase_ = 0.0f;
  sample_ = nullptr;
  dragging_audio_file_ = false;
  addBottomRoundedCorners();

  dragging_overlay_.setTargetComponent(this);

  setFill(true);
  bottom_.setFill(true);
  setLineWidth(2.0f);
  bottom_.setLineWidth(2.0f);
}

SampleViewer::~SampleViewer() {
  stopActiveAudition();
}

float SampleViewer::getWaveformDrawHeight() const {
  float h = static_cast<float>(getHeight());
  float r = 1.0f;
  if (const SynthSection* sec = findParentComponentOfClass<SynthSection>())
    r = std::clamp(sec->getSizeRatio(), 0.52f, 3.0f);
  if (drawer_expanded_) {
    int mm = std::max(12, static_cast<int>(std::round(kMinimapHeight * r)));
    int ribbon = (chop_mode_ > 0) ? std::max(11, static_cast<int>(std::round(kKeyRibbonHeight * r))) : 0;
    return std::max(16.0f, h - static_cast<float>(mm + ribbon));
  }
  bool is_zoomed = (view_end_ - view_start_) < 0.998;
  return is_zoomed ? std::max(12.0f, h - 7.0f * r) : std::max(8.0f, h);
}

bool SampleViewer::isInMinimap(int y_px) const {
  float r = 1.0f;
  if (const SynthSection* sec = findParentComponentOfClass<SynthSection>())
    r = std::clamp(sec->getSizeRatio(), 0.52f, 3.0f);
  int mm = std::max(12, static_cast<int>(std::round(kMinimapHeight * r)));
  return drawer_expanded_ && y_px >= (getHeight() - mm);
}

bool SampleViewer::isInKeyRibbon(int y_px) const {
  if (!drawer_expanded_ || chop_mode_ <= 0)
    return false;
  float r = 1.0f;
  if (const SynthSection* sec = findParentComponentOfClass<SynthSection>())
    r = std::clamp(sec->getSizeRatio(), 0.52f, 3.0f);
  int mm = std::max(12, static_cast<int>(std::round(kMinimapHeight * r)));
  int rb = std::max(11, static_cast<int>(std::round(kKeyRibbonHeight * r)));
  int minimap_top = getHeight() - mm;
  int ribbon_top = minimap_top - rb;
  return y_px >= ribbon_top && y_px < minimap_top;
}

void SampleViewer::setDrawerExpanded(bool expanded) {
  if (drawer_expanded_ == expanded)
    return;
  stopActiveAudition();
  drawer_expanded_ = expanded;
  setLinePositions();
  redrawSlices();
}

void SampleViewer::setSelectedSlice(int index, bool notify) {
  auto slices = getEditableSlices();
  int clamped = slices.empty() ? 0 : std::clamp(index, 0, static_cast<int>(slices.size()) - 1);
  if (selected_slice_ != clamped) {
    selected_slice_ = clamped;
    redrawSlices();
  }
  if (notify) {
    for (Listener* listener : listeners_)
      listener->sliceSelected(selected_slice_);
  }
}

void SampleViewer::stopActiveAudition() {
  if (audition_midi_note_ >= 0) {
    int note = audition_midi_note_;
    audition_midi_note_ = -1;
    audition_slice_ = -1;
    for (Listener* listener : listeners_)
      listener->sliceAuditionRequested(note, false);
    redrawSlices();
  }
}

void SampleViewer::audioFileLoaded(const File& file) {
  stopActiveAudition();
  view_start_ = 0.0;
  view_end_ = 1.0;
  selected_slice_ = 0;
  for (Listener* listener : listeners_)
    listener->sampleLoaded(file);

  setLinePositions();
}

void SampleViewer::repaintAudio() {
  dragging_audio_file_ = false;
  setLinePositions();
  redrawSlices();
}

void SampleViewer::resetZoom() {
  view_start_ = 0.0;
  view_end_ = 1.0;
  setLinePositions();
  redrawSlices();
  for (Listener* listener : listeners_)
    listener->zoomChanged(1.0);
}

void SampleViewer::zoomBy(double span_multiplier, double anchor_frac) {
  if (!sample_ || sample_->originalLength() <= 0)
    return;
  double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
  double frac = std::clamp(anchor_frac, 0.0, 1.0);
  double anchor = view_start_ + frac * span;
  double new_span = std::clamp(span * span_multiplier, 1.0 / kMaxZoom, 1.0);
  view_start_ = anchor - frac * new_span;
  view_end_ = view_start_ + new_span;
  clampViewport();
  setLinePositions();
  redrawSlices();
  double zf = getZoomFactor();
  for (Listener* listener : listeners_)
    listener->zoomChanged(zf);
}

void SampleViewer::clampViewport() {
  double span = std::clamp(view_end_ - view_start_, 1.0 / kMaxZoom, 1.0);
  view_start_ = std::clamp(view_start_, 0.0, 1.0 - span);
  view_end_ = view_start_ + span;
}

void SampleViewer::redrawSlices() {
  slice_overlay_.setState(sample_, chop_mode_, hovered_slice_, dragging_slice_,
                          selected_slice_, audition_slice_, drawer_expanded_,
                          snapped_to_transient_, view_start_, view_end_);
  slice_overlay_.redrawImage(true);
}

Rectangle<int> SampleViewer::getResetBadgeRect() const {
  if (drawer_expanded_)
    return Rectangle<int>();
  float r = 1.0f;
  if (const SynthSection* sec = findParentComponentOfClass<SynthSection>())
    r = std::clamp(sec->getSizeRatio(), 0.52f, 3.0f);
  int bw = std::max(20, static_cast<int>(std::round(34.0f * r)));
  int bh = std::max(9, static_cast<int>(std::round(13.0f * r)));
  return Rectangle<int>(getWidth() - bw - std::max(2, static_cast<int>(std::round(3.0f * r))),
                        getHeight() - bh - std::max(5, static_cast<int>(std::round(9.0f * r))), bw, bh);
}

bool SampleViewer::isInScrollbar(int y_px) const {
  if (drawer_expanded_)
    return isInMinimap(y_px);
  return (view_end_ - view_start_) < 0.998 && y_px >= (getHeight() - 8);
}

float SampleViewer::sampleToX(int samp) const {
  if (!sample_ || sample_->originalLength() <= 0 || getWidth() <= 1)
    return 0.0f;
  double norm = static_cast<double>(samp) / static_cast<double>(sample_->originalLength());
  double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
  return static_cast<float>(((norm - view_start_) / span) * static_cast<double>(getWidth()));
}

int SampleViewer::xToSample(float x_px) const {
  if (!sample_ || getWidth() <= 1)
    return 0;
  double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
  double norm = std::clamp(view_start_ + (static_cast<double>(x_px) / static_cast<double>(getWidth())) * span, 0.0, 1.0);
  return static_cast<int>(std::llround(norm * static_cast<double>(sample_->originalLength())));
}

std::vector<vital::Sample::Slice> SampleViewer::getEditableSlices() const {
  if (!sample_)
    return {};
  int orig_len = sample_->originalLength();
  if (orig_len <= 0)
    return {};
  auto slices = sample_->getSlices();
  if (slices.empty() && chop_mode_ > 0) {
    for (int i = 0; i < 16; ++i) {
      vital::Sample::Slice sl;
      sl.midi_note = 36 + i;
      sl.start_sample = static_cast<int>((static_cast<int64_t>(i) * orig_len) / 16);
      sl.end_sample = static_cast<int>((static_cast<int64_t>(i + 1) * orig_len) / 16);
      slices.push_back(sl);
    }
  }
  return slices;
}

int SampleViewer::hitTestSliceBoundary(int x_px, int y_px, int tolerance_px) const {
  if (chop_mode_ <= 0 || !sample_ || getWidth() <= 4)
    return -1;
  if (isInMinimap(y_px) || isInKeyRibbon(y_px))
    return -1;
  if (sample_->originalLength() <= 0)
    return -1;
  int eff_tol = (y_px <= 16) ? std::max(tolerance_px, 9) : tolerance_px;
  auto slices = getEditableSlices();
  int best_idx = -1;
  int best_dist = eff_tol + 1;
  for (size_t i = 0; i < slices.size(); ++i) {
    int sx = static_cast<int>(std::round(sampleToX(slices[i].start_sample)));
    int d = std::abs(x_px - sx);
    if (d <= eff_tol && d < best_dist) {
      best_dist = d;
      best_idx = static_cast<int>(i);
    }
  }
  return best_idx;
}

int SampleViewer::hitTestSliceRegion(int x_px) const {
  if (chop_mode_ <= 0 || !sample_ || getWidth() <= 4)
    return -1;
  int samp = xToSample(static_cast<float>(x_px));
  auto slices = getEditableSlices();
  for (size_t i = 0; i < slices.size(); ++i) {
    if (samp >= slices[i].start_sample && samp <= slices[i].end_sample)
      return static_cast<int>(i);
  }
  return slices.empty() ? -1 : static_cast<int>(slices.size()) - 1;
}

int SampleViewer::snapSamplePosition(int raw_sample, bool shift_bypass, bool* out_snapped_transient) const {
  if (out_snapped_transient)
    *out_snapped_transient = false;
  if (!sample_)
    return std::max(0, raw_sample);
  int orig_len = sample_->originalLength();
  int sr = std::max(8000, sample_->sampleRate());
  int clamped = std::clamp(raw_sample, 0, std::max(0, orig_len - 2));

  if (snap_enabled_ && !shift_bypass && getWidth() > 4) {
    // Magnetic snap (+-9 px in current zoomed screen space) to detected transient peak!
    double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
    int magnet_samples = std::max(16, static_cast<int>(std::ceil((9.0 / static_cast<double>(getWidth())) * span * orig_len)));
    auto transients = sample_->getTransients();
    int best_tr = -1;
    int best_dist = magnet_samples + 1;
    for (int t : transients) {
      int d = std::abs(t - clamped);
      if (d <= magnet_samples && d < best_dist) {
        best_dist = d;
        best_tr = t;
      }
    }
    if (best_tr >= 0) {
      if (out_snapped_transient)
        *out_snapped_transient = true;
      return best_tr;
    }
  }

  return sample_->findNearestZeroCrossing(clamped, std::max(32, sr / 500));
}

void SampleViewer::notifySlicesEdited(int new_mode) {
  chop_mode_ = new_mode;
  for (Listener* listener : listeners_)
    listener->chopSlicesEdited(new_mode);
  redrawSlices();
}

void SampleViewer::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  if (!sample_ || sample_->originalLength() <= 0 || getWidth() <= 4)
    return;

  double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
  bool changed = false;

  double dy = wheel.isReversed ? -static_cast<double>(wheel.deltaY) : static_cast<double>(wheel.deltaY);
  if (std::abs(dy) > 1e-4) {
    double frac = std::clamp(static_cast<double>(e.x) / static_cast<double>(getWidth()), 0.0, 1.0);
    double anchor = view_start_ + frac * span;
    double factor = std::pow(0.55, dy * 3.0);
    double new_span = std::clamp(span * factor, 1.0 / kMaxZoom, 1.0);
    view_start_ = anchor - frac * new_span;
    view_end_ = view_start_ + new_span;
    clampViewport();
    span = view_end_ - view_start_;
    changed = true;
  }

  double dx = wheel.isReversed ? -static_cast<double>(wheel.deltaX) : static_cast<double>(wheel.deltaX);
  if (std::abs(dx) > 1e-4 && span < 0.999) {
    double shift = -dx * span * 0.45;
    view_start_ += shift;
    view_end_ += shift;
    clampViewport();
    changed = true;
  }

  if (changed) {
    setLinePositions();
    redrawSlices();
    double zf = getZoomFactor();
    for (Listener* listener : listeners_)
      listener->zoomChanged(zf);
  }
}

void SampleViewer::mouseMove(const MouseEvent& e) {
  if (isInMinimap(e.y)) {
    if (hovered_slice_ != -1) {
      hovered_slice_ = -1;
      redrawSlices();
    }
    float w = std::max(1.0f, static_cast<float>(getWidth()));
    float vx0 = static_cast<float>(view_start_ * w);
    float vx1 = vx0 + std::max(16.0f, static_cast<float>((view_end_ - view_start_) * w));
    if (std::abs(static_cast<float>(e.x) - vx0) <= 6.0f || std::abs(static_cast<float>(e.x) - vx1) <= 6.0f)
      setMouseCursor(MouseCursor::LeftRightResizeCursor);
    else
      setMouseCursor(MouseCursor::PointingHandCursor);
    return;
  }

  if (isInKeyRibbon(e.y)) {
    if (hovered_slice_ != -1) {
      hovered_slice_ = -1;
      redrawSlices();
    }
    setMouseCursor(MouseCursor::PointingHandCursor);
    return;
  }

  if ((view_end_ - view_start_) < 0.998 && (isInScrollbar(e.y) || getResetBadgeRect().contains(e.x, e.y))) {
    if (hovered_slice_ != -1) {
      hovered_slice_ = -1;
      redrawSlices();
    }
    setMouseCursor(MouseCursor::PointingHandCursor);
    return;
  }

  if (chop_mode_ <= 0 || !sample_) {
    if (hovered_slice_ != -1) {
      hovered_slice_ = -1;
      redrawSlices();
    }
    setMouseCursor(MouseCursor::NormalCursor);
    return;
  }

  int hit = hitTestSliceBoundary(e.x, e.y, 6);
  if (hit != hovered_slice_) {
    hovered_slice_ = hit;
    setMouseCursor(hit >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
    redrawSlices();
  }
  else {
    setMouseCursor(hit >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
  }
}

void SampleViewer::mouseExit(const MouseEvent&) {
  stopActiveAudition();
  if (drag_mode_ == kDragNone && hovered_slice_ != -1) {
    hovered_slice_ = -1;
    setMouseCursor(MouseCursor::NormalCursor);
    redrawSlices();
  }
}

void SampleViewer::mouseDown(const MouseEvent& e) {
  if (!sample_)
    return;

  bool is_zoomed = (view_end_ - view_start_) < 0.998;

  if (is_zoomed && !e.mods.isPopupMenu() && getResetBadgeRect().contains(e.x, e.y)) {
    resetZoom();
    return;
  }

  // Minimap bar interaction (edge zoom or pan)
  if (!e.mods.isPopupMenu() && isInMinimap(e.y)) {
    float w = std::max(1.0f, static_cast<float>(getWidth()));
    float vx0 = static_cast<float>(view_start_ * w);
    float vx1 = vx0 + std::max(16.0f, static_cast<float>((view_end_ - view_start_) * w));
    drag_start_x_ = e.x;
    drag_start_v0_ = view_start_;
    drag_start_v1_ = view_end_;

    if (std::abs(static_cast<float>(e.x) - vx0) <= 6.0f) {
      drag_mode_ = kDragMinimapLeft;
      return;
    }
    if (std::abs(static_cast<float>(e.x) - vx1) <= 6.0f) {
      drag_mode_ = kDragMinimapRight;
      return;
    }

    drag_mode_ = kDragScrollbar;
    double span = view_end_ - view_start_;
    double click_norm = std::clamp(static_cast<double>(e.x) / static_cast<double>(w), 0.0, 1.0);
    if (click_norm < view_start_ || click_norm > view_end_) {
      view_start_ = click_norm - 0.5 * span;
      view_end_ = view_start_ + span;
      clampViewport();
      setLinePositions();
      redrawSlices();
      drag_start_v0_ = view_start_;
      drag_start_v1_ = view_end_;
    }
    return;
  }

  // On-Slice Piano-Roll Audition Key Ribbon click!
  if (!e.mods.isPopupMenu() && isInKeyRibbon(e.y)) {
    int region = hitTestSliceRegion(e.x);
    auto slices = getEditableSlices();
    if (region >= 0 && region < static_cast<int>(slices.size())) {
      stopActiveAudition();
      selected_slice_ = region;
      audition_slice_ = region;
      audition_midi_note_ = slices[static_cast<size_t>(region)].midi_note;
      drag_mode_ = kDragKeyAudition;
      for (Listener* listener : listeners_) {
        listener->sliceSelected(selected_slice_);
        listener->sliceAuditionRequested(audition_midi_note_, true);
      }
      redrawSlices();
    }
    return;
  }

  // Compact mode 6px bottom scrollbar
  if (is_zoomed && !drawer_expanded_ && !e.mods.isPopupMenu() && isInScrollbar(e.y)) {
    drag_mode_ = kDragScrollbar;
    drag_start_x_ = e.x;
    double span = view_end_ - view_start_;
    double click_norm = std::clamp(static_cast<double>(e.x) / std::max(1.0, static_cast<double>(getWidth())), 0.0, 1.0);
    if (click_norm < view_start_ || click_norm > view_end_) {
      view_start_ = click_norm - 0.5 * span;
      view_end_ = view_start_ + span;
      clampViewport();
      setLinePositions();
      redrawSlices();
    }
    drag_start_v0_ = view_start_;
    drag_start_v1_ = view_end_;
    return;
  }

  // Middle-mouse drag OR Alt-drag anywhere -> smooth horizontal pan
  if (is_zoomed && (e.mods.isMiddleButtonDown() || e.mods.isAltDown())) {
    drag_mode_ = kDragPan;
    drag_start_x_ = e.x;
    drag_start_v0_ = view_start_;
    drag_start_v1_ = view_end_;
    setMouseCursor(MouseCursor::DraggingHandCursor);
    return;
  }

  if (chop_mode_ <= 0)
    return;

  if (e.mods.isPopupMenu()) {
    int region = hitTestSliceRegion(e.x);
    int boundary = hitTestSliceBoundary(e.x, e.y, 9);
    int target_idx = (boundary >= 0) ? boundary : region;
    if (target_idx >= 0)
      setSelectedSlice(target_idx, true);

    PopupMenu menu;
    if (target_idx >= 0)
      menu.addItem(1, "Reverse Slice");
    if (target_idx > 0)
      menu.addItem(2, "Delete Marker");
    menu.addSeparator();
    menu.addItem(3, "Auto-Detect Transients");
    menu.addItem(4, "Equal Grid 16");
    menu.addItem(6, "RMS Match Slice Levels");
    if (is_zoomed) {
      menu.addSeparator();
      menu.addItem(5, "Reset Zoom (1:1)");
    }

    int choice = menu.show();
    if (choice == 1 && target_idx >= 0) {
      auto slices = getEditableSlices();
      if (target_idx < static_cast<int>(slices.size())) {
        slices[static_cast<size_t>(target_idx)].reverse = !slices[static_cast<size_t>(target_idx)].reverse;
        sample_->setSlices(slices, slices.front().midi_note);
        notifySlicesEdited(3);
      }
    }
    else if (choice == 2 && target_idx > 0) {
      auto slices = getEditableSlices();
      if (target_idx < static_cast<int>(slices.size())) {
        int merged_end = slices[static_cast<size_t>(target_idx)].end_sample;
        slices[static_cast<size_t>(target_idx - 1)].end_sample = merged_end;
        slices.erase(slices.begin() + target_idx);
        int root = slices.empty() ? 36 : slices.front().midi_note;
        for (size_t i = 0; i < slices.size(); ++i)
          slices[i].midi_note = std::clamp(root + static_cast<int>(i), 0, 127);
        sample_->setSlices(slices, root);
        setSelectedSlice(std::max(0, target_idx - 1), true);
        notifySlicesEdited(3);
      }
    }
    else if (choice == 3) {
      sample_->detectTransients(sample_->getTransientSensitivity());
      sample_->autoSliceTransients(16, 36);
      notifySlicesEdited(1);
    }
    else if (choice == 4) {
      sample_->autoSliceEqual(16, 36);
      notifySlicesEdited(2);
    }
    else if (choice == 6) {
      sample_->rmsMatchSlices();
      notifySlicesEdited(chop_mode_);
    }
    else if (choice == 5) {
      resetZoom();
    }
    return;
  }

  int hit = hitTestSliceBoundary(e.x, e.y, 6);
  if (hit >= 0) {
    drag_slices_ = getEditableSlices();
    if (hit < static_cast<int>(drag_slices_.size())) {
      drag_mode_ = kDragSlice;
      dragging_slice_ = hit;
      hovered_slice_ = hit;
      selected_slice_ = hit;
      snapped_to_transient_ = false;
      for (Listener* listener : listeners_)
        listener->sliceSelected(selected_slice_);
      setMouseCursor(MouseCursor::LeftRightResizeCursor);
      redrawSlices();
      return;
    }
  }

  int region = hitTestSliceRegion(e.x);
  if (region >= 0)
    setSelectedSlice(region, true);
}

void SampleViewer::mouseDrag(const MouseEvent& e) {
  if (!sample_ || getWidth() <= 4)
    return;

  if (drag_mode_ == kDragKeyAudition)
    return;

  if (drag_mode_ == kDragMinimapLeft || drag_mode_ == kDragMinimapRight) {
    double dx_norm = static_cast<double>(e.x - drag_start_x_) / static_cast<double>(getWidth());
    double min_span = 1.0 / kMaxZoom;
    if (drag_mode_ == kDragMinimapLeft) {
      view_start_ = std::clamp(drag_start_v0_ + dx_norm, 0.0, drag_start_v1_ - min_span);
      view_end_ = drag_start_v1_;
    }
    else {
      view_start_ = drag_start_v0_;
      view_end_ = std::clamp(drag_start_v1_ + dx_norm, drag_start_v0_ + min_span, 1.0);
    }
    setLinePositions();
    redrawSlices();
    double zf = getZoomFactor();
    for (Listener* listener : listeners_)
      listener->zoomChanged(zf);
    return;
  }

  if (drag_mode_ == kDragScrollbar) {
    double dx_norm = static_cast<double>(e.x - drag_start_x_) / static_cast<double>(getWidth());
    view_start_ = drag_start_v0_ + dx_norm;
    view_end_ = drag_start_v1_ + dx_norm;
    clampViewport();
    setLinePositions();
    redrawSlices();
    return;
  }

  if (drag_mode_ == kDragPan) {
    double span = drag_start_v1_ - drag_start_v0_;
    double dx_norm = -static_cast<double>(e.x - drag_start_x_) / static_cast<double>(getWidth()) * span;
    view_start_ = drag_start_v0_ + dx_norm;
    view_end_ = drag_start_v1_ + dx_norm;
    clampViewport();
    setLinePositions();
    redrawSlices();
    return;
  }

  if (drag_mode_ != kDragSlice || dragging_slice_ < 0 || drag_slices_.empty())
    return;

  int idx = dragging_slice_;
  if (idx >= static_cast<int>(drag_slices_.size()))
    return;

  int orig_len = sample_->originalLength();
  int raw_samp = xToSample(static_cast<float>(e.x));
  bool snapped_tr = false;
  int snapped = snapSamplePosition(raw_samp, e.mods.isShiftDown(), &snapped_tr);
  snapped_to_transient_ = snapped_tr;

  int min_samp = (idx > 0) ? (drag_slices_[static_cast<size_t>(idx - 1)].start_sample + 256) : 0;
  int max_samp = std::max(min_samp + 64, drag_slices_[static_cast<size_t>(idx)].end_sample - 256);
  max_samp = std::min(max_samp, std::max(256, orig_len - 256));
  int clamped = std::clamp(snapped, min_samp, max_samp);

  drag_slices_[static_cast<size_t>(idx)].start_sample = clamped;
  if (idx > 0)
    drag_slices_[static_cast<size_t>(idx - 1)].end_sample = clamped;

  int root = drag_slices_.front().midi_note;
  sample_->setSlices(drag_slices_, root);
  notifySlicesEdited(3);
}

void SampleViewer::mouseUp(const MouseEvent& e) {
  stopActiveAudition();
  if (drag_mode_ != kDragNone) {
    drag_mode_ = kDragNone;
    dragging_slice_ = -1;
    snapped_to_transient_ = false;
    hovered_slice_ = hitTestSliceBoundary(e.x, e.y, 6);
    setMouseCursor(hovered_slice_ >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
    redrawSlices();
  }
}

void SampleViewer::mouseDoubleClick(const MouseEvent& e) {
  if (!sample_ || e.mods.isPopupMenu())
    return;

  if (isInScrollbar(e.y) || isInMinimap(e.y)) {
    resetZoom();
    return;
  }

  if (isInKeyRibbon(e.y) || chop_mode_ <= 0)
    return;

  auto slices = getEditableSlices();
  if (static_cast<int>(slices.size()) >= vital::Sample::kMaxSlices)
    return;

  int pos = snapSamplePosition(xToSample(static_cast<float>(e.x)), e.mods.isShiftDown());
  int orig_len = sample_->originalLength();
  if (pos <= 256 || pos >= orig_len - 256)
    return;

  for (size_t i = 0; i < slices.size(); ++i) {
    if (pos > slices[i].start_sample + 256 && pos < slices[i].end_sample - 256) {
      vital::Sample::Slice added = slices[i];
      added.start_sample = pos;
      added.reverse = false;
      slices[i].end_sample = pos;
      slices.insert(slices.begin() + static_cast<ptrdiff_t>(i + 1), added);
      int root = slices.front().midi_note;
      for (size_t k = 0; k < slices.size(); ++k)
        slices[k].midi_note = std::clamp(root + static_cast<int>(k), 0, 127);
      sample_->setSlices(slices, root);
      setSelectedSlice(static_cast<int>(i + 1), true);
      notifySlicesEdited(3);
      break;
    }
  }
}

void SampleViewer::setLinePositions() {
  if (sample_ == nullptr)
    return;

  int sample_length = sample_->originalLength();
  if (sample_length <= 1)
    return;

  const vital::mono_float* buffer = sample_->buffer();
  double span = std::max(1.0 / kMaxZoom, view_end_ - view_start_);
  float draw_h = getWaveformDrawHeight();
  float center = draw_h * 0.5f;

  double vis_start = view_start_ * static_cast<double>(sample_length);
  double vis_span = span * static_cast<double>(sample_length);
  double samples_per_bin = vis_span / static_cast<double>(kResolution);

  for (int i = 0; i < kResolution; ++i) {
    double f_start = vis_start + static_cast<double>(i) * samples_per_bin;
    double f_end = vis_start + static_cast<double>(i + 1) * samples_per_bin;

    if (samples_per_bin < 1.5) {
      int i0 = std::clamp(static_cast<int>(std::floor(f_start)), 0, sample_length - 1);
      int i1 = std::min(i0 + 1, sample_length - 1);
      float frac = static_cast<float>(f_start - static_cast<double>(i0));
      float v = buffer[i0] + frac * (buffer[i1] - buffer[i0]);
      setYAt(i, center - v * center);
      bottom_.setYAt(i, center - v * center);
    }
    else {
      int start_index = std::clamp(static_cast<int>(std::floor(f_start)), 0, sample_length - 1);
      int end_index = std::clamp(static_cast<int>(std::ceil(f_end)), start_index + 1, sample_length);
      float max_v = buffer[start_index];
      float min_v = buffer[start_index];
      for (int s = start_index + 1; s < end_index; ++s) {
        float v = buffer[s];
        if (v > max_v) max_v = v;
        if (v < min_v) min_v = v;
      }
      setYAt(i, center - max_v * center);
      bottom_.setYAt(i, center - min_v * center);
    }
  }
}

std::string SampleViewer::getName() {
  if (sample_)
    return sample_->getName();
  return "";
}

void SampleViewer::resized() {
  bottom_.setBounds(getLocalBounds());
  slice_overlay_.setBounds(getLocalBounds());
  dragging_overlay_.setColor(findColour(Skin::kOverlayScreen, true));

  for (int i = 0; i < kResolution; ++i) {
    float t = i / (kResolution - 1.0f);
    setXAt(i, getWidth() * t);
    bottom_.setXAt(i, getWidth() * t);
  }

  if (sample_phase_output_ == nullptr) {
    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    if (parent)
      sample_phase_output_ = parent->getSynth()->getStatusOutput("sample_phase");
  }

  OpenGlLineRenderer::resized();
  setLinePositions();
  redrawSlices();
}

void SampleViewer::render(OpenGlWrapper& open_gl, bool animate) {
  animate_ = animate;

  float boost_amount = findValue(Skin::kWidgetLineBoost);
  float fill_boost_amount = findValue(Skin::kWidgetFillBoost);
  setBoostAmount(boost_amount);
  bottom_.setBoostAmount(boost_amount);
  setFillBoostAmount(fill_boost_amount);
  bottom_.setFillBoostAmount(fill_boost_amount);

  if (sample_ == nullptr)
    return;

  int sample_length = sample_->originalLength();
  if (sample_phase_output_ == nullptr || sample_length == 0)
    return;

  vital::poly_float encoded_phase = sample_phase_output_->value();
  std::pair<vital::poly_float, vital::poly_float> decoded = vital::utils::decodePhaseAndVoice(encoded_phase);
  vital::poly_float raw_phase = decoded.first;
  vital::poly_float voice = decoded.second;

  float v0 = static_cast<float>(view_start_);
  float inv_span = static_cast<float>(1.0 / std::max(1.0 / kMaxZoom, view_end_ - view_start_));
  vital::poly_float phase = (raw_phase - v0) * inv_span;

  vital::poly_mask switch_mask = vital::poly_float::notEqual(voice, last_voice_);
  vital::poly_float phase_reset = vital::utils::clamp(phase, 0.0f, 1.0f);
  last_phase_ = vital::utils::maskLoad(last_phase_, phase_reset, switch_mask);

  if (!sample_phase_output_->isClearValue(raw_phase) && vital::poly_float::notEqual(raw_phase, 0.0f).anyMask() != 0) {
    vital::poly_float phase_clamped = vital::utils::clamp(phase, 0.0f, 1.0f);
    vital::poly_float phase_delta = vital::poly_float::abs(phase_clamped - last_phase_);
    vital::poly_float decay = vital::poly_float(1.0f) - phase_delta * kSpeedDecayMult;
    decay = vital::utils::clamp(decay, kBoostDecay, 1.0f);
    decayBoosts(decay);
    bottom_.decayBoosts(decay);

    if (animate_) {
      boostRange(last_phase_, phase_clamped, 0, decay);
      bottom_.boostRange(last_phase_, phase_clamped, 0, decay);
    }
    last_phase_ = phase_clamped;
  }
  else {
    decayBoosts(kBoostDecay);
    bottom_.decayBoosts(kBoostDecay);
    last_phase_ = 0.0f;
  }

  last_voice_ = voice;

  float fill_fade = 0.0f;
  if (parent_)
    fill_fade = parent_->findValue(Skin::kWidgetFillFade);

  Colour line, fill;
  if (isActive()) {
    line = findColour(Skin::kWidgetPrimary2, true);
    fill = findColour(Skin::kWidgetSecondary2, true);
  }
  else {
    line = findColour(Skin::kWidgetPrimaryDisabled, true);
    fill = findColour(Skin::kWidgetSecondaryDisabled, true);
  }

  setColor(line);
  bottom_.setColor(line);
  setFillColors(fill.withMultipliedAlpha(1.0f - fill_fade), fill);
  bottom_.setFillColors(fill.withMultipliedAlpha(1.0f - fill_fade), fill);

  drawLines(open_gl, false);
  bottom_.drawLines(open_gl, false);

  if (isActive()) {
    line = findColour(Skin::kWidgetPrimary1, true);
    fill = findColour(Skin::kWidgetSecondary1, true);
  }
  else {
    line = findColour(Skin::kWidgetPrimaryDisabled, true);
    fill = findColour(Skin::kWidgetSecondaryDisabled, true);
  }

  setColor(line);
  bottom_.setColor(line);
  setFillColors(fill.withMultipliedAlpha(1.0f - fill_fade), fill);
  bottom_.setFillColors(fill.withMultipliedAlpha(1.0f - fill_fade), fill);

  drawLines(open_gl, anyBoostValue());
  bottom_.drawLines(open_gl, anyBoostValue());

  bool is_zoomed = (view_end_ - view_start_) < 0.998;
  if (chop_mode_ > 0 || is_zoomed || drawer_expanded_)
    slice_overlay_.render(open_gl, animate);

  if (dragging_audio_file_)
    dragging_overlay_.render(open_gl, animate);
  renderCorners(open_gl, animate);
}
