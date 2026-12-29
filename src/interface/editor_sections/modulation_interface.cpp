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

#include "modulation_interface.h"

#include "envelope_section.h"
#include "extra_mod_section.h"
#include "lfo_section.h"
#include "random_section.h"
#include "synth_gui_interface.h"

namespace {
  const char* kKeyboardTopModulationStrings[] = {
    "note",
    "velocity",
    "lift",
    "note_in_octave"
  };

  const char* kKeyboardBottomModulationStrings[] = {
   "aftertouch",
   "slide",
   "stereo",
   "random",
  };
}

ModulationInterface::ModulationInterface(SynthGuiData* synth_data) : SynthSection("modulation") {
  for (int i = 0; i < vital::kNumEnvelopes; ++i) {
    std::string string_num = std::to_string(i + 1);
    std::string prefix = "env_" + string_num;
    envelopes_[i] = std::make_unique<EnvelopeSection>("ENVELOPE " + string_num, prefix,
                                                      synth_data->mono_modulations, synth_data->poly_modulations);
    addSubSection(envelopes_[i].get());
    envelopes_[i]->setVisible(i == 0);
  }

  envelope_tab_selector_ = std::make_unique<ModulationTabSelector>("env", vital::kNumEnvelopes);
  addSubSection(envelope_tab_selector_.get());
  envelope_tab_selector_->addListener(this);
  envelope_tab_selector_->registerModulationButtons(this);
  envelope_tab_selector_->enableSelections();
  envelope_tab_selector_->setMinModulationsShown(kMinEnvelopeModulationsToShow);
  envelope_tab_selector_->connectRight(true);
  envelope_tab_selector_->drawBorders(false);

  for (int i = 0; i < vital::kNumLfos; ++i) {
    std::string string_num = std::to_string(i + 1);
    std::string prefix = "lfo_" + string_num;
    lfos_[i] = std::make_unique<LfoSection>("LFO " + string_num, prefix, synth_data->synth->getLfoSource(i),
                                            synth_data->mono_modulations, synth_data->poly_modulations);
    addSubSection(lfos_[i].get());
    lfos_[i]->setVisible(i == 0);
  }

  lfo_tab_selector_ = std::make_unique<ModulationTabSelector>("lfo", vital::kNumLfos);
  addSubSection(lfo_tab_selector_.get());
  lfo_tab_selector_->addListener(this);
  lfo_tab_selector_->registerModulationButtons(this);
  lfo_tab_selector_->enableSelections();
  lfo_tab_selector_->setMinModulationsShown(kMinLfoModulationsToShow);
  lfo_tab_selector_->connectRight(true);
  lfo_tab_selector_->drawBorders(false);

  for (int i = 0; i < vital::kNumRandomLfos; ++i) {
    std::string string_num = std::to_string(i + 1);
    std::string prefix = "random_" + string_num;
    random_lfos_[i] = std::make_unique<RandomSection>("RANDOM " + string_num, prefix,
                                                      synth_data->mono_modulations, synth_data->poly_modulations);
    addSubSection(random_lfos_[i].get());
    random_lfos_[i]->setVisible(i == 0);
  }

  random_tab_selector_ = std::make_unique<ModulationTabSelector>("random", vital::kNumRandomLfos);
  addSubSection(random_tab_selector_.get());
  random_tab_selector_->addListener(this);
  random_tab_selector_->registerModulationButtons(this);
  random_tab_selector_->enableSelections();
  random_tab_selector_->setMinModulationsShown(kMinRandomModulationsToShow);
  random_tab_selector_->connectRight(true);
  random_tab_selector_->drawBorders(false);
  for (int i = 0; i < vital::kNumRandomLfos; ++i)
    random_tab_selector_->getButton(i)->overrideText("RND " + String(i + 1));

  // NOVA 2.0: the 8 MPE sources live in one 26px pill strip. Source names are unchanged
  // (note, velocity, lift, note_in_octave, aftertouch, slide, stereo, random) so every saved
  // modulation route and ModulationManager lookup keeps working; only the captions are shorter.
  keyboard_modulations_top_ = std::make_unique<ModulationTabSelector>("top", 4, kKeyboardTopModulationStrings);
  addSubSection(keyboard_modulations_top_.get());
  keyboard_modulations_top_->registerModulationButtons(this);
  keyboard_modulations_top_->setVertical(false);
  keyboard_modulations_top_->getButton(0)->overrideText("NOTE");
  keyboard_modulations_top_->getButton(1)->overrideText("VEL");
  keyboard_modulations_top_->getButton(2)->overrideText("LIFT");
  keyboard_modulations_top_->getButton(3)->overrideText("OCT");
  keyboard_modulations_top_->drawBorders(false);

  keyboard_modulations_bottom_ = std::make_unique<ModulationTabSelector>("bottom", 4, kKeyboardBottomModulationStrings);
  addSubSection(keyboard_modulations_bottom_.get());
  keyboard_modulations_bottom_->registerModulationButtons(this);
  keyboard_modulations_bottom_->setVertical(false);
  keyboard_modulations_bottom_->getButton(0)->overrideText("PRESS");
  keyboard_modulations_bottom_->getButton(1)->overrideText("SLIDE");
  keyboard_modulations_bottom_->getButton(2)->overrideText("STEREO");
  keyboard_modulations_bottom_->getButton(3)->overrideText("RAND");
  keyboard_modulations_bottom_->drawBorders(false);

  setOpaque(false);
}

ModulationInterface::~ModulationInterface() { }

void ModulationInterface::paintBackground(Graphics& g) {
  // No full fill: the parent (FullInterface) paints the canvas / T1 zone underneath, so the
  // gaps between cards read as one calm zone instead of black gutters.
  paintBackgroundShadow(g);

  int mod_x = lfo_tab_selector_->getX();
  int lfo_env_width = lfos_[0]->getRight() - mod_x;
  Rectangle<int> lfo_bounds(mod_x, lfo_tab_selector_->getY(), lfo_env_width, lfo_tab_selector_->getHeight());
  paintBody(g, lfo_bounds);
  Rectangle<int> env_bounds(mod_x, envelope_tab_selector_->getY(), lfo_env_width, envelope_tab_selector_->getHeight());
  paintBody(g, env_bounds);

  int random_width = random_lfos_[0]->getRight() - mod_x;
  Rectangle<int> random_bounds(mod_x, random_tab_selector_->getY(), random_width, random_tab_selector_->getHeight());
  paintBody(g, random_bounds);

  paintChildrenBackgrounds(g);
  g.saveState();
  int tabs_right = lfo_tab_selector_->getRight();
  g.reduceClipRegion(tabs_right, 0, getWidth() - tabs_right, getHeight());
  paintBorder(g, lfo_bounds);
  paintBorder(g, env_bounds);
  paintBorder(g, random_bounds);
  g.restoreState();

  // Leading "MPE" caption for the pill strip (T2 label).
  setLabelFont(g);
  int strip_w = keyboard_modulations_top_->getX();
  g.drawText("MPE", 0, keyboard_modulations_top_->getY(), strip_w,
             keyboard_modulations_top_->getHeight(), Justification::centredLeft, false);
}

void ModulationInterface::paintBackgroundShadow(Graphics& g) {
  // NOVA 2.0: no tab shadows (they turn muddy on dark graphite).
}

void ModulationInterface::resized() {
  int padding = getPadding();
  int active_width = getWidth();
  int mod_width = findValue(Skin::kModulationButtonWidth);

  int strip_height = std::max(18, static_cast<int>(findValue(Skin::kMpeStripHeight)));
  int stacked_height = getHeight() - strip_height - padding;
  int cards_height = std::max(0, stacked_height - 2 * padding);
  int envelope_height = static_cast<int>(cards_height * 0.34f);
  int lfo_height = static_cast<int>(cards_height * 0.40f);

  envelope_tab_selector_->setBounds(0, 0, mod_width, envelope_height);
  Rectangle<int> envelope_bounds(mod_width, 0, active_width - mod_width, envelope_height);
  for (int i = 0; i < vital::kNumEnvelopes; ++i)
    envelopes_[i]->setBounds(envelope_bounds);

  int lfo_y = envelope_bounds.getBottom() + padding;
  lfo_tab_selector_->setBounds(0, lfo_y, mod_width, lfo_height);
  Rectangle<int> lfo_bounds(mod_width, lfo_y, active_width - mod_width, lfo_height);
  for (int i = 0; i < vital::kNumLfos; ++i)
    lfos_[i]->setBounds(lfo_bounds);

  // RANDOM now spans the full width (the MPE grid moved into the strip below).
  int random_y = lfo_bounds.getBottom() + padding;
  int random_height = std::max(0, stacked_height - random_y);
  random_tab_selector_->setBounds(0, random_y, mod_width, random_height);
  Rectangle<int> random_bounds(mod_width, random_y, active_width - mod_width, random_height);
  for (int i = 0; i < vital::kNumRandomLfos; ++i)
    random_lfos_[i]->setBounds(random_bounds);

  // MPE pill strip: [ MPE | NOTE VEL LIFT OCT | PRESS SLIDE STEREO RAND ]
  int strip_y = getHeight() - strip_height;
  int label_width = static_cast<int>(44 * size_ratio_);
  int strip_gap = std::max(2, static_cast<int>(6 * size_ratio_));
  int half = std::max(0, (active_width - label_width - strip_gap) / 2);
  keyboard_modulations_top_->setBounds(label_width, strip_y, half, strip_height);
  keyboard_modulations_bottom_->setBounds(label_width + half + strip_gap, strip_y,
                                          std::max(0, active_width - label_width - half - strip_gap), strip_height);

  // Tab rails sit inside the T1 zone: paint their gutters in the zone tone, not the black canvas.
  // (Re-applied on every resize because Skin::setComponentColors clears per-component colours.)
  Colour zone = findColour(Skin::kZoneBackground, true);
  if (!zone.isTransparent()) {
    for (ModulationTabSelector* selector : { envelope_tab_selector_.get(), lfo_tab_selector_.get(),
                                             random_tab_selector_.get(), keyboard_modulations_top_.get(),
                                             keyboard_modulations_bottom_.get() })
      selector->setColour(Skin::kBackground, zone);
  }

  envelope_tab_selector_->setFontSize(getModFontSize());
  lfo_tab_selector_->setFontSize(getModFontSize());
  random_tab_selector_->setFontSize(getModFontSize());
  keyboard_modulations_top_->setFontSize(getModFontSize());
  keyboard_modulations_bottom_->setFontSize(getModFontSize());

  SynthSection::resized();
}

void ModulationInterface::reset() {
  lfo_tab_selector_->reset();
  envelope_tab_selector_->reset();
  random_tab_selector_->reset();
  keyboard_modulations_top_->reset();
  keyboard_modulations_bottom_->reset();

  for (int i = 0; i < vital::kNumEnvelopes; ++i) {
    if (envelopes_[i]->isVisible())
      envelopes_[i]->reset();
  }
  for (int i = 0; i < vital::kNumLfos; ++i) {
    if (lfos_[i]->isVisible())
      lfos_[i]->reset();
  }
  for (int i = 0; i < vital::kNumRandomLfos; ++i) {
    if (random_lfos_[i]->isVisible())
      random_lfos_[i]->reset();
  }
}

void ModulationInterface::checkNumShown() {
  lfo_tab_selector_->checkNumShown(true);
  envelope_tab_selector_->checkNumShown(true);
  random_tab_selector_->checkNumShown(true);
  keyboard_modulations_top_->checkNumShown(true);
  keyboard_modulations_bottom_->checkNumShown(true);
}

void ModulationInterface::modulationSelected(ModulationTabSelector* selector, int index) {
  Image image(Image::ARGB, 1, 1, false);
  Graphics g(image);

  if (selector == envelope_tab_selector_.get()) {
    for (int i = 0; i < vital::kNumEnvelopes; ++i)
      envelopes_[i]->setVisible(i == index);
    envelopes_[index]->paintOpenGlChildrenBackgrounds(g);
    envelopes_[index]->reset();
  }
  else if (selector == lfo_tab_selector_.get()) {
    for (int i = 0; i < vital::kNumLfos; ++i)
      lfos_[i]->setVisible(i == index);
    lfos_[index]->paintOpenGlChildrenBackgrounds(g);
    lfos_[index]->reset();
  }
  else if (selector == random_tab_selector_.get()) {
    for (int i = 0; i < vital::kNumRandomLfos; ++i)
      random_lfos_[i]->setVisible(i == index);
    random_lfos_[index]->paintOpenGlChildrenBackgrounds(g);
    random_lfos_[index]->reset();
  }
}

bool ModulationInterface::selectSourceByName(const std::string& source_name) {
  auto parseOneBased = [&](const char* prefix, int max_count) -> int {
    size_t plen = std::char_traits<char>::length(prefix);
    if (source_name.size() <= plen || source_name.compare(0, plen, prefix) != 0)
      return -1;
    int idx = std::atoi(source_name.c_str() + plen) - 1;
    return (idx >= 0 && idx < max_count) ? idx : -1;
  };

  int env_idx = parseOneBased("env_", vital::kNumEnvelopes);
  if (env_idx >= 0) {
    envelope_tab_selector_->selectIndex(env_idx);
    return true;
  }

  int lfo_idx = parseOneBased("lfo_", vital::kNumLfos);
  if (lfo_idx >= 0) {
    lfo_tab_selector_->selectIndex(lfo_idx);
    return true;
  }

  int rnd_idx = parseOneBased("random_", vital::kNumRandomLfos);
  if (rnd_idx >= 0) {
    random_tab_selector_->selectIndex(rnd_idx);
    return true;
  }

  for (const char* mpe : kKeyboardTopModulationStrings) {
    if (source_name == mpe)
      return true;
  }
  for (const char* mpe : kKeyboardBottomModulationStrings) {
    if (source_name == mpe)
      return true;
  }
  return false;
}
