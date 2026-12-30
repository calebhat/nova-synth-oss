/* Copyright 2026 NOVA Synth (GPLv3)
 * Visual Filter Type Picker Modal implementation.
 * All internal helpers live inside namespace filter_picker_detail to avoid
 * unnamed-namespace collisions in unity_build/interface_editor_sections2.cpp.
 */

#include "filter_picker_modal.h"

#include "filter_response.h"
#include "filter_section.h"
#include "fonts.h"
#include "linux_window_helper.h"
#include "nova_transport_toggle.h"
#include "nova_type.h"
#include "skin.h"
#include "synth_slider.h"
#include "synth_strings.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace filter_picker_detail {

  using cf = std::complex<float>;

  constexpr float kMinMidiNote = 8.0f;
  constexpr float kMaxMidiNote = 137.0f;
  constexpr float kMinDb = -30.0f;
  constexpr float kMaxDb = 20.0f;
  constexpr float kPi = 3.14159265359f;

  inline cf safeDivide(cf num, cf den) {
    float n2 = std::norm(den);
    if (n2 < 1e-8f || !std::isfinite(n2))
      return cf(0.0f, 0.0f);
    cf res = num / den;
    if (!std::isfinite(res.real()) || !std::isfinite(res.imag()))
      return cf(0.0f, 0.0f);
    return res;
  }

  inline cf onePoleResponse(float cutoff_ratio) {
    return safeDivide(cf(1.0f, 0.0f), cf(1.0f, cutoff_ratio));
  }

  inline float getCutoffRatio(float x_ndc, float midi_cutoff) {
    float percent = 0.5f * (x_ndc + 1.0f);
    float midi_note = kMinMidiNote + percent * (kMaxMidiNote - kMinMidiNote);
    float exp_val = std::clamp((midi_note - midi_cutoff) / 12.0f, -12.0f, 8.0f);
    return std::pow(2.0f, exp_val);
  }

  inline float responseToNormY(cf response) {
    float mag = std::max(1e-5f, std::abs(response));
    float db = 8.685889638065037f * std::log(mag);
    if (!std::isfinite(db))
      return 0.0f;
    return std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0f, 1.0f);
  }

  struct RowMeta {
    const char* name;
    const char* tag;
    int num_cols;
  };

  static constexpr RowMeta kRows[FilterPickerModal::kNumRows] = {
    { "ANALOG",    "Warm Sallen-Key",  5 },
    { "DIRTY",     "Driven Nonlinear", 5 },
    { "LADDER",    "Fat 4-Pole",       5 },
    { "DIGITAL",   "Clean SVF",        5 },
    { "SPECIALTY", "Diode / Vowel / Phaser", 6 },
    { "COMB",      "Comb & Flanger",   6 },
  };

  inline std::string shortCardName(int model, int style) {
    switch (static_cast<vital::constants::FilterModel>(model)) {
      case vital::constants::kAnalog:
      case vital::constants::kDirty:
      case vital::constants::kLadder:
      case vital::constants::kDigital:
        if (style >= 0 && style < 5)
          return strings::kFilterStyleNames[style];
        break;
      case vital::constants::kDiode:
        return style == 0 ? "Diode Shelf" : "Diode Cut";
      case vital::constants::kFormant:
        return style == 0 ? "Formant AOIE" : "Formant AIUO";
      case vital::constants::kPhase:
        return style == 0 ? "Phaser +" : "Phaser -";
      case vital::constants::kComb: {
        static const char* kCombShort[6] = {
          "LH Comb", "LH Flange+", "LH Flange-",
          "Band Comb", "Band Flange+", "Band Flange-"
        };
        if (style >= 0 && style < 6)
          return kCombShort[style];
        break;
      }
      default:
        break;
    }
    return "Filter";
  }

  inline std::string formatBarValue(SynthSlider* slider) {
    if (slider == nullptr)
      return "--";
    String text = NovaType::ascii(slider->getTextFromValue(slider->getValue())).trim();
    int colon = text.indexOf(": ");
    if (colon > 0 && colon + 2 < text.length())
      text = text.substring(colon + 2).trim();
    text = text.replace(" semitones", " st");
    text = text.replace(" semitone", " st");
    text = text.replace(" cents", " ct");
    text = text.replace(" cent", " ct");
    text = text.replace(" secs", " s");
    return text.toStdString();
  }

} // namespace filter_picker_detail

FilterPickerModal::FilterPickerModal()
    : SynthSection("filter_picker_modal"),
      phaser_filter_(false) {
  analog_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  dirty_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  ladder_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  digital_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  diode_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  formant_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  comb_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);
  phaser_filter_.setSampleRate(FilterResponse::kDefaultVisualSampleRate);

  canvas_.setUseAlpha(false);
  canvas_.setScissor(false);
  canvas_.setColor(Colours::white);

  buildCatalog();
  setWantsKeyboardFocus(true);
  setInterceptsMouseClicks(true, true);
  setSkinOverride(Skin::kPopupBrowser);
}

FilterPickerModal::~FilterPickerModal() = default;

void FilterPickerModal::buildCatalog() {
  cards_.clear();
  cards_.reserve(32);

  // Rows 0..3: Analog, Dirty, Ladder, Digital (5 styles each)
  const int main_models[4] = {
    vital::constants::kAnalog,
    vital::constants::kDirty,
    vital::constants::kLadder,
    vital::constants::kDigital
  };
  for (int r = 0; r < 4; ++r) {
    for (int s = 0; s < 5; ++s) {
      CardItem c;
      c.row = r;
      c.col = s;
      c.model = main_models[r];
      c.style = s;
      c.title = filter_picker_detail::shortCardName(c.model, c.style);
      c.subtitle = filter_picker_detail::kRows[r].name;
      cards_.push_back(std::move(c));
    }
  }

  // Row 4: Specialty (Diode x2, Formant x2, Phaser x2)
  const std::pair<int, int> specialty[6] = {
    { vital::constants::kDiode, 0 },
    { vital::constants::kDiode, 1 },
    { vital::constants::kFormant, 0 },
    { vital::constants::kFormant, 1 },
    { vital::constants::kPhase, 0 },
    { vital::constants::kPhase, 1 },
  };
  for (int col = 0; col < 6; ++col) {
    CardItem c;
    c.row = 4;
    c.col = col;
    c.model = specialty[col].first;
    c.style = specialty[col].second;
    c.title = filter_picker_detail::shortCardName(c.model, c.style);
    c.subtitle = strings::kFilterModelNames[c.model];
    cards_.push_back(std::move(c));
  }

  // Row 5: Comb & Flange (6 styles)
  for (int s = 0; s < 6; ++s) {
    CardItem c;
    c.row = 5;
    c.col = s;
    c.model = vital::constants::kComb;
    c.style = s;
    c.title = filter_picker_detail::shortCardName(c.model, c.style);
    c.subtitle = "Comb";
    cards_.push_back(std::move(c));
  }
}

void FilterPickerModal::openFor(FilterSection* section) {
  if (section == nullptr)
    return;
  target_filter_ = section;
  committed_model_ = section->getCurrentModel();
  committed_style_ = section->getCurrentStyle();
  hovered_card_ = -1;
  dragging_bar_ = -1;
  close_hovered_ = false;
  power_hovered_ = false;

  syncParamBars();
  layoutModal();
  armOpenGuard();
  setVisible(true);
  toFront(true);
  nova_x11::claimFocusFromHostWrapper(this);
  grabKeyboardFocus();
  rebuildCanvas();
}

void FilterPickerModal::closeCommitted() {
  if (target_filter_ != nullptr && hovered_card_ >= 0 && hovered_card_ < static_cast<int>(cards_.size())) {
    committed_model_ = cards_[hovered_card_].model;
    committed_style_ = cards_[hovered_card_].style;
    target_filter_->setModelAndStyle(committed_model_, committed_style_);
  }
  hovered_card_ = -1;
  dragging_bar_ = -1;
  target_filter_ = nullptr;
  setVisible(false);
}

void FilterPickerModal::cancelAndClose() {
  restoreCommitted();
  hovered_card_ = -1;
  dragging_bar_ = -1;
  target_filter_ = nullptr;
  setVisible(false);
}

void FilterPickerModal::restoreCommitted() {
  if (target_filter_ == nullptr)
    return;
  if (target_filter_->getCurrentModel() != committed_model_ ||
      target_filter_->getCurrentStyle() != committed_style_) {
    target_filter_->setModelAndStyle(committed_model_, committed_style_);
    syncParamBars();
  }
}

void FilterPickerModal::applyPreview(int card_idx) {
  if (target_filter_ == nullptr || card_idx < 0 || card_idx >= static_cast<int>(cards_.size()))
    return;
  const CardItem& c = cards_[card_idx];
  if (target_filter_->getCurrentModel() != c.model || target_filter_->getCurrentStyle() != c.style) {
    target_filter_->setModelAndStyle(c.model, c.style);
    syncParamBars();
  }
}

void FilterPickerModal::syncParamBars() {
  if (target_filter_ == nullptr)
    return;

  int active_model = (hovered_card_ >= 0 && hovered_card_ < static_cast<int>(cards_.size()))
                         ? cards_[hovered_card_].model
                         : target_filter_->getCurrentModel();
  bool is_formant = (active_model == vital::constants::kFormant);
  bool is_comb = (active_model == vital::constants::kComb);

  if (is_formant) {
    param_bars_[0].label = "FORMANT X";
    param_bars_[0].slider = target_filter_->getFormantXSlider();
    param_bars_[0].bipolar = false;
    param_bars_[0].reset_value = 0.5;

    param_bars_[1].label = "FORMANT Y";
    param_bars_[1].slider = target_filter_->getFormantYSlider();
    param_bars_[1].bipolar = false;
    param_bars_[1].reset_value = 0.5;

    param_bars_[2].label = "SPREAD";
    param_bars_[2].slider = target_filter_->getFormantSpreadSlider();
    param_bars_[2].bipolar = true;
    param_bars_[2].reset_value = 0.0;

    param_bars_[3].label = "PEAK";
    param_bars_[3].slider = target_filter_->getFormantResonanceSlider();
    param_bars_[3].bipolar = false;
    param_bars_[3].reset_value = 0.5;
  }
  else {
    param_bars_[0].label = "CUTOFF";
    param_bars_[0].slider = target_filter_->getCutoffSlider();
    param_bars_[0].bipolar = false;
    param_bars_[0].reset_value = 60.0;

    param_bars_[1].label = "RESONANCE";
    param_bars_[1].slider = target_filter_->getResonanceSlider();
    param_bars_[1].bipolar = false;
    param_bars_[1].reset_value = 0.25;

    param_bars_[2].label = "MORPH";
    param_bars_[2].slider = target_filter_->getBlendSlider();
    param_bars_[2].bipolar = true;
    param_bars_[2].reset_value = 0.0;

    param_bars_[3].label = is_comb ? "CUT" : "DRIVE";
    param_bars_[3].slider = is_comb ? target_filter_->getBlendTransposeSlider() : target_filter_->getDriveSlider();
    param_bars_[3].bipolar = false;
    param_bars_[3].reset_value = is_comb ? 42.0 : 0.0;
  }
}

void FilterPickerModal::resized() {
  SynthSection::resized();
  layoutModal();
  if (isVisible())
    rebuildCanvas();
}

void FilterPickerModal::layoutModal() {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w < 40.0f || h < 40.0f)
    return;

  float ratio = std::max(0.75f, getSizeRatio());
  float pad_x = std::round(18.0f * ratio);
  float pad_y = std::round(14.0f * ratio);

  float panel_w = std::min(w - 2.0f * pad_x, std::round(1180.0f * ratio));
  float panel_h = std::min(h - 2.0f * pad_y, std::round(740.0f * ratio));
  float panel_x = std::round((w - panel_w) * 0.5f);
  float panel_y = std::round((h - panel_h) * 0.5f);
  panel_bounds_ = Rectangle<float>(panel_x, panel_y, panel_w, panel_h);

  float hdr_h = std::round(40.0f * ratio);
  float bar_row_h = std::round(42.0f * ratio);
  float inner_pad = std::round(14.0f * ratio);
  float content_x = panel_x + inner_pad;
  float content_w = panel_w - 2.0f * inner_pad;

  // Header controls
  float close_sz = std::round(26.0f * ratio);
  close_bounds_ = Rectangle<float>(panel_bounds_.getRight() - inner_pad - close_sz,
                                   panel_y + (hdr_h - close_sz) * 0.5f,
                                   close_sz, close_sz);

  float power_w = std::round(78.0f * ratio);
  float power_h = std::round(24.0f * ratio);
  power_bounds_ = Rectangle<float>(content_x + std::round(148.0f * ratio),
                                   panel_y + (hdr_h - power_h) * 0.5f,
                                   power_w, power_h);

  // Sculpting bar strip
  float bar_y = panel_y + hdr_h + std::round(4.0f * ratio);
  float bar_gap = std::round(10.0f * ratio);
  float bar_w = (content_w - bar_gap * (kNumParamBars - 1)) / static_cast<float>(kNumParamBars);
  for (int i = 0; i < kNumParamBars; ++i) {
    Rectangle<float> b(content_x + i * (bar_w + bar_gap), bar_y, bar_w, bar_row_h);
    param_bars_[i].bounds = b;
    float tr_pad = std::round(10.0f * ratio);
    float tr_h = std::round(8.0f * ratio);
    param_bars_[i].track_bounds = Rectangle<float>(b.getX() + tr_pad,
                                                   b.getBottom() - tr_h - std::round(8.0f * ratio),
                                                   b.getWidth() - 2.0f * tr_pad, tr_h);
  }

  // 6-row grid area
  float grid_y = bar_y + bar_row_h + std::round(12.0f * ratio);
  float grid_h = panel_bounds_.getBottom() - inner_pad - grid_y;
  float row_gap = std::round(7.0f * ratio);
  float col_gap = std::round(7.0f * ratio);
  float row_h = (grid_h - row_gap * (kNumRows - 1)) / static_cast<float>(kNumRows);
  float label_w = std::round(142.0f * ratio);
  float cards_x = content_x + label_w + std::round(8.0f * ratio);
  float cards_w = content_w - label_w - std::round(8.0f * ratio);

  for (int r = 0; r < kNumRows; ++r) {
    float ry = grid_y + r * (row_h + row_gap);
    row_label_bounds_[r] = Rectangle<float>(content_x, ry, label_w, row_h);
  }

  for (auto& c : cards_) {
    int num_cols = filter_picker_detail::kRows[c.row].num_cols;
    float cw = (cards_w - col_gap * (num_cols - 1)) / static_cast<float>(num_cols);
    float cx = cards_x + c.col * (cw + col_gap);
    float cy = grid_y + c.row * (row_h + row_gap);
    c.bounds = Rectangle<float>(cx, cy, cw, row_h);

    float cp = std::round(5.0f * ratio);
    float title_h = std::round(16.0f * ratio);
    c.plot_bounds = Rectangle<float>(cx + cp, cy + cp, cw - 2.0f * cp,
                                     std::max(14.0f, row_h - title_h - 2.0f * cp));
  }
}

void FilterPickerModal::focusLost(FocusChangeType cause) {
  if (!isVisible())
    return;
  if (Time::currentTimeMillis() - opened_ms_ < 180 && cause != FocusChangeType::focusChangedByMouseClick) {
    Component::SafePointer<FilterPickerModal> self(this);
    MessageManager::callAsync([self]() mutable {
      if (self && self->isVisible() && self->isShowing())
        self->grabKeyboardFocus();
    });
    return;
  }
  if (dragging_bar_ >= 0)
    return;
  cancelAndClose();
}

int FilterPickerModal::findCardFor(int model, int style) const {
  for (int i = 0; i < static_cast<int>(cards_.size()); ++i) {
    if (cards_[i].model == model && cards_[i].style == style)
      return i;
  }
  return -1;
}

int FilterPickerModal::hitTestCard(Point<float> pos) const {
  for (int i = 0; i < static_cast<int>(cards_.size()); ++i) {
    if (cards_[i].bounds.contains(pos))
      return i;
  }
  return -1;
}

int FilterPickerModal::hitTestParamBar(Point<float> pos) const {
  for (int i = 0; i < kNumParamBars; ++i) {
    if (param_bars_[i].slider != nullptr && param_bars_[i].bounds.contains(pos))
      return i;
  }
  return -1;
}

void FilterPickerModal::updateHoverAt(Point<float> pos) {
  bool prev_close = close_hovered_;
  bool prev_power = power_hovered_;
  close_hovered_ = close_bounds_.contains(pos);
  power_hovered_ = power_bounds_.contains(pos);

  int hit = hitTestCard(pos);
  if (hit != hovered_card_) {
    hovered_card_ = hit;
    if (hovered_card_ >= 0)
      applyPreview(hovered_card_);
    else
      restoreCommitted();
    dirty_ = true;
    rebuildCanvas();
  }
  else if (prev_close != close_hovered_ || prev_power != power_hovered_) {
    dirty_ = true;
    rebuildCanvas();
  }
}

void FilterPickerModal::moveSelectionBy(int d_row, int d_col) {
  int idx = (hovered_card_ >= 0) ? hovered_card_ : findCardFor(committed_model_, committed_style_);
  if (idx < 0)
    idx = 0;
  int r = cards_[idx].row;
  int c = cards_[idx].col;

  r = (r + d_row + kNumRows) % kNumRows;
  int cols = filter_picker_detail::kRows[r].num_cols;
  if (d_col != 0)
    c = (c + d_col + cols) % cols;
  else
    c = std::min(c, cols - 1);

  for (int i = 0; i < static_cast<int>(cards_.size()); ++i) {
    if (cards_[i].row == r && cards_[i].col == c) {
      hovered_card_ = i;
      applyPreview(i);
      dirty_ = true;
      rebuildCanvas();
      return;
    }
  }
}

bool FilterPickerModal::keyPressed(const KeyPress& key) {
  if (!isVisible())
    return false;
  int code = key.getKeyCode();
  if (code == KeyPress::escapeKey) {
    cancelAndClose();
    return true;
  }
  if (code == KeyPress::spaceKey)
    return nova_transport::handleSpacebarToggle(key, this);
  if (code == KeyPress::returnKey) {
    closeCommitted();
    return true;
  }
  if (code == KeyPress::leftKey) {
    moveSelectionBy(0, -1);
    return true;
  }
  if (code == KeyPress::rightKey) {
    moveSelectionBy(0, 1);
    return true;
  }
  if (code == KeyPress::upKey) {
    moveSelectionBy(-1, 0);
    return true;
  }
  if (code == KeyPress::downKey) {
    moveSelectionBy(1, 0);
    return true;
  }
  return false;
}

void FilterPickerModal::setSliderFromMouseX(int bar_idx, float x) {
  if (bar_idx < 0 || bar_idx >= kNumParamBars)
    return;
  SynthSlider* s = param_bars_[bar_idx].slider;
  if (s == nullptr)
    return;
  Rectangle<float> tr = param_bars_[bar_idx].track_bounds;
  float prop = std::clamp((x - tr.getX()) / std::max(1.0f, tr.getWidth()), 0.0f, 1.0f);
  s->setValue(s->proportionOfLengthToValue(prop), sendNotificationSync);
  dirty_ = true;
  rebuildCanvas();
}

void FilterPickerModal::mouseMove(const MouseEvent& e) {
  updateHoverAt(e.position);
}

void FilterPickerModal::mouseExit(const MouseEvent& e) {
  (void)e;
  if (dragging_bar_ >= 0)
    return;
  if (hovered_card_ >= 0 || close_hovered_ || power_hovered_) {
    hovered_card_ = -1;
    close_hovered_ = false;
    power_hovered_ = false;
    restoreCommitted();
    dirty_ = true;
    rebuildCanvas();
  }
}

void FilterPickerModal::mouseDown(const MouseEvent& e) {
  Point<float> pos = e.position;
  if (!panel_bounds_.contains(pos) || close_bounds_.contains(pos)) {
    cancelAndClose();
    return;
  }

  if (power_bounds_.contains(pos) && target_filter_ && target_filter_->activator()) {
    ToggleButton* act = target_filter_->activator();
    act->setToggleState(!act->getToggleState(), sendNotificationSync);
    dirty_ = true;
    rebuildCanvas();
    return;
  }

  int bar = hitTestParamBar(pos);
  if (bar >= 0) {
    dragging_bar_ = bar;
    setSliderFromMouseX(bar, pos.x);
    return;
  }

  int hit = hitTestCard(pos);
  if (hit >= 0) {
    hovered_card_ = hit;
    closeCommitted();
    return;
  }
}

void FilterPickerModal::mouseDrag(const MouseEvent& e) {
  if (dragging_bar_ >= 0)
    setSliderFromMouseX(dragging_bar_, e.position.x);
}

void FilterPickerModal::mouseUp(const MouseEvent& e) {
  (void)e;
  dragging_bar_ = -1;
}

void FilterPickerModal::mouseDoubleClick(const MouseEvent& e) {
  int bar = hitTestParamBar(e.position);
  if (bar >= 0 && param_bars_[bar].slider != nullptr) {
    SynthSlider* s = param_bars_[bar].slider;
    double target = s->isDoubleClickReturnEnabled() ? s->getDoubleClickReturnValue() : param_bars_[bar].reset_value;
    s->setValue(target, sendNotificationSync);
    dirty_ = true;
    rebuildCanvas();
  }
}

void FilterPickerModal::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  int bar = hitTestParamBar(e.position);
  if (bar >= 0 && param_bars_[bar].slider != nullptr) {
    SynthSlider* s = param_bars_[bar].slider;
    float step = (e.mods.isShiftDown() ? 0.01f : 0.04f) * (wheel.deltaY >= 0.0f ? 1.0f : -1.0f);
    double prop = std::clamp(s->valueToProportionOfLength(s->getValue()) + step, 0.0, 1.0);
    s->setValue(s->proportionOfLengthToValue(prop), sendNotificationSync);
    dirty_ = true;
    rebuildCanvas();
  }
}

void FilterPickerModal::evaluateCurve(int model, int style, std::array<float, kCurvePoints>& out_norm_y) {
  using namespace filter_picker_detail;

  vital::SynthFilter::FilterState state;
  float cutoff = target_filter_ && target_filter_->getCutoffSlider()
                     ? std::max(0.0f, static_cast<float>(target_filter_->getCutoffSlider()->getValue()))
                     : 60.0f;
  float res_pct = target_filter_ && target_filter_->getResonanceSlider()
                      ? static_cast<float>(target_filter_->getResonanceSlider()->getValue())
                      : 0.25f;
  float blend = target_filter_ && target_filter_->getBlendSlider()
                    ? std::clamp(static_cast<float>(target_filter_->getBlendSlider()->getValue()), 0.0f, 2.0f)
                    : 0.0f;
  float transpose = target_filter_ && target_filter_->getBlendTransposeSlider()
                        ? static_cast<float>(target_filter_->getBlendTransposeSlider()->getValue())
                        : 42.0f;
  float fx = target_filter_ && target_filter_->getFormantXSlider()
                 ? static_cast<float>(target_filter_->getFormantXSlider()->getValue())
                 : 0.5f;
  float fy = target_filter_ && target_filter_->getFormantYSlider()
                 ? static_cast<float>(target_filter_->getFormantYSlider()->getValue())
                 : 0.5f;

  state.midi_cutoff = cutoff;
  state.resonance_percent = res_pct;
  state.pass_blend = blend;
  state.transpose = transpose;
  state.interpolate_x = fx;
  state.interpolate_y = fy;
  state.style = style;

  auto fm = static_cast<vital::constants::FilterModel>(model);
  if (fm == vital::constants::kFormant) {
    state.resonance_percent = target_filter_ && target_filter_->getFormantResonanceSlider()
                                  ? static_cast<float>(target_filter_->getFormantResonanceSlider()->getValue())
                                  : 0.5f;
    state.pass_blend = target_filter_ && target_filter_->getFormantSpreadSlider()
                           ? static_cast<float>(target_filter_->getFormantSpreadSlider()->getValue())
                           : 0.0f;
    state.transpose = target_filter_ && target_filter_->getFormantTransposeSlider()
                          ? static_cast<float>(target_filter_->getFormantTransposeSlider()->getValue())
                          : 0.0f;
  }

  float db24 = (style != vital::SynthFilter::k12Db) ? 1.0f : 0.0f;

  float midi_c = cutoff;
  float res = 0.0f;
  float drv = 1.0f;
  float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f;
  float f_cut[4]{}, f_res[4]{}, f_low[4]{}, f_band[4]{}, f_high[4]{};
  vital::CombFilter::FeedbackStyle comb_fb = vital::CombFilter::kComb;

  if (fm == vital::constants::kAnalog) {
    analog_filter_.setupFilter(state);
    res = std::clamp(analog_filter_.getResonance()[0], 0.0f, 2.0f);
    drv = analog_filter_.getDrive()[0];
    s0 = analog_filter_.getLowAmount()[0];
    s1 = analog_filter_.getBandAmount()[0];
    s2 = analog_filter_.getHighAmount()[0];
    s3 = analog_filter_.getLowAmount24(style)[0];
    s4 = analog_filter_.getHighAmount24(style)[0];
  }
  else if (fm == vital::constants::kDirty) {
    dirty_filter_.setupFilter(state);
    res = std::clamp(dirty_filter_.getResonance()[0], 0.05f, 2.0f);
    drv = dirty_filter_.getDrive()[0];
    s0 = dirty_filter_.getLowAmount()[0];
    s1 = dirty_filter_.getBandAmount()[0];
    s2 = dirty_filter_.getHighAmount()[0];
    s3 = dirty_filter_.getLowAmount24(style)[0];
    s4 = dirty_filter_.getHighAmount24(style)[0];
  }
  else if (fm == vital::constants::kLadder) {
    ladder_filter_.setupFilter(state);
    res = ladder_filter_.getResonance()[0];
    drv = ladder_filter_.getDrive()[0];
    s0 = ladder_filter_.getStageScale(0)[0];
    s1 = ladder_filter_.getStageScale(1)[0];
    s2 = ladder_filter_.getStageScale(2)[0];
    s3 = ladder_filter_.getStageScale(3)[0];
    s4 = ladder_filter_.getStageScale(4)[0];
  }
  else if (fm == vital::constants::kDigital) {
    digital_filter_.setupFilter(state);
    midi_c = digital_filter_.getMidiCutoff()[0];
    res = std::clamp(digital_filter_.getResonance()[0], 0.0f, 2.0f);
    drv = digital_filter_.getDrive()[0];
    s0 = digital_filter_.getLowAmount()[0];
    s1 = digital_filter_.getBandAmount()[0];
    s2 = digital_filter_.getHighAmount()[0];
    s3 = digital_filter_.getLowAmount24(style)[0];
    s4 = digital_filter_.getHighAmount24(style)[0];
  }
  else if (fm == vital::constants::kDiode) {
    diode_filter_.setupFilter(state);
    res = diode_filter_.getResonance()[0];
    drv = diode_filter_.getDrive()[0];
    db24 = diode_filter_.getHighPassAmount()[0];
    s0 = std::max(0.01f, diode_filter_.getHighPassRatio()[0]);
  }
  else if (fm == vital::constants::kFormant) {
    formant_filter_.setupFilter(state);
    for (int k = 0; k < 4; ++k) {
      vital::DigitalSvf* fg = formant_filter_.getFormant(k);
      f_cut[k] = fg->getMidiCutoff()[0];
      f_res[k] = fg->getResonance()[0];
      float fd = fg->getDrive()[0];
      f_low[k] = fg->getLowAmount()[0] * fd;
      f_band[k] = fg->getBandAmount()[0] * fd;
      f_high[k] = fg->getHighAmount()[0] * fd;
    }
  }
  else if (fm == vital::constants::kComb) {
    comb_filter_.setupFilter(state);
    comb_fb = vital::CombFilter::getFeedbackStyle(style);
    res = std::clamp(comb_filter_.getResonance()[0], -0.98f, 0.98f);
    drv = comb_filter_.getDrive()[0];
    s0 = comb_filter_.getLowAmount()[0];
    s1 = comb_filter_.getHighAmount()[0];
    s2 = comb_filter_.getFilterMidiCutoff()[0];
    s3 = comb_filter_.getFilter2MidiCutoff()[0];
  }
  else if (fm == vital::constants::kPhase) {
    phaser_filter_.setupFilter(state);
    res = phaser_filter_.getResonance()[0];
    s0 = phaser_filter_.getPeak1Amount()[0];
    s1 = phaser_filter_.getPeak3Amount()[0];
    s2 = phaser_filter_.getPeak5Amount()[0];
  }

  for (int i = 0; i < kCurvePoints; ++i) {
    float x = 2.0f * (static_cast<float>(i) / static_cast<float>(kCurvePoints - 1)) - 1.0f;
    float alt = static_cast<float>((i / 2) % 2);
    cf response(1.0f, 0.0f);

    if (fm == vital::constants::kAnalog) {
      cf op = onePoleResponse(getCutoffRatio(x, midi_c));
      cf low = op * op;
      cf band = op - low;
      cf high = cf(1.0f, 0.0f) - op - band;
      cf pre_num = s3 * low + s1 * band + s4 * high;
      cf num = s0 * low + s1 * band + s2 * high;
      cf fb = op * (cf(1.0f, 0.0f) - op);
      cf r_pre = safeDivide(pre_num, cf(1.0f, 0.0f) - fb);
      cf r_res = safeDivide(num, cf(1.0f, 0.0f) - res * fb);
      response = drv * r_res;
      response = response + db24 * (r_pre * response - response);
    }
    else if (fm == vital::constants::kDirty) {
      cf op = onePoleResponse(getCutoffRatio(x, midi_c));
      cf low = op * op;
      cf band = op - low;
      cf high = cf(1.0f, 0.0f) - op - band;
      cf pre_num = s3 * low + s1 * band + s4 * high;
      cf num = s0 * low + s1 * band + s2 * high;
      cf fb = op * (cf(1.0f, 0.0f) - op);
      cf r_loop = safeDivide(band, cf(1.0f / std::max(0.05f, res), 0.0f) - fb);
      cf r_pre = safeDivide(pre_num, cf(1.0f, 0.0f) - fb);
      cf r_res = num * (cf(1.0f, 0.0f) + r_loop);
      response = drv * r_res;
      response = response + db24 * (r_pre * response - response);
    }
    else if (fm == vital::constants::kLadder) {
      cf op_inv(1.0f, getCutoffRatio(x, midi_c));
      cf p2 = op_inv * op_inv;
      cf p3 = p2 * op_inv;
      cf p4 = p3 * op_inv;
      cf num = drv * (s0 * p4 + s1 * p3 + s2 * p2 + s3 * op_inv + cf(s4, 0.0f));
      cf den = p4 + cf(res, 0.0f);
      response = safeDivide(num, den);
    }
    else if (fm == vital::constants::kDigital) {
      float g = getCutoffRatio(x, midi_c);
      cf g2(g * g, 0.0f);
      cf den = g2 + cf(0.0f, g * res) + cf(-1.0f, 0.0f);
      cf num = -s0 * cf(1.0f, 0.0f) + s1 * cf(0.0f, g) + s2 * g2;
      cf num_pre = -s3 * cf(1.0f, 0.0f) + s1 * cf(0.0f, g) + s4 * g2;
      cf pre_den = g2 + cf(0.0f, g) + cf(-1.0f, 0.0f);
      response = safeDivide(num, den);
      cf pre_resp = safeDivide(num_pre, pre_den);
      response = response + db24 * (response * pre_resp - response);
      response *= drv;
    }
    else if (fm == vital::constants::kDiode) {
      float ratio = getCutoffRatio(x, midi_c);
      cf op = onePoleResponse(ratio);
      cf hp_op = onePoleResponse(ratio / s0);
      cf high = cf(1.0f, 0.0f) - 2.0f * hp_op + hp_op * hp_op;
      cf hp_fb = hp_op * (cf(1.0f, 0.0f) - hp_op);
      cf hp_resp = safeDivide(high, cf(1.0f, 0.0f) - hp_fb);
      hp_resp = cf(1.0f, 0.0f) + db24 * (hp_resp - cf(1.0f, 0.0f));
      cf loop = op * op;
      cf series = 0.125f * loop * loop;
      cf chain = safeDivide(series, cf(1.0f, 0.0f) + series - loop);
      response = safeDivide(drv * chain, cf(1.0f, 0.0f) + res * chain) * hp_resp;
    }
    else if (fm == vital::constants::kFormant) {
      cf sum(0.0f, 0.0f);
      for (int k = 0; k < 4; ++k) {
        float g = getCutoffRatio(x, f_cut[k]);
        cf g2(g * g, 0.0f);
        cf den = g2 + cf(0.0f, g * f_res[k]) + cf(-1.0f, 0.0f);
        cf num = -f_low[k] * cf(1.0f, 0.0f) + f_band[k] * cf(0.0f, g) + f_high[k] * g2;
        sum += safeDivide(num, den);
      }
      response = sum;
    }
    else if (fm == vital::constants::kComb) {
      float shift = (comb_fb == vital::CombFilter::kNegativeFlange) ? 12.0f : 0.0f;
      float max_cycles = (comb_fb == vital::CombFilter::kComb) ? 6.0f : 8.0f;
      float ratio = getCutoffRatio(x, midi_c + shift);
      float max_step = (ratio >= max_cycles) ? 1.0f : 0.0f;
      cf delay(std::cos(2.0f * kPi * ratio), -std::sin(2.0f * kPi * ratio));
      cf lp = onePoleResponse(getCutoffRatio(x, s2));
      cf hp = cf(1.0f, 0.0f) - lp;
      cf op = s0 * lp + s1 * hp;
      cf hp2 = cf(1.0f, 0.0f) - onePoleResponse(getCutoffRatio(x, s3));
      cf comb_chain = op * hp2;

      if (comb_fb == vital::CombFilter::kComb) {
        cf tick = res * delay;
        cf fin = cf(1.0f - 0.5f * std::fabs(res), 0.0f) * comb_chain;
        cf den = cf(1.0f, 0.0f) - tick * comb_chain;
        float rv = comb_chain.real() * std::fabs(res);
        cf env_den = (1.0f - alt) * cf(1.0f - rv, 0.0f) + alt * cf(1.0f + rv, 0.0f);
        den = max_step * env_den + (1.0f - max_step) * den;
        response = safeDivide(drv * fin, den);
      }
      else if (comb_fb == vital::CombFilter::kPositiveFlange) {
        cf fin = cf(0.70710678f, 0.0f) * comb_chain;
        cf den = cf(1.0f, 0.0f) - res * delay;
        cf rv = comb_chain * res;
        cf env_den = (1.0f - alt) * (delay * (cf(1.0f, 0.0f) - rv)) + alt * (-delay * (cf(1.0f, 0.0f) + rv));
        den = max_step * env_den + (1.0f - max_step) * den;
        response = cf(0.70710678f * drv, 0.0f) + safeDivide(fin, den) * delay;
      }
      else {
        cf fin = cf(0.70710678f, 0.0f) * comb_chain;
        cf den = cf(1.0f, 0.0f) + res * delay * comb_chain;
        cf rv = -comb_chain * res;
        cf env_den = (1.0f - alt) * (delay * (cf(1.0f, 0.0f) - rv)) + alt * (-delay * (cf(1.0f, 0.0f) + rv));
        den = max_step * env_den + (1.0f - max_step) * den;
        response = cf(0.70710678f * drv, 0.0f) - safeDivide(fin, den) * delay;
      }
    }
    else if (fm == vital::constants::kPhase) {
      float g = getCutoffRatio(x, midi_c);
      cf op = onePoleResponse(g);
      cf ap = cf(1.0f, 0.0f) - 2.0f * op;
      cf hp = ap * ap;
      cf p1 = hp * hp;
      cf p3 = p1 * p1;
      cf p5 = p3 * p1;
      cf chain = s0 * p1 + s1 * p3 + s2 * p5;
      float inv = 1.0f - 2.0f * db24;
      cf fb_chain = chain * onePoleResponse(0.05f * g) * (cf(1.0f, 0.0f) - onePoleResponse(20.0f * g));
      cf ph_resp = safeDivide(chain, cf(1.0f, 0.0f) - inv * res * fb_chain);
      response = cf(0.5f, 0.0f) + 0.5f * inv * ph_resp;
    }

    out_norm_y[i] = responseToNormY(response);
  }
}

void FilterPickerModal::rebuildCanvas() {
  int lw = getWidth();
  int lh = getHeight();
  if (lw <= 10 || lh <= 10 || target_filter_ == nullptr)
    return;

  int mult = std::max(1, getPixelMultiple());
  float ratio = std::max(0.75f, getSizeRatio());
  int img_w = lw * mult;
  int img_h = lh * mult;

  Image img(Image::ARGB, img_w, img_h, true);
  Graphics g(img);
  g.addTransform(AffineTransform::scale(static_cast<float>(mult)));

  // Translucent backdrop
  g.fillAll(Colour(0xc406080c));

  // Modal body shell
  float panel_r = std::round(12.0f * ratio);
  g.setColour(Colour(0xff14171d));
  g.fillRoundedRectangle(panel_bounds_, panel_r);
  g.setColour(Colour(0x28ffffff));
  g.drawRoundedRectangle(panel_bounds_.reduced(0.5f), panel_r, 1.0f);

  // Header Row 1
  float inner_pad = std::round(14.0f * ratio);
  float hdr_h = std::round(40.0f * ratio);
  float hdr_y = panel_bounds_.getY();

  const Colour amber(0xffff9f43);
  const Colour cyan(0xff64d2ff);
  const Colour text_hi(0xfff2f5f9);
  const Colour text_dim(0xff8e96a6);

  Font title_font = Fonts::instance()->proportional_regular().withPointHeight(std::round(14.0f * ratio));
  g.setFont(title_font);
  g.setColour(text_hi);
  g.drawText(NovaType::ascii(target_filter_->getFilterHeaderTitle() + " TYPE"),
             Rectangle<float>(panel_bounds_.getX() + inner_pad, hdr_y, std::round(140.0f * ratio), hdr_h),
             Justification::centredLeft, true);

  // Power toggle pill
  bool is_on = target_filter_->isActive();
  float pr = std::min(power_bounds_.getHeight() * 0.5f, 12.0f * ratio);
  g.setColour(is_on ? amber.withAlpha(power_hovered_ ? 0.30f : 0.18f)
                    : Colour(power_hovered_ ? 0xff363b47 : 0xff22262f));
  g.fillRoundedRectangle(power_bounds_, pr);
  g.setColour(is_on ? amber.withAlpha(0.85f) : Colour(0x30ffffff));
  g.drawRoundedRectangle(power_bounds_.reduced(0.5f), pr, 1.0f);
  g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::round(10.5f * ratio)));
  g.setColour(is_on ? amber : text_dim);
  g.drawText(is_on ? "ON" : "BYPASSED", power_bounds_, Justification::centred, false);

  // Live status pill (ACTIVE vs PREVIEWING LIVE)
  bool previewing = (hovered_card_ >= 0 && hovered_card_ < static_cast<int>(cards_.size()));
  std::string active_label;
  if (previewing) {
    active_label = "PREVIEWING LIVE: " + std::string(strings::kFilterModelNames[cards_[hovered_card_].model]) +
                   " : " + filter_picker_detail::shortCardName(cards_[hovered_card_].model, cards_[hovered_card_].style);
  }
  else {
    active_label = "ACTIVE: " + std::string(strings::kFilterModelNames[committed_model_]) +
                   " : " + filter_picker_detail::shortCardName(committed_model_, committed_style_);
  }
  float status_x = power_bounds_.getRight() + std::round(14.0f * ratio);
  float hint_reserve = std::round(240.0f * ratio);
  float status_max_with_hint = close_bounds_.getX() - status_x - hint_reserve;
  float status_w = (status_max_with_hint >= std::round(120.0f * ratio))
                       ? std::min(std::round(340.0f * ratio), status_max_with_hint)
                       : std::max(60.0f * ratio, close_bounds_.getX() - status_x - std::round(12.0f * ratio));
  Font status_font = Fonts::instance()->proportional_regular().withPointHeight(std::round(11.0f * ratio));
  g.setFont(status_font);
  g.setColour(previewing ? amber : cyan);
  g.drawText(NovaType::ascii(String(active_label)),
             Rectangle<float>(status_x, hdr_y, status_w, hdr_h),
             Justification::centredLeft, true);

  // Right hint
  float hint_right = close_bounds_.getX() - std::round(12.0f * ratio);
  float hint_w = std::max(0.0f, hint_right - (status_x + status_w + std::round(8.0f * ratio)));
  if (hint_w > std::round(100.0f * ratio)) {
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::round(10.0f * ratio)));
    g.setColour(text_dim);
    g.drawText("Hover to audition  |  Click to apply  |  Space: Play/Pause",
               Rectangle<float>(status_x + status_w + std::round(8.0f * ratio), hdr_y, hint_w, hdr_h),
               Justification::centredRight, true);
  }

  // Close [X] button
  g.setColour(close_hovered_ ? Colour(0x38ffffff) : Colour(0x18ffffff));
  g.fillRoundedRectangle(close_bounds_, close_bounds_.getHeight() * 0.3f);
  Path xp;
  float cx = close_bounds_.getCentreX();
  float cy = close_bounds_.getCentreY();
  float xr = close_bounds_.getWidth() * 0.22f;
  xp.startNewSubPath(cx - xr, cy - xr);
  xp.lineTo(cx + xr, cy + xr);
  xp.startNewSubPath(cx + xr, cy - xr);
  xp.lineTo(cx - xr, cy + xr);
  g.setColour(close_hovered_ ? text_hi : text_dim);
  g.strokePath(xp, PathStrokeType(1.6f * ratio, PathStrokeType::mitered, PathStrokeType::rounded));

  // Header Row 2: Live Parameter Sculpting Strip
  for (int i = 0; i < kNumParamBars; ++i) {
    const auto& bar = param_bars_[i];
    bool is_res = (i == 1);
    float br = std::round(7.0f * ratio);
    g.setColour(Colour(0xff0d1015));
    g.fillRoundedRectangle(bar.bounds, br);
    g.setColour((dragging_bar_ == i || is_res) ? amber.withAlpha(dragging_bar_ == i ? 0.85f : 0.35f)
                                                : Colour(0x1cffffff));
    g.drawRoundedRectangle(bar.bounds.reduced(0.5f), br, 1.0f);

    float tx = bar.track_bounds.getX();
    float ty = bar.bounds.getY() + std::round(5.0f * ratio);
    float tw = bar.track_bounds.getWidth();
    float th = std::round(16.0f * ratio);
    Font label_font = Fonts::instance()->proportional_regular().withPointHeight(std::round(9.8f * ratio));
    Font val_font = Fonts::instance()->monospace().withPointHeight(std::round(10.5f * ratio));
    String bar_val = NovaType::ascii(String(filter_picker_detail::formatBarValue(bar.slider)));
    float label_need = label_font.getStringWidthFloat(String(bar.label)) + std::round(8.0f * ratio);
    float val_gap = std::round(6.0f * ratio);
    float label_draw_w = std::min(tw * 0.48f, label_need);
    float val_x = tx + label_draw_w + val_gap;
    float val_draw_w = std::max(24.0f * ratio, tx + tw - val_x);

    g.setFont(label_font);
    g.setColour(is_res ? amber.withAlpha(0.95f) : text_dim);
    g.drawText(bar.label, Rectangle<float>(tx, ty, label_draw_w, th), Justification::centredLeft, true);

    g.setFont(val_font);
    g.setColour(text_hi);
    g.drawText(bar_val,
               Rectangle<float>(val_x, ty, val_draw_w, th),
               Justification::centredRight, true);

    Rectangle<float> tr = bar.track_bounds;
    g.setColour(Colour(0x20ffffff));
    g.fillRoundedRectangle(tr, tr.getHeight() * 0.5f);

    if (bar.slider != nullptr) {
      float prop = static_cast<float>(std::clamp(bar.slider->valueToProportionOfLength(bar.slider->getValue()), 0.0, 1.0));
      Colour fill_c = is_res ? amber : cyan;
      if (bar.bipolar) {
        float mid = tr.getCentreX();
        float fx = tr.getX() + prop * tr.getWidth();
        float x0 = std::min(mid, fx);
        float fw = std::max(2.0f, std::fabs(fx - mid));
        g.setColour(fill_c);
        g.fillRoundedRectangle(Rectangle<float>(x0, tr.getY(), fw, tr.getHeight()), tr.getHeight() * 0.5f);
      }
      else {
        float fw = std::max(tr.getHeight(), prop * tr.getWidth());
        g.setColour(fill_c);
        g.fillRoundedRectangle(Rectangle<float>(tr.getX(), tr.getY(), fw, tr.getHeight()), tr.getHeight() * 0.5f);
      }
      float hx = tr.getX() + prop * tr.getWidth();
      float hr = tr.getHeight() * 0.72f;
      g.setColour(text_hi);
      g.fillEllipse(hx - hr, tr.getCentreY() - hr, hr * 2.0f, hr * 2.0f);
    }
  }

  // Row family badges
  for (int r = 0; r < kNumRows; ++r) {
    Rectangle<float> lb = row_label_bounds_[r];
    g.setColour(Colour(0xff101319));
    g.fillRoundedRectangle(lb, std::round(6.0f * ratio));
    g.setColour(Colour(0x14ffffff));
    g.drawRoundedRectangle(lb.reduced(0.5f), std::round(6.0f * ratio), 1.0f);

    float pad = std::round(8.0f * ratio);
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::round(11.0f * ratio)));
    g.setColour(text_hi);
    g.drawText(filter_picker_detail::kRows[r].name,
               Rectangle<float>(lb.getX() + pad, lb.getCentreY() - std::round(14.0f * ratio),
                                lb.getWidth() - 2.0f * pad, std::round(15.0f * ratio)),
               Justification::centredLeft, true);

    Font row_tag_font = Fonts::instance()->proportional_regular().withPointHeight(std::round(9.5f * ratio));
    float row_tag_w = row_tag_font.getStringWidthFloat(filter_picker_detail::kRows[r].tag);
    float row_tag_budget = lb.getWidth() - 2.0f * pad;
    if (row_tag_w > row_tag_budget && row_tag_w > 1.0f)
      row_tag_font = row_tag_font.withPointHeight(std::max(6.5f * ratio, std::round(9.5f * ratio) * (row_tag_budget / row_tag_w)));
    g.setFont(row_tag_font);
    g.setColour(text_dim);
    g.drawText(filter_picker_detail::kRows[r].tag,
               Rectangle<float>(lb.getX() + pad, lb.getCentreY() + std::round(1.0f * ratio),
                                row_tag_budget, std::round(13.0f * ratio)),
               Justification::centredLeft, true);
  }

  // 32 Visual Curve Cards
  float cutoff_norm = 0.5f;
  if (target_filter_->getCutoffSlider()) {
    float cval = static_cast<float>(target_filter_->getCutoffSlider()->getValue());
    cutoff_norm = std::clamp((cval - filter_picker_detail::kMinMidiNote) /
                                 (filter_picker_detail::kMaxMidiNote - filter_picker_detail::kMinMidiNote),
                             0.0f, 1.0f);
  }
  float zero_db_norm = (0.0f - filter_picker_detail::kMinDb) /
                       (filter_picker_detail::kMaxDb - filter_picker_detail::kMinDb);

  std::array<float, kCurvePoints> curve{};
  for (int i = 0; i < static_cast<int>(cards_.size()); ++i) {
    const CardItem& card = cards_[i];
    bool is_committed = (card.model == committed_model_ && card.style == committed_style_);
    bool is_hovered = (i == hovered_card_);
    float cr = std::round(7.0f * ratio);

    // Card shell
    g.setColour(is_hovered ? Colour(0xff1e2430) : (is_committed ? Colour(0xff1c1b18) : Colour(0xff0d1015)));
    g.fillRoundedRectangle(card.bounds, cr);

    // Plot recessed well
    g.setColour(Colour(0xff080a0d));
    g.fillRoundedRectangle(card.plot_bounds, std::round(4.0f * ratio));

    // Hairlines: 0 dB line + cutoff marker tick
    float pb_x = card.plot_bounds.getX();
    float pb_y = card.plot_bounds.getY();
    float pb_w = card.plot_bounds.getWidth();
    float pb_h = card.plot_bounds.getHeight();
    float zero_y = pb_y + (1.0f - zero_db_norm) * pb_h;
    g.setColour(Colour(0x18ffffff));
    g.fillRect(pb_x + 2.0f, zero_y, pb_w - 4.0f, 1.0f);

    if (card.model != vital::constants::kFormant) {
      float cx_tick = pb_x + cutoff_norm * pb_w;
      g.setColour(Colour(0x1c64d2ff));
      g.fillRect(cx_tick, pb_y + 2.0f, 1.0f, pb_h - 4.0f);
    }

    // Evaluate and draw exact frequency response curve
    evaluateCurve(card.model, card.style, curve);

    Path stroke_path;
    Path fill_path;
    for (int p = 0; p < kCurvePoints; ++p) {
      float px = pb_x + pb_w * (static_cast<float>(p) / static_cast<float>(kCurvePoints - 1));
      float py = pb_y + 2.0f + (1.0f - curve[p]) * std::max(4.0f, pb_h - 4.0f);
      if (p == 0) {
        stroke_path.startNewSubPath(px, py);
        fill_path.startNewSubPath(px, pb_y + pb_h);
        fill_path.lineTo(px, py);
      }
      else {
        stroke_path.lineTo(px, py);
        fill_path.lineTo(px, py);
      }
    }
    fill_path.lineTo(pb_x + pb_w, pb_y + pb_h);
    fill_path.closeSubPath();

    Colour accent = (is_hovered || is_committed) ? amber : cyan;
    g.saveState();
    g.reduceClipRegion(card.plot_bounds.toNearestInt());
    ColourGradient grad(accent.withAlpha(is_hovered ? 0.34f : (is_committed ? 0.28f : 0.16f)),
                        pb_x, pb_y,
                        accent.withAlpha(0.02f),
                        pb_x, pb_y + pb_h, false);
    g.setGradientFill(grad);
    g.fillPath(fill_path);
    g.setColour(accent.withAlpha(is_hovered ? 1.0f : (is_committed ? 0.95f : 0.72f)));
    g.strokePath(stroke_path, PathStrokeType((is_hovered ? 2.0f : 1.55f) * ratio,
                                             PathStrokeType::curved, PathStrokeType::rounded));
    g.restoreState();

    // Card title row
    float tx = card.bounds.getX() + std::round(7.0f * ratio);
    float ty = card.plot_bounds.getBottom() + std::round(1.0f * ratio);
    float th = card.bounds.getBottom() - ty - std::round(2.0f * ratio);
    float tw = card.bounds.getWidth() - std::round(14.0f * ratio);

    if (is_committed) {
      float dot_d = std::round(5.5f * ratio);
      g.setColour(amber);
      g.fillEllipse(tx, ty + (th - dot_d) * 0.5f, dot_d, dot_d);
      tx += dot_d + std::round(4.5f * ratio);
      tw -= (dot_d + std::round(4.5f * ratio));
    }

    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::round(10.0f * ratio)));
    g.setColour(is_hovered ? text_hi : (is_committed ? amber : Colour(0xffd0d5df)));
    g.drawText(NovaType::ascii(String(card.title)),
               Rectangle<float>(tx, ty, std::max(10.0f, tw), std::max(10.0f, th)),
               Justification::centredLeft, true);

    // Card border highlight
    if (is_hovered) {
      g.setColour(amber.withAlpha(0.95f));
      g.drawRoundedRectangle(card.bounds.reduced(0.75f), cr, 1.5f);
    }
    else if (is_committed) {
      g.setColour(amber.withAlpha(0.55f));
      g.drawRoundedRectangle(card.bounds.reduced(0.5f), cr, 1.1f);
    }
    else {
      g.setColour(Colour(0x16ffffff));
      g.drawRoundedRectangle(card.bounds.reduced(0.5f), cr, 1.0f);
    }
  }

  canvas_.setOwnImage(img);
  dirty_ = false;
}

void FilterPickerModal::initOpenGlComponents(OpenGlWrapper& open_gl) {
  canvas_.init(open_gl);
  SynthSection::initOpenGlComponents(open_gl);
}

void FilterPickerModal::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  (void)animate;
  if (!isVisible() || getWidth() <= 0 || getHeight() <= 0)
    return;

  if (dirty_)
    rebuildCanvas();

  Rectangle<int> view_bounds(getLocalBounds());
  OpenGlComponent::setViewPort(this, view_bounds, open_gl);

  int mult = std::max(1, getPixelMultiple());
  int cw = canvas_.getImageWidth();
  int ch = canvas_.getImageHeight();
  if (cw <= 0 || ch <= 0)
    return;

  float image_width = static_cast<float>(vital::utils::nextPowerOfTwo(cw));
  float image_height = static_cast<float>(vital::utils::nextPowerOfTwo(ch));
  float width_ratio = image_width / static_cast<float>(mult * std::max(1, getWidth()));
  float height_ratio = image_height / static_cast<float>(mult * std::max(1, getHeight()));

  canvas_.setTopLeft(-1.0f, 1.0f);
  canvas_.setTopRight(2.0f * width_ratio - 1.0f, 1.0f);
  canvas_.setBottomLeft(-1.0f, 1.0f - 2.0f * height_ratio);
  canvas_.setBottomRight(2.0f * width_ratio - 1.0f, 1.0f - 2.0f * height_ratio);
  canvas_.drawImage(open_gl);
}

void FilterPickerModal::destroyOpenGlComponents(OpenGlWrapper& open_gl) {
  canvas_.destroy(open_gl);
  SynthSection::destroyOpenGlComponents(open_gl);
}
