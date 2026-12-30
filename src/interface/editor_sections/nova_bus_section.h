/* NOVA Synth Producer Output Bus & Live A/B/C Compare Strip (GPLv3) */

#pragma once

#include "JuceHeader.h"
#include "open_gl_image_component.h"
#include "synth_section.h"

class SynthSlider;

class NovaBusSection : public SynthSection {
  public:
    // NOVA 2.0: kConsole = 120px Design-view console card; kPerformCard = 472x500 Perform-view card
    // (big A|B|C segmented control + 3x2 Output Bus knobs). Same components, different rects.
    enum LayoutMode {
      kConsole,
      kPerformCard
    };

    NovaBusSection(String name);
    ~NovaBusSection() override;

    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { }
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void buttonClicked(Button* clicked_button) override;
    void sliderValueChanged(Slider* changed_slider) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;

    void setLayoutMode(LayoutMode mode);
    LayoutMode getLayoutMode() const { return layout_mode_; }

  private:
    class BusTelemetryStrip : public OpenGlImageComponent {
      public:
        BusTelemetryStrip();
        bool updateTelemetry(float gr_db, float out_peak_db, float clip_gr_db,
                             bool bypassed, float size_ratio);
        void paint(Graphics& g) override;

      private:
        float gr_db_ = 0.0f;
        float out_peak_db_ = -96.0f;
        float clip_gr_db_ = 0.0f;
        bool bypassed_ = false;
        float size_ratio_ = 1.0f;
    };

    void updateSnapshotButtons();
    void updateRateButtonText();
    void layoutConsole();
    void layoutPerformCard();
    Rectangle<int> getSegmentBounds() const;
    Rectangle<int> getLiveBounds() const;

    LayoutMode layout_mode_ = kConsole;

    std::unique_ptr<OpenGlToggleButton> live_badge_;
    std::unique_ptr<OpenGlToggleButton> snap_save_btn_;
    std::unique_ptr<OpenGlToggleButton> slot_buttons_[3]; // A, B, C
    std::unique_ptr<BusTelemetryStrip> telemetry_strip_;

    std::unique_ptr<SynthSlider> sub_mono_knob_;
    std::unique_ptr<SynthSlider> pocket_hpf_knob_;
    std::unique_ptr<SynthSlider> sc_low_knob_;
    std::unique_ptr<SynthSlider> pump_depth_knob_;
    std::unique_ptr<SynthSlider> vocal_pocket_knob_;
    std::unique_ptr<OpenGlToggleButton> pump_rate_btn_;
    std::unique_ptr<SynthSlider> output_trim_knob_;

    int pump_rate_index_;
    bool bypassed_ = false;
    uint32_t sc_source_mode_ = 0u;
    int telemetry_frame_div_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NovaBusSection)
};
