/* NOVA Pitch Corrector, Formant Shifter, Diatonic Harmonizer, 16-Band Vocoder, Velvet Doubler & Vocal Dynamics Strip (GPLv3) */

#include "nova_pitch_section.h"

#include "fonts.h"
#include "skin.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

#include <algorithm>
#include <cmath>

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

  smooth_knob_ = std::make_unique<SynthSlider>("nova_pitch_smooth");
  addSlider(smooth_knob_.get());
  smooth_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  smooth_knob_->setPopupPlacement(BubbleComponent::below);

  humanize_knob_ = std::make_unique<SynthSlider>("nova_pitch_humanize");
  addSlider(humanize_knob_.get());
  humanize_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  humanize_knob_->setPopupPlacement(BubbleComponent::below);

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

  // Emerald vocal accent dot reflects real active state (muted slate when all controls are bypassed).
  float title_w = findValue(Skin::kTitleWidth);
  float dot_d = std::max(4.5f, 5.5f * size_ratio_);
  g.setColour(pitch_active_ ? Colour(0xff10f5b5) : Colour(0xff5c6169));
  g.fillEllipse(title_w * 0.5f - dot_d * 0.5f, 6.5f * size_ratio_ - dot_d * 0.5f, dot_d, dot_d);

  paintKnobShadows(g);
  setLabelFont(g);
  drawLabelForComponent(g, "SNAP", snap_knob_.get());
  drawLabelForComponent(g, "SPEED", speed_knob_.get());
  drawLabelForComponent(g, "SMOOTH", smooth_knob_.get());
  drawLabelForComponent(g, "HUMAN", humanize_knob_.get());
  drawLabelForComponent(g, "FORMANT", formant_knob_.get());
  drawLabelForComponent(g, "MIX", pitch_mix_knob_.get());
  drawLabelForComponent(g, "DOUBLE", double_knob_.get());
  drawLabelForComponent(g, "HARMONY", harmony_knob_.get());
  int col_pad = std::max(1, static_cast<int>(std::round(4.0f * size_ratio_)));
  Rectangle<int> harm_col(harmony_mode_btn_->getX() - col_pad, vocoder_knob_->getY(),
                          harmony_mode_btn_->getWidth() + 2 * col_pad, vocoder_knob_->getHeight());
  drawLabel(g, "HARM MODE", harm_col);
  drawLabelForComponent(g, "VOCODER", vocoder_knob_.get());
  Rectangle<int> voc_col(vocoder_mode_btn_->getX() - col_pad, vocoder_knob_->getY(),
                         vocoder_mode_btn_->getWidth() + 2 * col_pad, vocoder_knob_->getHeight());
  drawLabel(g, "VOC MODE", voc_col);
  drawLabelForComponent(g, "DE-ESS", deess_knob_.get());
  drawLabelForComponent(g, "MUD 240", mud_knob_.get());
  drawLabelForComponent(g, "FX DUCK", fx_duck_knob_.get());
  paintChildrenBackgrounds(g);
  paintBorder(g);
}

void NovaPitchSection::resized() {
  setSkinValue(Skin::kKnobOffset, 0.0f);
  float r = size_ratio_;
  for (SynthSlider* k : { snap_knob_.get(), speed_knob_.get(), smooth_knob_.get(), humanize_knob_.get(),
                          formant_knob_.get(), pitch_mix_knob_.get(), double_knob_.get(), harmony_knob_.get(),
                          vocoder_knob_.get(), deess_knob_.get(), mud_knob_.get(),
                          fx_duck_knob_.get() }) {
    if (k)
      k->setKnobSizeScale(0.80f);
  }
  int title_w = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  int area_x = title_w + widget_margin;
  int area_w = std::max(1, getWidth() - area_x - widget_margin);
  int label_h = std::max(8, static_cast<int>(findValue(Skin::kLabelBackgroundHeight)));

  // Balanced 7 + 7 grouped card (zero cramped 8-knob row, scales cleanly down to 0.60x):
  //   Row 1 (Pitch & Stack, 7):  SNAP | SPEED | SMOOTH | HUMAN | FORMANT | MIX | DOUBLE
  //   Row 2 (Harm/Voc/Dyn, 7):   HARMONY | HARM MODE | VOCODER | VOC MODE | DE-ESS | MUD 240 | FX DUCK
  int row_gap = std::max(2, static_cast<int>(std::round(4.0f * r)));
  int pad_y = std::max(2, static_cast<int>(std::round(4.0f * r)));
  int usable_h = std::max(2, getHeight() - 2 * pad_y - row_gap);
  int row_h = usable_h / 2;
  int row1_y = pad_y;
  int row2_y = pad_y + row_h + row_gap;
  int cell_w = std::max(1, area_w / 7);

  snap_knob_->setBounds(area_x + 0 * cell_w, row1_y, cell_w, row_h);
  speed_knob_->setBounds(area_x + 1 * cell_w, row1_y, cell_w, row_h);
  smooth_knob_->setBounds(area_x + 2 * cell_w, row1_y, cell_w, row_h);
  humanize_knob_->setBounds(area_x + 3 * cell_w, row1_y, cell_w, row_h);
  formant_knob_->setBounds(area_x + 4 * cell_w, row1_y, cell_w, row_h);
  pitch_mix_knob_->setBounds(area_x + 5 * cell_w, row1_y, cell_w, row_h);
  double_knob_->setBounds(area_x + 6 * cell_w, row1_y, area_w - 6 * cell_w, row_h);

  int pill_w = std::max(18, cell_w - std::max(3, static_cast<int>(std::round(8.0f * r))));
  int pill_h = std::clamp(static_cast<int>(std::round(23.0f * r)), 10, std::max(10, row_h - label_h));
  int pill_avail = std::max(pill_h, row_h - label_h - std::max(1, static_cast<int>(std::round(3.0f * r))));
  int pill_y = row2_y + std::max(0, (pill_avail - pill_h) / 2);

  harmony_knob_->setBounds(area_x + 0 * cell_w, row2_y, cell_w, row_h);
  harmony_mode_btn_->setBounds(area_x + 1 * cell_w + (cell_w - pill_w) / 2, pill_y, pill_w, pill_h);
  vocoder_knob_->setBounds(area_x + 2 * cell_w, row2_y, cell_w, row_h);
  vocoder_mode_btn_->setBounds(area_x + 3 * cell_w + (cell_w - pill_w) / 2, pill_y, pill_w, pill_h);
  deess_knob_->setBounds(area_x + 4 * cell_w, row2_y, cell_w, row_h);
  mud_knob_->setBounds(area_x + 5 * cell_w, row2_y, cell_w, row_h);
  fx_duck_knob_->setBounds(area_x + 6 * cell_w, row2_y, area_w - 6 * cell_w, row_h);

  SynthSection::resized();
  updateHarmonyButton();
  updateVocoderButton();
}

bool NovaPitchSection::computePitchActive() const {
  return (snap_knob_ && snap_knob_->getValue() > 0.01) ||
         (smooth_knob_ && smooth_knob_->getValue() > 0.01) ||
         (formant_knob_ && std::abs(formant_knob_->getValue()) > 0.05) ||
         (double_knob_ && double_knob_->getValue() > 0.01) ||
         (harmony_knob_ && harmony_knob_->getValue() > 0.01) ||
         (vocoder_knob_ && vocoder_knob_->getValue() > 0.01) ||
         (deess_knob_ && deess_knob_->getValue() > 0.05) ||
         (mud_knob_ && mud_knob_->getValue() > 0.05) ||
         (fx_duck_knob_ && fx_duck_knob_->getValue() > 0.01);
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
  pitch_active_ = computePitchActive();
  updateHarmonyButton();
  updateVocoderButton();
  repaintBackground();
}

void NovaPitchSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  if (controls.count("nova_harmony_mode"))
    harmony_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_harmony_mode"]->value())), 0, 3);
  if (controls.count("nova_vocoder_mode"))
    vocoder_mode_index_ = std::clamp(static_cast<int>(std::lround(controls["nova_vocoder_mode"]->value())), 0, 3);
  pitch_active_ = computePitchActive();
  updateHarmonyButton();
  updateVocoderButton();
  repaintBackground();
}

void NovaPitchSection::updateHarmonyButton() {
  int idx = std::clamp(harmony_mode_index_, 0, 3);
  harmony_mode_btn_->setText(kHarmonyModeLabels[idx]);
  harmony_mode_btn_->setColour(Skin::kUiButton, Colour(0xff14302a));
  harmony_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff10f5b5));
  harmony_mode_btn_->setToggleState(false, dontSendNotification);
  harmony_mode_btn_->getGlComponent()->setColors();
}

void NovaPitchSection::updateVocoderButton() {
  int idx = std::clamp(vocoder_mode_index_, 0, 3);
  vocoder_mode_btn_->setText(kVocoderModeLabels[idx]);
  vocoder_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1d1838));
  vocoder_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xffb58dff));
  vocoder_mode_btn_->setToggleState(false, dontSendNotification);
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
    harmony_mode_btn_->setToggleState(false, dontSendNotification);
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
    vocoder_mode_btn_->setToggleState(false, dontSendNotification);
    return;
  }
  SynthSection::buttonClicked(clicked_button);
}

void NovaPitchSection::sliderValueChanged(Slider* changed_slider) {
  SynthSection::sliderValueChanged(changed_slider);
  bool now_active = computePitchActive();
  if (now_active != pitch_active_) {
    pitch_active_ = now_active;
    repaintBackground();
  }
}

void NovaPitchSection::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  if ((++sync_frame_div_ & 3) == 0) {
    SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
    SynthBase* synth = gui ? gui->getSynth() : nullptr;
    if (synth) {
      auto& ctrls = synth->getControls();
      int new_harm = harmony_mode_index_;
      int new_voc = vocoder_mode_index_;
      if (ctrls.count("nova_harmony_mode"))
        new_harm = std::clamp(static_cast<int>(std::lround(ctrls["nova_harmony_mode"]->value())), 0, 3);
      if (ctrls.count("nova_vocoder_mode"))
        new_voc = std::clamp(static_cast<int>(std::lround(ctrls["nova_vocoder_mode"]->value())), 0, 3);
      bool now_active = computePitchActive();
      if (new_harm != harmony_mode_index_ || new_voc != vocoder_mode_index_ || now_active != pitch_active_) {
        Component::SafePointer<NovaPitchSection> safe(this);
        MessageManager::callAsync([safe, new_harm, new_voc, now_active]() {
          NovaPitchSection* p = safe.getComponent();
          if (p == nullptr)
            return;
          if (new_harm != p->harmony_mode_index_) {
            p->harmony_mode_index_ = new_harm;
            p->updateHarmonyButton();
          }
          if (new_voc != p->vocoder_mode_index_) {
            p->vocoder_mode_index_ = new_voc;
            p->updateVocoderButton();
          }
          if (now_active != p->pitch_active_) {
            p->pitch_active_ = now_active;
            p->repaintBackground();
          }
        });
      }
    }
  }
  SynthSection::renderOpenGlComponents(open_gl, animate);
}
