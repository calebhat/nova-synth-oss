/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Semantic Modulation UX & OpenGL 3.2 Engine
 *   - Labeled Destination Pill Chips in source trays (zero nameless pie circles)
 *   - Always-visible color-coded Target Knob Source Micro-Badges ([M1][L1])
 *   - Dual-Layer V2 GPU Modulation Rings (static range arc + 60 FPS live signal dot)
 *   - Interactive SDF Cutout Spotlight Scrim + Batched Cubic Bezier Signal Rays
 *   - Click-to-Arm [MAP] Mode, Right-Click "+ Modulate With...", Live Drag Preview Pill
 *   - Retires 192 redundant ModulationAmountKnob child widgets for <15ms createEditor()
 */

#pragma once

#include "JuceHeader.h"

#include "bezier_ray_renderer.h"
#include "modulation_button.h"
#include "modulation_chip_atlas.h"
#include "modulation_palette.h"
#include "open_gl_color_multi_quad.h"
#include "open_gl_image_component.h"
#include "synth_constants.h"
#include "synth_module.h"
#include "synth_section.h"
#include "synth_slider.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class ModulationMeter;
class ModulationDestination;

class ModulationManager : public SynthSection,
                          public ModulationButton::Listener,
                          public SynthSlider::SliderListener,
                          public SynthSlider::ModulationMapDelegate,
                          public TextEditor::Listener {
  public:
    static constexpr int kIndicesPerMeter = 6;
    static constexpr float kDragImageWidthPercent = 0.018f;
    static constexpr int kMaxVisibleChipsPerSource = 3;

    enum class SpotlightState {
      kIdle,
      kHoverSource,
      kHoverChip,
      kHoverTargetBadge,
      kHoverTargetKnob,
      kMapArmed,
      kDragging,
      kFlashConfirm
    };

    ModulationManager(std::map<std::string, ModulationButton*> modulation_buttons,
                      std::map<std::string, SynthSlider*> sliders,
                      vital::output_map mono_modulations,
                      vital::output_map poly_modulations);
    ~ModulationManager() override;

    // --- Wave 2 Integration Hooks ---
    // Call at the very top of FullInterface::handleEscapeKey(); returns true if it
    // dismissed a popover, [MAP] mode, or active drag (preserving 2-tap Esc window close!).
    bool cancelActiveModMode();
    bool isMapModeArmed() const { return armed_map_source_ != nullptr; }
    bool isPopoverOrEditorActive() const {
      return popover_open_ || (depth_text_editor_ && depth_text_editor_->isVisible());
    }
    void toggleMapModeForSource(const std::string& source_name);
    void setInspectMatrixCallback(std::function<void(int)> callback) {
      inspect_matrix_callback_ = std::move(callback);
    }
    void setSwitchToEffectsCallback(std::function<void()> callback) {
      switch_to_effects_callback_ = std::move(callback);
    }

    // --- Cross-Page Tracking & Navigation API (v2.1) ---
    void onTabChanged(int new_tab);
    void jumpToDestination(const std::string& destination_name, const std::string& source_name = "");
    void jumpToSource(const std::string& source_name);
    void triggerArrivalPulse(const std::string& param_name, const std::string& source_name = "");

    // --- Existing Public API (100% Backwards-Compatible with FullInterface) ---
    void connectModulation(std::string source, std::string destination);
    void removeModulation(std::string source, std::string destination);
    void setModulationValues(std::string source, std::string destination,
                             vital::mono_float amount, bool bipolar, bool stereo, bool bypass);
    void reset() override;
    void initAuxConnections();

    void resized() override;
    void parentHierarchyChanged() override;
    void updateModulationMeterLocations();
    void setModulationAmounts();
    void setVisibleMeterBounds();
    void hideUnusedHoverModulations();

    // JUCE Mouse & Hit-Test Overrides (Zero-Component Hit-Test for Chips, Badges, Popover, Map Banner)
    bool hitTest(int x, int y) override;
    void mouseMove(const MouseEvent& e) override;
    void mouseEnter(const MouseEvent& e) override;
    void mouseExit(const MouseEvent& e) override;
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseDoubleClick(const MouseEvent& e) override;
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) override;

    // TextEditor::Listener (single shared inline numeric depth editor)
    void textEditorReturnKeyPressed(TextEditor& editor) override;
    void textEditorFocusLost(TextEditor& editor) override;
    void textEditorEscapeKeyPressed(TextEditor& editor) override;

    // ModulationButton::Listener
    void modulationDisconnected(vital::ModulationConnection* connection, bool last) override;
    void modulationSelected(ModulationButton* source) override;
    void modulationClicked(ModulationButton* source) override;
    void modulationCleared() override;
    void startModulationMap(ModulationButton* source, const MouseEvent& e) override;
    void modulationDragged(const MouseEvent& e) override;
    void modulationWheelMoved(const MouseEvent& e, const MouseWheelDetails& wheel) override;
    void endModulationMap() override;
    void modulationLostFocus(ModulationButton* source) override;
    void modulationHoverStarted(ModulationButton* source) override;
    void modulationHoverEnded(ModulationButton* source) override;
    void modulationMapToggled(ModulationButton* source) override;
    void modulationJumpRequested(ModulationButton* source, const std::string& destination_name) override;

    // SynthSlider::SliderListener
    void hoverStarted(SynthSlider* slider) override;
    void hoverEnded(SynthSlider* slider) override;
    void menuFinished(SynthSlider* slider) override;
    void modulationsChanged(const std::string& name) override;
    void modulationAmountChanged(SynthSlider* slider) override;
    void modulationRemoved(SynthSlider* slider) override;
    void mouseDown(SynthSlider* slider) override;
    void mouseUp(SynthSlider* slider) override;
    void doubleClick(SynthSlider* slider) override;

    // SynthSlider::ModulationMapDelegate (Mode A [MAP] & Mode B Right-Click Quick Connect)
    bool isModMapArmedForSlider(SynthSlider* slider) const override;
    void mapModeMouseDown(SynthSlider* slider, const MouseEvent& e) override;
    void mapModeMouseDrag(SynthSlider* slider, const MouseEvent& e) override;
    void mapModeMouseUp(SynthSlider* slider, const MouseEvent& e) override;
    void quickConnectModulation(SynthSlider* slider, const std::string& source_name, bool default_bipolar) override;
    void inspectModulationInMatrix(int connection_index) override;
    void openTargetModInspector(SynthSlider* slider) override;
    void jumpToModSource(const std::string& source_name) override;
    void sliderValueDidChange(SynthSlider* slider) override;

    // OpenGL Lifecycle (Pass 1 = renderMeters, Pass 2 = renderOpenGlComponents)
    void initOpenGlComponents(OpenGlWrapper& open_gl) override;
    void renderMeters(OpenGlWrapper& open_gl, bool animate);
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;
    void destroyOpenGlComponents(OpenGlWrapper& open_gl) override;
    void paintBackground(Graphics& g) override { rebuildHitCaches(); }

    bool hasFreeConnection();
    int getModulationIndex(const std::string& source, const std::string& destination);
    vital::ModulationConnection* getConnection(int index);
    vital::ModulationConnection* getConnection(const std::string& source, const std::string& dest);
    float getAuxMultiplier(int index) const;
    void clearModulationSource();

  private:
    struct SliderBinding {
      std::string param_name;
      SynthSlider* slider = nullptr;
      std::unique_ptr<ModulationMeter> meter;
      std::unique_ptr<ModulationDestination> destination;
      Viewport* viewport = nullptr;
    };

    struct TabBadgeHitItem {
      Rectangle<float> bounds;
      int tab_index = -1;
      int count = 0;
      std::string source_name;
      std::string first_dest_name;
    };

    struct ChipHitItem {
      Rectangle<float> bounds;
      Rectangle<float> close_bounds;
      std::string source_name;
      std::string destination_name;
      int connection_index = -1;
      int overflow_count = 0;
      bool is_overflow = false;
      bool is_summary = false;
      bool narrow_mode = false;
      bool is_offpage = false;
      std::string offpage_tag;
    };

    struct BadgeHitItem {
      Rectangle<float> bounds;
      const SynthSlider* slider = nullptr;
      std::string source_name;
      std::string destination_name;
      int connection_index = -1;
      int overflow_count = 0;
      bool is_overflow = false;
    };

    struct PopoverRowItem {
      Rectangle<float> row_bounds;
      Rectangle<float> jump_bounds;
      Rectangle<float> bipolar_bounds;
      Rectangle<float> stereo_bounds;
      Rectangle<float> bypass_bounds;
      Rectangle<float> remove_bounds;
      int connection_index = -1;
      std::string source_name;
      std::string destination_name;
    };

    enum class DragTargetKind {
      kNone,
      kChip,
      kBadge,
      kPopoverRow
    };

    enum ConnectionMenuId {
      kMenuFollowTarget = 1,
      kMenuJumpSource,
      kMenuToggleBipolar,
      kMenuToggleStereo,
      kMenuToggleBypass,
      kMenuInvertPolarity,
      kMenuResetDepth,
      kMenuEnterValue,
      kMenuInspectMatrix,
      kMenuDisconnect
    };

    void registerSliderBinding(const std::string& name, SynthSlider* slider,
                               const vital::Output* mono_total, const vital::Output* poly_total);
    void discoverAdditionalSliders(Component* root);
    void ensureViewportQuads(Viewport* vp, bool rotary);
    const SliderBinding* resolveVisibleBinding(const std::string& param_name) const;
    const SliderBinding* findBindingForSlider(const SynthSlider* slider) const;
    bool isRectVisibleInViewport(Component* comp, Rectangle<float> rect_in_mgr) const;

    int getHeaderTabCount() const;
    int getCurrentActiveTab() const;
    std::string getHeaderTabName(int tab_index) const;
    Rectangle<float> getHeaderTabRect(int tab_index) const;
    int resolveSliderTab(const SynthSlider* slider, const std::string& param_name) const;
    int resolveSourceTab(const std::string& source_name) const;
    void selectHeaderTab(int tab_index);
    void syncHeaderTabBadges(const std::string& active_source, float full_w, float full_h,
                             int& oq, int& overflow_cursor);
    Rectangle<float> getBackBreadcrumbBounds() const;
    bool isBackBreadcrumbActive() const;
    void clearBackBreadcrumb();

    void createModulationMeter(const vital::Output* mono_total, const vital::Output* poly_total,
                               SynthSlider* slider);
    void createModulationDestination(const std::string& name, SynthSlider* slider);
    void rebuildHitCaches();
    void updateButtonConnectionCounts();
    void updateDestinationHighlights(const std::string& source_name);
    void hideDestinationHighlights();

    void openSourcePopover(const std::string& source_name, Rectangle<int> anchor_bounds);
    void openTargetPopover(const std::string& destination_name, Rectangle<int> anchor_bounds);
    void closePopover();
    void rebuildPopoverRows();

    void showConnectionContextMenu(int connection_index, Point<int> pos);
    void showDepthTextEntry(int connection_index, Rectangle<float> anchor_rect);
    void commitDepthTextEntry();
    void toggleConnectionBypass(int connection_index);
    void toggleConnectionBipolar(int connection_index);
    void toggleConnectionStereo(int connection_index);
    void invertConnectionPolarity(int connection_index);
    void triggerConfirmationFlash(int connection_index, int duration_ms = 900);

    // Drag-and-Drop temporary preview helpers
    void clearTemporaryModulation();
    void modulationDraggedToComponent(Component* component, bool bipolar);
    void setTemporaryModulationBipolar(Component* component, bool bipolar);

    // Spotlight & Bezier geometry helpers
    void updateSpotlightAndTiming(float dt_sec);
    void buildChipsAndBadgesPass(float full_w, float full_h);
    void buildSourceMetersPass(float full_w, float full_h);
    void buildSpotlightAndOverlayPass(float full_w, float full_h);
    Point<float> getSourceRayAnchor(const std::string& source_name, Point<float>& out_tangent,
                                    Rectangle<float>* out_source_cutout = nullptr) const;
    bool getTargetRayAnchor(const std::string& destination_name, Point<float> from_source,
                            Point<float>& out_point, Point<float>& out_tangent,
                            Rectangle<float>& out_cutout, float& out_cutout_radius,
                            std::string& out_collapsed_prefix) const;
    Rectangle<float> getMapBannerBounds() const;
    Rectangle<float> getMapDoneButtonBounds() const;

    std::unique_ptr<Component> modulation_destinations_;

    // Source / drag / map-mode state
    ModulationButton* current_source_;
    ModulationButton* current_modulator_;
    ModulationButton* armed_map_source_;
    ModulationDestination* temporarily_set_destination_;
    SynthSlider* temporarily_set_synth_slider_;
    bool temporarily_set_bipolar_;
    Point<int> mouse_drag_start_;
    Point<int> mouse_drag_position_;
    bool modifying_;
    bool dragging_;

    // Mode A direct knob map-drag state
    SynthSlider* map_drag_slider_;
    int map_drag_conn_idx_;
    Point<int> map_drag_last_pos_;
    float map_drag_accum_amount_;
    bool map_drag_created_new_;
    bool map_drag_moved_;

    // Inline chip / badge / popover vertical depth drag state
    DragTargetKind inline_drag_kind_;
    int inline_drag_conn_idx_;
    std::string inline_drag_source_;
    std::string inline_drag_dest_;
    Rectangle<int> inline_drag_anchor_bounds_;
    Point<int> inline_drag_start_screen_;
    Point<int> inline_drag_start_local_;
    Point<int> inline_drag_last_pos_;
    float inline_drag_accum_amount_;
    bool inline_drag_moved_;

    // Cross-page navigation, drag-over-tab, arrival radial pulse & return breadcrumb
    int last_known_tab_;
    int drag_hover_tab_;
    long long drag_hover_tab_start_ms_;
    std::string arrival_param_name_;
    std::string arrival_source_name_;
    long long arrival_start_ms_;
    long long arrival_until_ms_;
    Colour arrival_color_;
    int return_tab_;
    std::string return_tab_label_;
    long long return_breadcrumb_until_ms_;
    bool hovered_back_pill_;
    int hovered_tab_badge_idx_;
    float tab_badge_alpha_;
    bool gl_initialized_;
    bool native_tab_badges_active_;
    std::map<int, std::pair<int, uint32_t>> last_pushed_tab_badges_;
    bool additional_sliders_discovered_;
    vital::output_map mono_modulations_;
    vital::output_map poly_modulations_;

    // Hover & Spotlight controller state
    SpotlightState spotlight_state_;
    std::string hovered_source_name_;
    std::string hovered_overflow_source_;
    std::string hovered_target_name_;
    int hovered_chip_conn_idx_;
    bool hovered_chip_close_x_;
    int hovered_badge_conn_idx_;
    int hovered_popover_row_idx_;
    int flash_conn_idx_;
    long long hover_started_ms_;
    long long flash_until_ms_;
    long long last_frame_ms_;
    float scrim_alpha_;
    float ray_alpha_;
    float pulse_phase_;
    float map_pulse_phase_;

    // Idle power-saver dirty tracking
    int idle_static_frames_;
    uint64_t last_meter_hash_;
    uint64_t last_chip_badge_hash_;
    uint64_t last_visibility_sig_;

    // Popover state (overflow source chips OR multi-source target inspector)
    bool popover_open_;
    bool popover_is_target_mode_;
    std::string popover_key_;
    Rectangle<float> popover_bounds_;
    std::vector<PopoverRowItem> popover_rows_;

    // Flat hit-test caches (zero JUCE child Component overhead!)
    std::vector<ChipHitItem> chip_hits_;
    std::vector<BadgeHitItem> badge_hits_;
    std::vector<TabBadgeHitItem> tab_badge_hits_;

    // Single shared numeric depth editor
    std::unique_ptr<OpenGlTextEditor> depth_text_editor_;
    int editing_depth_conn_idx_;

    // Wave 2 integration callbacks
    std::function<void(int)> inspect_matrix_callback_;
    std::function<void()> switch_to_effects_callback_;

    // Source buttons, sliders, meters, destinations, lock-free readouts
    std::map<std::string, ModulationButton*> modulation_buttons_;
    std::map<std::string, const vital::StatusOutput*> modulation_source_readouts_;
    std::array<const vital::StatusOutput*, vital::kMaxModulationConnections> connection_amount_readouts_;
    std::map<std::string, vital::poly_float> smooth_mod_values_;
    std::map<std::string, bool> active_mod_values_;
    const vital::StatusOutput* num_voices_readout_;

    std::vector<SliderBinding> slider_bindings_;
    std::unordered_map<std::string, std::vector<size_t>> bindings_by_param_;
    std::unordered_map<const SynthSlider*, size_t> binding_by_slider_;

    std::map<std::string, ModulationDestination*> destination_lookup_;
    std::map<std::string, SynthSlider*> slider_model_lookup_;
    std::vector<std::unique_ptr<ModulationDestination>> all_destinations_;
    std::map<std::string, std::unique_ptr<ModulationMeter>> meter_lookup_;
    std::map<int, int> aux_connections_from_to_;
    std::map<int, int> aux_connections_to_from_;

    // OpenGL 3.2 Batched GPU Renderers
    std::map<Viewport*, std::unique_ptr<OpenGlColorMultiQuad>> rotary_meters_;
    std::map<Viewport*, std::unique_ptr<OpenGlColorMultiQuad>> linear_meters_;
    std::map<Viewport*, std::unique_ptr<OpenGlColorMultiQuad>> rotary_destinations_;
    std::map<Viewport*, std::unique_ptr<OpenGlColorMultiQuad>> linear_destinations_;
    std::unique_ptr<OpenGlColorMultiQuad> source_meter_quads_;
    std::unique_ptr<OpenGlColorMultiQuad> chip_badge_quads_;
    std::unique_ptr<ModulationChipAtlas> chip_badge_atlas_;
    std::unique_ptr<OpenGlSpotlightScrim> spotlight_scrim_;
    std::unique_ptr<BezierRayRenderer> bezier_rays_;
    std::unique_ptr<OpenGlColorMultiQuad> arrival_pulse_quads_;
    std::unique_ptr<OpenGlColorMultiQuad> overlay_quads_;
    std::unique_ptr<ModulationChipAtlas> overlay_atlas_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModulationManager)
};
