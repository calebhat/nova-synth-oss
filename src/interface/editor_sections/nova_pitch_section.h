/* NOVA Pitch Corrector, Formant Shifter, Diatonic Harmonizer, 16-Band Vocoder, Velvet Doubler & Vocal Dynamics Strip (GPLv3) */

#pragma once

#include "JuceHeader.h"
#include "synth_section.h"

class SynthSlider;

class NovaPitchSection : public SynthSection {
  public:
    NovaPitchSection(String name);
    ~NovaPitchSection() override;

    void paintBackground(Graphics& g) override;
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void buttonClicked(Button* clicked_button) override;
    void sliderValueChanged(Slider* changed_slider) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;

  private:
    void updateHarmonyButton();
    void updateVocoderButton();
    bool computePitchActive() const;

    std::unique_ptr<SynthSlider> snap_knob_;
    std::unique_ptr<SynthSlider> speed_knob_;
    std::unique_ptr<SynthSlider> smooth_knob_;
    std::unique_ptr<SynthSlider> humanize_knob_;
    std::unique_ptr<SynthSlider> formant_knob_;
    std::unique_ptr<SynthSlider> pitch_mix_knob_;
    std::unique_ptr<SynthSlider> double_knob_;
    std::unique_ptr<SynthSlider> harmony_knob_;
    std::unique_ptr<OpenGlToggleButton> harmony_mode_btn_;
    std::unique_ptr<SynthSlider> vocoder_knob_;
    std::unique_ptr<OpenGlToggleButton> vocoder_mode_btn_;
    std::unique_ptr<SynthSlider> deess_knob_;
    std::unique_ptr<SynthSlider> mud_knob_;
    std::unique_ptr<SynthSlider> fx_duck_knob_;

    int harmony_mode_index_;
    int vocoder_mode_index_;
    bool pitch_active_ = false;
    int sync_frame_div_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NovaPitchSection)
};
