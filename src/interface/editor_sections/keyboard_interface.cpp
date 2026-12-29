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

#include "keyboard_interface.h"

#include "skin.h"
#include "midi_keyboard.h"

KeyboardInterface::KeyboardInterface(MidiKeyboardState* keyboard_state) : SynthSection("keyboard") {
  keyboard_ = std::make_unique<MidiKeyboard>(*keyboard_state);
  addOpenGlComponent(keyboard_.get());

  setOpaque(false);
  setSkinOverride(Skin::kKeyboard);
}

KeyboardInterface::~KeyboardInterface() { }

void KeyboardInterface::paintBackground(Graphics& g) {
  if (!ribbon_mode_)
    paintBody(g);
  paintChildrenBackgrounds(g);
}

void KeyboardInterface::resized() {
  // Tiny inset in ribbon mode keeps the rounded key ends off the window edge.
  int inset = ribbon_mode_ ? std::max(0, static_cast<int>(std::round(1.0f * size_ratio_))) : 0;
  keyboard_->setBounds(getLocalBounds().reduced(0, inset));
  SynthSection::resized();
}
