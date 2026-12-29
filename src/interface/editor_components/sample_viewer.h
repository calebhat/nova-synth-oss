/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth (GPLv3): Expandable Logic Quick Sampler Workspace,
 * 1024-Vertex Peak/Zero-Crossing Waveform, Minimap Viewport Bar, On-Slice Piano-Roll
 * Audition Ribbon, and Magnetic Transient Grab Flags (pure 7-bit ASCII).
 */

#pragma once

#include "JuceHeader.h"

#include "audio_file_drop_source.h"
#include "common.h"
#include "open_gl_image_component.h"
#include "open_gl_line_renderer.h"
#include "synth_types.h"
#include "sample_source.h"
#include "synth_module.h"

class SampleViewer : public OpenGlLineRenderer, public AudioFileDropSource {
  public:
    static constexpr int kResolution = 1024;
    static constexpr float kBoostDecay = 0.9f;
    static constexpr float kSpeedDecayMult = 5.0f;
    static constexpr double kMaxZoom = 128.0;
    static constexpr int kMinimapHeight = 24;
    static constexpr int kKeyRibbonHeight = 22;

    class Listener {
      public:
        virtual ~Listener() { }
        virtual void sampleLoaded(const File& file) = 0;
        virtual void chopSlicesEdited(int new_chop_mode) { }
        virtual void zoomChanged(double zoom_factor) { }
        virtual void sliceSelected(int slice_index) { }
        virtual void sliceAuditionRequested(int midi_note, bool note_on) { }
    };

    SampleViewer();
    virtual ~SampleViewer();

    void init(OpenGlWrapper& open_gl) override {
      OpenGlLineRenderer::init(open_gl);
      bottom_.init(open_gl);
      slice_overlay_.init(open_gl);
      dragging_overlay_.init(open_gl);
    }
    void render(OpenGlWrapper& open_gl, bool animate) override;
    void destroy(OpenGlWrapper& open_gl) override {
      OpenGlLineRenderer::destroy(open_gl);
      bottom_.destroy(open_gl);
      slice_overlay_.destroy(open_gl);
      dragging_overlay_.destroy(open_gl);
    }

    void resized() override;
    void setActive(bool active) { active_ = active; }
    bool isActive() const { return active_; }

    void audioFileLoaded(const File& file) override;
    void repaintAudio();
    void setLinePositions();
    void resetZoom();
    void zoomBy(double span_multiplier, double anchor_frac = 0.5);
    double getZoomFactor() const { return 1.0 / std::max(1.0 / kMaxZoom, view_end_ - view_start_); }

    void setDrawerExpanded(bool expanded);
    bool isDrawerExpanded() const { return drawer_expanded_; }

    int getSelectedSlice() const { return selected_slice_; }
    void setSelectedSlice(int index, bool notify = false);

    void fileDragEnter(const StringArray& files, int x, int y) override {
      dragging_audio_file_ = true;
    }

    void fileDragExit(const StringArray& files) override {
      dragging_audio_file_ = false;
    }

    void mouseMove(const MouseEvent& e) override;
    void mouseExit(const MouseEvent& e) override;
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseDoubleClick(const MouseEvent& e) override;
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) override;

    std::string getName();

    void addListener(Listener* listener) {
      listeners_.push_back(listener);
    }

    void setSample(vital::Sample* sample) {
      sample_ = sample;
      view_start_ = 0.0;
      view_end_ = 1.0;
      selected_slice_ = 0;
      setLinePositions();
      redrawSlices();
    }
    void setChopMode(int mode) {
      if (chop_mode_ != mode) {
        chop_mode_ = mode;
        setLinePositions();
        redrawSlices();
      }
    }
    void setSnapEnabled(bool enabled) {
      if (snap_enabled_ != enabled) {
        snap_enabled_ = enabled;
        redrawSlices();
      }
    }
    bool isSnapEnabled() const { return snap_enabled_; }
    void redrawSlices();
    void stopActiveAudition();

  private:
    enum DragMode {
      kDragNone,
      kDragSlice,
      kDragPan,
      kDragScrollbar,
      kDragMinimapLeft,
      kDragMinimapRight,
      kDragKeyAudition
    };

    float getWaveformDrawHeight() const;
    bool isInMinimap(int y_px) const;
    bool isInKeyRibbon(int y_px) const;
    std::vector<vital::Sample::Slice> getEditableSlices() const;
    int hitTestSliceBoundary(int x_px, int y_px, int tolerance_px = 6) const;
    int hitTestSliceRegion(int x_px) const;
    float sampleToX(int samp) const;
    int xToSample(float x_px) const;
    int snapSamplePosition(int raw_sample, bool shift_bypass, bool* out_snapped_transient = nullptr) const;
    void clampViewport();
    void notifySlicesEdited(int new_mode);
    Rectangle<int> getResetBadgeRect() const;
    bool isInScrollbar(int y_px) const;

    class SliceMarkerOverlay : public OpenGlImageComponent {
      public:
        SliceMarkerOverlay() : OpenGlImageComponent("SliceMarkers"),
                               sample_(nullptr), chop_mode_(0), hovered_idx_(-1), dragging_idx_(-1),
                               selected_idx_(0), audition_idx_(-1), drawer_expanded_(false),
                               snapped_transient_(false), view_start_(0.0), view_end_(1.0) {
          setInterceptsMouseClicks(false, false);
        }
        void setState(vital::Sample* s, int mode, int hovered, int dragging, int selected,
                      int audition_idx, bool expanded, bool snapped_tr, double v0, double v1) {
          sample_ = s;
          chop_mode_ = mode;
          hovered_idx_ = hovered;
          dragging_idx_ = dragging;
          selected_idx_ = selected;
          audition_idx_ = audition_idx;
          drawer_expanded_ = expanded;
          snapped_transient_ = snapped_tr;
          view_start_ = v0;
          view_end_ = v1;
        }
        void paint(Graphics& g) override;
      private:
        vital::Sample* sample_;
        int chop_mode_;
        int hovered_idx_;
        int dragging_idx_;
        int selected_idx_;
        int audition_idx_;
        bool drawer_expanded_;
        bool snapped_transient_;
        double view_start_;
        double view_end_;
    };

    std::vector<Listener*> listeners_;

    const vital::StatusOutput* sample_phase_output_;
    vital::poly_float last_phase_;
    vital::poly_float last_voice_;
    vital::Sample* sample_;

    OpenGlLineRenderer bottom_;
    SliceMarkerOverlay slice_overlay_;
    OpenGlQuad dragging_overlay_;

    int chop_mode_;
    bool snap_enabled_;
    bool drawer_expanded_;
    bool snapped_to_transient_;
    int hovered_slice_;
    int dragging_slice_;
    int selected_slice_;
    int audition_slice_;
    int audition_midi_note_;
    DragMode drag_mode_;
    int drag_start_x_;
    double drag_start_v0_;
    double drag_start_v1_;
    double view_start_;
    double view_end_;
    std::vector<vital::Sample::Slice> drag_slices_;

    bool dragging_audio_file_;
    bool animate_;
    bool active_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SampleViewer)
};
