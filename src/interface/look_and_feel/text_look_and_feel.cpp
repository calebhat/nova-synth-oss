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

#include "text_look_and_feel.h"

#include "skin.h"
#include "fonts.h"
#include "synth_button.h"
#include "synth_section.h"
#include "synth_slider.h"
#include "text_selector.h"

TextLookAndFeel::TextLookAndFeel() { }

void TextLookAndFeel::drawRotarySlider(Graphics& g, int x, int y, int width, int height,
                                       float slider_t, float start_angle, float end_angle,
                                       Slider& slider) {
  static constexpr float kTextPercentage = 0.5f;

  SynthSlider* s_slider = dynamic_cast<SynthSlider*>(&slider);
  TextSelector* selector = dynamic_cast<TextSelector*>(&slider);
  float text_percentage = kTextPercentage;
  bool active = true;
  String text = slider.getTextFromValue(slider.getValue());
  float offset = 0.0f;
  float font_size = slider.getHeight() * text_percentage;
  if (s_slider) {
    text_percentage = s_slider->getTextHeightPercentage();
    font_size = slider.getHeight() * text_percentage;
    active = s_slider->isActive();
    text = s_slider->getSliderTextFromValue(slider.getValue());

    offset = s_slider->findValue(Skin::kTextComponentOffset);
    if (text_percentage == 0.0f)
      font_size = s_slider->findValue(Skin::kTextComponentFontSize);
  }

  Colour text_color = slider.findColour(Skin::kTextComponentText, true);
  if (!active)
    text_color = text_color.withMultipliedAlpha(0.5f);

  if (selector && dynamic_cast<PaintPatternSelector*>(&slider) == nullptr) {
    // Apple-style dropdown Select trigger: subtle pill highlight on hover + crisp chevron.
    bool hovered = selector->isSelectHovered();
    float rounding = s_slider ? std::min(height * 0.45f, s_slider->findValue(Skin::kWidgetRoundedCorner)) : 5.0f;
    Rectangle<float> box(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f,
                         std::max(1.0f, static_cast<float>(width) - 1.0f),
                         std::max(1.0f, static_cast<float>(height) - 1.0f));
    if (hovered) {
      g.setColour(Colour(0x14ffffff));
      g.fillRoundedRectangle(box, rounding);
    }
    g.setColour(hovered ? Colour(0x44ffffff) : Colour(0x1effffff));
    g.drawRoundedRectangle(box, rounding, 1.0f);

    int arrow_zone = std::max(8, static_cast<int>(std::round(height * 0.52f)));
    int left_pad = std::max(3, static_cast<int>(std::round(width * 0.06f)));
    float cy = y + height * 0.5f + offset;
    float cx = x + width - arrow_zone * 0.54f;
    float hw = std::max(1.8f, height * 0.11f);
    float hh = hw * 0.65f;

    g.setColour(text_color);
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(font_size));
    g.drawFittedText(text, x + left_pad, y + static_cast<int>(std::round(offset)),
                     std::max(6, width - left_pad - arrow_zone), height,
                     Justification::centredLeft, 1, 0.72f);

    Path chevron;
    chevron.startNewSubPath(cx - hw, cy - hh * 0.45f);
    chevron.lineTo(cx, cy + hh * 0.55f);
    chevron.lineTo(cx + hw, cy - hh * 0.45f);
    g.setColour(text_color.withAlpha(hovered ? 0.95f : 0.68f));
    g.strokePath(chevron, PathStrokeType(std::max(1.0f, height * 0.055f),
                                         PathStrokeType::curved, PathStrokeType::rounded));
    return;
  }

  g.setColour(text_color);
  g.setFont(Fonts::instance()->proportional_regular().withPointHeight(font_size));
  g.drawText(text, x, y + std::round(offset), width, height, Justification::centred, false);
}

void TextLookAndFeel::drawToggleButton(Graphics& g, ToggleButton& button, bool hover, bool is_down) {
  static constexpr float kTextPercentage = 0.7f;
  static constexpr float kTextShrinkage = 0.98f;

  bool toggled = button.getToggleState();
  SynthButton* s_button = dynamic_cast<SynthButton*>(&button);
  const std::string* string_lookup = nullptr;
  if (s_button) {
    string_lookup = s_button->getStringLookup();
  }

  if (toggled && string_lookup == nullptr) {
    if (is_down)
      g.setColour(button.findColour(Skin::kIconButtonOnPressed, true));
    else if (hover)
      g.setColour(button.findColour(Skin::kIconButtonOnHover, true));
    else
      g.setColour(button.findColour(Skin::kIconButtonOn, true));
  }
  else {
    if (is_down)
      g.setColour(button.findColour(Skin::kIconButtonOffPressed, true));
    else if (hover)
      g.setColour(button.findColour(Skin::kIconButtonOffHover, true));
    else
      g.setColour(button.findColour(Skin::kIconButtonOff, true));
  }

  String text = button.getButtonText();
  if (string_lookup) {
    int index = toggled ? 1 : 0;
    text = string_lookup[index];
  }

  int rounding = 0;
  float text_percentage = kTextPercentage;
  if (is_down)
    text_percentage *= kTextShrinkage;

  float font_size = button.getHeight() * text_percentage;
  SynthSection* section = button.findParentComponentOfClass<SynthSection>();
  if (section) {
    font_size = section->findValue(Skin::kButtonFontSize) * (is_down ? kTextShrinkage : 1.0f);
    rounding = section->findValue(Skin::kWidgetRoundedCorner);
  }

  if (text.isEmpty())
    g.fillRoundedRectangle(button.getLocalBounds().toFloat(), rounding);
  else {
    g.setFont(Fonts::instance()->monospace().withPointHeight(font_size));
    g.drawText(text, 0, 0, button.getWidth(), button.getHeight(), Justification::centred);
  }
}

void TextLookAndFeel::drawTickBox(Graphics& g, Component& component,
                                  float x, float y, float w, float h, bool ticked,
                                  bool enabled, bool mouse_over, bool button_down) {
  float border_width = 1.5f;
  if (ticked) {
    g.setColour(Colours::red);
    g.fillRect(x + 3 * border_width, y + 3 * border_width,
               w - 6 * border_width, h - 6 * border_width);
  }
}

void TextLookAndFeel::drawLabel(Graphics& g, Label& label) {
  Colour text = label.findColour(Skin::kBodyText, true);
  label.setColour(Label::textColourId, text);

  DefaultLookAndFeel::drawLabel(g, label);
}

void TextLookAndFeel::drawComboBox(Graphics& g, int width, int height, bool is_down,
                                   int button_x, int button_y, int button_w, int button_h, ComboBox& box) {
  Colour background = box.findColour(Skin::kTextComponentBackground, true);
  Colour text = box.findColour(Skin::kBodyText, true);
  Colour caret = box.findColour(Skin::kTextEditorCaret, true);

  box.setColour(ComboBox::backgroundColourId, background);
  box.setColour(ComboBox::arrowColourId, caret);
  box.setColour(ComboBox::outlineColourId, Colours::transparentBlack);
  box.setColour(ComboBox::textColourId, text);

  DefaultLookAndFeel::drawComboBox(g, width, height, is_down, button_x, button_y, button_w, button_h, box);
}
