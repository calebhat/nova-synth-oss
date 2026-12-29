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

#include <bitset>
#include <functional>

#include "collapsed_module_pill.h"
#include "filter_section.h"
#include "open_gl_multi_quad.h"
#include "oscillator_section.h"
#include "sample_section.h"
#include "synth_section.h"

class OpenGlShapeButton;

// NOVA 2.0 (Campaign 08, 01-opus S9.1): progressive disclosure.
// Inactive OSC / SMP / FILTER modules collapse into one 30px dock row of [+ ...] pills; the active
// modules share the reclaimed height through a min/pref height solver. Powering a module off with
// its own button never collapses it under the cursor ("Peek": it stays expanded and dimmed until
// a preset load, an editor reopen or the rail collapse chevron).
class SynthesisInterface : public SynthSection, public OscillatorSection::Listener,
                           public SampleSection::Listener, public FilterSection::Listener,
                           public CollapsedModulePill::Listener {
  public:
    enum ModuleIndex {
      kOsc1,
      kOsc2,
      kOsc3,
      kSample,
      kFilter1,
      kFilter2,
      kNumModules
    };

    // Height budget at size ratio 1.0 (multiplied by size_ratio_).
    static constexpr int kOscMinHeight = 124;
    static constexpr int kOscPrefHeight = 168;
    static constexpr int kOscMaxHeight = 196;
    static constexpr int kSampleMinHeight = 76;
    static constexpr int kSamplePrefHeight = 96;
    static constexpr int kFilterMinHeight = 150;
    static constexpr int kPillMaxWidth = 240;
    static constexpr int kPillsPerRow = 3;

    SynthesisInterface(Authentication* auth,
                       const vital::output_map& mono_modulations,
                       const vital::output_map& poly_modulations);
    virtual ~SynthesisInterface();

    void paintBackground(Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void setAllValues(vital::control_map& controls) override;
    void buttonClicked(Button* clicked_button) override;
    void guiChanged(SynthButton* button) override;

    void setFocus() { grabKeyboardFocus(); }
    void distortionTypeChanged(OscillatorSection* section, int type) override;
    void oscillatorDestinationChanged(OscillatorSection* section, int destination) override;
    void oscillatorActiveChanged(OscillatorSection* section, bool active) override;

    void sampleDestinationChanged(SampleSection* section, int destination) override;
    // Optional SampleSection hooks (Wave 1C). Declared without `override` so this compiles whether
    // or not SampleSection::Listener already provides them; when it does they override implicitly.
    void sampleActiveChanged(SampleSection* section, bool active);
    void sampleDrawerToggled(SampleSection* section, bool expanded);

    void filterSerialSelected(FilterSection* section) override;
    void oscInputToggled(FilterSection* section, int index, bool on) override;
    void sampleInputToggled(FilterSection* section, bool on) override;
    void filterActiveChanged(FilterSection* section, bool active) override;

    void pillEnableClicked(CollapsedModulePill* pill) override;
    void pillPeekClicked(CollapsedModulePill* pill) override;
    void pillHoverChanged(CollapsedModulePill* pill, bool hovering) override;

    Slider* getWaveFrameSlider(int index) { return oscillators_[index]->getWaveFrameSlider(); }
    Rectangle<int> getOscillatorBounds(int index) { return oscillators_[index]->getBounds(); }
    const OscillatorSection* getOscillatorSection(int index) const { return oscillators_[index].get(); }

    void setWavetableName(int index, String name) { oscillators_[index]->setName(name); }

    FilterSection* getFilterSection1() { return filter_section_1_.get(); }
    FilterSection* getFilterSection2() { return filter_section_2_.get(); }
    OscillatorSection* getOscillatorSection(int index) { return oscillators_[index].get(); }
    SampleSection* getSampleSection() { return sample_section_.get(); }

    // ---- Wave 2 integration hooks -------------------------------------------------------------
    // Called after every progressive-disclosure relayout. FullInterface should refresh
    // ModulationManager (resized / setVisibleMeterBounds / hideUnusedHoverModulations) and call
    // repaintSynthesisSection(). Without a callback, only repaintSynthesisSection() is requested.
    void setLayoutChangedCallback(std::function<void()> callback) { layout_changed_callback_ = std::move(callback); }
    bool isModuleExpanded(int module_index) const;
    bool isModulePeeking(int module_index) const { return module_index >= 0 && module_index < kNumModules && peek_[module_index]; }
    // Expand a collapsed module. enable = true also powers it on; false peeks (dimmed, still off).
    void expandModule(int module_index, bool enable);
    void collapseModule(int module_index);

  private:
    SynthSection* getModule(int module_index) const;
    bool isModuleOn(int module_index) const;
    void moduleActivityChanged(int module_index, bool active);
    void relayout();
    int layoutDock(int y, int pill_height, int padding, const std::vector<int>& collapsed);
    void updatePillSummaries();
    Rectangle<int> getCollapseButtonBounds(int module_index) const;
    int getSampleDrawerHeight() const;
    void closeSampleDrawer();
    bool isSampleDrawerOpen() const { return getSampleDrawerHeight() > 0; }

    std::unique_ptr<FilterSection> filter_section_1_;
    std::unique_ptr<FilterSection> filter_section_2_;
    std::unique_ptr<OscillatorSection> oscillators_[vital::kNumOscillators];
    std::unique_ptr<SampleSection> sample_section_;

    std::unique_ptr<CollapsedModulePill> pills_[kNumModules];
    std::unique_ptr<OpenGlShapeButton> collapse_buttons_[kNumModules];
    OpenGlQuad pill_hover_;

    std::bitset<kNumModules> peek_;
    bool expanded_cache_[kNumModules];
    bool applying_values_;
    std::function<void()> layout_changed_callback_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthesisInterface)
};
