/* Copyright 2026 NOVA Synth (GPLv3)
 *
 * PerformSection: the hero display well of the NOVA 2.0 Perform View (Campaign 08, 01-opus S9.3).
 *
 *   - Live output Spectrogram (fed by the same StereoMemory as the header analyzer).
 *   - A playable XY Filter 1 curve: an extra FilterResponse bound to FilterSection 1's REAL sliders
 *     via FilterSection::bindResponse() - dragging sets cutoff (x) and resonance (y).
 *   - Floating T2/T3 readouts (FILTER 1 / model, CUTOFF, RES), refreshed at 15 Hz on the message
 *     thread only while visible.
 *
 * Zero SynthSliders are created here, so there are no duplicate parameter attachments, no extra
 * ModulationManager meters and < 1 ms of createEditor() cost. All drawn strings are 7-bit ASCII.
 *
 * Wave 2 wiring (FullInterface):
 *   perform_section_ = std::make_unique<PerformSection>(synth_data->mono_modulations, synth_data->poly_modulations);
 *   addSubSection(perform_section_.get()); perform_section_->setVisible(false);
 *   perform_section_->bindFilter(synthesis_interface_->getFilterSection1());
 *   setAudioMemory(): also perform_section_->setAudioMemory(memory);
 *   Declare perform_section_ AFTER synthesis_interface_ so it is destroyed first (unbind is safe).
 */

#pragma once

#include "JuceHeader.h"
#include "synth_section.h"

class FilterResponse;
class FilterSection;
class PlainTextComponent;
class Spectrogram;

namespace vital {
  class StereoMemory;
}

class PerformSection : public SynthSection, public Timer {
  public:
    static constexpr int kReadoutHz = 15;

    PerformSection(const vital::output_map& mono_modulations, const vital::output_map& poly_modulations);
    virtual ~PerformSection();

    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { }
    void resized() override;
    void visibilityChanged() override;
    void timerCallback() override;

    void setAudioMemory(const vital::StereoMemory* memory);
    void bindFilter(FilterSection* filter);
    void unbindFilter();
    FilterSection* getBoundFilter() const { return bound_filter_; }

  private:
    void updateReadouts(bool force);

    std::unique_ptr<Spectrogram> spectrum_;
    std::unique_ptr<FilterResponse> hero_filter_;
    std::unique_ptr<PlainTextComponent> filter_title_;
    std::unique_ptr<PlainTextComponent> filter_model_;
    std::unique_ptr<PlainTextComponent> cutoff_readout_;
    std::unique_ptr<PlainTextComponent> resonance_readout_;
    std::unique_ptr<Component> filter_picker_hotspot_;

    FilterSection* bound_filter_;
    double last_cutoff_;
    double last_resonance_;
    int last_model_;
    int last_style_;
    bool last_active_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PerformSection)
};
