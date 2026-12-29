/* NOVA Synth Producer Output Bus & Live A/B/C Compare Panel (GPLv3) */

#include "nova_bus_section.h"

#include "fonts.h"
#include "nova_sidechain_bus.h"
#include "nova_type.h"
#include "skin.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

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

  // LIVE: green signal dot + T2 caption (no filled pill).
  Rectangle<int> live = getLiveBounds();
  if (!live.isEmpty()) {
    float dot = std::max(4.0f, 6.0f * size_ratio_);
    float dot_x = live.getX();
    float dot_y = live.getCentreY() - dot * 0.5f;
    g.setColour(Colour(0xff30d158));
    g.fillEllipse(dot_x, dot_y, dot, dot);
    setLabelFont(g);
    int text_x = static_cast<int>(dot_x + dot + 6.0f * size_ratio_);
    g.drawText("LIVE", text_x, live.getY(), live.getRight() - text_x, live.getHeight(),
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
  int pad = std::max(6, static_cast<int>(12 * r));
  int top_row_h = static_cast<int>(36 * r);
  int btn_h = std::max(18, static_cast<int>(26 * r));
  int btn_y = (top_row_h - btn_h) / 2 + static_cast<int>(4 * r);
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

  // Six producer-bus knobs with T2 captions underneath.
  int bus_y = top_row_h + static_cast<int>(8 * r);
  int label_reserve = static_cast<int>(findValue(Skin::kLabelBackgroundHeight)) + static_cast<int>(6 * r);
  int knob_h = std::max(30, h - bus_y - label_reserve);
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
