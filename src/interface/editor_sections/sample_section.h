/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Expandable 760x360 Logic Quick Sampler Drawer,
 * Per-Slice Pitch/Gain/Reverse Inspector, 1-Click Key Lock, Transient Sensitivity,
 * and RMS Slice Level Matching (pure 7-bit ASCII).
 */

#pragma once

#include "JuceHeader.h"

#include "synth_section.h"
#include "preset_selector.h"
#include "sample_viewer.h"
#include "transpose_quantize.h"

class OpenGlSlider;
class SynthSlider;
class OpenGlShapeButton;

class SampleSection : public SynthSection,
                      public SampleViewer::Listener,
                      public PresetSelector::Listener,
                      public TransposeQuantizeButton::Listener {
  public:
    class Listener {
      public:
        virtual ~Listener() { }
        virtual void sampleDestinationChanged(SampleSection* sample, int destination) = 0;
        virtual void sampleActiveChanged(SampleSection* section, bool active) { }
        virtual void sampleDrawerToggled(SampleSection* section, bool expanded) { }
    };

    SampleSection(String name);
    ~SampleSection() override;

    void parentHierarchyChanged() override;

    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { if (isActive()) paintTabShadow(g); }
    void setActive(bool active) override;
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void sliderValueChanged(Slider* moved_slider) override;
    void buttonClicked(Button* clicked_button) override;
    void mouseDown(const MouseEvent& e) override;
    void setDestinationSelected(int selection);
    void setupDestination();
    void toggleFilterInput(int filter_index, bool on);

    bool isDrawerExpanded() const { return drawer_expanded_; }
    int getDrawerHeight() const {
      return drawer_expanded_ ? static_cast<int>(std::round(360.0f * size_ratio_)) : 0;
    }
    void setDrawerExpanded(bool expanded);

    void loadFile(const File& file) override;
    void sampleLoaded(const File& file) override { loadFile(file); }
    void chopSlicesEdited(int new_chop_mode) override;
    void zoomChanged(double zoom_factor) override;
    void sliceSelected(int slice_index) override;
    void sliceAuditionRequested(int midi_note, bool note_on) override;
    void stopSampleAudition() {
      if (sample_viewer_)
        sample_viewer_->stopActiveAudition();
    }
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) override;
    File getCurrentFile() override { return sample_ ? File(sample_->getLastBrowsedFile()) : File(); }

    void prevClicked() override;
    void nextClicked() override;
    void textMouseDown(const MouseEvent& e) override;
    void quantizeUpdated() override;

    void addListener(Listener* listener) { listeners_.push_back(listener); }

  private:
    void updateChopButton();
    void updateSnapButton();
    void updateZoomButtons();
    void updateExpandButton();
    void updateSliceCountButton();
    void updateRootNoteButton();
    void updateKeyLockButton();
    void syncSelectedSliceControls();
    void applySelectedSliceEdits();
    void showKeyLockMenu();

    std::vector<Listener*> listeners_;
    std::unique_ptr<TransposeQuantizeButton> transpose_quantize_button_;
    std::unique_ptr<SynthSlider> transpose_;
    std::unique_ptr<SynthSlider> tune_;
    std::unique_ptr<SynthSlider> pan_;
    std::unique_ptr<SynthSlider> level_;
    std::unique_ptr<SampleViewer> sample_viewer_;
    std::unique_ptr<PresetSelector> preset_selector_;

    int current_destination_;
    std::string destination_control_name_;
    std::unique_ptr<PlainTextComponent> destination_text_;
    std::unique_ptr<ShapeButton> destination_selector_;
    std::unique_ptr<OpenGlShapeButton> prev_destination_;
    std::unique_ptr<OpenGlShapeButton> next_destination_;

    std::unique_ptr<SynthButton> on_;
    std::unique_ptr<OpenGlShapeButton> loop_;
    std::unique_ptr<OpenGlShapeButton> bounce_;
    std::unique_ptr<OpenGlShapeButton> keytrack_;
    std::unique_ptr<OpenGlShapeButton> random_phase_;
    std::unique_ptr<OpenGlToggleButton> chop_mode_btn_;
    std::unique_ptr<OpenGlToggleButton> snap_btn_;
    std::unique_ptr<OpenGlToggleButton> zoom_out_btn_;
    std::unique_ptr<OpenGlToggleButton> zoom_in_btn_;
    std::unique_ptr<OpenGlToggleButton> zoom_reset_btn_;
    std::unique_ptr<OpenGlToggleButton> expand_btn_;

    // Expanded Quick Sampler Drawer widgets
    std::unique_ptr<OpenGlToggleButton> slice_count_btn_;
    std::unique_ptr<OpenGlToggleButton> root_note_btn_;
    std::unique_ptr<OpenGlToggleButton> key_lock_btn_;
    std::unique_ptr<OpenGlSlider> transient_sens_;
    std::unique_ptr<OpenGlSlider> slice_pitch_;
    std::unique_ptr<OpenGlSlider> slice_gain_;
    std::unique_ptr<OpenGlToggleButton> slice_rev_btn_;
    std::unique_ptr<OpenGlToggleButton> slice_del_btn_;
    std::unique_ptr<OpenGlToggleButton> rms_match_btn_;

    int chop_mode_;
    int slice_count_;
    int slice_root_midi_;
    bool snap_enabled_;
    bool drawer_expanded_;
    bool syncing_slice_controls_;

    AudioSampleBuffer sample_buffer_;
    vital::Sample* sample_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SampleSection)
};
