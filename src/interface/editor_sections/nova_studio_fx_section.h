/* NOVA Synth v1.5 Studio FX Card (Shimmer, Granular, Stutter, Tape, Air, Soft Clip) (GPLv3) */

#pragma once

#include "JuceHeader.h"
#include "synth_section.h"

class SynthSlider;

class NovaStudioFxSection : public SynthSection {
  public:
    NovaStudioFxSection(String name);
    ~NovaStudioFxSection() override;

    void paintBackground(Graphics& g) override;
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void buttonClicked(Button* clicked_button) override;

  private:
    void updateStutterButton();
    void updateMorphButton();

    std::unique_ptr<SynthSlider> shimmer_knob_;
    std::unique_ptr<SynthSlider> granular_knob_;
    std::unique_ptr<OpenGlToggleButton> stutter_mode_btn_;
    std::unique_ptr<SynthSlider> stutter_mix_knob_;
    std::unique_ptr<OpenGlToggleButton> morph_mode_btn_;
    std::unique_ptr<SynthSlider> morph_amount_knob_;
    std::unique_ptr<SynthSlider> tape_knob_;
    std::unique_ptr<SynthSlider> air_knob_;
    std::unique_ptr<SynthSlider> soft_clip_knob_;

    int stutter_mode_index_;
    int morph_source_index_;
    int morph_dir_index_;
    int morph_res_index_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NovaStudioFxSection)
};
