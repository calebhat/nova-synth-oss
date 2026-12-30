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

#include "extra_mod_section.h"

#include "line_map_editor.h"
#include "macro_knob_section.h"
#include "skin.h"
#include "fonts.h"
#include "modulation_button.h"
#include "synth_gui_interface.h"

namespace {
  const char* kModulationStrings[] = {
     "pitch_wheel",
     "mod_wheel"
  };

  // Wave 2 adds MacroKnobSection::setPerformLayout(bool); detect it so this builds either way.
  template <typename T>
  auto setMacroPerformLayoutImpl(T* macros, bool perform, int) -> decltype(macros->setPerformLayout(perform), void()) {
    macros->setPerformLayout(perform);
  }
  template <typename T>
  void setMacroPerformLayoutImpl(T*, bool, long) { }
}

ExtraModSection::ExtraModSection(String name, SynthGuiData* synth_data) : SynthSection(name) {
#if !NOVA_FX_PLUGIN
  other_modulations_ = std::make_unique<ModulationTabSelector>("OTHER", 2, kModulationStrings);
  other_modulations_->getButton(0)->overrideText("PITCH");
  other_modulations_->getButton(1)->overrideText("MOD");
  other_modulations_->drawBorders(false);
  addSubSection(other_modulations_.get());
  other_modulations_->registerModulationButtons(this);
  other_modulations_->setVertical(true);
#endif

  macro_knobs_ = std::make_unique<MacroKnobSection>("MACRO");
  addSubSection(macro_knobs_.get());
}

ExtraModSection::~ExtraModSection() { }

void ExtraModSection::paintBackground(Graphics& g) {
  // NOVA 2.0: one T2 card for the whole bank (wheel sources + macros) instead of 10 boxes.
  paintBody(g);

  if (other_modulations_) {
    g.saveState();
    Rectangle<int> bounds = getLocalArea(other_modulations_.get(), other_modulations_->getLocalBounds());
    g.reduceClipRegion(bounds);
    g.setOrigin(bounds.getTopLeft());
    other_modulations_->paintBackground(g);
    g.restoreState();
  }

  paintChildrenBackgrounds(g);
  paintBorder(g);
}

void ExtraModSection::paintBackgroundShadow(Graphics& g) {
  // Shadows are off in the graphite skin.
}

void ExtraModSection::setPerformLayout(bool perform) {
  if (perform_layout_ == perform)
    return;
  perform_layout_ = perform;
  setMacroPerformLayoutImpl(macro_knobs_.get(), perform, 0);
  resized();
}

void ExtraModSection::resized() {
  int padding = getPadding();
  int inset = std::max(2, static_cast<int>(std::round(4.0f * size_ratio_)));
  if (other_modulations_) {
    // Decoupled from kModulationButtonWidth: 74px fits full "PITCH [M]" & "MOD [M]" without ellipsis.
    int mod_width = static_cast<int>(std::round(74.0f * size_ratio_));
    int macro_x = mod_width + padding;
    int macro_w = std::max(1, getWidth() - macro_x - inset);

    other_modulations_->setBounds(inset, inset, std::max(1, mod_width - inset), std::max(1, getHeight() - 2 * inset));
    macro_knobs_->setBounds(macro_x, 0, macro_w, getHeight());

    // The wheel-source rail sits on the card: fill its gutter with the card tone, not the canvas.
    Colour body = findColour(Skin::kBody, true);
    if (!body.isTransparent())
      other_modulations_->setColour(Skin::kBackground, body);
  }
  else {
    macro_knobs_->setBounds(inset, 0, std::max(1, getWidth() - 2 * inset), getHeight());
  }

  SynthSection::resized();
  if (other_modulations_)
    other_modulations_->setFontSize(getModFontSize());
}
