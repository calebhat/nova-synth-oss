/* Copyright 2026 NOVA Synth (GPLv3)
 * Dedicated 1120x680 Apple Spatial Channel-Strip UI for NOVA Synth FX (NOVASynthFX.vst3):
 *   Card 1: Pitch, Stack & Vocoder (Live YIN Needle + Snap/Formant/Mix/Doubler/4-Voice Choir + 16-Band Vocoder)
 *   Card 2: Vocal Pocket & EQ      (Live FFT Spectrogram + 3-Node Parametric EQ + 240Hz Mud / 6.5kHz De-Ess GR)
 *   Card 3: Space & Stutter        (Shimmer/Granular/Tail-Duck Halo + 6-Pad Beat Stutter Strip + Tape/Air)
 *   Card 4: Output Bus & Pump      (128-Vertex Scrolling Sidechain GR Scope + Rate/Role/A-B-C Snapshots/Dry A-B)
 * Pure 7-bit ASCII string literals; 100% VST3 parameter & preset state compatible.
 */

#pragma once

#include "JuceHeader.h"
#include "synth_section.h"
#include "equalizer_response.h"
#include "nova_fx_telemetry.h"
#include "open_gl_image_component.h"
#include "open_gl_line_renderer.h"
#include "oscilloscope.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

class SynthButton;
class SynthGuiInterface;
class SynthSlider;
class TabSelector;

class NovaFxConsole : public SynthSection, public EqualizerResponse::Listener {
  public:
    static constexpr int kDefaultWindowWidth = 1120;
    static constexpr int kDefaultWindowHeight = 680;
    static constexpr int kNumHarmonyModes = 4;
    static constexpr int kNumVocoderModes = 4;
    static constexpr int kNumStutterModes = 8;
    static constexpr int kNumPumpRates = 5;

    class Listener {
      public:
        virtual ~Listener() = default;
        virtual void fxConsoleChainRequested() { }
        virtual void fxConsoleSnapshotChanged(const std::string& slot) { }
    };

    explicit NovaFxConsole(const vital::output_map& mono_modulations);
    ~NovaFxConsole() override;

    void parentHierarchyChanged() override;
    void paintBackground(Graphics& g) override;
    void paintBackgroundShadow(Graphics& g) override { }
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void sliderValueChanged(Slider* moved_slider) override;
    void buttonClicked(Button* clicked_button) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;

    void lowBandSelected() override;
    void midBandSelected() override;
    void highBandSelected() override;

    void setAudioMemory(const vital::StereoMemory* memory);
    void refreshKeyAndSnapshotPills();
    void addListener(Listener* listener) { listeners_.push_back(listener); }

  private:
    class PitchTelemetryWell : public OpenGlImageComponent {
      public:
        static constexpr int kRibbonLen = 48;

        PitchTelemetryWell();
        bool updateFromTelemetry(float detected_midi, float target_midi, float raw_error_cents,
                                 float error_cents, uint32_t choir_voices,
                                 float snap_amt, int key_root, int key_scale, int note_mask,
                                 float harmony_mix, float vocoder_mix, int vocoder_mode,
                                 uint32_t midi_held_notes);
        void paint(Graphics& g) override;
        void mouseDown(const MouseEvent& e) override;
        void setToggleNoteCallback(std::function<void(int)> cb) { on_toggle_note_ = std::move(cb); }

      private:
        struct RibbonSample {
          bool voiced = false;
          float raw_ct = 0.0f;
          float out_ct = 0.0f;
        };

        float detected_midi_ = 0.0f;
        float target_midi_ = 0.0f;
        float raw_error_cents_ = 0.0f;
        float error_cents_ = 0.0f;
        uint32_t choir_voices_ = 0u;
        float snap_amt_ = 0.0f;
        int key_root_ = 0;
        int key_scale_ = 0;
        int note_mask_ = 0;
        float harmony_mix_ = 0.0f;
        float vocoder_mix_ = 0.0f;
        int vocoder_mode_ = 0;
        uint32_t midi_held_notes_ = 0u;
        std::array<RibbonSample, kRibbonLen> ribbon_{};
        int ribbon_head_ = 0;
        bool ribbon_has_voiced_ = false;
        std::function<void(int)> on_toggle_note_;
    };

    class VocalDynamicsOverlay : public OpenGlImageComponent {
      public:
        VocalDynamicsOverlay();
        bool updateFromTelemetry(float exp_gr_db, float mud_gr_db, float deess_gr_db);
        void paint(Graphics& g) override;

      private:
        float exp_gr_db_ = 0.0f;
        float mud_gr_db_ = 0.0f;
        float deess_gr_db_ = 0.0f;
    };

    class SpaceTelemetryWell : public OpenGlImageComponent {
      public:
        SpaceTelemetryWell();
        bool updateFromTelemetry(float shimmer, float granular, float duck_gr_db,
                                 uint32_t stutter_step, float tape, float air,
                                 int morph_source, float morph_amount);
        void paint(Graphics& g) override;

      private:
        float shimmer_ = 0.0f;
        float granular_ = 0.0f;
        float duck_gr_db_ = 0.0f;
        uint32_t stutter_step_ = 0u;
        float tape_ = 0.0f;
        float air_ = 0.0f;
        int morph_source_ = 0;
        float morph_amount_ = 0.0f;
    };

    class FlipPadWell : public OpenGlImageComponent {
      public:
        FlipPadWell();
        bool updateState(uint16_t mask, float random01, int loop_bars_idx, int play_step, int active_slice);
        void paint(Graphics& g) override;
        void mouseDown(const MouseEvent& e) override;

        std::function<void(uint16_t)> onMaskChanged;
        std::function<void(Rectangle<float>)> onBarsMenuRequested;

      private:
        Rectangle<float> getBarsPillBounds() const;
        Rectangle<float> getAllPillBounds() const;
        Rectangle<float> getClrPillBounds() const;
        Rectangle<float> getPadBounds(int idx) const;

        uint16_t mask_ = 0xFFFFu;
        float random01_ = 0.45f;
        int loop_bars_idx_ = 0;
        int play_step_ = 0;
        int active_slice_ = 0;
        std::array<int, 16> slice_map_{{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }};
    };

    class PumpScopeRenderer : public OpenGlLineRenderer {
      public:
        static constexpr int kScopePoints = 128;
        PumpScopeRenderer();
        void pushTelemetrySample(float combined_gr_db);
        void syncVertices();

      private:
        std::array<float, kScopePoints> history_db_{};
        int write_head_ = 0;
    };

    class BusTelemetryOverlay : public OpenGlImageComponent {
      public:
        BusTelemetryOverlay();
        bool updateFromTelemetry(float in_peak_db, float out_peak_db, float pump_db,
                                 float sc_low_db, float vox_pkt_db, float clip_gr_db,
                                 uint32_t sc_source_mode, bool bypassed);
        void paint(Graphics& g) override;

      private:
        float in_peak_db_ = -96.0f;
        float out_peak_db_ = -96.0f;
        float pump_db_ = 0.0f;
        float sc_low_db_ = 0.0f;
        float vox_pkt_db_ = 0.0f;
        float clip_gr_db_ = 0.0f;
        uint32_t sc_source_mode_ = 0u;
        bool bypassed_ = false;
    };

    Rectangle<int> getCardBounds(int card_index) const;
    Rectangle<int> getWellBounds(const Rectangle<int>& card) const;
    void ensureEqEnabledOnEdit();
    void updateEqBandVisibility();
    void setEqGainActive();
    void updateHarmonySelect();
    void updateVocoderSelect();
    void updateStutterSelect();
    void updateMorphButton();
    void updateCard3FlipVisibility();
    void updatePumpRateSelect();
    void updateRoleAndBypassButtons();
    bool computeCard1Active() const;
    bool computeCard2Active() const;
    bool computeCard3Active() const;

    SynthGuiInterface* parent_gui_ = nullptr;
    std::vector<Listener*> listeners_;

    // Card 1: Pitch, Stack & Vocoder
    std::unique_ptr<OpenGlToggleButton> key_pill_btn_;
    std::unique_ptr<PitchTelemetryWell> pitch_well_;
    std::unique_ptr<OpenGlToggleButton> harmony_select_btn_;
    std::unique_ptr<OpenGlToggleButton> vocoder_select_btn_;
    std::unique_ptr<SynthSlider> pitch_snap_;
    std::unique_ptr<SynthSlider> pitch_speed_;
    std::unique_ptr<SynthSlider> pitch_smooth_;
    std::unique_ptr<SynthSlider> pitch_humanize_;
    std::unique_ptr<SynthSlider> formant_shift_;
    std::unique_ptr<SynthSlider> pitch_mix_;
    std::unique_ptr<SynthSlider> vocal_double_;
    std::unique_ptr<SynthSlider> harmony_mix_;
    std::unique_ptr<SynthSlider> vocoder_mix_;

    // Card 2: Vocal Pocket & EQ
    std::unique_ptr<SynthButton> eq_on_;
    std::unique_ptr<Spectrogram> spectrogram_;
    std::unique_ptr<EqualizerResponse> eq_response_;
    std::unique_ptr<VocalDynamicsOverlay> dyn_overlay_;
    std::unique_ptr<TabSelector> eq_band_selector_;
    std::unique_ptr<OpenGlShapeButton> eq_low_mode_;
    std::unique_ptr<OpenGlShapeButton> eq_band_mode_;
    std::unique_ptr<OpenGlShapeButton> eq_high_mode_;
    std::unique_ptr<SynthSlider> dyn_expander_;
    std::unique_ptr<SynthSlider> dyn_mud_;
    std::unique_ptr<SynthSlider> dyn_deess_;
    std::unique_ptr<SynthSlider> eq_low_cutoff_;
    std::unique_ptr<SynthSlider> eq_low_resonance_;
    std::unique_ptr<SynthSlider> eq_low_gain_;
    std::unique_ptr<SynthSlider> eq_band_cutoff_;
    std::unique_ptr<SynthSlider> eq_band_resonance_;
    std::unique_ptr<SynthSlider> eq_band_gain_;
    std::unique_ptr<SynthSlider> eq_high_cutoff_;
    std::unique_ptr<SynthSlider> eq_high_resonance_;
    std::unique_ptr<SynthSlider> eq_high_gain_;

    // Card 3: Space & Beat Stutter / Beat Flip
    std::unique_ptr<OpenGlToggleButton> chain_fx_btn_;
    std::unique_ptr<OpenGlToggleButton> morph_mode_btn_;
    std::unique_ptr<SpaceTelemetryWell> space_well_;
    std::unique_ptr<FlipPadWell> flip_pad_well_;
    std::unique_ptr<OpenGlToggleButton> stutter_select_btn_;
    std::unique_ptr<OpenGlToggleButton> flip_toggle_btn_;
    std::unique_ptr<SynthSlider> shimmer_mix_;
    std::unique_ptr<SynthSlider> granular_mix_;
    std::unique_ptr<SynthSlider> morph_amount_;
    std::unique_ptr<SynthSlider> fx_duck_;
    std::unique_ptr<SynthSlider> flip_random_;
    std::unique_ptr<SynthSlider> flip_swing_;
    std::unique_ptr<SynthSlider> flip_choke_;
    std::unique_ptr<SynthSlider> stutter_mix_;
    std::unique_ptr<SynthSlider> tape_warmth_;
    std::unique_ptr<SynthSlider> air_exciter_;
    std::unique_ptr<SynthSlider> morph_bandwidth_;

    // Card 4: Output Bus & Pump
    std::unique_ptr<OpenGlToggleButton> dry_ab_btn_;
    std::unique_ptr<OpenGlToggleButton> bus_role_btn_;
    std::unique_ptr<PumpScopeRenderer> pump_scope_;
    std::unique_ptr<BusTelemetryOverlay> bus_overlay_;
    std::unique_ptr<OpenGlToggleButton> pump_rate_select_btn_;
    std::unique_ptr<SynthSlider> pump_depth_;
    std::unique_ptr<SynthSlider> sc_low_db_;
    std::unique_ptr<SynthSlider> vocal_pocket_db_;
    std::unique_ptr<SynthSlider> sub_mono_hz_;
    std::unique_ptr<SynthSlider> pocket_hpf_hz_;
    std::unique_ptr<SynthSlider> pump_shape_;
    std::unique_ptr<SynthSlider> soft_clip_;
    std::unique_ptr<SynthSlider> output_trim_db_;

    int harmony_mode_ = 0;
    int vocoder_mode_ = 0;
    int stutter_mode_ = 0;
    bool stutter_clean_ = false;
    int morph_source_ = 0;
    int morph_dir_ = 0;
    int morph_res_ = 0;
    int flip_bars_idx_ = 0;
    uint16_t flip_mask_ = 0xFFFFu;
    int pump_rate_ = 0;
    int bus_role_ = 0;
    int key_root_ = 0;
    int key_scale_ = 0;
    int pitch_note_mask_ = 0;
    bool bypassed_ = false;
    bool card1_active_ = false;
    bool card2_active_ = false;
    bool card3_active_ = false;
    int telemetry_frame_div_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NovaFxConsole)
};
