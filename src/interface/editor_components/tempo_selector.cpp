/* Copyright 2013-2019 Matt Tytel
 *
 * vital is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * vital is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with vital.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "tempo_selector.h"

#include "paths.h"
#include "skin.h"
#include "default_look_and_feel.h"

TempoSelector::TempoSelector(String name) : SynthSlider(name), free_slider_(nullptr),
                                            tempo_slider_(nullptr), keytrack_transpose_slider_(nullptr),
                                            keytrack_tune_slider_(nullptr) {
  paintToImage(true);
  setMouseCursor(MouseCursor::PointingHandCursor);
}

void TempoSelector::mouseEnter(const MouseEvent& e) {
  SynthSlider::mouseEnter(e);
  if (!hovered_) {
    hovered_ = true;
    redoImage();
  }
}

void TempoSelector::mouseExit(const MouseEvent& e) {
  SynthSlider::mouseExit(e);
  if (hovered_) {
    hovered_ = false;
    redoImage();
  }
}

void TempoSelector::mouseDown(const MouseEvent& e) {
  if (e.mods.isPopupMenu()) {
    SynthSlider::mouseDown(e);
    return;
  }

  int original_val = static_cast<int>(std::round(getValue()));
  PopupItems options;
  options.addItem(kSeconds, "Seconds", original_val == kSeconds);
  options.addItem(kTempo, "Tempo", original_val == kTempo);
  options.addItem(kTempoDotted, "Tempo Dotted", original_val == kTempoDotted);
  options.addItem(kTempoTriplet, "Tempo Triplets", original_val == kTempoTriplet);
  if (getMaximum() >= kKeytrack)
    options.addItem(kKeytrack, "Keytrack", original_val == kKeytrack);

  parent_->showPopupSelector(
      this, Point<int>(0, getHeight()), options,
      [=](int value) { setValue(value); },
      [=]() {
        if (static_cast<int>(std::round(getValue())) != original_val)
          setValue(original_val);
      },
      [=](int value) {
        if (value >= 0 && value <= getMaximum() && static_cast<int>(std::round(getValue())) != value)
          setValue(value);
      });
}

void TempoSelector::mouseUp(const MouseEvent&) {
  // Popup menus and clicks are handled in mouseDown(); avoid double-triggering.
}

void TempoSelector::valueChanged() {
  int menu_value = getValue();

  free_slider_->setVisible(menu_value == kSeconds);
  tempo_slider_->setVisible(menu_value != kSeconds && menu_value != kKeytrack);

  if (keytrack_transpose_slider_)
    keytrack_transpose_slider_->setVisible(menu_value == kKeytrack);
  if (keytrack_tune_slider_)
    keytrack_tune_slider_->setVisible(menu_value == kKeytrack);

  SynthSlider::valueChanged();
}

void TempoSelector::paint(Graphics& g) {
  Rectangle<float> bounds = getLocalBounds().toFloat();
  if (hovered_) {
    g.setColour(Colour(0x16ffffff));
    g.fillRoundedRectangle(bounds.reduced(0.5f), 4.0f);
  }

  Colour icon_col = findColour(Skin::kIconSelectorIcon, true);
  if (hovered_)
    icon_col = icon_col.brighter(0.25f);
  g.setColour(icon_col);

  Path path;
  int value = getValue();
  if (value == kSeconds)
    path = Paths::clock();
  else if (value == kTempo || value == kTempoDotted)
    path = Paths::note();
  else if (value == kTempoTriplet)
    path = Paths::tripletNotes();
  else if (value == kKeytrack)
    path = Paths::keyboardBordered();

  // Leave a subtle bottom-right corner for the Select dropdown chevron.
  Rectangle<float> icon_bounds = bounds.reduced(bounds.getWidth() * 0.12f, bounds.getHeight() * 0.12f)
                                       .translated(-bounds.getWidth() * 0.05f, -bounds.getHeight() * 0.03f);
  g.fillPath(path, path.getTransformToScaleToFit(icon_bounds, true));
  if (value == kTempoDotted) {
    float dot_width = getWidth() / 9.0f;
    g.fillEllipse(icon_bounds.getX() + icon_bounds.getWidth() * 0.78f - dot_width * 0.5f,
                  icon_bounds.getCentreY(), dot_width, dot_width);
  }

  // Mini dropdown chevron affordance so TempoSelector clearly reads as a Select menu.
  float hw = std::clamp(bounds.getWidth() * 0.10f, 1.8f, 3.0f);
  float hh = hw * 0.65f;
  float cx = bounds.getRight() - hw - 3.0f;
  float cy = bounds.getBottom() - hh - 3.0f;
  Path chevron;
  chevron.startNewSubPath(cx - hw, cy - hh * 0.4f);
  chevron.lineTo(cx, cy + hh * 0.5f);
  chevron.lineTo(cx + hw, cy - hh * 0.4f);
  g.setColour(icon_col.withAlpha(hovered_ ? 0.95f : 0.65f));
  g.strokePath(chevron, PathStrokeType(1.25f, PathStrokeType::curved, PathStrokeType::rounded));
}

void TempoSelector::setFreeSlider(Slider* slider) {
  bool free_slider = getValue() == kSeconds;

  free_slider_ = slider;
  free_slider_->setVisible(free_slider);
}

void TempoSelector::setTempoSlider(Slider* slider) {
  bool visible = (getValue() != kSeconds) && (getValue() != kKeytrack);

  tempo_slider_ = slider;
  tempo_slider_->setVisible(visible);
}

void TempoSelector::setKeytrackTransposeSlider(Slider* slider) {
  bool visible = getValue() == kKeytrack;

  keytrack_transpose_slider_ = slider;
  keytrack_transpose_slider_->setVisible(visible);
}

void TempoSelector::setKeytrackTuneSlider(Slider* slider) {
  bool visible = getValue() == kKeytrack;

  keytrack_tune_slider_ = slider;
  keytrack_tune_slider_->setVisible(visible);
}
