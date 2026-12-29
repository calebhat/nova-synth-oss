/* Copyright 2026 NOVA Synth (GPLv3)
 * Visual Filter Type Picker Modal with live curve previews matching current
 * cutoff / resonance / morph / formant settings, inline sculpting bars, and
 * instant hover-to-audition live audio preview with revert-on-cancel.
 */

#pragma once

#include "JuceHeader.h"
#include "comb_filter.h"
#include "digital_svf.h"
#include "diode_filter.h"
#include "dirty_filter.h"
#include "formant_filter.h"
#include "ladder_filter.h"
#include "open_gl_image.h"
#include "phaser_filter.h"
#include "sallen_key_filter.h"
#include "synth_constants.h"
#include "synth_section.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

class FilterSection;
class SynthSlider;

class FilterPickerModal : public SynthSection {
  public:
    static constexpr int kCurvePoints = 96;
    static constexpr int kNumParamBars = 4;
    static constexpr int kNumRows = 6;

    FilterPickerModal();
    ~FilterPickerModal() override;

    void openFor(FilterSection* section);
    void closeCommitted();
    void cancelAndClose();
    void armOpenGuard() { opened_ms_ = Time::currentTimeMillis(); }
    FilterSection* getTargetFilter() const { return target_filter_; }

    void paintBackground(Graphics& g) override { }
    void paintBackgroundShadow(Graphics& g) override { }
    void resized() override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const KeyPress& key) override;

    void mouseMove(const MouseEvent& e) override;
    void mouseExit(const MouseEvent& e) override;
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseDoubleClick(const MouseEvent& e) override;
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) override;

    void initOpenGlComponents(OpenGlWrapper& open_gl) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;
    void destroyOpenGlComponents(OpenGlWrapper& open_gl) override;

  private:
    struct CardItem {
      int row = 0;
      int col = 0;
      int model = 0;
      int style = 0;
      std::string title;
      std::string subtitle;
      Rectangle<float> bounds;
      Rectangle<float> plot_bounds;
    };

    struct ParamBar {
      std::string label;
      SynthSlider* slider = nullptr;
      Rectangle<float> bounds;
      Rectangle<float> track_bounds;
      bool bipolar = false;
      double reset_value = 0.0;
    };

    void buildCatalog();
    void layoutModal();
    void syncParamBars();
    void applyPreview(int card_idx);
    void restoreCommitted();
    void updateHoverAt(Point<float> pos);
    void moveSelectionBy(int d_row, int d_col);
    int findCardFor(int model, int style) const;
    int hitTestCard(Point<float> pos) const;
    int hitTestParamBar(Point<float> pos) const;
    void evaluateCurve(int model, int style, std::array<float, kCurvePoints>& out_norm_y);
    void rebuildCanvas();
    void setSliderFromMouseX(int bar_idx, float x);

    FilterSection* target_filter_ = nullptr;
    int committed_model_ = 0;
    int committed_style_ = 0;
    int hovered_card_ = -1;
    int dragging_bar_ = -1;
    int64_t opened_ms_ = 0;
    bool close_hovered_ = false;
    bool power_hovered_ = false;
    bool dirty_ = true;

    Rectangle<float> panel_bounds_;
    Rectangle<float> close_bounds_;
    Rectangle<float> power_bounds_;
    std::array<Rectangle<float>, kNumRows> row_label_bounds_{};
    std::array<ParamBar, kNumParamBars> param_bars_{};
    std::vector<CardItem> cards_;

    vital::SallenKeyFilter analog_filter_;
    vital::DirtyFilter dirty_filter_;
    vital::LadderFilter ladder_filter_;
    vital::DigitalSvf digital_filter_;
    vital::DiodeFilter diode_filter_;
    vital::FormantFilter formant_filter_;
    vital::CombFilter comb_filter_;
    vital::PhaserFilter phaser_filter_;

    OpenGlImage canvas_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FilterPickerModal)
};
