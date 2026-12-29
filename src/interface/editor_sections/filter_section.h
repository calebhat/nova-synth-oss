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
#include "preset_selector.h"

class FilterResponse;
class OpenGlToggleButton;
class SynthButton;
class SynthSlider;
class TextSelector;
class TextSlider;

class FilterSection : public SynthSection, public PresetSelector::Listener {
  public:
    static constexpr int kBlendLabelPaddingY = 4;

    class Listener {
      public:
        virtual ~Listener() { }
        virtual void filterSerialSelected(FilterSection* section) = 0;
        virtual void oscInputToggled(FilterSection* section, int index, bool on) = 0;
        virtual void sampleInputToggled(FilterSection* section, bool on) = 0;
        // NOVA 2.0 progressive disclosure: fired whenever the filter power state actually changes.
        virtual void filterActiveChanged(FilterSection* section, bool active) { }
    };

    FilterSection(String suffix, const vital::output_map& mono_modulations);
    FilterSection(int index, const vital::output_map& mono_modulations, const vital::output_map& poly_modulations);
    ~FilterSection();

    void setFilterResponseSliders();

    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { if (isActive()) paintTabShadow(g); }
    void positionTopBottom();
    void positionLeftRight();
    // NOVA 2.0 full-width hero layout (used when the sibling filter is collapsed into the dock).
    void positionWide();
    void resized() override;
    void buttonClicked(Button* clicked_button) override;
    void setAllValues(vital::control_map& controls) override;

    void prevClicked() override;
    void nextClicked() override;
    void textMouseDown(const MouseEvent& e) override;

    Path getLeftMorphPath();
    Path getRightMorphPath();

    void setActive(bool active) override;
    void addListener(Listener* listener) { listeners_.push_back(listener); }
    void setFilterSelected(int menu_id);
    void setModelAndStyle(int model, int style);
    void clearFilterInput() { filter_input_->setToggleState(false, sendNotification); }
    void setOscillatorInput(int oscillator_index, bool input);
    void setSampleInput(bool input);

    // NOVA 2.0 Perform View: point an extra FilterResponse (owned elsewhere, e.g. PerformSection)
    // at THIS filter's real sliders so it draws and drags the same parameters. No new sliders are
    // created. Model/style changes are mirrored to every bound response.
    void bindResponse(FilterResponse* response);
    void unbindResponse(FilterResponse* response);
    int getCurrentModel() const { return current_model_; }
    int getCurrentStyle() const { return current_style_; }
    String getModelDisplayText() const;
    String getFilterHeaderTitle() const { return getName(); }
    SynthSlider* getCutoffSlider() const { return cutoff_.get(); }
    SynthSlider* getResonanceSlider() const { return resonance_.get(); }
    SynthSlider* getMixSlider() const { return mix_.get(); }
    SynthSlider* getBlendSlider() const { return blend_.get(); }
    SynthSlider* getDriveSlider() const { return drive_.get(); }
    SynthSlider* getFormantXSlider() const { return formant_x_.get(); }
    SynthSlider* getFormantYSlider() const { return formant_y_.get(); }
    SynthSlider* getFormantResonanceSlider() const { return formant_resonance_.get(); }
    SynthSlider* getFormantSpreadSlider() const { return formant_spread_.get(); }
    SynthSlider* getFormantTransposeSlider() const { return formant_transpose_.get(); }
    SynthSlider* getBlendTransposeSlider() const { return blend_transpose_.get(); }
    bool isWideLayout() const { return wide_layout_; }

  private:
    FilterSection(String name, String suffix);

    void showModelKnobs();
    void setFilterText();
    void setLabelText();
    void notifyFilterChange();
    void mirrorModelToBoundResponses();

    std::vector<Listener*> listeners_;
    std::vector<FilterResponse*> bound_responses_;
    bool wide_layout_ = false;

    std::string model_name_;
    std::string style_name_;
    int current_model_;
    int current_style_;
    bool specify_input_;

    std::unique_ptr<SynthButton> filter_on_;
    std::unique_ptr<PresetSelector> preset_selector_;
    std::unique_ptr<FilterResponse> filter_response_;
    std::unique_ptr<SynthSlider> mix_;
    std::unique_ptr<SynthSlider> cutoff_;
    std::unique_ptr<SynthSlider> resonance_;
    std::unique_ptr<SynthSlider> blend_;
    std::unique_ptr<SynthSlider> keytrack_;
    std::unique_ptr<SynthSlider> drive_;

    std::unique_ptr<SynthSlider> formant_x_;
    std::unique_ptr<SynthSlider> formant_y_;
    std::unique_ptr<SynthSlider> formant_transpose_;
    std::unique_ptr<SynthSlider> formant_resonance_;
    std::unique_ptr<SynthSlider> formant_spread_;

    std::unique_ptr<OpenGlToggleButton> osc1_input_;
    std::unique_ptr<OpenGlToggleButton> osc2_input_;
    std::unique_ptr<OpenGlToggleButton> osc3_input_;
    std::unique_ptr<OpenGlToggleButton> sample_input_;
    std::unique_ptr<SynthButton> filter_input_;

    std::unique_ptr<PlainTextComponent> filter_label_1_;
    std::unique_ptr<PlainTextComponent> filter_label_2_;

    std::unique_ptr<SynthSlider> blend_transpose_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FilterSection)
};

