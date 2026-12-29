/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Dual-Layer Static Range Arc + Live Signal Dot
 * rendered via VAO-backed OpenGlColorMultiQuad.
 */

#pragma once

#include "JuceHeader.h"

#include "common.h"

class OpenGlColorMultiQuad;
class SynthSlider;

namespace vital {
  struct Output;
}

class ModulationMeter : public Component {
  public:
    static constexpr float kHaloPadPx = 4.0f;

    ModulationMeter(const vital::Output* mono_total, const vital::Output* poly_total,
                    const SynthSlider* slider);
    virtual ~ModulationMeter();

    void resized() override;

    // Lock-free sample of base knob value and current mono+poly modulated values in [0, 1].
    void sampleLiveNormalized(bool use_poly, float& base_norm, float& live_l_norm, float& live_r_norm);

    // Populates one quad inside a viewport's OpenGlColorMultiQuad (kRotaryModulationV2Fragment
    // or kLinearModulationV2Fragment) with persistent static range + live ribbon + glowing bead.
    void writeDualLayerQuad(OpenGlColorMultiQuad& quads, int quad_index,
                            float full_width, float full_height,
                            float static_min_norm, float static_max_norm,
                            float base_norm, float live_l_norm, float live_r_norm,
                            float dot_intensity, bool stereo, bool bypass,
                            float inset_px, Colour family_color) const;

    // Geometry helpers in ModulationManager coordinate space (for Bezier rays & target badges).
    Rectangle<float> getMeterBoundsInParent() const;
    Point<float> getCenterInParent() const;
    float getOuterRadiusPx() const;

    bool isModulated() const { return modulated_; }
    bool isRotary() const { return rotary_; }
    bool isVerticalBar() const;
    void setModulated(bool modulated) { modulated_ = modulated; }
    vital::poly_float getModPercent() const { return mod_percent_; }

    const SynthSlider* destination() const { return destination_; }

  private:
    ModulationMeter() = delete;

    Rectangle<float> getLocalMeterBounds() const;
    float normToRotaryAngle(float norm) const;

    const vital::Output* mono_total_;
    const vital::Output* poly_total_;
    const SynthSlider* destination_;

    vital::poly_float current_value_;
    vital::poly_float mod_percent_;

    bool modulated_;
    bool rotary_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModulationMeter)
};
