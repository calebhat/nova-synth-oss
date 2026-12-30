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
    void sliderValueChanged(Slider* changed_slider) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;

  private:
    void updateStutterButton();
    void updateMorphButton();
    bool computeStudioActive() const;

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
    bool stutter_clean_ = false;
    int morph_source_index_;
    int morph_dir_index_;
    int morph_res_index_;
    bool studio_active_ = false;
    int sync_frame_div_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NovaStudioFxSection)
};
