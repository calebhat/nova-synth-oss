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

#include "preset_selector.h"

#include "skin.h"
#include "default_look_and_feel.h"
#include "fonts.h"
#include "nova_type.h"

PresetSelector::PresetSelector() : SynthSection("preset_selector"),
                                   font_height_ratio_(kDefaultFontHeightRatio),
                                   round_amount_(0.0f), hover_(false), text_component_(false),
                                   hover_quad_(Shaders::kRoundedRectangleFragment) {
  static const PathStrokeType arrow_stroke(0.05f, PathStrokeType::JointStyle::curved,
                                           PathStrokeType::EndCapStyle::rounded);

  setMouseCursor(MouseCursor::PointingHandCursor);

  hover_quad_.setInterceptsMouseClicks(false, false);
  hover_quad_.setColor(Colours::transparentBlack);
  addOpenGlComponent(&hover_quad_);

  text_ = std::make_unique<PlainTextComponent>("Text", "Init");
  // NOVA 2.0: Lato Regular (Montserrat Light at small sizes is ~30% wider and caused truncation).
  text_->setFontType(PlainTextComponent::kRegular);
  text_->setInterceptsMouseClicks(false, false);
  text_->setDropdownArrow(true);
  addOpenGlComponent(text_.get());
  text_->setScissor(true);

  prefix_text_ = std::make_unique<PlainTextComponent>("Prefix", "");
  prefix_text_->setFontType(PlainTextComponent::kRegular);
  prefix_text_->setInterceptsMouseClicks(false, false);
  prefix_text_->setJustification(Justification::centredLeft);
  addOpenGlComponent(prefix_text_.get());
  prefix_text_->setScissor(true);
  prefix_text_->setVisible(false);
  Path prev_line, prev_shape, next_line, next_shape;

  prev_preset_ = std::make_unique<OpenGlShapeButton>("Prev");
  addChildComponent(prev_preset_.get());
  addOpenGlComponent(prev_preset_->getGlComponent());
  prev_preset_->addListener(this);
  prev_line.startNewSubPath(0.65f, 0.3f);
  prev_line.lineTo(0.35f, 0.5f);
  prev_line.lineTo(0.65f, 0.7f);

  arrow_stroke.createStrokedPath(prev_shape, prev_line);
  prev_shape.addLineSegment(Line<float>(0.0f, 0.0f, 0.0f, 0.0f), 0.2f);
  prev_shape.addLineSegment(Line<float>(1.0f, 1.0f, 1.0f, 1.0f), 0.2f);
  prev_preset_->setShape(prev_shape);
  prev_preset_->setVisible(false);
  prev_preset_->getGlComponent()->setVisible(false);

  next_preset_ = std::make_unique<OpenGlShapeButton>("Next");
  addChildComponent(next_preset_.get());
  addOpenGlComponent(next_preset_->getGlComponent());
  next_preset_->addListener(this);
  next_line.startNewSubPath(0.35f, 0.3f);
  next_line.lineTo(0.65f, 0.5f);
  next_line.lineTo(0.35f, 0.7f);

  arrow_stroke.createStrokedPath(next_shape, next_line);
  next_shape.addLineSegment(Line<float>(0.0f, 0.0f, 0.0f, 0.0f), 0.2f);
  next_shape.addLineSegment(Line<float>(1.0f, 1.0f, 1.0f, 1.0f), 0.2f);
  next_preset_->setShape(next_shape);
  next_preset_->setVisible(false);
  next_preset_->getGlComponent()->setVisible(false);
}

PresetSelector::~PresetSelector() { }

void PresetSelector::setShowArrows(bool show_arrows) {
  if (show_arrows_ == show_arrows)
    return;
  show_arrows_ = show_arrows;
  prev_preset_->setVisible(show_arrows_);
  prev_preset_->getGlComponent()->setVisible(show_arrows_);
  next_preset_->setVisible(show_arrows_);
  next_preset_->getGlComponent()->setVisible(show_arrows_);
  text_->setDropdownArrow(!show_arrows_);
  resized();
}

void PresetSelector::paintBackground(Graphics& g) {
  float round_amount = round_amount_ > 0.0f ? round_amount_ : findValue(Skin::kWidgetRoundedCorner);
  round_amount = std::min(round_amount, getHeight() * 0.5f);
  Rectangle<float> bounds(0.5f, 0.5f, std::max(1.0f, getWidth() - 1.0f), std::max(1.0f, getHeight() - 1.0f));
  g.setColour(findColour(Skin::kPopupSelectorBackground, true));
  g.fillRoundedRectangle(bounds, round_amount);
  // Crisp Apple Select hairline border so every Select input is unmistakable.
  g.setColour(Colour(0x22ffffff));
  g.drawRoundedRectangle(bounds, round_amount, 1.0f);

  if (two_tone_ && !show_arrows_) {
    // Draw right-aligned dropdown chevron for two-tone header Select capsule.
    float h = static_cast<float>(getHeight());
    float w = static_cast<float>(getWidth());
    float arrow_zone = std::max(16.0f, h * 0.72f);
    float cx = w - arrow_zone * 0.52f;
    float cy = h * 0.52f;
    float hw = std::clamp(h * 0.14f, 2.5f, 4.2f);
    float hh = hw * 0.65f;
    Path chevron;
    chevron.startNewSubPath(cx - hw, cy - hh * 0.5f);
    chevron.lineTo(cx, cy + hh * 0.6f);
    chevron.lineTo(cx + hw, cy - hh * 0.5f);
    g.setColour(findColour(Skin::kPresetText, true).withAlpha(0.75f));
    g.strokePath(chevron, PathStrokeType(std::clamp(h * 0.06f, 1.3f, 1.8f),
                                         PathStrokeType::curved, PathStrokeType::rounded));
  }
}

void PresetSelector::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  float target = down_ ? 1.0f : (hover_ ? 0.65f : 0.0f);
  if (animate)
    hover_amount_ += (target - hover_amount_) * 0.28f;
  else
    hover_amount_ = target;

  if (hover_amount_ > 0.01f) {
    hover_quad_.setColor(Colour(0x16ffffff).withMultipliedAlpha(hover_amount_));
  }
  else {
    hover_quad_.setColor(Colours::transparentBlack);
  }
  SynthSection::renderOpenGlComponents(open_gl, animate);
}

void PresetSelector::setTwoTone(bool two_tone) {
  if (two_tone_ == two_tone)
    return;

  two_tone_ = two_tone;
  if (two_tone_) {
    raw_text_ = text_->getText();
    text_->setJustification(Justification::centredLeft);
    text_->setDropdownArrow(false);
  }
  else {
    prefix_text_->setVisible(false);
    text_->setJustification(Justification::centred);
    text_->setDropdownArrow(!show_arrows_);
  }
  resized();
}

Rectangle<int> PresetSelector::getTextArea() const {
  int height = getHeight();
  if (show_arrows_) {
    int arrow_width = two_tone_ ? static_cast<int>(std::round(height * 0.7f)) : height;
    return Rectangle<int>(arrow_width, 0, std::max(0, getWidth() - 2 * arrow_width), height);
  }
  int pad_left = std::max(6, static_cast<int>(std::round(height * 0.34f)));
  int pad_right = two_tone_ ? std::max(18, static_cast<int>(std::round(height * 0.78f)))
                            : std::max(4, static_cast<int>(std::round(height * 0.16f)));
  return Rectangle<int>(pad_left, 0, std::max(0, getWidth() - pad_left - pad_right), height);
}

void PresetSelector::layoutTwoTone() {
  Rectangle<int> area = getTextArea();
  if (area.getWidth() <= 0 || area.getHeight() <= 0)
    return;

  String clean = NovaType::ascii(raw_text_).trim();
  bool modified = clean.startsWithChar('*');
  String modified_mark = modified ? "* " : "";

  float target_pt = std::max(8.0f, area.getHeight() * font_height_ratio_);
  float fit_ratio = target_pt / 14.5f;
  float max_width = area.getWidth() - 2.0f * size_ratio_;
  if (modified)
    max_width -= NovaType::value(target_pt).getStringWidthFloat(modified_mark);

  NovaType::FittedTitle fitted = NovaType::fitTitle(clean, std::max(8.0f, max_width), fit_ratio);
  String prefix = fitted.prefix;
  String main = fitted.main;
  if (modified) {
    if (prefix.isNotEmpty())
      prefix = modified_mark + prefix;
    else
      main = modified_mark + main;
  }

  Font font = NovaType::value(fitted.point_height);
  float prefix_width = prefix.isEmpty() ? 0.0f : font.getStringWidthFloat(prefix);
  float main_width = font.getStringWidthFloat(main);
  float total = prefix_width + main_width;
  int start_x = std::max(area.getX(), static_cast<int>(std::round(area.getCentreX() - total * 0.5f)));
  int main_x = start_x + static_cast<int>(std::round(prefix_width));

  prefix_text_->setTextSize(fitted.point_height);
  prefix_text_->setText(prefix);
  prefix_text_->setColor(findColour(Skin::kLabelText, true));
  prefix_text_->setVisible(prefix.isNotEmpty());
  prefix_text_->setBounds(start_x, 0, std::max(1, area.getRight() - start_x), area.getHeight());

  text_->setTextSize(fitted.point_height);
  text_->setText(main);
  text_->setColor(findColour(Skin::kPresetText, true));
  text_->setBounds(main_x, 0, std::max(1, area.getRight() - main_x), area.getHeight());
}

void PresetSelector::resized() {
  SynthSection::resized();

  float round_amount = round_amount_ > 0.0f ? round_amount_ : findValue(Skin::kWidgetRoundedCorner);
  round_amount = std::min(round_amount, getHeight() * 0.5f);
  hover_quad_.setBounds(getLocalBounds());
  hover_quad_.setRounding(round_amount);

  prev_preset_->setVisible(show_arrows_);
  prev_preset_->getGlComponent()->setVisible(show_arrows_);
  next_preset_->setVisible(show_arrows_);
  next_preset_->getGlComponent()->setVisible(show_arrows_);

  if (text_component_) {
    SynthSection* parent = findParentComponentOfClass<SynthSection>();
    int button_height = parent ? static_cast<int>(parent->findValue(Skin::kTextComponentFontSize)) : 12;
    int offset = parent ? static_cast<int>(parent->findValue(Skin::kTextComponentOffset)) : 0;
    int button_y = (getHeight() - button_height) / 2 + offset;
    if (show_arrows_) {
      prev_preset_->setBounds(0, button_y, button_height, button_height);
      next_preset_->setBounds(getWidth() - button_height, button_y, button_height, button_height);
      text_->setDropdownArrow(false);
    }
    else {
      text_->setDropdownArrow(true);
      text_->setBuffer(std::max(4, static_cast<int>(getHeight() * 0.16f)));
    }
    text_->setBounds(getLocalBounds().translated(0, offset));
    text_->setTextSize(button_height);
  }
  else {
    int height = getHeight();
    Rectangle<int> area = getTextArea();
    if (show_arrows_) {
      int arrow_width = area.getX();
      prev_preset_->setBounds(0, 0, arrow_width, height);
      next_preset_->setBounds(getWidth() - arrow_width, 0, arrow_width, height);
    }
    if (two_tone_) {
      text_->setDropdownArrow(false);
      layoutTwoTone();
    }
    else {
      text_->setDropdownArrow(!show_arrows_);
      text_->setBuffer(std::max(4, static_cast<int>(height * 0.18f)));
      text_->setBounds(show_arrows_ ? area : getLocalBounds());
      text_->setTextSize(height * font_height_ratio_);
      text_->setColor(findColour(Skin::kPresetText, true));
    }
  }
}

void PresetSelector::mouseDown(const MouseEvent& e) {
  down_ = true;
  textMouseDown(e);
}

void PresetSelector::mouseUp(const MouseEvent& e) {
  down_ = false;
  textMouseUp(e);
}

void PresetSelector::buttonClicked(Button* clicked_button) {
  if (clicked_button == prev_preset_.get())
    clickPrev();
  else if (clicked_button == next_preset_.get())
    clickNext();
}

namespace {
  String sanitizePresetDisplay(String s) {
    s = s.replace(String::charToString(0x2605), "");
    s = s.replace(String::fromUTF8("\xe2\x98\x85"), "");
    if (s.startsWith("* "))
      s = "*" + s.substring(2).trimStart();
    else
      s = s.trimStart();
    return s;
  }
} // namespace

void PresetSelector::setText(String text) {
  if (two_tone_) {
    raw_text_ = sanitizePresetDisplay(text);
    layoutTwoTone();
    return;
  }
  text_->setText(NovaType::ascii(sanitizePresetDisplay(text)));
}

void PresetSelector::setText(String left, String center, String right) {
  text_->setText(NovaType::ascii(sanitizePresetDisplay(left + "  " + center + "  " + right)));
}

void PresetSelector::clickPrev() {
  for (Listener* listener : listeners_)
    listener->prevClicked();
}

void PresetSelector::clickNext() {
  for (Listener* listener : listeners_)
    listener->nextClicked();
}

void PresetSelector::textMouseDown(const MouseEvent& e) {
  for (Listener* listener : listeners_)
    listener->textMouseDown(e);
}

void PresetSelector::textMouseUp(const MouseEvent& e) {
  for (Listener* listener : listeners_)
    listener->textMouseUp(e);
}
