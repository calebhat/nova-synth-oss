/* NOVA Synth v2.1 Studio FX Card (Shimmer, Granular, Stutter, Spectral Morph, Tape, Air, Soft Clip) (GPLv3) */

#include "nova_studio_fx_section.h"

#include "fonts.h"
#include "nova_spectral_morph.h"
#include "skin.h"
#include "sound_engine.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

#include <algorithm>
#include <cmath>

namespace {
  const char* kStutterModeLabels[8] = { "OFF", "1/16", "1/32", "ROLL", "REV", "STOP", "FLIP", "1/8" };
  const char* kStutterMenuLabels[8] = {
    "Off",
    "1/16 Warp Stutter",
    "1/32 Fast Roll",
    "Triplet Roll",
    "Reverse Throw",
    "Tape Stop",
    "Beat Flip (16-Step)",
    "1/8 Warp Stutter"
  };

  const char* kMorphMenuLabels[9] = {
    "Off",
    "Sidechain Live 512 (A>B)",
    "Sidechain Silky 2048 (A>B)",
    "Sidechain Live 512 Swap (B>A)",
    "Sidechain Silky 2048 Swap (B>A)",
    "Sample Live 512 (A>B)",
    "Sample Silky 2048 (A>B)",
    "Sample Swap (B>A)",
    "Spectral Freeze Capture"
  };
} // namespace

NovaStudioFxSection::NovaStudioFxSection(String name)
    : SynthSection(name),
      stutter_mode_index_(0),
      morph_source_index_(0),
      morph_dir_index_(0),
      morph_res_index_(0) {
  setSidewaysAccentDot(true);
  shimmer_knob_ = std::make_unique<SynthSlider>("nova_shimmer_mix");
  addSlider(shimmer_knob_.get());
  shimmer_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  shimmer_knob_->setPopupPlacement(BubbleComponent::below);

  granular_knob_ = std::make_unique<SynthSlider>("nova_granular_mix");
  addSlider(granular_knob_.get());
  granular_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  granular_knob_->setPopupPlacement(BubbleComponent::below);

  stutter_mode_btn_ = std::make_unique<OpenGlToggleButton>("OFF");
  stutter_mode_btn_->setDropdownArrow(true);
  stutter_mode_btn_->setUiButton(false);
  stutter_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1b2536));
  stutter_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff273752));
  stutter_mode_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff131b27));
  stutter_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff94a3b8));
  stutter_mode_btn_->addListener(this);
  addAndMakeVisible(stutter_mode_btn_.get());
  addOpenGlComponent(stutter_mode_btn_->getGlComponent());

  stutter_mix_knob_ = std::make_unique<SynthSlider>("nova_stutter_mix");
  addSlider(stutter_mix_knob_.get());
  stutter_mix_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  stutter_mix_knob_->setPopupPlacement(BubbleComponent::below);

  morph_mode_btn_ = std::make_unique<OpenGlToggleButton>("OFF");
  morph_mode_btn_->setDropdownArrow(true);
  morph_mode_btn_->setUiButton(false);
  morph_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1b2536));
  morph_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff273752));
  morph_mode_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff131b27));
  morph_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff94a3b8));
  morph_mode_btn_->addListener(this);
  addAndMakeVisible(morph_mode_btn_.get());
  addOpenGlComponent(morph_mode_btn_->getGlComponent());

  morph_amount_knob_ = std::make_unique<SynthSlider>("nova_morph_amount");
  addSlider(morph_amount_knob_.get());
  morph_amount_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  morph_amount_knob_->setPopupPlacement(BubbleComponent::below);

  tape_knob_ = std::make_unique<SynthSlider>("nova_tape_warmth");
  addSlider(tape_knob_.get());
  tape_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  tape_knob_->setPopupPlacement(BubbleComponent::below);

  air_knob_ = std::make_unique<SynthSlider>("nova_air_exciter");
  addSlider(air_knob_.get());
  air_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  air_knob_->setPopupPlacement(BubbleComponent::below);

  soft_clip_knob_ = std::make_unique<SynthSlider>("nova_soft_clip");
  addSlider(soft_clip_knob_.get());
  soft_clip_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  soft_clip_knob_->setPopupPlacement(BubbleComponent::below);
}

NovaStudioFxSection::~NovaStudioFxSection() = default;

void NovaStudioFxSection::paintBackground(Graphics& g) {
  paintContainer(g);
  paintHeadingText(g);

  // Cyan studio accent dot reflects real active state (muted slate when all Studio FX are bypassed).
  float title_w = findValue(Skin::kTitleWidth);
  float dot_d = std::max(4.5f, 5.5f * size_ratio_);
  g.setColour(studio_active_ ? Colour(0xff00e5ff) : Colour(0xff5c6169));
  g.fillEllipse(title_w * 0.5f - dot_d * 0.5f, 6.5f * size_ratio_ - dot_d * 0.5f, dot_d, dot_d);

  paintKnobShadows(g);
  setLabelFont(g);
  drawLabelForComponent(g, "SHIMMER", shimmer_knob_.get());
  drawLabelForComponent(g, "GRANULAR", granular_knob_.get());
  int col_pad = std::max(1, static_cast<int>(std::round(4.0f * size_ratio_)));
  Rectangle<int> stut_col(stutter_mode_btn_->getX() - col_pad, shimmer_knob_->getY(),
                          stutter_mode_btn_->getWidth() + 2 * col_pad, shimmer_knob_->getHeight());
  drawLabel(g, "STUTTER", stut_col);
  drawLabelForComponent(g, "STUT MIX", stutter_mix_knob_.get());
  Rectangle<int> morph_col(morph_mode_btn_->getX() - col_pad, shimmer_knob_->getY(),
                           morph_mode_btn_->getWidth() + 2 * col_pad, shimmer_knob_->getHeight());
  drawLabel(g, "MORPH SRC", morph_col);
  drawLabelForComponent(g, "MORPH", morph_amount_knob_.get());
  drawLabelForComponent(g, "TAPE", tape_knob_.get());
  drawLabelForComponent(g, "AIR", air_knob_.get());
  drawLabelForComponent(g, "SOFT CLIP", soft_clip_knob_.get());
  paintChildrenBackgrounds(g);
  paintBorder(g);
}

void NovaStudioFxSection::resized() {
  setSkinValue(Skin::kKnobOffset, 0.0f);
  for (SynthSlider* k : { shimmer_knob_.get(), granular_knob_.get(), stutter_mix_knob_.get(),
                          morph_amount_knob_.get(), tape_knob_.get(), air_knob_.get(), soft_clip_knob_.get() }) {
    if (k)
      k->setKnobSizeScale(0.84f);
  }

  float r = size_ratio_;
  int title_w = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  int area_x = title_w + widget_margin;
  int area_w = std::max(1, getWidth() - area_x - widget_margin);
  int label_h = std::max(8, static_cast<int>(findValue(Skin::kLabelBackgroundHeight)));

  // Spacious 2-row grouped card (5 cells top, 4 cells bottom; scales cleanly down to 0.60x):
  //   Row 1 (Space, Stutter & Morph):  SHIMMER | GRANULAR | STUTTER [v] | STUT MIX | MORPH SRC [v]
  //   Row 2 (Morph & Master Polish):   MORPH | TAPE DRIFT | AIR SHEEN | SOFT CLIP
  int row_gap = std::max(2, static_cast<int>(std::round(4.0f * r)));
  int pad_y = std::max(2, static_cast<int>(std::round(4.0f * r)));
  int usable_h = std::max(2, getHeight() - 2 * pad_y - row_gap);
  int row_h = usable_h / 2;
  int row1_y = pad_y;
  int row2_y = pad_y + row_h + row_gap;

  int cell1_w = std::max(1, area_w / 5);
  int pill_w = std::max(20, cell1_w - std::max(4, static_cast<int>(std::round(12.0f * r))));
  int pill_h = std::clamp(static_cast<int>(std::round(23.0f * r)), 10, std::max(10, row_h - label_h));
  int pill_avail = std::max(pill_h, row_h - label_h - std::max(1, static_cast<int>(std::round(3.0f * r))));
  int pill_y = row1_y + std::max(0, (pill_avail - pill_h) / 2);

  shimmer_knob_->setBounds(area_x + 0 * cell1_w, row1_y, cell1_w, row_h);
  granular_knob_->setBounds(area_x + 1 * cell1_w, row1_y, cell1_w, row_h);
  stutter_mode_btn_->setBounds(area_x + 2 * cell1_w + (cell1_w - pill_w) / 2, pill_y, pill_w, pill_h);
  stutter_mix_knob_->setBounds(area_x + 3 * cell1_w, row1_y, cell1_w, row_h);
  morph_mode_btn_->setBounds(area_x + 4 * cell1_w + (cell1_w - pill_w) / 2, pill_y, pill_w, pill_h);

  int cell2_w = std::max(1, area_w / 4);
  morph_amount_knob_->setBounds(area_x + 0 * cell2_w, row2_y, cell2_w, row_h);
  tape_knob_->setBounds(area_x + 1 * cell2_w, row2_y, cell2_w, row_h);
  air_knob_->setBounds(area_x + 2 * cell2_w, row2_y, cell2_w, row_h);
  soft_clip_knob_->setBounds(area_x + 3 * cell2_w, row2_y, area_w - 3 * cell2_w, row_h);

  SynthSection::resized();
  updateStutterButton();
  updateMorphButton();
}

bool NovaStudioFxSection::computeStudioActive() const {
  return (shimmer_knob_ && shimmer_knob_->getValue() > 0.01) ||
         (granular_knob_ && granular_knob_->getValue() > 0.01) ||
         (stutter_mode_index_ > 0) ||
         (morph_source_index_ > 0 && morph_amount_knob_ && morph_amount_knob_->getValue() > 0.01) ||
         (tape_knob_ && tape_knob_->getValue() > 0.01) ||
         (air_knob_ && air_knob_->getValue() > 0.01) ||
         (soft_clip_knob_ && soft_clip_knob_->getValue() > 0.01);
}

void NovaStudioFxSection::reset() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (gui && gui->getSynth()) {
    auto& controls = gui->getSynth()->getControls();
    if (controls.count("nova_stutter_mode"))
      stutter_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_stutter_mode"]->value())), 0, 7);
    if (controls.count("nova_stutter_clean"))
      stutter_clean_ = controls["nova_stutter_clean"]->value() >= 0.5f;
    if (controls.count("nova_morph_source"))
      morph_source_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_source"]->value())), 0, 3);
    if (controls.count("nova_morph_direction"))
      morph_dir_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_direction"]->value())), 0, 1);
    if (controls.count("nova_morph_resolution"))
      morph_res_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_resolution"]->value())), 0, 1);
  }
  SynthSection::reset();
  studio_active_ = computeStudioActive();
  updateStutterButton();
  updateMorphButton();
  repaintBackground();
}

void NovaStudioFxSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_stutter_mode"))
    stutter_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_stutter_mode"]->value())), 0, 7);
  if (controls.count("nova_stutter_clean"))
    stutter_clean_ = controls["nova_stutter_clean"]->value() >= 0.5f;
  if (controls.count("nova_morph_source"))
    morph_source_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_source"]->value())), 0, 3);
  if (controls.count("nova_morph_direction"))
    morph_dir_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_direction"]->value())), 0, 1);
  if (controls.count("nova_morph_resolution"))
    morph_res_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_resolution"]->value())), 0, 1);
  studio_active_ = computeStudioActive();
  updateStutterButton();
  updateMorphButton();
  repaintBackground();
}

void NovaStudioFxSection::updateStutterButton() {
  int idx = std::clamp(stutter_mode_index_, 0, 7);
  String lbl(kStutterModeLabels[idx]);
  if (stutter_clean_ && (idx == 1 || idx == 2 || idx == 7))
    lbl += " CLN";
  stutter_mode_btn_->setText(lbl);
  bool active = (idx > 0);
  stutter_mode_btn_->setUiButton(active);
  if (active) {
    Colour c = (idx == 6) ? Colour(0xff10f5b5)
             : ((idx == 5) ? Colour(0xfff43f5e)
             : ((idx == 4) ? Colour(0xffa855f7) : Colour(0xffffb020)));
    stutter_mode_btn_->setColour(Skin::kUiActionButton, c);
    stutter_mode_btn_->setColour(Skin::kUiActionButtonHover, c.brighter(0.25f));
    stutter_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff0b0e14));
  }
  else {
    stutter_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1b2536));
    stutter_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff273752));
    stutter_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff94a3b8));
  }
  stutter_mode_btn_->setToggleState(false, dontSendNotification);
  stutter_mode_btn_->getGlComponent()->setColors();
}

void NovaStudioFxSection::updateMorphButton() {
  int src = std::clamp(morph_source_index_, 0, 3);
  String label = "OFF";
  if (src == 1) {
    if (morph_dir_index_ >= 1)
      label = (morph_res_index_ >= 1) ? "SC2K B>A" : "SC B>A";
    else
      label = (morph_res_index_ >= 1) ? "SC 2K" : "SC 512";
  }
  else if (src == 2) {
    if (morph_dir_index_ >= 1)
      label = "SMP B>A";
    else
      label = (morph_res_index_ >= 1) ? "SMP 2K" : "SMP";
  }
  else if (src == 3) {
    label = "FREEZE";
  }

  morph_mode_btn_->setText(label);
  bool active = (src > 0);
  morph_mode_btn_->setUiButton(active);
  if (active) {
    Colour c = (src == 3) ? Colour(0xffa855f7) : ((src == 2) ? Colour(0xff10f5b5) : Colour(0xff00e5ff));
    morph_mode_btn_->setColour(Skin::kUiActionButton, c);
    morph_mode_btn_->setColour(Skin::kUiActionButtonHover, c.brighter(0.2f));
    morph_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff0b0e14));
  }
  else {
    morph_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1b2536));
    morph_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff273752));
    morph_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff94a3b8));
  }
  morph_mode_btn_->setToggleState(false, dontSendNotification);
  morph_mode_btn_->getGlComponent()->setColors();
}

void NovaStudioFxSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == stutter_mode_btn_.get()) {
    PopupItems options;
    for (int i = 0; i < 8; ++i)
      options.addItem(i + 1, kStutterMenuLabels[i], i == stutter_mode_index_);
    options.addItem(9, stutter_clean_ ? "[x] Clean Stereo (Full-Range)" : "[ ] Clean Stereo (Full-Range)", stutter_clean_);
    Point<int> pos(stutter_mode_btn_->getX(), stutter_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* synth = gui ? gui->getSynth() : nullptr;
      if (selection == 9) {
        stutter_clean_ = !stutter_clean_;
        updateStutterButton();
        if (synth) {
          synth->beginChangeGesture("nova_stutter_clean");
          synth->valueChangedInternal("nova_stutter_clean", stutter_clean_ ? 1.0f : 0.0f);
          synth->endChangeGesture("nova_stutter_clean");
        }
        return;
      }
      if (selection < 1 || selection > 8)
        return;
      stutter_mode_index_ = selection - 1;
      updateStutterButton();
      if (synth) {
        synth->beginChangeGesture("nova_stutter_mode");
        synth->valueChangedInternal("nova_stutter_mode", static_cast<vital::mono_float>(stutter_mode_index_));
        synth->endChangeGesture("nova_stutter_mode");
      }
      bool now_active = computeStudioActive();
      if (now_active != studio_active_) {
        studio_active_ = now_active;
        repaintBackground();
      }
    });
    stutter_mode_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  if (clicked_button == morph_mode_btn_.get()) {
    int current_sel = 1;
    if (morph_source_index_ == 1 && morph_dir_index_ == 0 && morph_res_index_ == 0) current_sel = 2;
    else if (morph_source_index_ == 1 && morph_dir_index_ == 0 && morph_res_index_ == 1) current_sel = 3;
    else if (morph_source_index_ == 1 && morph_dir_index_ == 1 && morph_res_index_ == 0) current_sel = 4;
    else if (morph_source_index_ == 1 && morph_dir_index_ == 1 && morph_res_index_ == 1) current_sel = 5;
    else if (morph_source_index_ == 2 && morph_dir_index_ == 0 && morph_res_index_ == 0) current_sel = 6;
    else if (morph_source_index_ == 2 && morph_dir_index_ == 0 && morph_res_index_ == 1) current_sel = 7;
    else if (morph_source_index_ == 2 && morph_dir_index_ == 1) current_sel = 8;
    else if (morph_source_index_ == 3) current_sel = 9;

    PopupItems options;
    for (int i = 0; i < 9; ++i)
      options.addItem(i + 1, kMorphMenuLabels[i], (i + 1) == current_sel);
    Point<int> pos(morph_mode_btn_->getX(), morph_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 9)
        return;
      int src = 0, dir = 0, res = 0;
      if (selection == 2) { src = 1; dir = 0; res = 0; }
      else if (selection == 3) { src = 1; dir = 0; res = 1; }
      else if (selection == 4) { src = 1; dir = 1; res = 0; }
      else if (selection == 5) { src = 1; dir = 1; res = 1; }
      else if (selection == 6) { src = 2; dir = 0; res = 0; }
      else if (selection == 7) { src = 2; dir = 0; res = 1; }
      else if (selection == 8) { src = 2; dir = 1; res = 0; }
      else if (selection == 9) { src = 3; dir = 0; res = 1; }
      morph_source_index_ = src;
      morph_dir_index_ = dir;
      morph_res_index_ = res;
      updateMorphButton();
      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* synth = gui ? gui->getSynth() : nullptr;
      if (synth) {
        synth->beginChangeGesture("nova_morph_source");
        synth->valueChangedInternal("nova_morph_source", static_cast<vital::mono_float>(src));
        synth->endChangeGesture("nova_morph_source");
        synth->beginChangeGesture("nova_morph_direction");
        synth->valueChangedInternal("nova_morph_direction", static_cast<vital::mono_float>(dir));
        synth->endChangeGesture("nova_morph_direction");
        synth->beginChangeGesture("nova_morph_resolution");
        synth->valueChangedInternal("nova_morph_resolution", static_cast<vital::mono_float>(res));
        synth->endChangeGesture("nova_morph_resolution");
        if (src == 3 && synth->getEngine() && synth->getEngine()->getNovaSpectralMorph())
          synth->getEngine()->getNovaSpectralMorph()->triggerFreezeCapture();
      }
      bool now_active = computeStudioActive();
      if (now_active != studio_active_) {
        studio_active_ = now_active;
        repaintBackground();
      }
    });
    morph_mode_btn_->setToggleState(false, dontSendNotification);
    return;
  }

  SynthSection::buttonClicked(clicked_button);
}

void NovaStudioFxSection::sliderValueChanged(Slider* changed_slider) {
  SynthSection::sliderValueChanged(changed_slider);
  bool now_active = computeStudioActive();
  if (now_active != studio_active_) {
    studio_active_ = now_active;
    repaintBackground();
  }
}

void NovaStudioFxSection::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  if ((++sync_frame_div_ & 3) == 0) {
    SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
    SynthBase* synth = gui ? gui->getSynth() : nullptr;
    if (synth) {
      auto& ctrls = synth->getControls();
      int new_sm = stutter_mode_index_;
      bool new_sc = stutter_clean_;
      int new_ms = morph_source_index_;
      int new_md = morph_dir_index_;
      int new_mr = morph_res_index_;
      if (ctrls.count("nova_stutter_mode"))
        new_sm = std::clamp(static_cast<int>(std::lround(ctrls["nova_stutter_mode"]->value())), 0, 7);
      if (ctrls.count("nova_stutter_clean"))
        new_sc = ctrls["nova_stutter_clean"]->value() >= 0.5f;
      if (ctrls.count("nova_morph_source"))
        new_ms = std::clamp(static_cast<int>(std::lround(ctrls["nova_morph_source"]->value())), 0, 3);
      if (ctrls.count("nova_morph_direction"))
        new_md = std::clamp(static_cast<int>(std::lround(ctrls["nova_morph_direction"]->value())), 0, 1);
      if (ctrls.count("nova_morph_resolution"))
        new_mr = std::clamp(static_cast<int>(std::lround(ctrls["nova_morph_resolution"]->value())), 0, 1);
      bool stut_dirty = (new_sm != stutter_mode_index_) || (new_sc != stutter_clean_);
      bool morph_dirty = (new_ms != morph_source_index_) || (new_md != morph_dir_index_) || (new_mr != morph_res_index_);
      bool now_active = computeStudioActive();
      if (stut_dirty || morph_dirty || now_active != studio_active_) {
        Component::SafePointer<NovaStudioFxSection> safe(this);
        MessageManager::callAsync([safe, new_sm, new_sc, new_ms, new_md, new_mr, now_active]() {
          NovaStudioFxSection* p = safe.getComponent();
          if (p == nullptr)
            return;
          bool sd = (new_sm != p->stutter_mode_index_) || (new_sc != p->stutter_clean_);
          bool md = (new_ms != p->morph_source_index_) || (new_md != p->morph_dir_index_) || (new_mr != p->morph_res_index_);
          p->stutter_mode_index_ = new_sm;
          p->stutter_clean_ = new_sc;
          p->morph_source_index_ = new_ms;
          p->morph_dir_index_ = new_md;
          p->morph_res_index_ = new_mr;
          if (sd)
            p->updateStutterButton();
          if (md)
            p->updateMorphButton();
          if (now_active != p->studio_active_) {
            p->studio_active_ = now_active;
            p->repaintBackground();
          }
        });
      }
    }
  }
  SynthSection::renderOpenGlComponents(open_gl, animate);
}
