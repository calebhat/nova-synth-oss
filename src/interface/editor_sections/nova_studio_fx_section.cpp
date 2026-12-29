/* NOVA Synth v2.1 Studio FX Card (Shimmer, Granular, Stutter, Spectral Morph, Tape, Air, Soft Clip) (GPLv3) */

#include "nova_studio_fx_section.h"

#include "fonts.h"
#include "nova_spectral_morph.h"
#include "skin.h"
#include "sound_engine.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

namespace {
  const char* kStutterModeLabels[8] = { "OFF", "1/16", "1/32", "ROLL", "REV", "STOP", "FLIP", "1/8" };
  const char* kStutterMenuLabels[8] = {
    "Off",
    "1/16 Warp Stutter",
    "1/32 Fast Roll",
    "Beat Roll",
    "Reverse Throw",
    "Tape Stop",
    "Beat Flip (16-Step)",
    "1/8 Warp Stutter"
  };

  const char* kMorphMenuLabels[7] = {
    "Off",
    "Sidechain Live 512 (A>B)",
    "Sidechain Silky 2048 (A>B)",
    "Sidechain Swap (B>A)",
    "Sample Live 512 (A>B)",
    "Sample Silky 2048 (A>B)",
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

  // Cyan studio accent dot centered cleanly above reserved sideways title area
  float title_w = findValue(Skin::kTitleWidth);
  float dot_d = std::max(4.5f, 5.5f * size_ratio_);
  g.setColour(Colour(0xff00e5ff));
  g.fillEllipse(title_w * 0.5f - dot_d * 0.5f, 6.5f * size_ratio_ - dot_d * 0.5f, dot_d, dot_d);

  paintKnobShadows(g);
  setLabelFont(g);
  drawLabelForComponent(g, "SHIMMER", shimmer_knob_.get());
  drawLabelForComponent(g, "GRANULAR", granular_knob_.get());
  Rectangle<int> stut_col(stutter_mode_btn_->getX() - 4, shimmer_knob_->getY(),
                          stutter_mode_btn_->getWidth() + 8, shimmer_knob_->getHeight());
  drawLabel(g, "STUTTER", stut_col);
  drawLabelForComponent(g, "STUT MIX", stutter_mix_knob_.get());
  Rectangle<int> morph_col(morph_mode_btn_->getX() - 4, shimmer_knob_->getY(),
                           morph_mode_btn_->getWidth() + 8, shimmer_knob_->getHeight());
  drawLabel(g, "MORPH SRC", morph_col);
  drawLabelForComponent(g, "MORPH", morph_amount_knob_.get());
  drawLabelForComponent(g, "TAPE DRIFT", tape_knob_.get());
  drawLabelForComponent(g, "AIR SHEEN", air_knob_.get());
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

  int title_w = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  int area_x = title_w + widget_margin;
  int area_w = std::max(220, getWidth() - area_x - widget_margin);
  int label_h = std::max(14, static_cast<int>(findValue(Skin::kLabelBackgroundHeight)));

  // Spacious 2-row grouped card (5 cells top, 4 cells bottom -> >=100px/cell, zero label collision):
  //   Row 1 (Space, Stutter & Morph):  SHIMMER | GRANULAR | STUTTER [v] | STUT MIX | MORPH SRC [v]
  //   Row 2 (Morph & Master Polish):   MORPH | TAPE DRIFT | AIR SHEEN | SOFT CLIP
  int row_gap = std::max(4, static_cast<int>(std::round(4.0f * size_ratio_)));
  int pad_y = std::max(4, static_cast<int>(std::round(4.0f * size_ratio_)));
  int usable_h = std::max(96, getHeight() - 2 * pad_y - row_gap);
  int row_h = usable_h / 2;
  int row1_y = pad_y;
  int row2_y = pad_y + row_h + row_gap;

  int cell1_w = area_w / 5;
  int pill_w = std::max(60, cell1_w - static_cast<int>(12 * size_ratio_));
  int pill_h = std::max(20, static_cast<int>(23 * size_ratio_));
  int pill_avail = std::max(pill_h, row_h - label_h - static_cast<int>(4 * size_ratio_));
  int pill_y = row1_y + std::max(2, (pill_avail - pill_h) / 2);

  shimmer_knob_->setBounds(area_x + 0 * cell1_w, row1_y, cell1_w, row_h);
  granular_knob_->setBounds(area_x + 1 * cell1_w, row1_y, cell1_w, row_h);
  stutter_mode_btn_->setBounds(area_x + 2 * cell1_w + (cell1_w - pill_w) / 2, pill_y, pill_w, pill_h);
  stutter_mix_knob_->setBounds(area_x + 3 * cell1_w, row1_y, cell1_w, row_h);
  morph_mode_btn_->setBounds(area_x + 4 * cell1_w + (cell1_w - pill_w) / 2, pill_y, pill_w, pill_h);

  int cell2_w = area_w / 4;
  morph_amount_knob_->setBounds(area_x + 0 * cell2_w, row2_y, cell2_w, row_h);
  tape_knob_->setBounds(area_x + 1 * cell2_w, row2_y, cell2_w, row_h);
  air_knob_->setBounds(area_x + 2 * cell2_w, row2_y, cell2_w, row_h);
  soft_clip_knob_->setBounds(area_x + 3 * cell2_w, row2_y, cell2_w, row_h);

  SynthSection::resized();
  updateStutterButton();
  updateMorphButton();
}

void NovaStudioFxSection::reset() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (gui && gui->getSynth()) {
    auto& controls = gui->getSynth()->getControls();
    if (controls.count("nova_stutter_mode"))
      stutter_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_stutter_mode"]->value())), 0, 7);
    if (controls.count("nova_morph_source"))
      morph_source_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_source"]->value())), 0, 3);
    if (controls.count("nova_morph_direction"))
      morph_dir_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_direction"]->value())), 0, 1);
    if (controls.count("nova_morph_resolution"))
      morph_res_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_resolution"]->value())), 0, 1);
  }
  SynthSection::reset();
  updateStutterButton();
  updateMorphButton();
}

void NovaStudioFxSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_stutter_mode"))
    stutter_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_stutter_mode"]->value())), 0, 7);
  if (controls.count("nova_morph_source"))
    morph_source_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_source"]->value())), 0, 3);
  if (controls.count("nova_morph_direction"))
    morph_dir_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_direction"]->value())), 0, 1);
  if (controls.count("nova_morph_resolution"))
    morph_res_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_morph_resolution"]->value())), 0, 1);
  updateStutterButton();
  updateMorphButton();
}

void NovaStudioFxSection::updateStutterButton() {
  int idx = std::clamp(stutter_mode_index_, 0, 7);
  stutter_mode_btn_->setText(kStutterModeLabels[idx]);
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
  stutter_mode_btn_->getGlComponent()->setColors();
}

void NovaStudioFxSection::updateMorphButton() {
  int src = std::clamp(morph_source_index_, 0, 3);
  String label = "OFF";
  if (src == 1)
    label = (morph_dir_index_ >= 1) ? "SC B>A" : (morph_res_index_ >= 1 ? "SC 2K" : "SC 512");
  else if (src == 2)
    label = (morph_res_index_ >= 1) ? "SMP 2K" : "SMP";
  else if (src == 3)
    label = "FREEZE";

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
  morph_mode_btn_->getGlComponent()->setColors();
}

void NovaStudioFxSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == stutter_mode_btn_.get()) {
    PopupItems options;
    for (int i = 0; i < 8; ++i)
      options.addItem(i + 1, kStutterMenuLabels[i], i == stutter_mode_index_);
    Point<int> pos(stutter_mode_btn_->getX(), stutter_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 8)
        return;
      stutter_mode_index_ = selection - 1;
      updateStutterButton();
      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* synth = gui ? gui->getSynth() : nullptr;
      if (synth) {
        synth->beginChangeGesture("nova_stutter_mode");
        synth->valueChangedInternal("nova_stutter_mode", static_cast<vital::mono_float>(stutter_mode_index_));
        synth->endChangeGesture("nova_stutter_mode");
      }
    });
    return;
  }

  if (clicked_button == morph_mode_btn_.get()) {
    int current_sel = 1;
    if (morph_source_index_ == 1 && morph_dir_index_ == 0 && morph_res_index_ == 0) current_sel = 2;
    else if (morph_source_index_ == 1 && morph_dir_index_ == 0 && morph_res_index_ == 1) current_sel = 3;
    else if (morph_source_index_ == 1 && morph_dir_index_ == 1) current_sel = 4;
    else if (morph_source_index_ == 2 && morph_res_index_ == 0) current_sel = 5;
    else if (morph_source_index_ == 2 && morph_res_index_ == 1) current_sel = 6;
    else if (morph_source_index_ == 3) current_sel = 7;

    PopupItems options;
    for (int i = 0; i < 7; ++i)
      options.addItem(i + 1, kMorphMenuLabels[i], (i + 1) == current_sel);
    Point<int> pos(morph_mode_btn_->getX(), morph_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 7)
        return;
      int src = 0, dir = 0, res = 0;
      if (selection == 2) { src = 1; dir = 0; res = 0; }
      else if (selection == 3) { src = 1; dir = 0; res = 1; }
      else if (selection == 4) { src = 1; dir = 1; res = 0; }
      else if (selection == 5) { src = 2; dir = 0; res = 0; }
      else if (selection == 6) { src = 2; dir = 0; res = 1; }
      else if (selection == 7) { src = 3; dir = 0; res = 1; }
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
        synth->valueChangedInternal("nova_morph_direction", static_cast<vital::mono_float>(dir));
        synth->valueChangedInternal("nova_morph_resolution", static_cast<vital::mono_float>(res));
        if (src == 3 && synth->getEngine() && synth->getEngine()->getNovaSpectralMorph())
          synth->getEngine()->getNovaSpectralMorph()->triggerFreezeCapture();
      }
    });
    return;
  }

  SynthSection::buttonClicked(clicked_button);
}
