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

class MidiKeyboard;

class KeyboardInterface  : public SynthSection {
  public:
    KeyboardInterface(MidiKeyboardState* keyboard_state);
    ~KeyboardInterface();

    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { }
    void resized() override;

    // NOVA 2.0: the keyboard is a slim 24px ribbon (64px expanded); FullInterface owns the height
    // (Skin::kKeyboardRibbonHeight / kKeyboardExpandedHeight). Ribbon mode drops the card fill so
    // the keys sit directly on the canvas.
    void setRibbonMode(bool ribbon) { ribbon_mode_ = ribbon; }
    bool isRibbonMode() const { return ribbon_mode_; }

    void setFocus() { grabKeyboardFocus(); }
  
  private:
    std::unique_ptr<MidiKeyboard> keyboard_;
    bool ribbon_mode_ = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KeyboardInterface)
};

