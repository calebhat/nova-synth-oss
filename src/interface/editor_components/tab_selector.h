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

#pragma once

#include "JuceHeader.h"

#include "open_gl_image_component.h"

#include <array>

class TabSelector : public Slider, private Timer {
  public:
    static constexpr float kDefaultFontHeightPercent = 0.26f;
    static constexpr int kMaxTabs = 12;

    TabSelector(String name);
    ~TabSelector() override;

    void paint(Graphics& g) override;

    void mouseEvent(const MouseEvent& e);
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseExit(const MouseEvent& e) override;

    void setNames(std::vector<std::string> names) {
      names_ = std::move(names);
      redoImage();
    }
    void setFontHeightPercent(float percent) { font_height_percent_ = percent; }
    float getFontHeightPercent() { return font_height_percent_; }

    void setActive(bool active) {
      if (active_ != active) {
        active_ = active;
        redoImage();
      }
    }

    int getNumTabs() const {
      int range_tabs = static_cast<int>(std::round(getMaximum() - getMinimum())) + 1;
      if (!names_.empty())
        return std::max(1, std::min(range_tabs, static_cast<int>(names_.size())));
      return std::max(1, range_tabs);
    }

    Rectangle<int> getTabBounds(int tab) const;
    String getTabName(int tab) const;

    void setTabBadge(int tab, int count, Colour accent);
    void clearTabBadges();

    virtual void valueChanged() override {
      Slider::valueChanged();
      startSlideTo(static_cast<float>(getValue()));
    }

    OpenGlImageComponent* getImageComponent() { return &image_component_; }
    void redoImage() { image_component_.redrawImage(true); }

  private:
    struct TabBadge {
      int count = 0;
      Colour accent = Colour(0xff64d2ff);
      float alpha = 0.0f;
      float target_alpha = 0.0f;
    };

    void timerCallback() override;
    void startSlideTo(float target);
    int getTabX(int position) const;

    OpenGlImageComponent image_component_;

    float font_height_percent_;
    bool active_;
    std::vector<std::string> names_;

    float anim_pos_ = 0.0f;
    float target_pos_ = 0.0f;
    bool anim_initialized_ = false;
    int hovered_tab_ = -1;
    std::array<TabBadge, kMaxTabs> badges_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TabSelector)
};

