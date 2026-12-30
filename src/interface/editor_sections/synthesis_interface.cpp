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

#include "synthesis_interface.h"

#include "filter_section.h"
#include "full_interface.h"
#include "oscillator_section.h"
#include "producers_module.h"
#include "skin.h"
#include "synth_button.h"
#include "synth_oscillator.h"
#include "sample_section.h"

namespace {
  const char* kModuleLabels[SynthesisInterface::kNumModules] = {
    "OSC 1", "OSC 2", "OSC 3", "SAMPLE CHOPPER", "FILTER 1", "FILTER 2"
  };

  // ---- Optional SampleSection drawer API (owned by Wave 1C). Detected at compile time so this file
  // builds against both the current SampleSection and the drawer-enabled one.
  template <typename T>
  auto drawerHeightImpl(const T* section, int) -> decltype(section->isDrawerExpanded(), section->getDrawerHeight(), int()) {
    return section->isDrawerExpanded() ? section->getDrawerHeight() : 0;
  }
  template <typename T>
  int drawerHeightImpl(const T*, long) { return 0; }

  template <typename T>
  auto closeDrawerImpl(T* section, int) -> decltype(section->setDrawerExpanded(false), void()) {
    section->setDrawerExpanded(false);
  }
  template <typename T>
  void closeDrawerImpl(T*, long) { }

  Path collapseChevron() {
    static const PathStrokeType stroke(0.08f, PathStrokeType::JointStyle::curved, PathStrokeType::EndCapStyle::rounded);
    Path line, shape;
    line.startNewSubPath(0.32f, 0.58f);
    line.lineTo(0.5f, 0.40f);
    line.lineTo(0.68f, 0.58f);
    stroke.createStrokedPath(shape, line);
    shape.addLineSegment(Line<float>(0.0f, 0.0f, 0.0f, 0.0f), 0.2f);
    shape.addLineSegment(Line<float>(1.0f, 1.0f, 1.0f, 1.0f), 0.2f);
    return shape;
  }
} // namespace

SynthesisInterface::SynthesisInterface(Authentication* auth,
                                       const vital::output_map& mono_modulations,
                                       const vital::output_map& poly_modulations) :
    SynthSection("synthesis"), pill_hover_(Shaders::kRoundedRectangleFragment), applying_values_(false) {
  filter_section_2_ = std::make_unique<FilterSection>(2, mono_modulations, poly_modulations);
  addSubSection(filter_section_2_.get());
  filter_section_2_->addListener(this);

  filter_section_1_ = std::make_unique<FilterSection>(1, mono_modulations, poly_modulations);
  addSubSection(filter_section_1_.get());
  filter_section_1_->addListener(this);

  for (int i = 0; i < vital::kNumOscillators; ++i) {
    oscillators_[i] = std::make_unique<OscillatorSection>(auth, i, mono_modulations, poly_modulations);
    addSubSection(oscillators_[i].get());
    oscillators_[i]->addListener(this);
  }

  sample_section_ = std::make_unique<SampleSection>("SMP");
  addSubSection(sample_section_.get());
  sample_section_->addListener(this);

  // Watch every module's power button so collapse/expand also works for modules whose section
  // does not (yet) fire an active-changed callback (e.g. SampleSection before Wave 1C).
  for (int i = 0; i < kNumModules; ++i) {
    expanded_cache_[i] = true;
    if (SynthButton* power = dynamic_cast<SynthButton*>(getModule(i)->activator()))
      power->addButtonListener(this);

    pills_[i] = std::make_unique<CollapsedModulePill>(i, kModuleLabels[i]);
    pills_[i]->setListener(this);
    addChildComponent(pills_[i].get());

    collapse_buttons_[i] = std::make_unique<OpenGlShapeButton>("collapse_" + String(i));
    addChildComponent(collapse_buttons_[i].get());
    addOpenGlComponent(collapse_buttons_[i]->getGlComponent());
    collapse_buttons_[i]->getGlComponent()->setAlwaysOnTop(true);
    collapse_buttons_[i]->getGlComponent()->setVisible(false);
    collapse_buttons_[i]->addListener(this);
    collapse_buttons_[i]->setShape(collapseChevron());
  }

  addOpenGlComponent(&pill_hover_);
  pill_hover_.setInterceptsMouseClicks(false, false);
  pill_hover_.setVisible(false);

  setOpaque(false);
}

SynthesisInterface::~SynthesisInterface() { }

SynthSection* SynthesisInterface::getModule(int module_index) const {
  switch (module_index) {
    case kOsc1: return oscillators_[0].get();
    case kOsc2: return oscillators_[1].get();
    case kOsc3: return oscillators_[2].get();
    case kSample: return sample_section_.get();
    case kFilter1: return filter_section_1_.get();
    case kFilter2: return filter_section_2_.get();
    default: return nullptr;
  }
}

bool SynthesisInterface::isModuleOn(int module_index) const {
  SynthSection* module = getModule(module_index);
  if (module == nullptr)
    return false;
  if (ToggleButton* power = module->activator())
    return power->getToggleState();
  return module->isActive();
}

bool SynthesisInterface::isModuleExpanded(int module_index) const {
  if (module_index < 0 || module_index >= kNumModules)
    return false;
  return isModuleOn(module_index) || peek_[module_index];
}

int SynthesisInterface::getSampleDrawerHeight() const {
  return drawerHeightImpl(sample_section_.get(), 0);
}

void SynthesisInterface::closeSampleDrawer() {
  closeDrawerImpl(sample_section_.get(), 0);
}

void SynthesisInterface::paintBackground(Graphics& g) {
  paintChildrenBackgrounds(g);

  CollapsedModulePill::Style style;
  style.fill = findColour(Skin::kBody, true);
  style.hairline = findColour(Skin::kCardTopHighlight, true);
  style.plus = findColour(Skin::kRotaryArc, true);
  style.label = findColour(Skin::kBodyText, true);
  style.summary = findColour(Skin::kTertiaryText, true);
  style.size_ratio = size_ratio_;

  for (auto& pill : pills_) {
    if (pill->isVisible())
      CollapsedModulePill::paintPill(g, pill->getBounds(), pill->getLabel(), pill->getSummary(), style);
  }
}

void SynthesisInterface::updatePillSummaries() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = gui ? gui->getSynth() : nullptr;
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    bool on = isModuleOn(kOsc1 + i);
    String summary;
    if (on)
      summary = "ON";
    else {
      std::string wt_name = oscillators_[i]->getFileName();
      if (wt_name.empty() && synth && synth->getWavetable(i))
        wt_name = synth->getWavetable(i)->getName();
      summary = String(wt_name);
    }
    pills_[kOsc1 + i]->setSummary(summary);
  }
  pills_[kSample]->setSummary(isModuleOn(kSample) ? "ON" : "");
  pills_[kFilter1]->setSummary(filter_section_1_->getModelDisplayText());
  pills_[kFilter2]->setSummary(filter_section_2_->getModelDisplayText());
}

int SynthesisInterface::layoutDock(int y, int pill_height, int padding, const std::vector<int>& collapsed) {
  for (auto& pill : pills_)
    pill->setVisible(false);

  if (collapsed.empty())
    return y;

  int width = getWidth();
  int num = static_cast<int>(collapsed.size());
  int per_row = std::min(kPillsPerRow, num);
  int max_pill = static_cast<int>(kPillMaxWidth * size_ratio_);
  int pill_width = std::min(max_pill, (width - (per_row - 1) * padding) / per_row);
  // Fill the row exactly when the pills would nearly span it anyway (3 pills at 712px).
  if (per_row == kPillsPerRow && pill_width * per_row + (per_row - 1) * padding > width - padding)
    pill_width = (width - (per_row - 1) * padding) / per_row;

  int rows = (num + kPillsPerRow - 1) / kPillsPerRow;
  for (int k = 0; k < num; ++k) {
    int row = k / kPillsPerRow;
    int col = k % kPillsPerRow;
    int x = col * (pill_width + padding);
    int py = y + row * (pill_height + padding);
    CollapsedModulePill* pill = pills_[collapsed[k]].get();
    pill->setBounds(x, py, pill_width, pill_height);
    pill->setVisible(true);
  }
  return y + rows * pill_height + (rows - 1) * padding + padding;
}

Rectangle<int> SynthesisInterface::getCollapseButtonBounds(int module_index) const {
  SynthSection* module = getModule(module_index);
  if (module == nullptr)
    return {};

  int title_width = static_cast<int>(findValue(Skin::kTitleWidth));
  int size = std::max(12, static_cast<int>(18 * size_ratio_));
  Rectangle<int> bounds = module->getBounds();
  if (module_index == kFilter1 || module_index == kFilter2) {
    // Horizontal title row: just right of the power button.
    return Rectangle<int>(bounds.getX() + title_width, bounds.getY() + (title_width - size) / 2, size, size);
  }
  // Sideways rail: bottom of the rail (hide on very short rails like compact SampleSection so it doesn't overlap heading).
  if (bounds.getHeight() < static_cast<int>(std::round(96.0f * size_ratio_)))
    return {};
  int x = bounds.getX() + (title_width - size) / 2;
  int inset = std::max(2, static_cast<int>(4 * size_ratio_));
  return Rectangle<int>(x, bounds.getBottom() - size - inset, size, size);
}

void SynthesisInterface::resized() {
  if (getWidth() <= 0 || getHeight() <= 0) {
    SynthSection::resized();
    return;
  }

  float r = size_ratio_;
  int padding = getPadding();
  int pill_height = std::max(18, static_cast<int>(findValue(Skin::kPillHeight)));
  int width = getWidth();

  bool open[kNumModules];
  for (int i = 0; i < kNumModules; ++i)
    open[i] = isModuleExpanded(i);

  int drawer_height = open[kSample] ? getSampleDrawerHeight() : 0;
  bool drawer_mode = drawer_height > 0;

  bool osc_shown[vital::kNumOscillators];
  int num_osc = 0;
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    // While the Quick Sampler drawer is open the oscillators step aside into the dock.
    osc_shown[i] = open[kOsc1 + i] && !drawer_mode;
    num_osc += osc_shown[i] ? 1 : 0;
  }
  bool sample_shown = open[kSample];
  bool filter_shown[2] = { open[kFilter1], open[kFilter2] };
  bool has_filter_row = filter_shown[0] || filter_shown[1];

  std::vector<int> collapsed;
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    if (!osc_shown[i])
      collapsed.push_back(kOsc1 + i);
  }
  if (!sample_shown)
    collapsed.push_back(kSample);
  for (int f = 0; f < 2; ++f) {
    if (!filter_shown[f])
      collapsed.push_back(kFilter1 + f);
  }

  int num_collapsed = static_cast<int>(collapsed.size());
  int dock_rows = (num_collapsed + kPillsPerRow - 1) / kPillsPerRow;
  int dock_height = dock_rows > 0 ? dock_rows * pill_height + (dock_rows - 1) * padding : 0;
  int rows = num_osc + (sample_shown ? 1 : 0) + (dock_rows > 0 ? 1 : 0) + (has_filter_row ? 1 : 0);
  int avail = getHeight() - std::max(0, rows - 1) * padding - dock_height;

  int osc_min = kOscMinHeight * r;
  int osc_pref = kOscPrefHeight * r;
  int osc_max = kOscMaxHeight * r;
  int smp_min = kSampleMinHeight * r;
  int smp_pref = kSamplePrefHeight * r;
  int filter_min = kFilterMinHeight * r;

  int osc_h = osc_pref;
  int smp_h = sample_shown ? (drawer_mode ? drawer_height : smp_pref) : 0;
  int filter_h = 0;

  if (has_filter_row) {
    filter_h = avail - num_osc * osc_h - smp_h;
    if (filter_h < filter_min) {
      // Shrink oscillators (and the compact sample strip) toward their minimums.
      int deficit = filter_min - filter_h;
      int osc_room = num_osc * (osc_pref - osc_min);
      int smp_room = (sample_shown && !drawer_mode) ? (smp_pref - smp_min) : 0;
      float t = std::min(1.0f, deficit / std::max(1.0f, static_cast<float>(osc_room + smp_room)));
      osc_h -= static_cast<int>(t * (osc_pref - osc_min));
      if (sample_shown && !drawer_mode)
        smp_h -= static_cast<int>(t * (smp_pref - smp_min));
      filter_h = avail - num_osc * osc_h - smp_h;
      if (drawer_mode && filter_h < filter_min) {
        smp_h = std::max(smp_min, smp_h - (filter_min - filter_h));
        filter_h = avail - num_osc * osc_h - smp_h;
      }
    }
    else if (num_osc > 0 && filter_h > 2 * osc_pref) {
      // Very sparse patch: let the oscillators breathe a little too.
      int extra = std::min(osc_max - osc_pref, (filter_h - 2 * osc_pref) / (num_osc + 1));
      osc_h += extra;
      filter_h -= extra * num_osc;
    }
    filter_h = std::max(0, filter_h);
  }
  else if (num_osc > 0) {
    osc_h = std::min(osc_max, std::max(osc_min, (avail - smp_h) / num_osc));
  }

  int y = 0;
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    oscillators_[i]->setVisible(osc_shown[i]);
    if (osc_shown[i]) {
      oscillators_[i]->setBounds(0, y, width, osc_h);
      y += osc_h + padding;
    }
  }

  sample_section_->setVisible(sample_shown);
  if (sample_shown) {
    sample_section_->setBounds(0, y, width, smp_h);
    y += smp_h + padding;
  }

  updatePillSummaries();
  y = layoutDock(y, pill_height, padding, collapsed);

  filter_section_1_->setVisible(filter_shown[0]);
  filter_section_2_->setVisible(filter_shown[1]);
  if (filter_shown[0] && filter_shown[1]) {
    int width_left = (width - padding) / 2;
    filter_section_1_->setBounds(0, y, width_left, filter_h);
    filter_section_2_->setBounds(width_left + padding, y, width - width_left - padding, filter_h);
  }
  else if (filter_shown[0])
    filter_section_1_->setBounds(0, y, width, filter_h);
  else if (filter_shown[1])
    filter_section_2_->setBounds(0, y, width, filter_h);

  for (int i = 0; i < kNumModules; ++i) {
    expanded_cache_[i] = open[i];
    SynthSection* module = getModule(i);
    bool peeking = peek_[i] && module->isVisible() && !isModuleOn(i);
    collapse_buttons_[i]->setVisible(peeking);
    collapse_buttons_[i]->getGlComponent()->setVisible(peeking);
    if (peeking)
      collapse_buttons_[i]->setBounds(getCollapseButtonBounds(i));
  }

  pill_hover_.setColor(findColour(Skin::kLightenScreen, true));
  pill_hover_.setRounding(pill_height * 0.5f);
  pill_hover_.setVisible(false);
  for (auto& pill : pills_) {
    if (pill->isVisible() && pill->isHovering()) {
      pill_hover_.setBounds(pill->getBounds());
      pill_hover_.setVisible(true);
    }
  }

  SynthSection::resized();
}

void SynthesisInterface::relayout() {
  resized();
  // Not laid out yet (editor construction / setAllValues before the first resize): nothing to refresh.
  if (getWidth() <= 0 || getHeight() <= 0)
    return;

  if (layout_changed_callback_) {
    layout_changed_callback_();
    return;
  }
  if (FullInterface* parent = findParentComponentOfClass<FullInterface>())
    parent->repaintSynthesisSection();
}

void SynthesisInterface::moduleActivityChanged(int module_index, bool active) {
  if (applying_values_ || module_index < 0 || module_index >= kNumModules)
    return;

  if (active)
    peek_[module_index] = false;
  else if (expanded_cache_[module_index])
    peek_[module_index] = true;   // Peek law: stay put (dimmed) instead of vanishing under the cursor.

  if (isModuleExpanded(module_index) != expanded_cache_[module_index])
    relayout();
  else if (pills_[module_index]->isVisible()) {
    updatePillSummaries();
    if (FullInterface* parent = findParentComponentOfClass<FullInterface>())
      parent->repaintSynthesisSection();
  }
  else {
    // Still expanded: only the collapse chevron visibility may change.
    bool peeking = peek_[module_index] && !isModuleOn(module_index);
    collapse_buttons_[module_index]->setVisible(peeking);
    collapse_buttons_[module_index]->getGlComponent()->setVisible(peeking);
    if (peeking)
      collapse_buttons_[module_index]->setBounds(getCollapseButtonBounds(module_index));
  }
}

void SynthesisInterface::expandModule(int module_index, bool enable) {
  if (module_index < 0 || module_index >= kNumModules)
    return;

  if ((module_index <= kOsc3) && isSampleDrawerOpen())
    closeSampleDrawer();

  if (enable && !isModuleOn(module_index)) {
    peek_[module_index] = false;
    if (ToggleButton* power = getModule(module_index)->activator())
      power->triggerClick();   // async; arrives through guiChanged -> moduleActivityChanged
    peek_[module_index] = true; // keep it expanded immediately so the click target never jumps
  }
  else if (!enable) {
    peek_[module_index] = !isModuleOn(module_index);
  }
  relayout();
}

void SynthesisInterface::collapseModule(int module_index) {
  if (module_index < 0 || module_index >= kNumModules || isModuleOn(module_index))
    return;
  peek_[module_index] = false;
  relayout();
}

void SynthesisInterface::setAllValues(vital::control_map& controls) {
  applying_values_ = true;
  SynthSection::setAllValues(controls);
  applying_values_ = false;

  // Preset load / editor open: off modules collapse, on modules expand (Peek is cleared).
  peek_.reset();
  relayout();
}

void SynthesisInterface::buttonClicked(Button* clicked_button) {
  for (int i = 0; i < kNumModules; ++i) {
    if (clicked_button == collapse_buttons_[i].get()) {
      collapseModule(i);
      return;
    }
  }
  SynthSection::buttonClicked(clicked_button);
}

void SynthesisInterface::guiChanged(SynthButton* button) {
  for (int i = 0; i < kNumModules; ++i) {
    if (getModule(i)->activator() == button) {
      moduleActivityChanged(i, button->getToggleState());
      return;
    }
  }
  SynthSection::guiChanged(button);
}

void SynthesisInterface::visibilityChanged() {
  if (isShowing()) {
    for (int i = 0; i < vital::kNumOscillators; ++i)
      oscillators_[i]->loadBrowserState();
  }
}

void SynthesisInterface::oscillatorActiveChanged(OscillatorSection* section, bool active) {
  moduleActivityChanged(kOsc1 + section->index(), active);
}

void SynthesisInterface::filterActiveChanged(FilterSection* section, bool active) {
  moduleActivityChanged(section == filter_section_1_.get() ? kFilter1 : kFilter2, active);
}

void SynthesisInterface::sampleActiveChanged(SampleSection* section, bool active) {
  moduleActivityChanged(kSample, active);
}

void SynthesisInterface::sampleDrawerToggled(SampleSection* section, bool expanded) {
  if (expanded)
    peek_[kSample] = !isModuleOn(kSample);
  relayout();
}

void SynthesisInterface::pillEnableClicked(CollapsedModulePill* pill) {
  int index = pill->getModuleIndex();
  // Oscillators hidden by the sampler drawer are already on: the pill simply brings them back.
  expandModule(index, !isModuleOn(index));
}

void SynthesisInterface::pillPeekClicked(CollapsedModulePill* pill) {
  int index = pill->getModuleIndex();
  expandModule(index, false);
}

void SynthesisInterface::pillHoverChanged(CollapsedModulePill* pill, bool hovering) {
  if (hovering && pill->isVisible()) {
    pill_hover_.setBounds(pill->getBounds());
    pill_hover_.setVisible(true);
  }
  else {
    pill_hover_.setVisible(false);
  }
}

void SynthesisInterface::distortionTypeChanged(OscillatorSection* section, int distortion_type) {
  bool dependents[vital::kNumOscillators];
  for (int i = 0; i < vital::kNumOscillators; ++i)
    dependents[i] = false;

  int index = section->index();
  int last_index = index;
  while (!dependents[index]) {
    dependents[index] = true;
    last_index = index;
    int type = oscillators_[index]->getDistortion();
    if (vital::SynthOscillator::isFirstModulation(type))
      index = vital::ProducersModule::getFirstModulationIndex(index);
    else if (vital::SynthOscillator::isSecondModulation(type))
      index = vital::ProducersModule::getSecondModulationIndex(index);
    else
      return;
  }

  oscillators_[last_index]->resetOscillatorModulationDistortionType();
}

void SynthesisInterface::oscillatorDestinationChanged(OscillatorSection* section, int destination) {
  bool filter1_on = destination == vital::constants::kFilter1 || destination == vital::constants::kDualFilters;
  bool filter2_on = destination == vital::constants::kFilter2 || destination == vital::constants::kDualFilters;
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    if (oscillators_[i].get() == section) {
      filter_section_1_->setOscillatorInput(i, filter1_on);
      filter_section_2_->setOscillatorInput(i, filter2_on);
    }
  }
}

void SynthesisInterface::filterSerialSelected(FilterSection* section) {
  if (section == filter_section_1_.get())
    filter_section_2_->clearFilterInput();
  else
    filter_section_1_->clearFilterInput();
}

void SynthesisInterface::oscInputToggled(FilterSection* section, int index, bool on) {
  int filter_index = section == filter_section_1_.get() ? 0 : 1;
  oscillators_[index]->toggleFilterInput(filter_index, on);
}

void SynthesisInterface::sampleInputToggled(FilterSection* section, bool on) {
  int filter_index = section == filter_section_1_.get() ? 0 : 1;
  sample_section_->toggleFilterInput(filter_index, on);
}

void SynthesisInterface::sampleDestinationChanged(SampleSection* section, int destination) {
  bool filter1_on = destination == vital::constants::kFilter1 || destination == vital::constants::kDualFilters;
  bool filter2_on = destination == vital::constants::kFilter2 || destination == vital::constants::kDualFilters;
  filter_section_1_->setSampleInput(filter1_on);
  filter_section_2_->setSampleInput(filter2_on);
}
