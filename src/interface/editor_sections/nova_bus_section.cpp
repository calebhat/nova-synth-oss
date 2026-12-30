/* NOVA Synth Producer Output Bus & Live A/B/C Compare Panel (GPLv3) */

#include "nova_bus_section.h"

#include "fonts.h"
#include "nova_fx_telemetry.h"
#include "nova_sidechain_bus.h"
#include "nova_type.h"
#include "skin.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

#include <algorithm>
#include <cmath>

namespace {
  const char* kSlotNames[3] = { "A", "B", "C" };
  const char* kPumpRateLabels[5] = { "1/4", "1/2", "1/1", "1/8", "KICK" };
  const char* kPumpRateMenuLabels[5] = {
    "1/4 Note",
    "1/2 Note",
    "1 Bar",
    "1/8 Note",
    "Kick Sidechain"
  };
} // namespace

NovaBusSection::BusTelemetryStrip::BusTelemetryStrip()
    : OpenGlImageComponent("NovaBusTelemetryStrip") {
  setInterceptsMouseClicks(false, false);
  setUseAlpha(true);
}

bool NovaBusSection::BusTelemetryStrip::updateTelemetry(float gr_db, float out_peak_db, float clip_gr_db,
                                                        bool bypassed, float size_ratio) {
  bool changed = (std::abs(gr_db - gr_db_) >= 0.20f) ||
                 (std::abs(out_peak_db - out_peak_db_) >= 0.45f) ||
                 (std::abs(clip_gr_db - clip_gr_db_) >= 0.10f) ||
                 (bypassed != bypassed_) ||
                 (std::abs(size_ratio - size_ratio_) >= 0.02f);
  if (!changed)
    return false;
  gr_db_ = gr_db;
  out_peak_db_ = out_peak_db;
  clip_gr_db_ = clip_gr_db;
  bypassed_ = bypassed;
  size_ratio_ = size_ratio;
  redrawImage(true);
  return true;
}

void NovaBusSection::BusTelemetryStrip::paint(Graphics& g) {
  float w = static_cast<float>(getWidth());
  float h = static_cast<float>(getHeight());
  if (w < 36.0f || h < 12.0f)
    return;

  float scale = std::clamp(size_ratio_, 0.55f, 3.0f);
  Rectangle<float> bg(0.5f, 0.5f, w - 1.0f, h - 1.0f);
  g.setColour(Colour(0xff0a0b0d));
  g.fillRoundedRectangle(bg, 4.0f * scale);
  g.setColour(Colour(0x16ffffff));
  g.drawRoundedRectangle(bg, 4.0f * scale, 0.8f);

  float pad_x = 4.0f * scale;
  float inner_w = std::max(12.0f, w - 2.0f * pad_x);
  float bar_h = std::max(3.0f, std::min(4.5f, h * 0.20f));
  float gr_y = h * 0.28f - bar_h * 0.5f;
  float pk_y = h * 0.72f - bar_h * 0.5f;

  // Top bar: Gain Reduction (Pump / Low SC / Vocal Pocket)
  float gr_norm = bypassed_ ? 0.0f : std::clamp(gr_db_ / 18.0f, 0.0f, 1.0f);
  g.setColour(Colour(0x1cffffff));
  g.fillRoundedRectangle(pad_x, gr_y, inner_w, bar_h, bar_h * 0.5f);
  if (gr_norm > 0.01f) {
    float fw = std::max(2.0f, gr_norm * inner_w);
    g.setColour(Colour(0xff00e5ff));
    g.fillRoundedRectangle(pad_x + inner_w - fw, gr_y, fw, bar_h, bar_h * 0.5f);
  }

  // Bottom bar: Output Peak + Clip Alert
  float pk_norm = std::clamp((out_peak_db_ + 60.0f) / 60.0f, 0.0f, 1.0f);
  g.setColour(Colour(0x1cffffff));
  g.fillRoundedRectangle(pad_x, pk_y, inner_w, bar_h, bar_h * 0.5f);
  if (pk_norm > 0.01f) {
    float fw = std::max(2.0f, pk_norm * inner_w);
    bool hot = (out_peak_db_ >= -0.1f || clip_gr_db_ >= 0.1f);
    bool warn = (out_peak_db_ >= -3.0f);
    Colour pc = bypassed_ ? Colour(0xff6b7280)
              : (hot ? Colour(0xffff453a) : (warn ? Colour(0xffffb340) : Colour(0xff30d158)));
    g.setColour(pc);
    g.fillRoundedRectangle(pad_x, pk_y, fw, bar_h, bar_h * 0.5f);
  }

  // Compact numeric readout when space permits (e.g. Perform card or wide console)
  if (w >= 120.0f) {
    g.setFont(NovaType::paramLabel(std::clamp(7.8f * scale, 7.0f, 9.5f)));
    String txt;
    if (bypassed_)
      txt = "BYPASS";
    else if (clip_gr_db_ >= 0.1f)
      txt = "CLIP -" + String(clip_gr_db_, 1);
    else if (gr_db_ >= 0.2f)
      txt = "GR -" + String(gr_db_, 1) + " dB";
    else if (out_peak_db_ > -60.0f)
      txt = String(out_peak_db_, 1) + " dB";
    else
      txt = "OUT";
    g.setColour(bypassed_ ? Colour(0xffffb340)
              : (clip_gr_db_ >= 0.1f ? Colour(0xffff453a)
              : (gr_db_ >= 0.2f ? Colour(0xff64d2ff) : Colour(0xff8e939b))));
    g.drawText(txt, static_cast<int>(pad_x), 0, static_cast<int>(inner_w), static_cast<int>(h),
               Justification::centredRight, false);
  }
}

NovaBusSection::NovaBusSection(String name) : SynthSection(name), pump_rate_index_(0) {
  // NOVA 2.0: the always-filled cyan "NOVA LIVE" pill is replaced by a painted green dot + "LIVE"
  // caption (color means state, not decoration). The button is kept hidden for compatibility.
  live_badge_ = std::make_unique<OpenGlToggleButton>("NOVA LIVE");
  live_badge_->setUiButton(true);
  live_badge_->setToggleState(true, dontSendNotification);
  live_badge_->setInterceptsMouseClicks(false, false);
  addChildComponent(live_badge_.get());
  addOpenGlComponent(live_badge_->getGlComponent());
  live_badge_->getGlComponent()->setVisible(false);

  // A | B | C segmented control: transparent segments on a painted capsule; only the active
  // snapshot is filled (in its ATOM pad identity colour).
  for (int i = 0; i < 3; ++i) {
    slot_buttons_[i] = std::make_unique<OpenGlToggleButton>(kSlotNames[i]);
    slot_buttons_[i]->setUiButton(false);
    slot_buttons_[i]->addListener(this);
    addAndMakeVisible(slot_buttons_[i].get());
    addOpenGlComponent(slot_buttons_[i]->getGlComponent());
  }

  // Ghost buttons: no fill until hover.
  snap_save_btn_ = std::make_unique<OpenGlToggleButton>("Save");
  snap_save_btn_->setDropdownArrow(true);
  snap_save_btn_->setUiButton(false);
  snap_save_btn_->setColour(Skin::kUiButton, Colour(0x00000000));
  snap_save_btn_->setColour(Skin::kUiButtonHover, Colour(0x14ffffff));
  snap_save_btn_->setColour(Skin::kUiButtonPressed, Colour(0x0affffff));
  snap_save_btn_->setColour(Skin::kUiButtonText, Colour(0xffc9cdd3));
  snap_save_btn_->addListener(this);
  addAndMakeVisible(snap_save_btn_.get());
  addOpenGlComponent(snap_save_btn_->getGlComponent());

  pump_rate_btn_ = std::make_unique<OpenGlToggleButton>("1/4");
  pump_rate_btn_->setDropdownArrow(true);
  pump_rate_btn_->setUiButton(false);
  pump_rate_btn_->setColour(Skin::kUiButton, Colour(0x00000000));
  pump_rate_btn_->setColour(Skin::kUiButtonHover, Colour(0x14ffffff));
  pump_rate_btn_->setColour(Skin::kUiButtonPressed, Colour(0x0affffff));
  pump_rate_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f3f5));
  pump_rate_btn_->addListener(this);
  addAndMakeVisible(pump_rate_btn_.get());
  addOpenGlComponent(pump_rate_btn_->getGlComponent());

  sub_mono_knob_ = std::make_unique<SynthSlider>("nova_sub_mono_hz");
  addSlider(sub_mono_knob_.get());
  sub_mono_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  sub_mono_knob_->setPopupPlacement(BubbleComponent::above);

  pocket_hpf_knob_ = std::make_unique<SynthSlider>("nova_pocket_hpf_hz");
  addSlider(pocket_hpf_knob_.get());
  pocket_hpf_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  pocket_hpf_knob_->setPopupPlacement(BubbleComponent::above);

  sc_low_knob_ = std::make_unique<SynthSlider>("nova_sc_low_db");
  addSlider(sc_low_knob_.get());
  sc_low_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  sc_low_knob_->setPopupPlacement(BubbleComponent::above);

  pump_depth_knob_ = std::make_unique<SynthSlider>("nova_pump_depth");
  addSlider(pump_depth_knob_.get());
  pump_depth_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  pump_depth_knob_->setPopupPlacement(BubbleComponent::above);

  vocal_pocket_knob_ = std::make_unique<SynthSlider>("nova_vocal_pocket_db");
  addSlider(vocal_pocket_knob_.get());
  vocal_pocket_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  vocal_pocket_knob_->setPopupPlacement(BubbleComponent::above);

  output_trim_knob_ = std::make_unique<SynthSlider>("nova_output_trim_db");
  addSlider(output_trim_knob_.get());
  output_trim_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  output_trim_knob_->setPopupPlacement(BubbleComponent::above);

  telemetry_strip_ = std::make_unique<BusTelemetryStrip>();
  addAndMakeVisible(telemetry_strip_.get());
  addOpenGlComponent(telemetry_strip_.get());
}

NovaBusSection::~NovaBusSection() = default;

void NovaBusSection::paintBackground(Graphics& g) {
  paintBody(g);
  paintBorder(g);

  bool perform = layout_mode_ == kPerformCard;

  if (perform) {
    // T1 module titles inside the Perform card.
    int pad = static_cast<int>(24 * size_ratio_);
    int title_h = static_cast<int>(18 * size_ratio_);
    g.setColour(findColour(Skin::kHeadingText, true));
    g.setFont(NovaType::moduleTitle(size_ratio_));
    g.drawText("Snapshots", pad, pad, getWidth() - 2 * pad, title_h, Justification::centredLeft, false);
    int bus_title_y = snap_save_btn_->getBottom() + static_cast<int>(28 * size_ratio_);
    g.drawText("Output Bus", pad, bus_title_y, getWidth() - 2 * pad, title_h, Justification::centredLeft, false);
  }

  // A | B | C capsule behind the transparent segments (T3 well).
  Rectangle<int> segment = getSegmentBounds();
  if (!segment.isEmpty()) {
    Colour well = findColour(Skin::kWellBackground, true);
    g.setColour(well.isTransparent() ? findColour(Skin::kWidgetBackground, true) : well);
    float rounding = perform ? 10.0f * size_ratio_ : segment.getHeight() * 0.5f;
    g.fillRoundedRectangle(segment.toFloat(), rounding);
  }

  // LIVE: signal dot reflects bypass / SHM sidechain link state (color = state, not decoration).
  Rectangle<int> live = getLiveBounds();
  if (!live.isEmpty()) {
    float dot = std::max(4.0f, 6.0f * size_ratio_);
    float dot_x = live.getX();
    float dot_y = live.getCentreY() - dot * 0.5f;
    Colour dot_col = bypassed_ ? Colour(0xffffb340)
                   : (sc_source_mode_ > 0u ? Colour(0xff00e5ff) : Colour(0xff30d158));
    g.setColour(dot_col);
    g.fillEllipse(dot_x, dot_y, dot, dot);
    setLabelFont(g);
    if (bypassed_)
      g.setColour(Colour(0xffffb340));
    int text_x = static_cast<int>(dot_x + dot + 6.0f * size_ratio_);
    const char* status_lbl = bypassed_ ? "DRY" : (sc_source_mode_ > 0u ? "SC" : "LIVE");
    g.drawText(status_lbl, text_x, live.getY(), live.getRight() - text_x, live.getHeight(),
               Justification::centredLeft, false);
  }

  // "RATE" caption left of the pump-rate ghost button.
  setLabelFont(g);
  int rate_lbl_w = static_cast<int>(40 * size_ratio_);
  g.drawText("RATE", pump_rate_btn_->getX() - rate_lbl_w - static_cast<int>(4 * size_ratio_),
             pump_rate_btn_->getY(), rate_lbl_w, pump_rate_btn_->getHeight(), Justification::centredRight, false);

  // T2 labels directly beneath each knob.
  int label_h = static_cast<int>(findValue(Skin::kLabelBackgroundHeight));
  auto drawCap = [&](Component* c, const String& text) {
    if (!c)
      return;
    int cx = c->getX() + c->getWidth() / 2;
    int w = std::max(c->getWidth(), static_cast<int>(84 * size_ratio_));
    g.drawText(text, cx - w / 2, c->getBottom(), w, label_h, Justification::centred, false);
  };

  drawCap(sub_mono_knob_.get(), "SUB MONO");
  drawCap(pocket_hpf_knob_.get(), "POCKET HPF");
  drawCap(sc_low_knob_.get(), "LOW SC");
  drawCap(pump_depth_knob_.get(), "PUMP");
  drawCap(vocal_pocket_knob_.get(), "VOX PKT");
  drawCap(output_trim_knob_.get(), "TRIM");

  paintKnobShadows(g);
  paintChildrenBackgrounds(g);
}

void NovaBusSection::setLayoutMode(LayoutMode mode) {
  if (layout_mode_ == mode)
    return;
  layout_mode_ = mode;
  resized();
  repaintBackground();
}

Rectangle<int> NovaBusSection::getSegmentBounds() const {
  if (slot_buttons_[0] == nullptr || slot_buttons_[2] == nullptr)
    return {};
  int inset = std::max(1, static_cast<int>(std::round(2.0f * size_ratio_)));
  return slot_buttons_[0]->getBounds().getUnion(slot_buttons_[2]->getBounds()).expanded(inset);
}

Rectangle<int> NovaBusSection::getLiveBounds() const {
  return live_badge_ ? live_badge_->getBounds() : Rectangle<int>();
}

void NovaBusSection::layoutConsole() {
  float r = size_ratio_;
  int w = getWidth();
  int h = getHeight();
  int pad = std::max(3, static_cast<int>(std::round(12.0f * r)));
  int top_row_h = static_cast<int>(std::round(36.0f * r));
  int btn_h = std::max(12, static_cast<int>(std::round(26.0f * r)));
  int btn_y = (top_row_h - btn_h) / 2 + static_cast<int>(std::round(4.0f * r));
  int x = pad;

  // [ * LIVE ]  [ A | B | C ]  [ Save v ]                    RATE [ 1/2 v ]
  int live_w = static_cast<int>(52 * r);
  live_badge_->setBounds(x, btn_y, live_w, btn_h);
  x += live_w + static_cast<int>(8 * r);

  int slot_w = static_cast<int>(34 * r);
  int seg_inset = std::max(1, static_cast<int>(std::round(2.0f * r)));
  for (int i = 0; i < 3; ++i)
    slot_buttons_[i]->setBounds(x + seg_inset + i * slot_w, btn_y + seg_inset, slot_w, btn_h - 2 * seg_inset);
  x += 3 * slot_w + 2 * seg_inset + static_cast<int>(8 * r);

  int save_w = static_cast<int>(64 * r);
  snap_save_btn_->setBounds(x, btn_y, save_w, btn_h);

  int rate_w = static_cast<int>(64 * r);
  pump_rate_btn_->setBounds(w - pad - rate_w, btn_y, rate_w, btn_h);

  // Slim live GR + Output Peak strip centered in the open gap between Save and RATE.
  if (telemetry_strip_) {
    int rate_lbl_w = static_cast<int>(40 * r);
    int strip_x = snap_save_btn_->getRight() + static_cast<int>(8 * r);
    int strip_right = pump_rate_btn_->getX() - rate_lbl_w - static_cast<int>(10 * r);
    int strip_w = strip_right - strip_x;
    if (strip_w >= static_cast<int>(40 * r)) {
      int strip_h = std::max(14, btn_h - static_cast<int>(6 * r));
      telemetry_strip_->setVisible(true);
      telemetry_strip_->setBounds(strip_x, btn_y + (btn_h - strip_h) / 2, strip_w, strip_h);
    }
    else {
      telemetry_strip_->setVisible(false);
    }
  }

  // Six producer-bus knobs with T2 captions underneath.
  int bus_y = top_row_h + static_cast<int>(8 * r);
  int label_reserve = static_cast<int>(findValue(Skin::kLabelBackgroundHeight)) + std::max(2, static_cast<int>(std::round(6.0f * r)));
  int knob_h = std::max(16, h - bus_y - label_reserve);
  int cell_w = (w - 2 * pad) / 6;
  SynthSlider* knobs[6] = { sub_mono_knob_.get(), pocket_hpf_knob_.get(), sc_low_knob_.get(),
                            pump_depth_knob_.get(), vocal_pocket_knob_.get(), output_trim_knob_.get() };
  for (int i = 0; i < 6; ++i) {
    knobs[i]->setKnobSizeScale(1.0f);
    knobs[i]->setBounds(pad + i * cell_w, bus_y, cell_w, knob_h);
  }
}

void NovaBusSection::layoutPerformCard() {
  float r = size_ratio_;
  int w = getWidth();
  int h = getHeight();
  int pad = static_cast<int>(24 * r);
  int inner_w = w - 2 * pad;

  // Large A | B | C segmented control.
  int seg_y = pad + static_cast<int>(26 * r);
  int seg_h = static_cast<int>(56 * r);
  int seg_inset = std::max(1, static_cast<int>(std::round(4.0f * r)));
  int slot_w = (inner_w - 2 * seg_inset) / 3;
  for (int i = 0; i < 3; ++i)
    slot_buttons_[i]->setBounds(pad + seg_inset + i * slot_w, seg_y + seg_inset, slot_w, seg_h - 2 * seg_inset);

  // [ Save v ]        [ * LIVE ]        RATE [ 1/2 v ]
  int row_y = seg_y + seg_h + static_cast<int>(12 * r);
  int row_h = static_cast<int>(30 * r);
  snap_save_btn_->setBounds(pad, row_y, static_cast<int>(96 * r), row_h);
  int live_w = static_cast<int>(60 * r);
  live_badge_->setBounds(pad + (inner_w - live_w) / 2, row_y, live_w, row_h);
  int rate_w = static_cast<int>(72 * r);
  pump_rate_btn_->setBounds(w - pad - rate_w, row_y, rate_w, row_h);

  // Slim live GR + Output Peak strip aligned right of the "Output Bus" title row.
  if (telemetry_strip_) {
    int bus_title_y = snap_save_btn_->getBottom() + static_cast<int>(28 * r);
    int title_h = static_cast<int>(18 * r);
    int strip_w = std::min(static_cast<int>(188 * r), inner_w / 2);
    telemetry_strip_->setVisible(true);
    telemetry_strip_->setBounds(w - pad - strip_w, bus_title_y, strip_w, std::max(16, title_h));
  }

  // 3 x 2 Output Bus grid below the "Output Bus" title (capped cell height to avoid vertical voids).
  int grid_y = row_y + row_h + static_cast<int>(28 * r) + static_cast<int>(18 * r) + static_cast<int>(10 * r);
  int grid_h = std::max(80, h - pad - grid_y);
  int cell_w = inner_w / 3;
  int max_cell_h = static_cast<int>(std::round(112.0f * r));
  int cell_h = std::min(max_cell_h, grid_h / 2);
  int grid_start_y = grid_y + std::max(0, (grid_h - 2 * cell_h) / 2);
  int label_reserve = static_cast<int>(findValue(Skin::kLabelBackgroundHeight)) + static_cast<int>(8 * r);
  SynthSlider* knobs[6] = { sub_mono_knob_.get(), pocket_hpf_knob_.get(), sc_low_knob_.get(),
                            pump_depth_knob_.get(), vocal_pocket_knob_.get(), output_trim_knob_.get() };
  for (int i = 0; i < 6; ++i) {
    int col = i % 3;
    int row = i / 3;
    knobs[i]->setKnobSizeScale(1.42f);
    knobs[i]->setBounds(pad + col * cell_w, grid_start_y + row * cell_h, cell_w, std::max(36, cell_h - label_reserve));
  }
}

void NovaBusSection::resized() {
  setSkinValue(Skin::kKnobOffset, 0.0f);

  if (layout_mode_ == kPerformCard)
    layoutPerformCard();
  else
    layoutConsole();

  SynthSection::resized();
  updateSnapshotButtons();
  updateRateButtonText();
  snap_save_btn_->getGlComponent()->setColors();
}

void NovaBusSection::reset() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (gui && gui->getSynth()) {
    auto& controls = gui->getSynth()->getControls();
    if (controls.count("nova_pump_rate"))
      pump_rate_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_pump_rate"]->value())), 0, 4);
  }
  SynthSection::reset();
  updateRateButtonText();
  updateSnapshotButtons();
}

void NovaBusSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_pump_rate"))
    pump_rate_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_pump_rate"]->value())), 0, 4);
  updateRateButtonText();
  updateSnapshotButtons();
}

void NovaBusSection::updateRateButtonText() {
  int idx = std::clamp(pump_rate_index_, 0, 4);
  pump_rate_btn_->setText(kPumpRateLabels[idx]);
  // Ghost button: value text in T3 primary; KICK sidechain shows in the signal green.
  pump_rate_btn_->setColour(Skin::kUiButton, Colour(0x00000000));
  pump_rate_btn_->setColour(Skin::kUiButtonText, idx == 4 ? Colour(0xff30d158) : Colour(0xfff2f3f5));
  pump_rate_btn_->getGlComponent()->setColors();
}

void NovaBusSection::updateSnapshotButtons() {
  // ATOM pad identity colours (A cyan, B green, C orange) in the calmer Apple dark-mode tones.
  static const Colour kActiveSlotBg[3] = {
    Colour(0xff64d2ff),
    Colour(0xff30d158),
    Colour(0xffff9f0a)
  };

  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = gui ? gui->getSynth() : nullptr;
  std::string active = synth ? synth->getActiveSnapshot() : "";
  Colour empty_text = findColour(Skin::kLabelText, true);
  if (empty_text.isTransparent())
    empty_text = Colour(0xff8e939b);

  for (int i = 0; i < 3; ++i) {
    std::string slot(kSlotNames[i]);
    bool is_active = (active == slot);
    bool has_data = synth ? synth->hasSnapshot(slot) : false;
    slot_buttons_[i]->setUiButton(is_active);
    if (is_active) {
      slot_buttons_[i]->setColour(Skin::kUiActionButton, kActiveSlotBg[i]);
      slot_buttons_[i]->setColour(Skin::kUiActionButtonHover, kActiveSlotBg[i].brighter(0.15f));
      slot_buttons_[i]->setColour(Skin::kUiActionButtonPressed, kActiveSlotBg[i].darker(0.15f));
      slot_buttons_[i]->setColour(Skin::kUiButtonText, Colour(0xff06121a));
    }
    else {
      // Transparent segment on the capsule: populated slots show their identity colour as text.
      slot_buttons_[i]->setColour(Skin::kUiButton, Colour(0x00000000));
      slot_buttons_[i]->setColour(Skin::kUiButtonHover, Colour(0x14ffffff));
      slot_buttons_[i]->setColour(Skin::kUiButtonPressed, Colour(0x0affffff));
      slot_buttons_[i]->setColour(Skin::kUiButtonText, has_data ? kActiveSlotBg[i] : empty_text);
    }
    slot_buttons_[i]->setToggleState(is_active, dontSendNotification);
    slot_buttons_[i]->getGlComponent()->setColors();
  }
}

void NovaBusSection::buttonClicked(Button* clicked_button) {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = gui ? gui->getSynth() : nullptr;

  if (clicked_button == pump_rate_btn_.get()) {
    PopupItems options;
    for (int i = 0; i < 5; ++i)
      options.addItem(i + 1, kPumpRateMenuLabels[i], i == pump_rate_index_);
    Point<int> pos(pump_rate_btn_->getX(), pump_rate_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 5)
        return;
      pump_rate_index_ = selection - 1;
      updateRateButtonText();
      SynthGuiInterface* g2 = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* s2 = g2 ? g2->getSynth() : nullptr;
      if (s2) {
        s2->beginChangeGesture("nova_pump_rate");
        s2->valueChangedInternal("nova_pump_rate", static_cast<vital::mono_float>(pump_rate_index_));
        s2->endChangeGesture("nova_pump_rate");
      }
    });
    pump_rate_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == snap_save_btn_.get()) {
    PopupItems options;
    std::string active = synth ? synth->getActiveSnapshot() : "A";
    options.addItem(1, "Save to A (Verse)", active == "A");
    options.addItem(2, "Save to B (Drop)", active == "B");
    options.addItem(3, "Save to C (Build)", active == "C");
    Point<int> pos(snap_save_btn_->getX(), snap_save_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 3)
        return;
      SynthGuiInterface* g2 = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* s2 = g2 ? g2->getSynth() : nullptr;
      if (s2) {
        s2->saveSnapshot(kSlotNames[selection - 1]);
        updateSnapshotButtons();
      }
    });
    snap_save_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  for (int i = 0; i < 3; ++i) {
    if (clicked_button == slot_buttons_[i].get()) {
      if (synth) {
        std::string slot(kSlotNames[i]);
        ModifierKeys mods = ModifierKeys::getCurrentModifiers();
        bool shift_down = mods.isShiftDown();
        bool alt_or_ctrl = mods.isAltDown() || mods.isCtrlDown();
        if (shift_down) {
          // Global Snapshot Broadcast: recall locally (if populated) & broadcast to ALL open instances (<2ms)
          if (synth->hasSnapshot(slot)) {
            synth->recallSnapshot(slot);
            if (gui) {
              gui->updateFullGui();
              gui->notifyFresh();
            }
          }
          nova_bus::broadcastGlobalSnapshot(i);
        }
        else if (alt_or_ctrl || !synth->hasSnapshot(slot)) {
          synth->saveSnapshot(slot);
        }
        else {
          synth->recallSnapshot(slot);
          if (gui) {
            gui->updateFullGui();
            gui->notifyFresh();
          }
        }
        updateSnapshotButtons();
      }
      return;
    }
  }

  SynthSection::buttonClicked(clicked_button);
}

void NovaBusSection::sliderValueChanged(Slider* changed_slider) {
  SynthSection::sliderValueChanged(changed_slider);
}

void NovaBusSection::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  if ((++telemetry_frame_div_ & 1) == 0) {
    SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
    SynthBase* synth = gui ? gui->getSynth() : nullptr;
    if (synth) {
      const vital::NovaFxTelemetry& tel = synth->getFxTelemetry();
      auto& ctrls = synth->getControls();
      bool live_bypass = ctrls.count("bypass") ? (ctrls["bypass"]->value() >= 0.5f) : false;
      uint32_t live_sc = tel.sc_source_mode.load(std::memory_order_relaxed);
      if (live_bypass != bypassed_ || live_sc != sc_source_mode_) {
        bypassed_ = live_bypass;
        sc_source_mode_ = live_sc;
        Component::SafePointer<NovaBusSection> safe(this);
        MessageManager::callAsync([safe]() {
          if (NovaBusSection* p = safe.getComponent())
            p->repaintBackground();
        });
      }
      if (ctrls.count("nova_pump_rate")) {
        int live_rate = std::clamp(static_cast<int>(std::lround(ctrls["nova_pump_rate"]->value())), 0, 4);
        if (live_rate != pump_rate_index_) {
          pump_rate_index_ = live_rate;
          Component::SafePointer<NovaBusSection> safe(this);
          MessageManager::callAsync([safe]() {
            if (NovaBusSection* p = safe.getComponent())
              p->updateRateButtonText();
          });
        }
      }
      if (telemetry_strip_ && telemetry_strip_->isVisible()) {
        float pump_db = tel.pump_gain_db.load(std::memory_order_relaxed);
        float sc_low = tel.sc_low_gr_db.load(std::memory_order_relaxed);
        float vox_pkt = tel.vox_pocket_gr_db.load(std::memory_order_relaxed);
        float total_gr = std::max({ std::abs(pump_db), sc_low, vox_pkt });
        telemetry_strip_->updateTelemetry(
            total_gr,
            tel.out_peak_db.load(std::memory_order_relaxed),
            tel.soft_clip_gr_db.load(std::memory_order_relaxed),
            bypassed_,
            size_ratio_);
      }
    }
  }
  SynthSection::renderOpenGlComponents(open_gl, animate);
}
