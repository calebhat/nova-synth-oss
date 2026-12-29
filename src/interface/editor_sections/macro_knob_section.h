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
#include "synth_section.h"
#include "synth_constants.h"

class MacroLabel;
class SingleMacroSection;

// NOVA 2.0 macro bank. Borderless tiles sit on the parent T2 card (ExtraModSection).
//   kGrid2x4: console grid, 2 rows x 4 tiles with a hairline row separator.
//   kRow1x8:  Perform view, 8 tall tiles in one row (big knob + value readout).
// A 15Hz timer (only while showing) drives the amber hardware-touch halo per tile.
class MacroKnobSection : public SynthSection, private Timer {
  public:
    enum LayoutMode {
      kGrid2x4,
      kRow1x8
    };

    MacroKnobSection(String name);
    ~MacroKnobSection();

    void paintBackground(Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

    void setLayoutMode(LayoutMode mode);
    LayoutMode getLayoutMode() const { return layout_mode_; }
    // Detected via SFINAE by ExtraModSection: true = Perform 1x8 row, false = 2x4 grid.
    void setPerformLayout(bool row_1x8) { setLayoutMode(row_1x8 ? kRow1x8 : kGrid2x4); }

  private:
    void timerCallback() override;
    void updateTimerState();
    void updateLiveState();

    std::unique_ptr<SingleMacroSection> macros_[vital::kNumTotalMacros];
    LayoutMode layout_mode_;
    bool fast_poll_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MacroKnobSection)
};

