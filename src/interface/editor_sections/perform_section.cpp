/* Copyright 2026 NOVA Synth (GPLv3)
 * NOVA 2.0 Perform View hero well (see perform_section.h).
 */

#include "perform_section.h"

#include "filter_response.h"
#include "filter_section.h"
#include "fonts.h"
#include "full_interface.h"
#include "nova_session_key.h"
#include "nova_type.h"
#include "oscilloscope.h"
#include "skin.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"

PerformSection::PerformSection(const vital::output_map& mono_modulations,
                               const vital::output_map& poly_modulations) :
    SynthSection("perform"), bound_filter_(nullptr), last_cutoff_(-1.0e9), last_resonance_(-1.0e9),
    last_model_(-1), last_style_(-1), last_active_(false) {
  spectrum_ = std::make_unique<Spectrogram>();
  addOpenGlComponent(spectrum_.get());
  spectrum_->setInterceptsMouseClicks(false, false);
  spectrum_->paintBackgroundLines(true);
  spectrum_->setMinDb(-60.0f);
  spectrum_->setMaxDb(0.0f);

  hero_filter_ = std::make_unique<FilterResponse>(1, mono_modulations, poly_modulations);
  addOpenGlComponent(hero_filter_.get());
  hero_filter_->setVisible(false);
  hero_filter_->setInterceptsMouseClicks(false, false);

  filter_title_ = std::make_unique<PlainTextComponent>("perform_filter_title", "FILTER 1");
  filter_model_ = std::make_unique<PlainTextComponent>("perform_filter_model", "");
  cutoff_readout_ = std::make_unique<PlainTextComponent>("perform_cutoff", "");
  resonance_readout_ = std::make_unique<PlainTextComponent>("perform_resonance", "");

  for (PlainTextComponent* text : { filter_title_.get(), filter_model_.get(),
                                    cutoff_readout_.get(), resonance_readout_.get() }) {
    addOpenGlComponent(text);
    text->setFontType(PlainTextComponent::kRegular);
    text->setInterceptsMouseClicks(false, false);
  }
  filter_title_->setJustification(Justification::centredLeft);
  filter_model_->setJustification(Justification::centredLeft);
  cutoff_readout_->setJustification(Justification::centredRight);
  resonance_readout_->setJustification(Justification::centredRight);

  // Curve + response fill use the Filter identity colour (Apple orange) from the skin override.
  struct PickerHotspot : public Component {
    PerformSection* owner;
    explicit PickerHotspot(PerformSection* o) : owner(o) {
      setMouseCursor(MouseCursor::PointingHandCursor);
    }
    void mouseDown(const MouseEvent& e) override {
      (void)e;
      if (!owner)
        return;
      if (FullInterface* fi = owner->findParentComponentOfClass<FullInterface>()) {
        if (owner->getBoundFilter())
          fi->openFilterPickerModal(owner->getBoundFilter());
        else
          fi->setViewMode(FullInterface::kDesignView, true);
      }
    }
  };
  filter_picker_hotspot_ = std::make_unique<PickerHotspot>(this);
  addAndMakeVisible(filter_picker_hotspot_.get());
  filter_picker_hotspot_->toFront(false);

  setSkinOverride(Skin::kFilter);
  setOpaque(false);
}

PerformSection::~PerformSection() {
  stopTimer();
  unbindFilter();
}

void PerformSection::setAudioMemory(const vital::StereoMemory* memory) {
  spectrum_->setAudioMemory(memory);
}

void PerformSection::bindFilter(FilterSection* filter) {
  if (bound_filter_ == filter)
    return;
  unbindFilter();

  bound_filter_ = filter;
  if (bound_filter_) {
    bound_filter_->bindResponse(hero_filter_.get());
    hero_filter_->setVisible(true);
    hero_filter_->setInterceptsMouseClicks(true, true);
  }
  updateReadouts(true);
}

void PerformSection::unbindFilter() {
  if (bound_filter_)
    bound_filter_->unbindResponse(hero_filter_.get());
  bound_filter_ = nullptr;
  if (hero_filter_) {
    hero_filter_->setVisible(false);
    hero_filter_->setInterceptsMouseClicks(false, false);
  }
}

void PerformSection::paintBackground(Graphics& g) {
  // T3 recessed well behind the analyzer; the OpenGL children paint their own fills on top.
  paintWell(g, getLocalBounds());
  paintOpenGlChildrenBackgrounds(g);
  paintWellEdges(g, getLocalBounds());
}

void PerformSection::resized() {
  SynthSection::resized();

  int inset = std::max(1, static_cast<int>(std::round(2.0f * size_ratio_)));
  Rectangle<int> well = getLocalBounds().reduced(inset);

  Colour well_colour = findColour(Skin::kWellBackground, true);
  // Synth Play uses cyan spectrum; FX Rack Play uses warm amber spectrum to reinforce mode identity.
  spectrum_->setColour(Skin::kBody, well_colour);
  spectrum_->setColour(Skin::kWidgetBackground, well_colour);
  if (bound_filter_ != nullptr) {
    spectrum_->setColour(Skin::kWidgetPrimary1, Colour(0xff64d2ff));
    spectrum_->setColour(Skin::kWidgetPrimary2, Colour(0xff33c2ff));
    spectrum_->setColour(Skin::kWidgetSecondary1, Colour(0x5564d2ff));
    spectrum_->setColour(Skin::kWidgetSecondary2, Colour(0x2233c2ff));
  }
  else {
    spectrum_->setColour(Skin::kWidgetPrimary1, Colour(0xffffb340));
    spectrum_->setColour(Skin::kWidgetPrimary2, Colour(0xffff9f0a));
    spectrum_->setColour(Skin::kWidgetSecondary1, Colour(0x55ffb340));
    spectrum_->setColour(Skin::kWidgetSecondary2, Colour(0x22ff9f0a));
  }
  spectrum_->setBounds(well);
  hero_filter_->setColour(Skin::kWidgetBackground, Colours::transparentBlack);
  hero_filter_->setBounds(well);

  int pad = static_cast<int>(16 * size_ratio_);
  int row_h = static_cast<int>(18 * size_ratio_);
  int half = well.getWidth() / 2;
  filter_title_->setBounds(well.getX() + pad, well.getY() + pad, half - pad, row_h);
  filter_model_->setBounds(well.getX() + pad, well.getY() + pad + row_h, half - pad, row_h);
  if (filter_picker_hotspot_) {
    int hotspot_w = bound_filter_ ? std::max(100, static_cast<int>(200 * size_ratio_))
                                  : std::max(120, well.getWidth() - 2 * pad);
    filter_picker_hotspot_->setBounds(well.getX() + pad, well.getY() + pad,
                                      hotspot_w, row_h * 2);
    filter_picker_hotspot_->toFront(false);
  }
  cutoff_readout_->setBounds(well.getX() + half, well.getY() + pad, half - pad, row_h);
  resonance_readout_->setBounds(well.getX() + half, well.getY() + pad + row_h, half - pad, row_h);

  filter_title_->setTextSize(findValue(Skin::kLabelHeight));
  filter_model_->setTextSize(13.0f * size_ratio_);
  cutoff_readout_->setTextSize(13.0f * size_ratio_);
  resonance_readout_->setTextSize(13.0f * size_ratio_);

  filter_title_->setColor(bound_filter_ ? findColour(Skin::kLabelText, true) : Colour(0xffffb340));
  filter_model_->setColor(findColour(Skin::kTextComponentText, true));
  cutoff_readout_->setColor(findColour(Skin::kTextComponentText, true));
  resonance_readout_->setColor(findColour(Skin::kTextComponentText, true));

  updateReadouts(true);
}

void PerformSection::visibilityChanged() {
  SynthSection::visibilityChanged();
  if (isVisible()) {
    updateReadouts(true);
    startTimerHz(kReadoutHz);
  }
  else
    stopTimer();
}

void PerformSection::timerCallback() {
  updateReadouts(false);
}

void PerformSection::updateReadouts(bool force) {
  if (bound_filter_ == nullptr) {
    filter_title_->setText("FX RACK  -  LIVE SPECTRUM");
    SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
    if (gui && gui->getSynth()) {
      SynthBase* synth = gui->getSynth();
      auto& ctrls = synth->getControls();
      int kr = ctrls.count("nova_key_root") ? std::clamp(static_cast<int>(std::lround(ctrls["nova_key_root"]->value())), 0, 11) : 0;
      int ks = ctrls.count("nova_key_scale") ? std::clamp(static_cast<int>(std::lround(ctrls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1) : 0;
      std::string snap = synth->getActiveSnapshot();
      String sub = NovaType::ascii(String(nova_key::formatKeyBadge(kr, ks))) +
                   (snap.empty() ? "   |   LIVE" : ("   |   SNAP " + String(snap)));
      filter_model_->setText(sub);

      const vital::NovaFxTelemetry& tel = synth->getFxTelemetry();
      float in_db = tel.in_peak_db.load(std::memory_order_relaxed);
      float out_db = tel.out_peak_db.load(std::memory_order_relaxed);
      float pump_db = std::abs(tel.pump_gain_db.load(std::memory_order_relaxed));
      float sc_db = tel.sc_low_gr_db.load(std::memory_order_relaxed);
      float vox_db = tel.vox_pocket_gr_db.load(std::memory_order_relaxed);
      float duck = std::max({ pump_db, sc_db, vox_db });
      bool bypassed = ctrls.count("bypass") && ctrls["bypass"]->value() >= 0.5f;
      auto fmtDb = [](float db) -> String {
        return (db <= -72.0f) ? String("-inf") : (String(db, 1) + " dB");
      };
      cutoff_readout_->setText("IN " + fmtDb(in_db) + "   |   OUT " + fmtDb(out_db));
      resonance_readout_->setText(bypassed ? "DRY BYPASS"
                                           : (duck >= 0.1f ? ("PUMP / DUCK  -" + String(duck, 1) + " dB")
                                                           : String("CLICK TO OPEN VOCAL & PITCH")));
    }
    else {
      filter_model_->setText("VOCAL & MASTER FX RACK");
      cutoff_readout_->setText("");
      resonance_readout_->setText("CLICK TO OPEN VOCAL & PITCH");
    }
    return;
  }

  filter_title_->setText("FILTER 1");

  bool active = bound_filter_->isActive();
  int model = bound_filter_->getCurrentModel();
  int style = bound_filter_->getCurrentStyle();
  SynthSlider* cutoff = bound_filter_->getCutoffSlider();
  SynthSlider* resonance = bound_filter_->getResonanceSlider();
  double cutoff_value = cutoff ? cutoff->getValue() : 0.0;
  double resonance_value = resonance ? resonance->getValue() : 0.0;

  if (!force && active == last_active_ && model == last_model_ && style == last_style_ &&
      cutoff_value == last_cutoff_ && resonance_value == last_resonance_)
    return;

  last_active_ = active;
  last_model_ = model;
  last_style_ = style;
  last_cutoff_ = cutoff_value;
  last_resonance_ = resonance_value;

  if (!active) {
    filter_model_->setText("OFF");
    cutoff_readout_->setText("");
    resonance_readout_->setText("");
    return;
  }

  filter_model_->setText(bound_filter_->getModelDisplayText());
  if (cutoff) {
    float hz = vital::utils::midiNoteToFrequency(static_cast<float>(cutoff_value));
    String hz_str = (hz >= 1000.0f) ? (String(hz / 1000.0f, 2) + " kHz")
                                    : (String(static_cast<int>(std::round(hz))) + " Hz");
    cutoff_readout_->setText("CUTOFF  " + hz_str);
  }
  if (resonance) {
    int res_pct = static_cast<int>(std::round(resonance_value * 100.0));
    resonance_readout_->setText("RES  " + String(res_pct) + "%");
  }
}
