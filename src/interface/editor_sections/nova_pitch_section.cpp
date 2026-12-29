/* NOVA Pitch Corrector, Formant Shifter, Diatonic Harmonizer, 16-Band Vocoder, Velvet Doubler & Vocal Dynamics Strip (GPLv3) */

#include "nova_pitch_section.h"

#include "fonts.h"
#include "skin.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

namespace {
  const char* kHarmonyModeLabels[4] = { "3RD", "3+5", "OCT", "CHOIR" };
  const char* kHarmonyMenuLabels[4] = {
    "Diatonic 3rd",
    "3rd + 5th Triad",
    "Octave Double",
    "4-Voice Choir"
  };

  const char* kVocoderModeLabels[4] = { "CHORD", "TALK", "SAW5", "WHISP" };
  const char* kVocoderMenuLabels[4] = {
    "Smart Chord (MIDI / Key)",
    "Talkbox Saw",
    "Supersaw 5ths",
    "Air Whisper"
  };
} // namespace

NovaPitchSection::NovaPitchSection(String name)
    : SynthSection(name), harmony_mode_index_(0), vocoder_mode_index_(0) {
  setSidewaysAccentDot(true);

  snap_knob_ = std::make_unique<SynthSlider>("nova_pitch_snap");
  addSlider(snap_knob_.get());
  snap_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  snap_knob_->setPopupPlacement(BubbleComponent::below);

  speed_knob_ = std::make_unique<SynthSlider>("nova_pitch_speed");
  addSlider(speed_knob_.get());
  speed_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  speed_knob_->setPopupPlacement(BubbleComponent::below);

  formant_knob_ = std::make_unique<SynthSlider>("nova_formant_shift");
  addSlider(formant_knob_.get());
  formant_knob_->setBipolar();
  formant_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  formant_knob_->setPopupPlacement(BubbleComponent::below);

  pitch_mix_knob_ = std::make_unique<SynthSlider>("nova_pitch_mix");
  addSlider(pitch_mix_knob_.get());
  pitch_mix_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  pitch_mix_knob_->setPopupPlacement(BubbleComponent::below);

  double_knob_ = std::make_unique<SynthSlider>("nova_vocal_double");
  addSlider(double_knob_.get());
  double_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  double_knob_->setPopupPlacement(BubbleComponent::below);

  harmony_knob_ = std::make_unique<SynthSlider>("nova_harmony_mix");
  addSlider(harmony_knob_.get());
  harmony_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  harmony_knob_->setPopupPlacement(BubbleComponent::below);

  harmony_mode_btn_ = std::make_unique<OpenGlToggleButton>("3RD");
  harmony_mode_btn_->setDropdownArrow(true);
  harmony_mode_btn_->setUiButton(false);
  harmony_mode_btn_->setColour(Skin::kUiButton, Colour(0xff14302a));
  harmony_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff1e473e));
  harmony_mode_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff0f221d));
  harmony_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff10f5b5));
  harmony_mode_btn_->addListener(this);
  addAndMakeVisible(harmony_mode_btn_.get());
  addOpenGlComponent(harmony_mode_btn_->getGlComponent());

  vocoder_knob_ = std::make_unique<SynthSlider>("nova_vocoder_mix");
  addSlider(vocoder_knob_.get());
  vocoder_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  vocoder_knob_->setPopupPlacement(BubbleComponent::below);

  vocoder_mode_btn_ = std::make_unique<OpenGlToggleButton>("CHORD");
  vocoder_mode_btn_->setDropdownArrow(true);
  vocoder_mode_btn_->setUiButton(false);
  vocoder_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1d1838));
  vocoder_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff2c2454));
  vocoder_mode_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff141028));
  vocoder_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xffb58dff));
  vocoder_mode_btn_->addListener(this);
  addAndMakeVisible(vocoder_mode_btn_.get());
  addOpenGlComponent(vocoder_mode_btn_->getGlComponent());

  deess_knob_ = std::make_unique<SynthSlider>("nova_dyn_deess_db");
  addSlider(deess_knob_.get());
  deess_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  deess_knob_->setPopupPlacement(BubbleComponent::below);

  mud_knob_ = std::make_unique<SynthSlider>("nova_dyn_mud_db");
  addSlider(mud_knob_.get());
  mud_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  mud_knob_->setPopupPlacement(BubbleComponent::below);

  fx_duck_knob_ = std::make_unique<SynthSlider>("nova_fx_duck");
  addSlider(fx_duck_knob_.get());
  fx_duck_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  fx_duck_knob_->setPopupPlacement(BubbleComponent::below);
}

NovaPitchSection::~NovaPitchSection() = default;

void NovaPitchSection::paintBackground(Graphics& g) {
  paintContainer(g);
  paintHeadingText(g);

  // Emerald vocal accent dot centered cleanly above reserved sideways title area
  float title_w = findValue(Skin::kTitleWidth);
  float dot_d = std::max(4.5f, 5.5f * size_ratio_);
  g.setColour(Colour(0xff10f5b5));
  g.fillEllipse(title_w * 0.5f - dot_d * 0.5f, 6.5f * size_ratio_ - dot_d * 0.5f, dot_d, dot_d);

  paintKnobShadows(g);
  setLabelFont(g);
  drawLabelForComponent(g, "SNAP", snap_knob_.get());
  drawLabelForComponent(g, "SPEED", speed_knob_.get());
  drawLabelForComponent(g, "FORMANT", formant_knob_.get());
  drawLabelForComponent(g, "MIX", pitch_mix_knob_.get());
  drawLabelForComponent(g, "DOUBLE", double_knob_.get());
  drawLabelForComponent(g, "HARMONY", harmony_knob_.get());
  Rectangle<int> harm_col(harmony_mode_btn_->getX() - 4, vocoder_knob_->getY(),
                          harmony_mode_btn_->getWidth() + 8, vocoder_knob_->getHeight());
  drawLabel(g, "HARM MODE", harm_col);
  drawLabelForComponent(g, "VOCODER", vocoder_knob_.get());
  Rectangle<int> voc_col(vocoder_mode_btn_->getX() - 4, vocoder_knob_->getY(),
                         vocoder_mode_btn_->getWidth() + 8, vocoder_knob_->getHeight());
  drawLabel(g, "VOC MODE", voc_col);
  drawLabelForComponent(g, "DE-ESS", deess_knob_.get());
  drawLabelForComponent(g, "MUD 240", mud_knob_.get());
  drawLabelForComponent(g, "FX DUCK", fx_duck_knob_.get());
  paintChildrenBackgrounds(g);
  paintBorder(g);
}

void NovaPitchSection::resized() {
  setSkinValue(Skin::kKnobOffset, 0.0f);
  for (SynthSlider* k : { snap_knob_.get(), speed_knob_.get(), formant_knob_.get(),
                          pitch_mix_knob_.get(), double_knob_.get(), harmony_knob_.get(),
                          vocoder_knob_.get(), deess_knob_.get(), mud_knob_.get(),
                          fx_duck_knob_.get() }) {
    if (k)
      k->setKnobSizeScale(0.82f);
  }
  int title_w = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  int area_x = title_w + widget_margin;
  int area_w = std::max(240, getWidth() - area_x - widget_margin);
  int label_h = std::max(14, static_cast<int>(findValue(Skin::kLabelBackgroundHeight)));

  // Spacious 2-row grouped card (6 cells per row -> ~88px/cell even in Synth's FX rail):
  //   Row 1 (Pitch & Stack):          SNAP | SPEED | FORMANT | MIX | DOUBLE | HARMONY
  //   Row 2 (Modes, Vocoder & Dyn):   HARM MODE | VOCODER | VOC MODE | DE-ESS | MUD 240 | FX DUCK
  int row_gap = std::max(4, static_cast<int>(std::round(4.0f * size_ratio_)));
  int pad_y = std::max(4, static_cast<int>(std::round(4.0f * size_ratio_)));
  int usable_h = std::max(96, getHeight() - 2 * pad_y - row_gap);
  int row_h = usable_h / 2;
  int row1_y = pad_y;
  int row2_y = pad_y + row_h + row_gap;
  int cell_w = area_w / 6;

  snap_knob_->setBounds(area_x + 0 * cell_w, row1_y, cell_w, row_h);
  speed_knob_->setBounds(area_x + 1 * cell_w, row1_y, cell_w, row_h);
  formant_knob_->setBounds(area_x + 2 * cell_w, row1_y, cell_w, row_h);
  pitch_mix_knob_->setBounds(area_x + 3 * cell_w, row1_y, cell_w, row_h);
  double_knob_->setBounds(area_x + 4 * cell_w, row1_y, cell_w, row_h);
  harmony_knob_->setBounds(area_x + 5 * cell_w, row1_y, cell_w, row_h);

  int pill_w = std::max(54, cell_w - static_cast<int>(10 * size_ratio_));
  int pill_h = std::max(20, static_cast<int>(23 * size_ratio_));
  int pill_avail = std::max(pill_h, row_h - label_h - static_cast<int>(4 * size_ratio_));
  int pill_y = row2_y + std::max(2, (pill_avail - pill_h) / 2);

  harmony_mode_btn_->setBounds(area_x + 0 * cell_w + (cell_w - pill_w) / 2, pill_y, pill_w, pill_h);
  vocoder_knob_->setBounds(area_x + 1 * cell_w, row2_y, cell_w, row_h);
  vocoder_mode_btn_->setBounds(area_x + 2 * cell_w + (cell_w - pill_w) / 2, pill_y, pill_w, pill_h);
  deess_knob_->setBounds(area_x + 3 * cell_w, row2_y, cell_w, row_h);
  mud_knob_->setBounds(area_x + 4 * cell_w, row2_y, cell_w, row_h);
  fx_duck_knob_->setBounds(area_x + 5 * cell_w, row2_y, cell_w, row_h);

  SynthSection::resized();
  updateHarmonyButton();
  updateVocoderButton();
}

void NovaPitchSection::reset() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (gui && gui->getSynth()) {
    auto& controls = gui->getSynth()->getControls();
    if (controls.count("nova_harmony_mode"))
      harmony_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_harmony_mode"]->value())), 0, 3);
    if (controls.count("nova_vocoder_mode"))
      vocoder_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_vocoder_mode"]->value())), 0, 3);
  }
  SynthSection::reset();
  updateHarmonyButton();
  updateVocoderButton();
}

void NovaPitchSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_harmony_mode"))
    harmony_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_harmony_mode"]->value())), 0, 3);
  if (controls.count("nova_vocoder_mode"))
    vocoder_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_vocoder_mode"]->value())), 0, 3);
  updateHarmonyButton();
  updateVocoderButton();
}

void NovaPitchSection::updateHarmonyButton() {
  int idx = std::clamp(harmony_mode_index_, 0, 3);
  harmony_mode_btn_->setText(kHarmonyModeLabels[idx]);
  harmony_mode_btn_->setColour(Skin::kUiButton, Colour(0xff14302a));
  harmony_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff10f5b5));
  harmony_mode_btn_->getGlComponent()->setColors();
}

void NovaPitchSection::updateVocoderButton() {
  int idx = std::clamp(vocoder_mode_index_, 0, 3);
  vocoder_mode_btn_->setText(kVocoderModeLabels[idx]);
  vocoder_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1d1838));
  vocoder_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xffb58dff));
  vocoder_mode_btn_->getGlComponent()->setColors();
}

void NovaPitchSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == harmony_mode_btn_.get()) {
    PopupItems options;
    for (int i = 0; i < 4; ++i)
      options.addItem(i + 1, kHarmonyMenuLabels[i], i == harmony_mode_index_);
    Point<int> pos(harmony_mode_btn_->getX(), harmony_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 4)
        return;
      harmony_mode_index_ = selection - 1;
      updateHarmonyButton();
      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* synth = gui ? gui->getSynth() : nullptr;
      if (synth) {
        synth->beginChangeGesture("nova_harmony_mode");
        synth->valueChangedInternal("nova_harmony_mode", static_cast<vital::mono_float>(harmony_mode_index_));
        synth->endChangeGesture("nova_harmony_mode");
      }
    });
    return;
  }
  if (clicked_button == vocoder_mode_btn_.get()) {
    PopupItems options;
    for (int i = 0; i < 4; ++i)
      options.addItem(i + 1, kVocoderMenuLabels[i], i == vocoder_mode_index_);
    Point<int> pos(vocoder_mode_btn_->getX(), vocoder_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 4)
        return;
      vocoder_mode_index_ = selection - 1;
      updateVocoderButton();
      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      SynthBase* synth = gui ? gui->getSynth() : nullptr;
      if (synth) {
        synth->beginChangeGesture("nova_vocoder_mode");
        synth->valueChangedInternal("nova_vocoder_mode", static_cast<vital::mono_float>(vocoder_mode_index_));
        synth->endChangeGesture("nova_vocoder_mode");
      }
    });
    return;
  }
  SynthSection::buttonClicked(clicked_button);
}
