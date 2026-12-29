/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Dual-Layer Static Range Arc + Live Signal Dot.
 */

#include "modulation_meter.h"

#include "open_gl_color_multi_quad.h"
#include "synth_gui_interface.h"
#include "synth_section.h"
#include "synth_slider.h"
#include "text_look_and_feel.h"

#include <algorithm>
#include <cmath>

ModulationMeter::ModulationMeter(const vital::Output* mono_total, const vital::Output* poly_total,
                                 const SynthSlider* slider)
    : mono_total_(mono_total),
      poly_total_(poly_total),
      destination_(slider),
      current_value_(0.0f),
      mod_percent_(0.0f),
      modulated_(false) {
  rotary_ = destination_->isRotary() && !destination_->isTextOrCurve();
  setInterceptsMouseClicks(false, false);
}

ModulationMeter::~ModulationMeter() = default;

void ModulationMeter::resized() {
  // Fixed Vital line-46 bug: query DESTINATION connections (not source connections!).
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent) {
    std::vector<vital::ModulationConnection*> connections =
        parent->getSynth()->getDestinationConnections(getName().toStdString());
    setModulated(!connections.empty());
  }
}

bool ModulationMeter::isVerticalBar() const {
  return destination_->getSliderStyle() == Slider::LinearBarVertical || destination_->isTextOrCurve();
}

Rectangle<float> ModulationMeter::getLocalMeterBounds() const {
  float width = static_cast<float>(getWidth());
  float height = static_cast<float>(getHeight());

  if (!destination_->isRotary() && !destination_->isTextOrCurve()) {
    SynthSection* parent = findParentComponentOfClass<SynthSection>();
    int widget_margin = parent ? static_cast<int>(parent->getWidgetMargin()) : 6;

    int total_width = destination_->isHorizontal() ? destination_->getHeight() : destination_->getWidth();
    int extra = total_width % 2;
    int slider_width = static_cast<int>(std::floor(SynthSlider::kLinearWidthPercent * total_width * 0.5f)) * 2 + extra;

    int inner_area = (total_width - slider_width) / 2;
    int outer_area = inner_area - widget_margin;
    int meter_width = std::max(3, static_cast<int>(SynthSlider::kLinearModulationPercent * total_width));
    int border = std::max<int>(1, (widget_margin - meter_width) / 2);
    float band_h = std::max(3.0f, static_cast<float>(inner_area - outer_area - 2 * border));

    if (destination_->isHorizontal())
      return Rectangle<float>(0.0f, static_cast<float>(outer_area + border), width, band_h);
    return Rectangle<float>(static_cast<float>(outer_area + border), 0.0f, band_h, height);
  }
  else if (!destination_->isTextOrCurve()) {
    float knob_scale = destination_->getKnobSizeScale();
    float meter_width = destination_->findValue(Skin::kKnobModMeterArcSize) * knob_scale;
    meter_width += destination_->findValue(Skin::kKnobModMeterArcThickness) * (1.0f - knob_scale);
    if (meter_width <= 4.0f)
      meter_width = std::min(width, height) * 0.78f;
    float offset = destination_->findValue(Skin::kKnobOffset);

    float center_x = width * 0.5f;
    float center_y = height * 0.5f + offset;
    return Rectangle<float>(center_x - meter_width * 0.5f, center_y - meter_width * 0.5f,
                            meter_width, meter_width);
  }

  return getLocalBounds().toFloat();
}

Rectangle<float> ModulationMeter::getMeterBoundsInParent() const {
  Rectangle<float> local = getLocalMeterBounds();
  return local.translated(static_cast<float>(getX()), static_cast<float>(getY()));
}

Point<float> ModulationMeter::getCenterInParent() const {
  return getMeterBoundsInParent().getCentre();
}

float ModulationMeter::getOuterRadiusPx() const {
  Rectangle<float> bounds = getLocalMeterBounds();
  if (rotary_)
    return bounds.getWidth() * 0.5f;
  return std::min(bounds.getWidth(), bounds.getHeight()) * 0.5f;
}

float ModulationMeter::normToRotaryAngle(float norm) const {
  float clamped = std::clamp(norm, 0.0f, 1.0f);
  if (&destination_->getLookAndFeel() == TextLookAndFeel::instance())
    return vital::utils::interpolate(-vital::kPi, 0.0f, clamped);
  float angle = SynthSlider::kRotaryAngle;
  return vital::utils::interpolate(-angle, angle, clamped);
}

void ModulationMeter::sampleLiveNormalized(bool use_poly,
                                           float& base_norm,
                                           float& live_l_norm,
                                           float& live_r_norm) {
  if (mono_total_) {
    current_value_ = mono_total_->trigger_value;
    if (poly_total_ && use_poly)
      current_value_ += poly_total_->trigger_value;
  }

  float min_v = static_cast<float>(destination_->getMinimum());
  float range = static_cast<float>(destination_->getMaximum() - destination_->getMinimum());
  float inv_range = (range > 1e-6f) ? (1.0f / range) : 0.0f;

  vital::poly_float value = (current_value_ - min_v) * inv_range;
  mod_percent_ = vital::utils::clamp(value, 0.0f, 1.0f);
  base_norm = std::clamp((static_cast<float>(destination_->getValue()) - min_v) * inv_range, 0.0f, 1.0f);
  live_l_norm = mod_percent_[0];
  live_r_norm = mod_percent_[1];
}

void ModulationMeter::writeDualLayerQuad(OpenGlColorMultiQuad& quads, int quad_index,
                                         float full_width, float full_height,
                                         float static_min_norm, float static_max_norm,
                                         float base_norm, float live_l_norm, float live_r_norm,
                                         float dot_intensity, bool stereo, bool bypass,
                                         float inset_px, Colour family_color) const {
  Rectangle<float> rect = getMeterBoundsInParent();
  // Expand by kHaloPadPx so glowing signal beads never hard-clip against quad edges!
  rect.expand(kHaloPadPx, kHaloPadPx);

  if (isVerticalBar() && !rotary_)
    quads.setRotatedCoordinates(quad_index, -1.0f, -1.0f, 2.0f, 2.0f);
  else
    quads.setCoordinates(quad_index, -1.0f, -1.0f, 2.0f, 2.0f);

  quads.setQuadPixelBounds(quad_index, rect, full_width, full_height);

  float flags = (stereo ? 1.0f : 0.0f) + (bypass ? 2.0f : 0.0f);

  if (rotary_) {
    float s_min = normToRotaryAngle(static_min_norm);
    float s_max = normToRotaryAngle(static_max_norm);
    float l_left = normToRotaryAngle(live_l_norm);
    float l_right = normToRotaryAngle(live_r_norm);
    float b_rad = normToRotaryAngle(base_norm);
    quads.setShaderValues(quad_index, s_min, s_max, l_left, l_right);
    quads.setAuxValues(quad_index, b_rad, dot_intensity, flags, inset_px);
  }
  else {
    float s_min = std::clamp(static_min_norm, 0.0f, 1.0f);
    float s_max = std::clamp(static_max_norm, 0.0f, 1.0f);
    float l_left = std::clamp(live_l_norm, 0.0f, 1.0f);
    float l_right = std::clamp(live_r_norm, 0.0f, 1.0f);
    float b_t = std::clamp(base_norm, 0.0f, 1.0f);
    quads.setShaderValues(quad_index, s_min, s_max, l_left, l_right);
    quads.setAuxValues(quad_index, b_t, dot_intensity, flags, inset_px);
  }

  quads.setQuadColor(quad_index, family_color);
}
