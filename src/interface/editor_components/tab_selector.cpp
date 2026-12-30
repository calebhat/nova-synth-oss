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

#include "tab_selector.h"

#include "fonts.h"
#include "nova_type.h"
#include "skin.h"

#include <algorithm>
#include <cmath>

TabSelector::TabSelector(String name) : Slider(name), font_height_percent_(kDefaultFontHeightPercent), active_(true) {
  image_component_.setComponent(this);
  image_component_.setScissor(true);

  setTextBoxStyle(Slider::NoTextBox, true, 0, 0);
  setColour(Slider::backgroundColourId, Colour(0xff303030));
  setColour(Slider::textBoxOutlineColourId, Colour(0x00000000));
  setRange(0, 1, 1);
  setMouseCursor(MouseCursor::PointingHandCursor);
}

TabSelector::~TabSelector() {
  stopTimer();
}

void TabSelector::startSlideTo(float target) {
  target_pos_ = target;
  if (!anim_initialized_ || !isShowing()) {
    anim_pos_ = target;
    anim_initialized_ = true;
    redoImage();
    return;
  }
  if (std::abs(anim_pos_ - target_pos_) < 0.002f) {
    anim_pos_ = target_pos_;
    redoImage();
    return;
  }
  if (!isTimerRunning())
    startTimerHz(60);
  redoImage();
}

void TabSelector::setTabBadge(int tab, int count, Colour accent) {
  if (tab < 0 || tab >= kMaxTabs)
    return;
  auto& b = badges_[static_cast<size_t>(tab)];
  int clamped = std::max(0, count);
  bool changed = (b.count != clamped) || (b.accent != accent) ||
                 ((clamped > 0 ? 1.0f : 0.0f) != b.target_alpha);
  b.count = clamped;
  if (clamped > 0)
    b.accent = accent;
  b.target_alpha = (clamped > 0) ? 1.0f : 0.0f;
  if (changed) {
    if (isShowing() && !isTimerRunning())
      startTimerHz(60);
    else if (!isShowing())
      b.alpha = b.target_alpha;
    redoImage();
  }
}

void TabSelector::clearTabBadges() {
  bool any_change = false;
  for (auto& b : badges_) {
    if (b.count != 0 || b.target_alpha > 0.0f || b.alpha > 0.0f) {
      b.count = 0;
      b.target_alpha = 0.0f;
      if (!isShowing())
        b.alpha = 0.0f;
      any_change = true;
    }
  }
  if (any_change) {
    if (isShowing() && !isTimerRunning())
      startTimerHz(60);
    redoImage();
  }
}

void TabSelector::timerCallback() {
  bool keep_running = false;

  // Silky 60fps exponential ease-out for the sliding active-tab pill (UI thread only).
  float diff = target_pos_ - anim_pos_;
  if (std::abs(diff) > 0.003f) {
    anim_pos_ += diff * 0.30f;
    keep_running = true;
  }
  else {
    anim_pos_ = target_pos_;
  }

  // Smooth fade for off-page modulator destination badges.
  for (auto& b : badges_) {
    float adiff = b.target_alpha - b.alpha;
    if (std::abs(adiff) > 0.01f) {
      b.alpha += adiff * 0.28f;
      keep_running = true;
    }
    else {
      b.alpha = b.target_alpha;
    }
  }

  redoImage();
  if (!keep_running)
    stopTimer();
}

Rectangle<int> TabSelector::getTabBounds(int tab) const {
  int num = getNumTabs();
  if (tab < 0 || tab >= num || getWidth() <= 0 || getHeight() <= 0)
    return {};
  int x0 = getTabX(tab);
  int x1 = getTabX(tab + 1);
  return Rectangle<int>(x0, 0, std::max(0, x1 - x0), getHeight());
}

String TabSelector::getTabName(int tab) const {
  if (tab < 0 || tab >= static_cast<int>(names_.size()))
    return {};
  return String(names_[static_cast<size_t>(tab)]);
}

void TabSelector::paint(Graphics& g) {
  int w = getWidth();
  int h = getHeight();
  if (w <= 2 || h <= 2)
    return;

  int num_types = getNumTabs();
  int selected = std::clamp(static_cast<int>(std::round(getValue())), 0, num_types - 1);
  if (!anim_initialized_) {
    anim_pos_ = static_cast<float>(selected);
    target_pos_ = anim_pos_;
    anim_initialized_ = true;
  }

  Colour accent = findColour(Skin::kWidgetPrimary1, true);
  if (!active_)
    accent = accent.withSaturation(0.0f);

  float radius = std::min(h * 0.5f, 10.0f * (h / 30.0f));
  float inset = std::max(2.0f, h * 0.09f);

  // Recessed Apple segmented-control well track.
  Colour track_bg = findColour(Skin::kWellBackground, true);
  if (track_bg.isTransparent())
    track_bg = Colour(0xff121418);
  g.setColour(track_bg);
  g.fillRoundedRectangle(0.5f, 0.5f, w - 1.0f, h - 1.0f, radius);
  g.setColour(Colour(0x1affffff));
  g.drawRoundedRectangle(0.5f, 0.5f, w - 1.0f, h - 1.0f, radius, 1.0f);

  // Subtle hover highlight behind non-active hovered tab.
  if (hovered_tab_ >= 0 && hovered_tab_ < num_types && hovered_tab_ != selected) {
    float hx0 = static_cast<float>(getTabX(hovered_tab_)) + inset;
    float hx1 = static_cast<float>(getTabX(hovered_tab_ + 1)) - inset;
    if (hx1 > hx0 + 2.0f) {
      g.setColour(Colour(0x12ffffff));
      g.fillRoundedRectangle(hx0, inset, hx1 - hx0, h - 2.0f * inset, std::max(3.0f, radius - inset));
    }
  }

  // Smoothly sliding elevated active-tab pill.
  float seg_w = static_cast<float>(w) / static_cast<float>(num_types);
  float pill_x = anim_pos_ * seg_w + inset;
  float pill_w = std::max(8.0f, seg_w - 2.0f * inset);
  float pill_h = std::max(6.0f, h - 2.0f * inset);
  float pill_r = std::max(3.0f, radius - inset);
  Rectangle<float> pill(pill_x, inset, pill_w, pill_h);

  Colour pill_fill = Colour(0xff262b34).interpolatedWith(accent, active_ ? 0.16f : 0.04f);
  g.setColour(pill_fill);
  g.fillRoundedRectangle(pill, pill_r);

  // Crisp top specular hairline + subtle accent border on active pill.
  g.setColour(active_ ? accent.withAlpha(0.55f) : Colour(0x28ffffff));
  g.drawRoundedRectangle(pill.reduced(0.5f), pill_r, 1.0f);
  g.setColour(Colour(0x22ffffff));
  g.fillRect(pill.getX() + pill_r * 0.5f, pill.getY() + 0.5f, std::max(2.0f, pill.getWidth() - pill_r), 1.0f);

  // Tab labels + animated off-page modulator destination badges.
  float font_pt = std::clamp(h * std::max(font_height_percent_, 0.40f), 6.5f, 26.0f);
  Font label_font = Fonts::instance()->proportional_regular().withPointHeight(font_pt);
  g.setFont(label_font);

  Colour inactive_text = findColour(Skin::kTextComponentText, true);
  if (inactive_text.isTransparent())
    inactive_text = Colour(0xff9aa1ab);

  for (int i = 0; i < num_types && i < static_cast<int>(names_.size()); ++i) {
    int from_x = getTabX(i);
    int to_x = getTabX(i + 1);
    int cell_w = to_x - from_x;

    float closeness = std::clamp(1.0f - std::abs(anim_pos_ - static_cast<float>(i)), 0.0f, 1.0f);
    Colour base_col = (i == hovered_tab_) ? Colour(0xffe6eaf0) : inactive_text.withAlpha(0.84f);
    Colour active_col = active_ ? Colour(0xfff5f8fc) : Colour(0xffc5cbd4);
    g.setColour(base_col.interpolatedWith(active_col, closeness));

    const auto& badge = (i < kMaxTabs) ? badges_[static_cast<size_t>(i)] : TabBadge{};
    bool has_badge = (badge.alpha > 0.02f && badge.count > 0);
    float bh = std::max(8.0f, h * 0.50f);
    String count_str = badge.count > 9 ? String("9+") : String(badge.count);
    Font bf = NovaType::paramLabel(std::max(5.5f, bh * 0.72f));
    float bw = has_badge ? std::max(bh, bf.getStringWidthFloat(count_str) + std::max(4.0f, h * 0.18f)) : 0.0f;
    int badge_reserve = has_badge ? static_cast<int>(std::ceil(bw + inset + 3.0f)) : 0;

    String text = NovaType::ascii(String(names_[static_cast<size_t>(i)]));
    int hpad = std::max(2, static_cast<int>(std::round(h * 0.12f)));
    g.drawFittedText(text, from_x + hpad, 0, std::max(6, cell_w - 2 * hpad - badge_reserve), h,
                     Justification::centred, 1, 0.72f);

    if (has_badge) {
      float bx = static_cast<float>(to_x) - bw - inset - 1.5f;
      float by = (static_cast<float>(h) - bh) * 0.5f;
      g.setColour(badge.accent.withAlpha(0.92f * badge.alpha));
      g.fillRoundedRectangle(bx, by, bw, bh, bh * 0.5f);
      g.setColour(Colour(0xff071018).withAlpha(badge.alpha));
      g.setFont(bf);
      g.drawText(count_str, Rectangle<float>(bx, by, bw, bh), Justification::centred, false);
      g.setFont(label_font);
    }
  }
}

void TabSelector::mouseEvent(const juce::MouseEvent &e) {
  int num = getNumTabs();
  if (getWidth() <= 0 || num <= 0)
    return;
  float x = e.getPosition().getX();
  int index = std::clamp(static_cast<int>(x * num / getWidth()), 0, num - 1);
  setValue(index);
}

void TabSelector::mouseDown(const juce::MouseEvent &e) {
  mouseEvent(e);
}

void TabSelector::mouseDrag(const juce::MouseEvent &e) {
  mouseEvent(e);
}

void TabSelector::mouseUp(const juce::MouseEvent &e) {
  mouseEvent(e);
}

void TabSelector::mouseMove(const juce::MouseEvent &e) {
  int num = getNumTabs();
  int next_hover = (getWidth() > 0 && num > 0)
                       ? std::clamp(static_cast<int>(e.position.x * num / getWidth()), 0, num - 1)
                       : -1;
  if (next_hover != hovered_tab_) {
    hovered_tab_ = next_hover;
    redoImage();
  }
}

void TabSelector::mouseExit(const juce::MouseEvent &e) {
  (void)e;
  if (hovered_tab_ != -1) {
    hovered_tab_ = -1;
    redoImage();
  }
}

int TabSelector::getTabX(int position) const {
  int num_types = getNumTabs();
  return static_cast<int>(std::round(static_cast<float>(getWidth() * position) / num_types));
}

