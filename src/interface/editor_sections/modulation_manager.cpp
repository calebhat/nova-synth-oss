/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Semantic Modulation UX & OpenGL 3.2 Engine.
 */

#include "modulation_manager.h"

#include "fonts.h"
#include "full_interface.h"
#include "modulation_connection_processor.h"
#include "modulation_interface.h"
#include "modulation_label_formatter.h"
#include "modulation_matrix.h"
#include "modulation_meter.h"
#include "modulation_palette.h"
#include "nova_type.h"
#include "shaders.h"
#include "skin.h"
#include "synth_gui_interface.h"
#include "synthesis_interface.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace mod_mgr_detail {

  constexpr float kDefaultModulationRatio = 0.25f;
  constexpr float kModSmoothDecay = 0.25f;
  constexpr float kFineDragMult = 0.14f;
  constexpr float kDepthDragPixels = 220.0f;
  constexpr long long kHoverSourceDwellMs = 95;
  constexpr long long kHoverChipDwellMs = 55;
  constexpr long long kHoverBadgeDwellMs = 35;
  constexpr long long kHoverTargetKnobDwellMs = 140;
  constexpr long long kDragTabSwitchDwellMs = 260;
  constexpr long long kArrivalPulseMs = 1150;
  constexpr long long kBackBreadcrumbMs = 6500;
  constexpr float kClickDragThresholdPx = 3.5f;

  // --- SFINAE bridges to optional FullInterface hooks (compile-safe before/after @ui-selects-layout lands) ---
  template <typename T>
  auto fiGetNumTabsImpl(const T* fi, int) -> decltype(fi->getNumTabs(), int()) {
    return fi ? fi->getNumTabs() : -1;
  }
  template <typename T>
  int fiGetNumTabsImpl(const T*, long) { return -1; }

  template <typename T>
  auto fiGetTabNameImpl(const T* fi, int tab, int) -> decltype(fi->getTabName(tab), String()) {
    return fi ? fi->getTabName(tab) : String();
  }
  template <typename T>
  String fiGetTabNameImpl(const T*, int, long) { return String(); }

  template <typename T>
  auto fiGetHeaderTabBoundsImpl(const T* fi, int tab, int) -> decltype(fi->getHeaderTabBounds(tab), Rectangle<int>()) {
    return fi ? fi->getHeaderTabBounds(tab) : Rectangle<int>();
  }
  template <typename T>
  Rectangle<int> fiGetHeaderTabBoundsImpl(const T*, int, long) { return Rectangle<int>(); }

  template <typename T>
  auto fiResolveTabForCompImpl(const T* fi, const Component* comp, int) -> decltype(fi->resolveTabForComponent(comp), int()) {
    return fi ? fi->resolveTabForComponent(comp) : -99;
  }
  template <typename T>
  int fiResolveTabForCompImpl(const T*, const Component*, long) { return -99; }

  template <typename T>
  auto fiSetTabModBadgeImpl(T* fi, int tab, int count, Colour accent, int)
      -> decltype(fi->setTabModBadge(tab, count, accent), bool()) {
    if (fi) {
      fi->setTabModBadge(tab, count, accent);
      return true;
    }
    return false;
  }
  template <typename T>
  bool fiSetTabModBadgeImpl(T*, int, int, Colour, long) { return false; }

  template <typename T>
  auto fiClearTabModBadgesImpl(T* fi, int) -> decltype(fi->clearTabModBadges(), bool()) {
    if (fi) {
      fi->clearTabModBadges();
      return true;
    }
    return false;
  }
  template <typename T>
  bool fiClearTabModBadgesImpl(T*, long) { return false; }

  template <typename T>
  auto fiNavigateToModTargetImpl(T* fi, const std::string& param, int)
      -> decltype(fi->navigateToModTarget(param), bool()) {
    return fi ? fi->navigateToModTarget(param) : false;
  }
  template <typename T>
  bool fiNavigateToModTargetImpl(T*, const std::string&, long) { return false; }

  template <typename T>
  auto fiNavigateToModSourceImpl(T* fi, const std::string& src, int)
      -> decltype(fi->navigateToModSource(src), bool()) {
    return fi ? fi->navigateToModSource(src) : false;
  }
  template <typename T>
  bool fiNavigateToModSourceImpl(T*, const std::string&, long) { return false; }

  Slider* findHeaderTabSlider(const Component* root) {
    if (root == nullptr)
      return nullptr;
    for (int i = 0; i < root->getNumChildComponents(); ++i) {
      Component* child = root->getChildComponent(i);
      if (child && child->getName() == "header_section") {
        for (int j = 0; j < child->getNumChildComponents(); ++j) {
          Component* hc = child->getChildComponent(j);
          if (hc && hc->getName() == "tab_selector")
            return dynamic_cast<Slider*>(hc);
        }
      }
    }
    return nullptr;
  }

  ModulationInterface* findModulationInterface(Component* root) {
    if (root == nullptr)
      return nullptr;
    for (int i = 0; i < root->getNumChildComponents(); ++i) {
      if (auto* mi = dynamic_cast<ModulationInterface*>(root->getChildComponent(i)))
        return mi;
    }
    return nullptr;
  }

  SynthesisInterface* findSynthesisInterface(Component* root) {
    if (root == nullptr)
      return nullptr;
    for (int i = 0; i < root->getNumChildComponents(); ++i) {
      if (auto* si = dynamic_cast<SynthesisInterface*>(root->getChildComponent(i)))
        return si;
    }
    return nullptr;
  }

  EffectsInterface* findEffectsInterface(Component* root) {
    if (root == nullptr)
      return nullptr;
    for (int i = 0; i < root->getNumChildComponents(); ++i) {
      if (auto* ei = dynamic_cast<EffectsInterface*>(root->getChildComponent(i)))
        return ei;
    }
    return nullptr;
  }

  int synthModuleIndexForParam(const std::string& param_name) {
    if (param_name.rfind("osc_1_", 0) == 0) return SynthesisInterface::kOsc1;
    if (param_name.rfind("osc_2_", 0) == 0) return SynthesisInterface::kOsc2;
    if (param_name.rfind("osc_3_", 0) == 0) return SynthesisInterface::kOsc3;
    if (param_name.rfind("sample_", 0) == 0) return SynthesisInterface::kSample;
    if (param_name.rfind("filter_1_", 0) == 0) return SynthesisInterface::kFilter1;
    if (param_name.rfind("filter_2_", 0) == 0) return SynthesisInterface::kFilter2;
    return -1;
  }

  std::string defaultTabDisplayName(int tab_index) {
    switch (tab_index) {
      case 0: return "PLAY";
#if NOVA_FX_PLUGIN
      case 1: return "VOCAL";
#else
      case 1: return "SYNTH";
#endif
      case 2: return "FX CHAIN";
      case 3: return "MOD";
      case 4: return "SETUP";
      default: return "TAB " + std::to_string(tab_index + 1);
    }
  }

  std::string shortTabCode(int tab_index) {
    switch (tab_index) {
      case 0: return "PLY";
#if NOVA_FX_PLUGIN
      case 1: return "VOX";
#else
      case 1: return "SYN";
#endif
      case 2: return "FX";
      case 3: return "MOD";
      case 4: return "SET";
      default: return "T" + std::to_string(tab_index + 1);
    }
  }

  bool isVisibleInHierarchy(Component* component) {
    if (component == nullptr || component->getParentComponent() == nullptr)
      return true;
    return component->isVisible() && isVisibleInHierarchy(component->getParentComponent());
  }

  float quantizeHashFloat(float v) {
    return std::round(v * 1000.0f);
  }

  uint64_t mixHash(uint64_t h, float v) {
    int32_t q = static_cast<int32_t>(quantizeHashFloat(v));
    h ^= static_cast<uint64_t>(static_cast<uint32_t>(q)) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
  }

  Point<float> safeUnit(Point<float> v, Point<float> fallback) {
    float len = std::hypot(v.x, v.y);
    return (len > 1e-4f) ? Point<float>(v.x / len, v.y / len) : fallback;
  }

  void computeStaticBounds(float base_norm, float amount, bool bipolar, float& out_min, float& out_max) {
    if (bipolar) {
      float half = std::fabs(amount) * 0.5f;
      out_min = std::clamp(base_norm - half, 0.0f, 1.0f);
      out_max = std::clamp(base_norm + half, 0.0f, 1.0f);
    }
    else {
      out_min = std::clamp(std::min(base_norm, base_norm + amount), 0.0f, 1.0f);
      out_max = std::clamp(std::max(base_norm, base_norm + amount), 0.0f, 1.0f);
    }
  }

  void computeChipFill(float amount, bool bipolar, float& out_min, float& out_max) {
    float a = std::clamp(amount, -1.0f, 1.0f);
    if (bipolar) {
      float half = std::fabs(a) * 0.5f;
      out_min = 0.5f - half;
      out_max = 0.5f + half;
    }
    else if (a >= 0.0f) {
      out_min = 0.0f;
      out_max = a;
    }
    else {
      out_min = 1.0f + a;
      out_max = 1.0f;
    }
  }

  std::string formatSourceTitle(SynthBase* synth, const std::string& source_name) {
    std::string code = ModulationPalette::getShortCode(source_name);
    if (synth && source_name.rfind("macro_control_", 0) == 0) {
      int idx = std::atoi(source_name.c_str() + 14) - 1;
      if (idx >= 0 && idx < vital::kNumTotalMacros) {
        std::string mname = NovaType::ascii(synth->getMacroName(idx)).toStdString();
        if (!mname.empty())
          return code + ": " + mname;
      }
    }
    return code + ": " + NovaType::ascii(ModulationMatrix::getUiSourceDisplayName(source_name)).toStdString();
  }

} // namespace mod_mgr_detail

class ModulationDestination : public Component {
  public:
    explicit ModulationDestination(SynthSlider* source)
        : destination_slider_(source),
          margin_(0),
          index_(0),
          size_multiple_(1.0f),
          active_(false),
          rectangle_(false),
          rotary_(true) {
      setName(source->getName());
    }
    ModulationDestination() = delete;
    ~ModulationDestination() override = default;

    SynthSlider* getDestinationSlider() const { return destination_slider_; }
    void setActive(bool active) { active_ = active; }
    void setSizeMultiple(float multiple) { size_multiple_ = multiple; }
    void setRectangle(bool rectangle) { rectangle_ = rectangle; }
    void setRotary(bool rotary) { rotary_ = rotary; }
    void setMargin(int margin) { margin_ = margin; }
    void setIndex(int index) { index_ = index; }

    bool hasExtraModulationTarget() const { return destination_slider_->getExtraModulationTarget() != nullptr; }
    bool isRotary() const { return !rectangle_ && rotary_; }
    bool isActive() const { return active_; }
    int getIndex() const { return index_; }

    Rectangle<float> getFillBounds() const {
      static constexpr float kBufferPercent = 0.4f;
      float width = static_cast<float>(getWidth());
      float height = static_cast<float>(getHeight());

      if (!rectangle_ && rotary_) {
        float offset = destination_slider_->findValue(Skin::kKnobOffset);
        float rotary_width = size_multiple_ * destination_slider_->findValue(Skin::kKnobModMeterArcSize);
        if (rotary_width <= 4.0f)
          rotary_width = std::min(width, height) * 0.8f;
        float x = (width - rotary_width) * 0.5f;
        float y = offset + (height - rotary_width) * 0.5f;
        return Rectangle<float>(x, y, rotary_width, rotary_width);
      }

      if (rectangle_)
        return getLocalBounds().toFloat();

      if (destination_slider_->getSliderStyle() == Slider::LinearBar) {
        float y = height * 0.5f * (1.0f - SynthSlider::kLinearWidthPercent);
        float glow_h = height * SynthSlider::kLinearWidthPercent;
        y -= 2.0f * glow_h * kBufferPercent;
        glow_h += 4.0f * kBufferPercent * glow_h;
        return Rectangle<float>(static_cast<float>(margin_), y, width - 2.0f * margin_, glow_h);
      }

      float x = width * 0.5f * (1.0f - SynthSlider::kLinearWidthPercent);
      float glow_w = width * SynthSlider::kLinearWidthPercent;
      x -= 2.0f * glow_w * kBufferPercent;
      glow_w += 4.0f * kBufferPercent * glow_w;
      return Rectangle<float>(x, static_cast<float>(margin_), glow_w, height - 2.0f * margin_);
    }

  private:
    SynthSlider* destination_slider_;
    int margin_;
    int index_;
    float size_multiple_;
    bool active_;
    bool rectangle_;
    bool rotary_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModulationDestination)
};

// ============================================================================
// Construction & Lifecycle
// ============================================================================

ModulationManager::ModulationManager(
    std::map<std::string, ModulationButton*> modulation_buttons,
    std::map<std::string, SynthSlider*> sliders,
    vital::output_map mono_modulations,
    vital::output_map poly_modulations)
    : SynthSection("modulation_manager"),
      current_source_(nullptr),
      current_modulator_(nullptr),
      armed_map_source_(nullptr),
      temporarily_set_destination_(nullptr),
      temporarily_set_synth_slider_(nullptr),
      temporarily_set_bipolar_(false),
      modifying_(false),
      dragging_(false),
      map_drag_slider_(nullptr),
      map_drag_conn_idx_(-1),
      map_drag_accum_amount_(0.0f),
      map_drag_created_new_(false),
      map_drag_moved_(false),
      inline_drag_kind_(DragTargetKind::kNone),
      inline_drag_conn_idx_(-1),
      inline_drag_accum_amount_(0.0f),
      inline_drag_moved_(false),
      last_known_tab_(-1),
      drag_hover_tab_(-1),
      drag_hover_tab_start_ms_(0),
      arrival_start_ms_(0),
      arrival_until_ms_(0),
      arrival_color_(Colour(0xff33c2ff)),
      return_tab_(-1),
      return_breadcrumb_until_ms_(0),
      hovered_back_pill_(false),
      hovered_tab_badge_idx_(-1),
      tab_badge_alpha_(0.0f),
      gl_initialized_(false),
      native_tab_badges_active_(false),
      additional_sliders_discovered_(false),
      mono_modulations_(std::move(mono_modulations)),
      poly_modulations_(std::move(poly_modulations)),
      spotlight_state_(SpotlightState::kIdle),
      hovered_chip_conn_idx_(-1),
      hovered_chip_close_x_(false),
      hovered_badge_conn_idx_(-1),
      hovered_popover_row_idx_(-1),
      flash_conn_idx_(-1),
      hover_started_ms_(0),
      flash_until_ms_(0),
      last_frame_ms_(Time::currentTimeMillis()),
      scrim_alpha_(0.0f),
      ray_alpha_(0.0f),
      pulse_phase_(0.0f),
      map_pulse_phase_(0.0f),
      idle_static_frames_(0),
      last_meter_hash_(0),
      last_chip_badge_hash_(0),
      last_visibility_sig_(0),
      popover_open_(false),
      popover_is_target_mode_(false),
      editing_depth_conn_idx_(-1),
      connection_amount_readouts_{},
      num_voices_readout_(nullptr) {
  setSkinOverride(Skin::kModulationDragDrop);
  setInterceptsMouseClicks(false, true);

  modulation_buttons_ = std::move(modulation_buttons);
  for (auto& kv : modulation_buttons_)
    kv.second->addListener(this);

  modulation_destinations_ = std::make_unique<Component>();
  modulation_destinations_->setInterceptsMouseClicks(false, true);
  addChildComponent(modulation_destinations_.get());

  slider_model_lookup_ = std::move(sliders);
  for (auto& kv : slider_model_lookup_) {
    const std::string& name = kv.first;
    auto mono_it = mono_modulations_.find(name);
    if (mono_it == mono_modulations_.end() || mono_it->second == nullptr)
      continue;

    auto poly_it = poly_modulations_.find(name);
    const vital::Output* poly_total = (poly_it != poly_modulations_.end()) ? poly_it->second : nullptr;
    registerSliderBinding(name, kv.second, mono_it->second, poly_total);
  }

  // Batched Z3..Z6 GPU Renderers
  source_meter_quads_ = std::make_unique<OpenGlColorMultiQuad>(
      std::max(32, static_cast<int>(modulation_buttons_.size())), Shaders::kModulationChipFragment);
  source_meter_quads_->setTargetComponent(this);

  chip_badge_quads_ = std::make_unique<OpenGlColorMultiQuad>(192, Shaders::kModulationChipFragment);
  chip_badge_quads_->setTargetComponent(this);

  chip_badge_atlas_ = std::make_unique<ModulationChipAtlas>();
  chip_badge_atlas_->setTargetComponent(this);

  spotlight_scrim_ = std::make_unique<OpenGlSpotlightScrim>();
  spotlight_scrim_->setTargetComponent(this);

  bezier_rays_ = std::make_unique<BezierRayRenderer>();
  bezier_rays_->setTargetComponent(this);

  arrival_pulse_quads_ = std::make_unique<OpenGlColorMultiQuad>(4, Shaders::kRotaryModulationV2Fragment);
  arrival_pulse_quads_->setTargetComponent(this);
  arrival_pulse_quads_->setMaxArc(vital::kPi);
  arrival_pulse_quads_->setThickness(3.2f);
  arrival_pulse_quads_->setNumQuads(0);

  overlay_quads_ = std::make_unique<OpenGlColorMultiQuad>(128, Shaders::kModulationChipFragment);
  overlay_quads_->setTargetComponent(this);

  overlay_atlas_ = std::make_unique<ModulationChipAtlas>();
  overlay_atlas_->setTargetComponent(this);

  // Single shared inline numeric depth entry (replaces 192 per-knob text editors!)
  depth_text_editor_ = std::make_unique<OpenGlTextEditor>("mod_depth_entry");
  depth_text_editor_->setMonospace();
  depth_text_editor_->setMultiLine(false);
  depth_text_editor_->setScrollToShowCursor(false);
  depth_text_editor_->addListener(this);
  depth_text_editor_->setSelectAllWhenFocused(true);
  depth_text_editor_->setJustification(Justification::centred);
  depth_text_editor_->setAlwaysOnTop(true);
  addChildComponent(depth_text_editor_.get());
  addOpenGlComponent(depth_text_editor_->getImageComponent());
}

ModulationManager::~ModulationManager() {
  for (auto& b : slider_bindings_) {
    if (b.slider)
      b.slider->setModulationMapDelegate(nullptr);
  }
}

void ModulationManager::ensureViewportQuads(Viewport* vp, bool rotary) {
  if (rotary) {
    if (rotary_meters_.count(vp) == 0) {
      auto meters = std::make_unique<OpenGlColorMultiQuad>(vital::kMaxModulationConnections * 2,
                                                           Shaders::kRotaryModulationV2Fragment);
      meters->setTargetComponent(this);
      meters->setScissorComponent(vp);
      meters->setMaxArc(SynthSlider::kRotaryAngle);
      rotary_meters_[vp] = std::move(meters);

      auto dests = std::make_unique<OpenGlColorMultiQuad>(256, Shaders::kRotaryModulationV2Fragment);
      dests->setTargetComponent(this);
      dests->setScissorComponent(vp);
      dests->setMaxArc(SynthSlider::kRotaryAngle);
      dests->setAlpha(0.0f);
      rotary_destinations_[vp] = std::move(dests);
    }
  }
  else {
    if (linear_meters_.count(vp) == 0) {
      auto meters = std::make_unique<OpenGlColorMultiQuad>(vital::kMaxModulationConnections * 2,
                                                           Shaders::kLinearModulationV2Fragment);
      meters->setTargetComponent(this);
      meters->setScissorComponent(vp);
      linear_meters_[vp] = std::move(meters);

      auto dests = std::make_unique<OpenGlColorMultiQuad>(128, Shaders::kModulationChipFragment);
      dests->setTargetComponent(this);
      dests->setScissorComponent(vp);
      dests->setAlpha(0.0f);
      linear_destinations_[vp] = std::move(dests);
    }
  }
}

void ModulationManager::registerSliderBinding(const std::string& name, SynthSlider* slider,
                                              const vital::Output* mono_total,
                                              const vital::Output* poly_total) {
  if (slider == nullptr || mono_total == nullptr)
    return;
  if (binding_by_slider_.count(slider) > 0)
    return;

  bool rotary = slider->isRotary() && !slider->isTextOrCurve();
  Viewport* vp = slider->findParentComponentOfClass<Viewport>();
  ensureViewportQuads(vp, rotary);

  SliderBinding binding;
  binding.param_name = name;
  binding.slider = slider;
  binding.viewport = vp;

  binding.meter = std::make_unique<ModulationMeter>(mono_total, poly_total, slider);
  addChildComponent(binding.meter.get());
  binding.meter->setName(name);
  binding.meter->setBounds(getLocalArea(slider, slider->getLocalBounds()));

  binding.destination = std::make_unique<ModulationDestination>(slider);
  modulation_destinations_->addAndMakeVisible(binding.destination.get());
  binding.destination->setRectangle(slider->isTextOrCurve());
  binding.destination->setRotary(slider->isRotary());
  binding.destination->setSizeMultiple(slider->getKnobSizeScale());

  size_t idx = slider_bindings_.size();
  slider_bindings_.push_back(std::move(binding));
  bindings_by_param_[name].push_back(idx);
  binding_by_slider_[slider] = idx;

  if (slider_model_lookup_.count(name) == 0)
    slider_model_lookup_[name] = slider;
  if (destination_lookup_.count(name) == 0)
    destination_lookup_[name] = slider_bindings_[idx].destination.get();

  slider->addSliderListener(this);
  slider->setModulationMapDelegate(this);
}

void ModulationManager::discoverAdditionalSliders(Component* root) {
  if (root == nullptr || root == this)
    return;
  if (auto* slider = dynamic_cast<SynthSlider*>(root)) {
    std::string name = slider->getName().toStdString();
    auto mono_it = mono_modulations_.find(name);
    if (mono_it != mono_modulations_.end() && mono_it->second != nullptr) {
      auto poly_it = poly_modulations_.find(name);
      const vital::Output* poly_total = (poly_it != poly_modulations_.end()) ? poly_it->second : nullptr;
      registerSliderBinding(name, slider, mono_it->second, poly_total);
    }
  }
  for (int i = 0; i < root->getNumChildComponents(); ++i)
    discoverAdditionalSliders(root->getChildComponent(i));
}

const ModulationManager::SliderBinding* ModulationManager::resolveVisibleBinding(const std::string& param_name) const {
  auto it = bindings_by_param_.find(param_name);
  if (it == bindings_by_param_.end() || it->second.empty())
    return nullptr;

  const SliderBinding* first_visible = nullptr;
  for (size_t idx : it->second) {
    const SliderBinding& b = slider_bindings_[idx];
    if (b.slider && mod_mgr_detail::isVisibleInHierarchy(b.slider)) {
      Rectangle<float> sb = getLocalArea(b.slider, b.slider->getLocalBounds()).toFloat();
      if (isRectVisibleInViewport(b.slider, sb))
        return &b;
      if (first_visible == nullptr)
        first_visible = &b;
    }
  }
  if (first_visible != nullptr)
    return first_visible;
  return &slider_bindings_[it->second.front()];
}

const ModulationManager::SliderBinding* ModulationManager::findBindingForSlider(const SynthSlider* slider) const {
  if (slider == nullptr)
    return nullptr;
  auto it = binding_by_slider_.find(slider);
  if (it == binding_by_slider_.end())
    return nullptr;
  return &slider_bindings_[it->second];
}

bool ModulationManager::isRectVisibleInViewport(Component* comp, Rectangle<float> rect_in_mgr) const {
  if (comp == nullptr)
    return false;
  Viewport* vp = comp->findParentComponentOfClass<Viewport>();
  if (vp == nullptr)
    return true;
  if (!mod_mgr_detail::isVisibleInHierarchy(vp))
    return false;
  Rectangle<float> vp_rect = getLocalArea(vp, vp->getLocalBounds()).toFloat();
  if (vp_rect.isEmpty())
    return false;
  return vp_rect.contains(rect_in_mgr.getCentre());
}

void ModulationManager::createModulationMeter(const vital::Output* mono_total,
                                              const vital::Output* poly_total,
                                              SynthSlider* slider) {
  (void)mono_total;
  (void)poly_total;
  (void)slider;
}

void ModulationManager::createModulationDestination(const std::string& name, SynthSlider* slider) {
  (void)name;
  (void)slider;
}

void ModulationManager::parentHierarchyChanged() {
  SynthSection::parentHierarchyChanged();

  // Discover duplicate-name SynthSlider views across NOVASynthFX Console, FX Chain & persistent Bottom Bus Dock!
  if (!additional_sliders_discovered_ && getParentComponent() != nullptr) {
    additional_sliders_discovered_ = true;
    discoverAdditionalSliders(getParentComponent());
  }

  if (!modulation_source_readouts_.empty())
    return;

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  SynthBase* synth = parent->getSynth();
  for (auto& kv : modulation_buttons_) {
    modulation_source_readouts_[kv.first] = synth->getStatusOutput(kv.first);
    smooth_mod_values_[kv.first] = 0.0f;
    active_mod_values_[kv.first] = false;
  }

  for (int i = 0; i < vital::kMaxModulationConnections; ++i)
    connection_amount_readouts_[i] = synth->getStatusOutput("modulation_amount_" + std::to_string(i + 1));

  num_voices_readout_ = synth->getStatusOutput("num_voices");
}

void ModulationManager::resized() {
  float meter_thickness = std::max(2.2f, findValue(Skin::kKnobModMeterArcThickness) * 0.85f);
  for (auto& kv : rotary_meters_)
    kv.second->setThickness(meter_thickness);
  for (auto& kv : linear_meters_)
    kv.second->setThickness(std::max(2.6f, meter_thickness));

  modulation_destinations_->setBounds(getLocalBounds());
  updateModulationMeterLocations();
  SynthSection::resized();

  if (armed_map_source_ != nullptr)
    updateDestinationHighlights(armed_map_source_->getName().toStdString());
  else if (dragging_ && current_source_ != nullptr)
    updateDestinationHighlights(current_source_->getName().toStdString());

  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::updateModulationMeterLocations() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  for (auto& b : slider_bindings_) {
    if (b.slider && b.meter)
      b.meter->setBounds(getLocalArea(b.slider, b.slider->getModulationMeterBounds()));

    if (parent && b.meter) {
      int num_mods = parent->getSynth()->getNumModulations(b.param_name);
      b.meter->setModulated(num_mods > 0);
      b.meter->setVisible(num_mods > 0);
    }
  }
}

void ModulationManager::setVisibleMeterBounds() {
  for (auto& b : slider_bindings_) {
    if (b.slider && b.meter && b.slider->isShowing())
      b.meter->setBounds(getLocalArea(b.slider, b.slider->getModulationMeterBounds()));
  }
  if (armed_map_source_ != nullptr)
    updateDestinationHighlights(armed_map_source_->getName().toStdString());
  else if (dragging_ && current_source_ != nullptr)
    updateDestinationHighlights(current_source_->getName().toStdString());
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::hideUnusedHoverModulations() {
  hovered_chip_conn_idx_ = -1;
  hovered_badge_conn_idx_ = -1;
  hovered_chip_close_x_ = false;
  hovered_tab_badge_idx_ = -1;
}

void ModulationManager::reset() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || modifying_)
    return;

  for (auto& b : slider_bindings_) {
    if (b.meter) {
      int num_mods = parent->getSynth()->getNumModulations(b.param_name);
      b.meter->setModulated(num_mods > 0);
      b.meter->setVisible(num_mods > 0);
    }
  }

  initAuxConnections();
  setModulationAmounts();
  if (getWidth() > 0)
    rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::setModulationAmounts() {
  if (modifying_)
    return;
  updateButtonConnectionCounts();
  if (getWidth() > 0)
    rebuildHitCaches();
  if (popover_open_)
    rebuildPopoverRows();
  idle_static_frames_ = 0;
}

void ModulationManager::initAuxConnections() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  aux_connections_from_to_.clear();
  aux_connections_to_from_.clear();

  vital::ModulationConnectionBank& bank = parent->getSynth()->getModulationBank();
  for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
    vital::ModulationConnection* conn = bank.atIndex(i);
    if (conn == nullptr || conn->destination_name.rfind("modulation_", 0) != 0)
      continue;
    int dest_slot = std::atoi(conn->destination_name.c_str() + 11) - 1;
    int src_slot = conn->modulation_processor->index();
    if (dest_slot >= 0 && dest_slot < vital::kMaxModulationConnections && dest_slot != src_slot) {
      aux_connections_from_to_[src_slot] = dest_slot;
      aux_connections_to_from_[dest_slot] = src_slot;
    }
  }
}

float ModulationManager::getAuxMultiplier(int index) const {
  float mult = 1.0f;
  int cur = index;
  int guard = 0;
  while (aux_connections_to_from_.count(cur) && guard++ < 8) {
    cur = aux_connections_to_from_.at(cur);
    mult *= 0.5f;
  }
  return mult;
}

bool ModulationManager::hasFreeConnection() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return false;
  vital::ModulationConnectionBank& bank = parent->getSynth()->getModulationBank();
  for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
    vital::ModulationConnection* conn = bank.atIndex(i);
    if (conn->source_name.empty() && conn->destination_name.empty())
      return true;
  }
  return false;
}

int ModulationManager::getModulationIndex(const std::string& source, const std::string& destination) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return -1;
  std::vector<vital::ModulationConnection*> conns = parent->getSynth()->getDestinationConnections(destination);
  for (vital::ModulationConnection* conn : conns) {
    if (conn->source_name == source)
      return conn->modulation_processor->index();
  }
  return -1;
}

vital::ModulationConnection* ModulationManager::getConnection(int index) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || index < 0 || index >= vital::kMaxModulationConnections)
    return nullptr;
  return parent->getSynth()->getModulationBank().atIndex(index);
}

vital::ModulationConnection* ModulationManager::getConnection(const std::string& source, const std::string& dest) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return nullptr;
  std::vector<vital::ModulationConnection*> conns = parent->getSynth()->getSourceConnections(source);
  for (vital::ModulationConnection* conn : conns) {
    if (conn->destination_name == dest)
      return conn;
  }
  return nullptr;
}

void ModulationManager::connectModulation(std::string source, std::string destination) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || source.empty() || destination.empty())
    return;
  modifying_ = true;
  parent->connectModulation(source, destination);
  modifying_ = false;
  updateButtonConnectionCounts();
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::removeModulation(std::string source, std::string destination) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || source.empty() || destination.empty())
    return;

  vital::ModulationConnection* conn = getConnection(source, destination);
  if (conn == nullptr) {
    rebuildHitCaches();
    return;
  }

  modifying_ = true;
  parent->disconnectModulation(source, destination);
  modulationsChanged(destination);
  modifying_ = false;
  updateButtonConnectionCounts();
  rebuildHitCaches();
  if (popover_open_)
    rebuildPopoverRows();
  idle_static_frames_ = 0;
}

void ModulationManager::setModulationValues(std::string source, std::string destination,
                                            vital::mono_float amount, bool bipolar, bool stereo, bool bypass) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || source.empty() || destination.empty())
    return;

  modifying_ = true;
  parent->setModulationValues(source, destination, std::clamp(amount, -1.0f, 1.0f), bipolar, stereo, bypass);
  int idx = getModulationIndex(source, destination);
  if (idx >= 0)
    parent->notifyModulationValueChanged(idx);
  modifying_ = false;
  idle_static_frames_ = 0;
}

// ============================================================================
// Wave 2 Escape / Mode Control Hooks
// ============================================================================

bool ModulationManager::cancelActiveModMode() {
  if (depth_text_editor_ && depth_text_editor_->isVisible()) {
    depth_text_editor_->setVisible(false);
    editing_depth_conn_idx_ = -1;
    return true;
  }
  if (popover_open_) {
    closePopover();
    return true;
  }
  if (dragging_) {
    clearTemporaryModulation();
    endModulationMap();
    return true;
  }
  if (armed_map_source_ != nullptr) {
    armed_map_source_->setMapArmed(false);
    armed_map_source_ = nullptr;
    hideDestinationHighlights();
    spotlight_state_ = SpotlightState::kIdle;
    idle_static_frames_ = 0;
    return true;
  }
  if (isBackBreadcrumbActive()) {
    clearBackBreadcrumb();
    return true;
  }
  return false;
}

// ============================================================================
// Cross-Page Tab Discovery, Navigation, Arrival Radial Pulse & Back Breadcrumb
// ============================================================================

int ModulationManager::getHeaderTabCount() const {
  if (auto* fi = findParentComponentOfClass<FullInterface>()) {
    int n = mod_mgr_detail::fiGetNumTabsImpl(fi, 0);
    if (n > 0)
      return n;
  }
  if (Slider* ts = mod_mgr_detail::findHeaderTabSlider(getParentComponent())) {
    int n = static_cast<int>(std::round(ts->getMaximum() - ts->getMinimum())) + 1;
    if (n > 0)
      return n;
  }
  return 5;
}

int ModulationManager::getCurrentActiveTab() const {
  if (Slider* ts = mod_mgr_detail::findHeaderTabSlider(getParentComponent()))
    return static_cast<int>(std::round(ts->getValue()));
  return 1;
}

std::string ModulationManager::getHeaderTabName(int tab_index) const {
  if (auto* fi = findParentComponentOfClass<FullInterface>()) {
    String s = mod_mgr_detail::fiGetTabNameImpl(fi, tab_index, 0);
    if (s.isNotEmpty())
      return NovaType::ascii(s).toUpperCase().toStdString();
  }
  return mod_mgr_detail::defaultTabDisplayName(tab_index);
}

Rectangle<float> ModulationManager::getHeaderTabRect(int tab_index) const {
  int num_tabs = std::max(1, getHeaderTabCount());
  if (tab_index < 0 || tab_index >= num_tabs)
    return Rectangle<float>();

  if (auto* fi = findParentComponentOfClass<FullInterface>()) {
    Rectangle<int> r = mod_mgr_detail::fiGetHeaderTabBoundsImpl(fi, tab_index, 0);
    if (!r.isEmpty())
      return getLocalArea(fi, r).toFloat();
  }

  if (Slider* ts = mod_mgr_detail::findHeaderTabSlider(getParentComponent())) {
    if (ts->isVisible() && ts->getWidth() > 20) {
      Rectangle<float> tabs = getLocalArea(ts, ts->getLocalBounds()).toFloat();
      float tab_w = tabs.getWidth() / static_cast<float>(num_tabs);
      return Rectangle<float>(tabs.getX() + tab_w * static_cast<float>(tab_index),
                              tabs.getY(), tab_w, tabs.getHeight());
    }
  }
  return Rectangle<float>();
}

int ModulationManager::resolveSliderTab(const SynthSlider* slider, const std::string& param_name) const {
  if (slider != nullptr) {
    if (auto* fi = findParentComponentOfClass<FullInterface>()) {
      int resolved = mod_mgr_detail::fiResolveTabForCompImpl(fi, slider, 0);
      if (resolved != -99)
        return resolved;
    }

    // Walk component hierarchy to find exact owning tab page (adapts automatically to Synth & FX Rack!)
    const Component* p = slider;
    while (p != nullptr && p != getParentComponent()) {
      String n = p->getName();
      if (n == "NOVA BUS" || n == "extra_mod_section" || n == "MACRO" || n == "BEND" || n == "VOLUME")
        return -1; // Persistent bottom dock / header
      if (n == "perform_section" || n == "PERFORM")
        return 0;
      if (n == "synthesis" || n == "nova_fx_console" || n == "NOVA FX CONSOLE" ||
          n.startsWithIgnoreCase("nova_fx_console"))
        return 1;
      if (n == "effects")
        return 2;
      if (n == "MODULATION MATRIX")
        return 3;
      if (n == "modulation") {
#if NOVA_FX_PLUGIN
        return 3;
#else
        // Right modulation rail is visible on Tabs 1..3 in Synth!
        int cur = getCurrentActiveTab();
        return (cur >= 1 && cur <= 3) ? cur : 1;
#endif
      }
      if (n == "master_controls" || n == "ADVANCED" || n == "MASTER CONTROLS")
        return 4;
      p = p->getParentComponent();
    }
  }

  // Fallback to semantic label formatter
  FormattedChipLabel lbl = ModulationLabelFormatter::formatChipLabel(param_name);
  if (lbl.page == ModTargetPage::kPersistentDock)
    return -1;
  return static_cast<int>(lbl.page);
}

int ModulationManager::resolveSourceTab(const std::string& source_name) const {
  auto it = modulation_buttons_.find(source_name);
  if (it != modulation_buttons_.end() && it->second != nullptr) {
    if (mod_mgr_detail::isVisibleInHierarchy(it->second))
      return getCurrentActiveTab();
    const Component* p = it->second;
    while (p != nullptr && p != getParentComponent()) {
      String n = p->getName();
      if (n == "extra_mod_section" || n == "MACRO")
        return -1;
      if (n == "modulation") {
#if NOVA_FX_PLUGIN
        return 3;
#else
        return 1;
#endif
      }
      p = p->getParentComponent();
    }
  }
#if NOVA_FX_PLUGIN
  return (source_name.rfind("macro_control_", 0) == 0 || source_name == "pitch_wheel" || source_name == "mod_wheel")
             ? -1
             : 3;
#else
  return (source_name.rfind("macro_control_", 0) == 0 || source_name == "pitch_wheel" || source_name == "mod_wheel")
             ? -1
             : 1;
#endif
}

void ModulationManager::selectHeaderTab(int tab_index) {
  int num_tabs = getHeaderTabCount();
  if (tab_index < 0 || tab_index >= num_tabs)
    return;

  if (Slider* ts = mod_mgr_detail::findHeaderTabSlider(getParentComponent())) {
    if (static_cast<int>(std::round(ts->getValue())) != tab_index)
      ts->setValue(static_cast<double>(tab_index), sendNotificationSync);
    return;
  }
  if (auto* fi = findParentComponentOfClass<FullInterface>())
    fi->tabSelected(tab_index);
}

void ModulationManager::onTabChanged(int new_tab) {
  last_known_tab_ = new_tab;
  closePopover();
  if (depth_text_editor_ && depth_text_editor_->isVisible()) {
    depth_text_editor_->setVisible(false);
    editing_depth_conn_idx_ = -1;
  }

  // Clear stale hover states from previous page (keep armed_map_source_ and active drag-over-tab alive!)
  hovered_target_name_.clear();
  hovered_overflow_source_.clear();
  hovered_chip_conn_idx_ = -1;
  hovered_badge_conn_idx_ = -1;
  hovered_chip_close_x_ = false;
  hovered_tab_badge_idx_ = -1;
  last_visibility_sig_ = 0;
  last_chip_badge_hash_ = 0;
  if (!dragging_) {
    hovered_source_name_.clear();
    temporarily_set_destination_ = nullptr;
    temporarily_set_synth_slider_ = nullptr;
  }

  if (return_tab_ >= 0 && new_tab == return_tab_)
    clearBackBreadcrumb();

  updateModulationMeterLocations();
  if (armed_map_source_ != nullptr)
    updateDestinationHighlights(armed_map_source_->getName().toStdString());
  else if (dragging_ && current_source_ != nullptr)
    updateDestinationHighlights(current_source_->getName().toStdString());

  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::jumpToDestination(const std::string& destination_name, const std::string& source_name) {
  if (destination_name.empty())
    return;

  closePopover();
  int prev_tab = getCurrentActiveTab();
  bool handled = false;
  if (auto* fi = findParentComponentOfClass<FullInterface>())
    handled = mod_mgr_detail::fiNavigateToModTargetImpl(fi, destination_name, 0);

  if (!handled) {
    const SliderBinding* binding = resolveVisibleBinding(destination_name);
    int target_tab = resolveSliderTab(binding ? binding->slider : nullptr, destination_name);
    if (target_tab >= 0 && target_tab != prev_tab)
      selectHeaderTab(target_tab);

    // Auto-expand collapsed Synth module if target is hidden inside SynthesisInterface
    if (SynthesisInterface* si = mod_mgr_detail::findSynthesisInterface(getParentComponent())) {
      int mod_idx = mod_mgr_detail::synthModuleIndexForParam(destination_name);
      if (mod_idx >= 0 && !si->isModuleExpanded(mod_idx))
        si->expandModule(mod_idx, false);
    }

    // Re-check visible binding after tab switch / expand and scroll Viewport if inside EffectsInterface
    const SliderBinding* after_binding = resolveVisibleBinding(destination_name);
    if (after_binding && after_binding->slider && after_binding->viewport) {
      Viewport* vp = after_binding->viewport;
      if (Component* content = vp->getViewedComponent()) {
        Point<int> rel = content->getLocalPoint(after_binding->slider, Point<int>(0, 0));
        int desired_y = std::max(0, rel.y - vp->getHeight() / 2 + after_binding->slider->getHeight() / 2);
        int max_y = std::max(0, content->getHeight() - vp->getHeight());
        vp->setViewPosition(Point<int>(0, std::clamp(desired_y, 0, max_y)));
      }
    }
  }

  int now_tab = getCurrentActiveTab();
  if (prev_tab >= 0 && now_tab != prev_tab) {
    return_tab_ = prev_tab;
    return_tab_label_ = getHeaderTabName(prev_tab);
    return_breadcrumb_until_ms_ = Time::currentTimeMillis() + mod_mgr_detail::kBackBreadcrumbMs;
  }

  setVisibleMeterBounds();
  triggerArrivalPulse(destination_name, source_name);
}

void ModulationManager::jumpToSource(const std::string& source_name) {
  if (source_name.empty())
    return;

  closePopover();
  int prev_tab = getCurrentActiveTab();
  bool handled = false;
  if (auto* fi = findParentComponentOfClass<FullInterface>())
    handled = mod_mgr_detail::fiNavigateToModSourceImpl(fi, source_name, 0);

  if (!handled) {
    int src_tab = resolveSourceTab(source_name);
    if (src_tab >= 0 && src_tab != prev_tab)
      selectHeaderTab(src_tab);
    if (ModulationInterface* mi = mod_mgr_detail::findModulationInterface(getParentComponent()))
      mi->selectSourceByName(source_name);
  }

  int now_tab = getCurrentActiveTab();
  if (prev_tab >= 0 && now_tab != prev_tab) {
    return_tab_ = prev_tab;
    return_tab_label_ = getHeaderTabName(prev_tab);
    return_breadcrumb_until_ms_ = Time::currentTimeMillis() + mod_mgr_detail::kBackBreadcrumbMs;
  }

  if (modulation_buttons_.count(source_name)) {
    current_modulator_ = modulation_buttons_[source_name];
    hovered_source_name_ = source_name;
    hover_started_ms_ = Time::currentTimeMillis() - mod_mgr_detail::kHoverSourceDwellMs;
  }
  arrival_param_name_.clear();
  arrival_source_name_ = source_name;
  arrival_start_ms_ = Time::currentTimeMillis();
  arrival_until_ms_ = arrival_start_ms_ + mod_mgr_detail::kArrivalPulseMs;
  arrival_color_ = ModulationPalette::getPaletteForSource(source_name).primary;
  setVisibleMeterBounds();
  idle_static_frames_ = 0;
}

void ModulationManager::triggerArrivalPulse(const std::string& param_name, const std::string& source_name) {
  arrival_param_name_ = param_name;
  arrival_source_name_ = source_name;
  arrival_start_ms_ = Time::currentTimeMillis();
  arrival_until_ms_ = arrival_start_ms_ + mod_mgr_detail::kArrivalPulseMs;
  if (!source_name.empty()) {
    arrival_color_ = ModulationPalette::getPaletteForSource(source_name).primary;
    int idx = getModulationIndex(source_name, param_name);
    if (idx >= 0)
      triggerConfirmationFlash(idx, static_cast<int>(mod_mgr_detail::kArrivalPulseMs));
  }
  else {
    arrival_color_ = Colour(0xff64d2ff);
  }
  idle_static_frames_ = 0;
}

Rectangle<float> ModulationManager::getBackBreadcrumbBounds() const {
  if (!isBackBreadcrumbActive())
    return Rectangle<float>();
  float ratio = std::max(0.55f, getSizeRatio());
  std::string txt = "< BACK TO " + return_tab_label_;
  float h = std::round(24.0f * ratio);
  float text_w = Fonts::instance()->proportional_regular()
                     .withPointHeight(std::clamp(h * 0.54f, 11.0f, 22.0f))
                     .getStringWidthFloat(NovaType::ascii(String(txt)));
  float w = std::clamp(text_w + 26.0f * ratio, 108.0f * ratio, 210.0f * ratio);
  float x = 18.0f * ratio;
  float y = 54.0f * ratio;
  return Rectangle<float>(x, y, w, h);
}

bool ModulationManager::isBackBreadcrumbActive() const {
  return return_tab_ >= 0 && Time::currentTimeMillis() < return_breadcrumb_until_ms_;
}

void ModulationManager::clearBackBreadcrumb() {
  return_tab_ = -1;
  return_tab_label_.clear();
  return_breadcrumb_until_ms_ = 0;
  hovered_back_pill_ = false;
  idle_static_frames_ = 0;
}

void ModulationManager::toggleMapModeForSource(const std::string& source_name) {
  auto it = modulation_buttons_.find(source_name);
  if (it != modulation_buttons_.end())
    modulationMapToggled(it->second);
}

void ModulationManager::clearModulationSource() {
  current_modulator_ = nullptr;
}

void ModulationManager::triggerConfirmationFlash(int connection_index, int duration_ms) {
  flash_conn_idx_ = connection_index;
  flash_until_ms_ = Time::currentTimeMillis() + duration_ms;
  idle_static_frames_ = 0;
}

// ============================================================================
// Hit-Test Cache Rebuilding (Zero-Component O(<=64) Architecture)
// ============================================================================

void ModulationManager::updateButtonConnectionCounts() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;
  SynthBase* synth = parent->getSynth();
  for (auto& kv : modulation_buttons_) {
    int cnt = static_cast<int>(synth->getSourceConnections(kv.first).size());
    kv.second->setConnectionCount(cnt, true);
  }
}

void ModulationManager::rebuildHitCaches() {
  chip_hits_.clear();
  badge_hits_.clear();

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || getWidth() <= 0 || getHeight() <= 0)
    return;

  SynthBase* synth = parent->getSynth();

  // 1. Source Tray Destination Pill Chips
  for (auto& kv : modulation_buttons_) {
    const std::string& src_name = kv.first;
    ModulationButton* btn = kv.second;
    if (btn == nullptr || !mod_mgr_detail::isVisibleInHierarchy(btn))
      continue;

    std::vector<vital::ModulationConnection*> conns = synth->getSourceConnections(src_name);
    btn->setConnectionCount(static_cast<int>(conns.size()), false);
    if (conns.empty())
      continue;

    // Sort by descending |amount| so the most important destination leads Row 1
    std::stable_sort(conns.begin(), conns.end(), [](const vital::ModulationConnection* a,
                                                    const vital::ModulationConnection* b) {
      return std::fabs(a->modulation_processor->currentBaseValue()) >
             std::fabs(b->modulation_processor->currentBaseValue());
    });

    Point<int> origin = getLocalPoint(btn, Point<int>(0, 0));
    int max_visible = btn->getMaxVisibleChips();
    int total = static_cast<int>(conns.size());

    if (btn->isCompactMpePill()) {
      // Compact 26px MPE strip pill acts as a direct popover opener when connected
      continue;
    }

    bool has_overflow = (total > max_visible);
    bool compact_summary = (max_visible == 1 && has_overflow);
    int chip_count = compact_summary
                         ? 0
                         : (has_overflow ? (btn->isHorizontalTray() ? max_visible : std::max(1, max_visible - 1))
                                         : std::min(total, max_visible));

    for (int i = 0; i < chip_count; ++i) {
      bool narrow = false;
      Rectangle<int> local_rect = btn->getChipSlotBounds(i, total, narrow);
      if (local_rect.isEmpty())
        continue;

      float ratio = std::max(0.75f, getSizeRatio());
      float close_w = std::round(14.0f * ratio);
      Rectangle<float> global_rect = (local_rect + origin).toFloat();
      ChipHitItem item;
      item.bounds = global_rect;
      item.close_bounds = Rectangle<float>(global_rect.getRight() - close_w, global_rect.getY(),
                                           close_w, global_rect.getHeight());
      item.source_name = src_name;
      item.destination_name = conns[i]->destination_name;
      item.connection_index = conns[i]->modulation_processor->index();
      item.is_overflow = false;
      item.is_summary = false;
      item.narrow_mode = narrow;

      // Determine whether destination is currently off-page (different tab) to render crisp [FX]/[SYN]/[VOX]/[SET] tag!
      const SliderBinding* vis_b = resolveVisibleBinding(item.destination_name);
      bool on_screen = (vis_b && vis_b->slider && mod_mgr_detail::isVisibleInHierarchy(vis_b->slider));
      if (!on_screen) {
        int dst_tab = resolveSliderTab(vis_b ? vis_b->slider : nullptr, item.destination_name);
        int cur_tab = getCurrentActiveTab();
        if (dst_tab >= 0 && dst_tab != cur_tab) {
          item.is_offpage = true;
          item.offpage_tag = mod_mgr_detail::shortTabCode(dst_tab);
        }
      }
      chip_hits_.push_back(std::move(item));
    }

    if (has_overflow) {
      Rectangle<int> ov_rect = btn->getOverflowPillBounds(total);
      if (!ov_rect.isEmpty()) {
        ChipHitItem ov;
        ov.bounds = (ov_rect + origin).toFloat();
        ov.source_name = src_name;
        ov.overflow_count = compact_summary ? total : (total - chip_count);
        ov.is_overflow = true;
        ov.is_summary = compact_summary;
        ov.narrow_mode = !btn->isHorizontalTray();
        chip_hits_.push_back(std::move(ov));
      }
    }
  }

  // 2. Always-Visible Target Knob Source Micro-Badges ([M1][L1]) across ALL visible multi-view slider instances
  float ratio = std::max(0.75f, getSizeRatio());
  float badge_w = std::round(24.0f * ratio);
  float badge_h = std::round(15.0f * ratio);
  float badge_gap = std::round(2.5f * ratio);

  for (const auto& binding : slider_bindings_) {
    const std::string& dest_name = binding.param_name;
    SynthSlider* slider = binding.slider;
    if (slider == nullptr || !mod_mgr_detail::isVisibleInHierarchy(slider))
      continue;

    std::vector<vital::ModulationConnection*> conns = synth->getDestinationConnections(dest_name);
    if (conns.empty())
      continue;

    Rectangle<float> slider_bounds = getLocalArea(slider, slider->getLocalBounds()).toFloat();
    // Strict Viewport clipping: never draw or hit-test badges for scrolled-out FX Chain / Matrix knobs!
    if (!isRectVisibleInViewport(slider, slider_bounds))
      continue;

    // Order: spotlighted/armed source first, then largest |amount|
    std::string priority_src = armed_map_source_ ? armed_map_source_->getName().toStdString() : hovered_source_name_;
    std::stable_sort(conns.begin(), conns.end(), [&priority_src](const vital::ModulationConnection* a,
                                                                  const vital::ModulationConnection* b) {
      bool ap = (!priority_src.empty() && a->source_name == priority_src);
      bool bp = (!priority_src.empty() && b->source_name == priority_src);
      if (ap != bp)
        return ap;
      return std::fabs(a->modulation_processor->currentBaseValue()) >
             std::fabs(b->modulation_processor->currentBaseValue());
    });

    int total = static_cast<int>(conns.size());
    int show_count = std::min(total, 2);
    bool has_more = (total > 2);
    int pill_slots = show_count + (has_more ? 1 : 0);
    float total_w = pill_slots * badge_w + std::max(0, pill_slots - 1) * badge_gap;

    float start_x = 0.0f;
    float start_y = 0.0f;

    if (slider->isRotary() && !slider->isTextOrCurve()) {
      // Anchor cleanly inside the open 72-deg bottom gap of the rotary arc (zero label overlap!)
      float cx = slider_bounds.getCentreX();
      float cy = slider_bounds.getCentreY() + slider->findValue(Skin::kKnobOffset);
      float outer_r = binding.meter ? binding.meter->getOuterRadiusPx() : 20.0f;
      start_x = cx - total_w * 0.5f;
      float label_h = std::max(14.0f * ratio,
                               slider->findValue(Skin::kLabelBackgroundHeight) - slider->findValue(Skin::kLabelOffset));
      float max_y = slider_bounds.getBottom() - label_h - badge_h - 1.0f;
      start_y = std::max(slider_bounds.getY() + 1.0f, std::min(cy + outer_r * 0.62f - badge_h * 0.35f, max_y));
    }
    else if (!slider->isTextOrCurve() && slider->isHorizontal()) {
      start_x = slider_bounds.getRight() - total_w - 2.0f;
      start_y = std::max(1.0f, slider_bounds.getY() - badge_h * 0.15f);
    }
    else {
      start_x = slider_bounds.getRight() - total_w - 2.0f;
      start_y = slider_bounds.getY() + 1.0f;
    }

    Rectangle<float> badge_strip(start_x, start_y, total_w, badge_h);
    if (!isRectVisibleInViewport(slider, badge_strip))
      continue;

    for (int i = 0; i < show_count; ++i) {
      BadgeHitItem b;
      b.bounds = Rectangle<float>(start_x + i * (badge_w + badge_gap), start_y, badge_w, badge_h);
      b.slider = slider;
      b.source_name = conns[i]->source_name;
      b.destination_name = dest_name;
      b.connection_index = conns[i]->modulation_processor->index();
      b.is_overflow = false;
      badge_hits_.push_back(std::move(b));
    }

    if (has_more) {
      BadgeHitItem ov;
      ov.bounds = Rectangle<float>(start_x + show_count * (badge_w + badge_gap), start_y, badge_w, badge_h);
      ov.slider = slider;
      ov.destination_name = dest_name;
      ov.overflow_count = total - show_count;
      ov.is_overflow = true;
      badge_hits_.push_back(std::move(ov));
    }
  }
  last_chip_badge_hash_ = 0;
}

// ============================================================================
// Overflow Popover (Source Overflow OR Multi-Source Target Inspector)
// ============================================================================

void ModulationManager::openSourcePopover(const std::string& source_name, Rectangle<int> anchor_bounds) {
  popover_open_ = true;
  popover_is_target_mode_ = false;
  popover_key_ = source_name;

  float pop_w = 276.0f * std::max(0.85f, getSizeRatio());
  popover_bounds_.setWidth(pop_w);
  rebuildPopoverRows();

  float pop_h = std::max(44.0f, popover_bounds_.getHeight());
  float x = static_cast<float>(anchor_bounds.getCentreX()) - pop_w * 0.5f;
  float y = static_cast<float>(anchor_bounds.getY()) - pop_h - 6.0f;
  if (y < 52.0f)
    y = static_cast<float>(anchor_bounds.getBottom()) + 6.0f;

  x = std::clamp(x, 8.0f, std::max(8.0f, static_cast<float>(getWidth()) - pop_w - 8.0f));
  y = std::clamp(y, 8.0f, std::max(8.0f, static_cast<float>(getHeight()) - pop_h - 8.0f));
  popover_bounds_ = Rectangle<float>(x, y, pop_w, pop_h);
  rebuildPopoverRows();
  idle_static_frames_ = 0;
}

void ModulationManager::openTargetPopover(const std::string& destination_name, Rectangle<int> anchor_bounds) {
  popover_open_ = true;
  popover_is_target_mode_ = true;
  popover_key_ = destination_name;

  float pop_w = 276.0f * std::max(0.85f, getSizeRatio());
  popover_bounds_.setWidth(pop_w);
  rebuildPopoverRows();

  float pop_h = std::max(44.0f, popover_bounds_.getHeight());
  float x = static_cast<float>(anchor_bounds.getCentreX()) - pop_w * 0.5f;
  float y = static_cast<float>(anchor_bounds.getBottom()) + 6.0f;
  if (y + pop_h > getHeight() - 8.0f)
    y = static_cast<float>(anchor_bounds.getY()) - pop_h - 6.0f;

  x = std::clamp(x, 8.0f, std::max(8.0f, static_cast<float>(getWidth()) - pop_w - 8.0f));
  y = std::clamp(y, 8.0f, std::max(8.0f, static_cast<float>(getHeight()) - pop_h - 8.0f));
  popover_bounds_ = Rectangle<float>(x, y, pop_w, pop_h);
  rebuildPopoverRows();
  idle_static_frames_ = 0;
}

void ModulationManager::closePopover() {
  popover_open_ = false;
  popover_rows_.clear();
  hovered_popover_row_idx_ = -1;
  idle_static_frames_ = 0;
}

void ModulationManager::rebuildPopoverRows() {
  popover_rows_.clear();
  if (!popover_open_)
    return;

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  SynthBase* synth = parent->getSynth();
  std::vector<vital::ModulationConnection*> conns = popover_is_target_mode_
                                                        ? synth->getDestinationConnections(popover_key_)
                                                        : synth->getSourceConnections(popover_key_);
  if (conns.empty()) {
    closePopover();
    return;
  }

  const float ratio = std::max(0.85f, getSizeRatio());
  const int max_rows = std::min<int>(8, static_cast<int>(conns.size()));
  const float pad = std::round(6.0f * ratio);
  const float header_h = std::round(22.0f * ratio);
  const float row_h = std::round(24.0f * ratio);
  const float row_gap = std::round(3.0f * ratio);
  const float pop_w = (popover_bounds_.getWidth() > 50.0f) ? popover_bounds_.getWidth() : std::round(276.0f * ratio);
  const float pop_h = pad * 2.0f + header_h + max_rows * row_h + std::max(0, max_rows - 1) * row_gap;
  popover_bounds_.setSize(pop_w, pop_h);

  float y = popover_bounds_.getY() + pad + header_h;
  float x = popover_bounds_.getX() + pad;
  float row_w = pop_w - 2.0f * pad;

  for (int i = 0; i < max_rows; ++i) {
    PopoverRowItem r;
    r.connection_index = conns[i]->modulation_processor->index();
    r.source_name = conns[i]->source_name;
    r.destination_name = conns[i]->destination_name;
    r.row_bounds = Rectangle<float>(x, y, row_w, row_h);

    float btn_w = std::round(24.0f * ratio);
    float byp_w = std::round(28.0f * ratio);
    float jump_w = std::round(20.0f * ratio);
    float rem_w = std::round(18.0f * ratio);
    float btn_gap = std::round(2.0f * ratio);
    float btn_h = row_h - std::round(4.0f * ratio);
    float by = y + std::round(2.0f * ratio);
    float rx = x + row_w - btn_gap;
    r.remove_bounds  = Rectangle<float>(rx - rem_w, by, rem_w, btn_h); rx -= (rem_w + btn_gap);
    r.bypass_bounds  = Rectangle<float>(rx - byp_w, by, byp_w, btn_h); rx -= (byp_w + btn_gap);
    r.stereo_bounds  = Rectangle<float>(rx - btn_w, by, btn_w, btn_h); rx -= (btn_w + btn_gap);
    r.bipolar_bounds = Rectangle<float>(rx - btn_w, by, btn_w, btn_h); rx -= (btn_w + btn_gap);
    r.jump_bounds    = Rectangle<float>(rx - jump_w, by, jump_w, btn_h);

    popover_rows_.push_back(std::move(r));
    y += row_h + row_gap;
  }
}

// ============================================================================
// Hit Testing & Direct Mouse Interaction
// ============================================================================

Rectangle<float> ModulationManager::getMapBannerBounds() const {
  if (armed_map_source_ == nullptr)
    return Rectangle<float>();
  float ratio = std::max(0.55f, getSizeRatio());
  float w = std::min(430.0f * ratio, static_cast<float>(getWidth()) - 40.0f);
  float h = std::round(26.0f * ratio);
  float x = (static_cast<float>(getWidth()) - w) * 0.5f;
  float y = 56.0f * ratio;
  return Rectangle<float>(x, y, w, h);
}

Rectangle<float> ModulationManager::getMapDoneButtonBounds() const {
  Rectangle<float> banner = getMapBannerBounds();
  if (banner.isEmpty())
    return Rectangle<float>();
  float ratio = std::max(0.55f, getSizeRatio());
  float btn_w = std::round(58.0f * ratio);
  float pad = std::round(3.0f * ratio);
  return Rectangle<float>(banner.getRight() - btn_w - pad, banner.getY() + pad,
                          btn_w, banner.getHeight() - 2.0f * pad);
}

bool ModulationManager::hitTest(int x, int y) {
  Point<float> pt(static_cast<float>(x), static_cast<float>(y));

  if (depth_text_editor_ && depth_text_editor_->isVisible() &&
      depth_text_editor_->getBounds().contains(x, y)) {
    return true;
  }

  // While popover is open, intercept anywhere so clicking outside cleanly dismisses it
  if (popover_open_)
    return true;

  if (armed_map_source_ != nullptr && getMapDoneButtonBounds().contains(pt))
    return true;

  if (isBackBreadcrumbActive() && getBackBreadcrumbBounds().contains(pt))
    return true;

  for (const auto& tb : tab_badge_hits_) {
    if (tb.bounds.contains(pt))
      return true;
  }

  for (const auto& c : chip_hits_) {
    if (c.bounds.contains(pt))
      return true;
  }
  for (const auto& b : badge_hits_) {
    if (b.bounds.contains(pt))
      return true;
  }

  return false;
}

void ModulationManager::mouseMove(const MouseEvent& e) {
  Point<float> pt = e.position;
  int prev_chip = hovered_chip_conn_idx_;
  bool prev_x = hovered_chip_close_x_;
  int prev_badge = hovered_badge_conn_idx_;
  int prev_pop_row = hovered_popover_row_idx_;
  bool prev_back = hovered_back_pill_;
  int prev_tab_badge = hovered_tab_badge_idx_;

  std::string prev_ov_src = hovered_overflow_source_;
  hovered_chip_conn_idx_ = -1;
  hovered_chip_close_x_ = false;
  hovered_badge_conn_idx_ = -1;
  hovered_popover_row_idx_ = -1;
  hovered_overflow_source_.clear();
  hovered_back_pill_ = isBackBreadcrumbActive() && getBackBreadcrumbBounds().contains(pt);
  hovered_tab_badge_idx_ = -1;

  if (popover_open_) {
    for (int i = 0; i < static_cast<int>(popover_rows_.size()); ++i) {
      if (popover_rows_[i].row_bounds.contains(pt)) {
        hovered_popover_row_idx_ = i;
        hovered_chip_conn_idx_ = popover_rows_[i].connection_index;
        break;
      }
    }
  }
  else {
    for (int i = 0; i < static_cast<int>(tab_badge_hits_.size()); ++i) {
      if (tab_badge_hits_[i].bounds.contains(pt)) {
        hovered_tab_badge_idx_ = i;
        break;
      }
    }
    if (hovered_tab_badge_idx_ < 0 && !hovered_back_pill_) {
      for (const auto& c : chip_hits_) {
        if (c.bounds.contains(pt)) {
          if (!c.is_overflow) {
            hovered_chip_conn_idx_ = c.connection_index;
            hovered_chip_close_x_ = c.close_bounds.contains(pt);
          }
          else {
            hovered_overflow_source_ = c.source_name;
          }
          break;
        }
      }
      if (hovered_chip_conn_idx_ < 0) {
        for (const auto& b : badge_hits_) {
          if (b.bounds.contains(pt)) {
            if (!b.is_overflow)
              hovered_badge_conn_idx_ = b.connection_index;
            break;
          }
        }
      }
    }
  }

  if (hovered_chip_conn_idx_ != prev_chip || hovered_badge_conn_idx_ != prev_badge ||
      hovered_chip_close_x_ != prev_x || hovered_popover_row_idx_ != prev_pop_row ||
      hovered_back_pill_ != prev_back || hovered_tab_badge_idx_ != prev_tab_badge ||
      hovered_overflow_source_ != prev_ov_src) {
    if ((hovered_chip_conn_idx_ >= 0 && prev_chip < 0) ||
        (hovered_badge_conn_idx_ >= 0 && prev_badge < 0) ||
        (!hovered_overflow_source_.empty() && prev_ov_src.empty())) {
      hover_started_ms_ = Time::currentTimeMillis();
    }
    idle_static_frames_ = 0;
  }
}

void ModulationManager::mouseEnter(const MouseEvent& e) {
  mouseMove(e);
}

void ModulationManager::mouseExit(const MouseEvent& e) {
  (void)e;
  if (inline_drag_kind_ == DragTargetKind::kNone) {
    hovered_chip_conn_idx_ = -1;
    hovered_chip_close_x_ = false;
    hovered_badge_conn_idx_ = -1;
    hovered_popover_row_idx_ = -1;
    hovered_overflow_source_.clear();
    hovered_back_pill_ = false;
    hovered_tab_badge_idx_ = -1;
    idle_static_frames_ = 0;
  }
}

void ModulationManager::mouseDown(const MouseEvent& e) {
  Point<float> pt = e.position;

  if (armed_map_source_ != nullptr && getMapDoneButtonBounds().contains(pt)) {
    cancelActiveModMode();
    return;
  }

  // Clickable [< BACK TO <TAB>] return breadcrumb pill
  if (isBackBreadcrumbActive() && getBackBreadcrumbBounds().contains(pt)) {
    int back = return_tab_;
    clearBackBreadcrumb();
    selectHeaderTab(back);
    return;
  }

  // Clickable Off-Page Destination Tab Badges ([2] on header tab -> jump straight to that tab + first target!)
  for (const auto& tb : tab_badge_hits_) {
    if (tb.bounds.contains(pt)) {
      if (!tb.first_dest_name.empty())
        jumpToDestination(tb.first_dest_name, tb.source_name);
      else if (tb.tab_index >= 0)
        selectHeaderTab(tb.tab_index);
      return;
    }
  }

  // 1. Popover interaction
  if (popover_open_) {
    if (!popover_bounds_.contains(pt)) {
      closePopover();
      return;
    }
    for (const auto& r : popover_rows_) {
      if (!r.row_bounds.contains(pt))
        continue;
      if (e.mods.isPopupMenu()) {
        showConnectionContextMenu(r.connection_index, e.getPosition());
        return;
      }
      if (r.jump_bounds.contains(pt)) {
        if (popover_is_target_mode_)
          jumpToSource(r.source_name);
        else
          jumpToDestination(r.destination_name, r.source_name);
        return;
      }
      if (r.remove_bounds.contains(pt)) {
        removeModulation(r.source_name, r.destination_name);
        return;
      }
      if (r.bypass_bounds.contains(pt)) {
        toggleConnectionBypass(r.connection_index);
        return;
      }
      if (r.stereo_bounds.contains(pt)) {
        toggleConnectionStereo(r.connection_index);
        return;
      }
      if (r.bipolar_bounds.contains(pt)) {
        toggleConnectionBipolar(r.connection_index);
        return;
      }
      // Start vertical depth drag on popover row body
      if (vital::ModulationConnection* conn = getConnection(r.connection_index)) {
        inline_drag_kind_ = DragTargetKind::kPopoverRow;
        inline_drag_conn_idx_ = r.connection_index;
        inline_drag_source_ = r.source_name;
        inline_drag_dest_ = r.destination_name;
        inline_drag_anchor_bounds_ = r.row_bounds.toNearestInt();
        inline_drag_start_screen_ = e.getScreenPosition();
        inline_drag_start_local_ = e.getPosition();
        inline_drag_last_pos_ = e.getPosition();
        inline_drag_accum_amount_ = conn->modulation_processor->currentBaseValue();
        inline_drag_moved_ = false;
      }
      return;
    }
    return;
  }

  // 2. Source Tray Destination Pill Chip interaction
  for (const auto& c : chip_hits_) {
    if (!c.bounds.contains(pt))
      continue;

    if (c.is_overflow) {
      openSourcePopover(c.source_name, c.bounds.toNearestInt());
      return;
    }

    if (e.mods.isPopupMenu()) {
      showConnectionContextMenu(c.connection_index, e.getPosition());
      return;
    }
    if (e.mods.isMiddleButtonDown()) {
      toggleConnectionBipolar(c.connection_index);
      return;
    }
    if (c.close_bounds.contains(pt)) {
      removeModulation(c.source_name, c.destination_name);
      return;
    }

    if (e.mods.isCommandDown()) {
      jumpToDestination(c.destination_name, c.source_name);
      return;
    }

    if (vital::ModulationConnection* conn = getConnection(c.connection_index)) {
      inline_drag_kind_ = DragTargetKind::kChip;
      inline_drag_conn_idx_ = c.connection_index;
      inline_drag_source_ = c.source_name;
      inline_drag_dest_ = c.destination_name;
      inline_drag_anchor_bounds_ = c.bounds.toNearestInt();
      inline_drag_start_screen_ = e.getScreenPosition();
      inline_drag_start_local_ = e.getPosition();
      inline_drag_last_pos_ = e.getPosition();
      inline_drag_accum_amount_ = conn->modulation_processor->currentBaseValue();
      inline_drag_moved_ = false;
    }
    return;
  }

  // 3. Target Knob Source Micro-Badge interaction
  for (const auto& b : badge_hits_) {
    if (!b.bounds.contains(pt))
      continue;

    if (b.is_overflow) {
      openTargetPopover(b.destination_name, b.bounds.toNearestInt());
      return;
    }

    if (e.mods.isPopupMenu()) {
      showConnectionContextMenu(b.connection_index, e.getPosition());
      return;
    }
    if (e.mods.isMiddleButtonDown()) {
      toggleConnectionBipolar(b.connection_index);
      return;
    }
    if (e.mods.isCommandDown()) {
      jumpToSource(b.source_name);
      return;
    }

    if (vital::ModulationConnection* conn = getConnection(b.connection_index)) {
      inline_drag_kind_ = DragTargetKind::kBadge;
      inline_drag_conn_idx_ = b.connection_index;
      inline_drag_source_ = b.source_name;
      inline_drag_dest_ = b.destination_name;
      inline_drag_anchor_bounds_ = b.bounds.toNearestInt();
      inline_drag_start_screen_ = e.getScreenPosition();
      inline_drag_start_local_ = e.getPosition();
      inline_drag_last_pos_ = e.getPosition();
      inline_drag_accum_amount_ = conn->modulation_processor->currentBaseValue();
      inline_drag_moved_ = false;
    }
    return;
  }
}

void ModulationManager::mouseDrag(const MouseEvent& e) {
  if (inline_drag_kind_ == DragTargetKind::kNone || inline_drag_conn_idx_ < 0)
    return;

  vital::ModulationConnection* conn = getConnection(inline_drag_conn_idx_);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;

  Point<int> cur = e.getPosition();
  if (!inline_drag_moved_) {
    float dist = std::hypot(static_cast<float>(cur.x - inline_drag_start_local_.x),
                            static_cast<float>(cur.y - inline_drag_start_local_.y));
    if (dist < mod_mgr_detail::kClickDragThresholdPx)
      return;
    inline_drag_moved_ = true;
    inline_drag_last_pos_ = cur;
  }

  float dy = static_cast<float>(inline_drag_last_pos_.y - cur.y);
  float dx = static_cast<float>(cur.x - inline_drag_last_pos_.x) * 0.25f;
  inline_drag_last_pos_ = cur;

  float fine = (e.mods.isShiftDown() || e.mods.isCommandDown()) ? mod_mgr_detail::kFineDragMult : 1.0f;
  float delta = std::clamp(dy + dx, -40.0f, 40.0f) * fine / mod_mgr_detail::kDepthDragPixels;
  inline_drag_accum_amount_ = std::clamp(inline_drag_accum_amount_ + delta, -1.0f, 1.0f);

  bool bipolar = conn->modulation_processor->isBipolar();
  bool stereo = conn->modulation_processor->isStereo();
  bool bypass = conn->modulation_processor->isBypassed();
  setModulationValues(conn->source_name, conn->destination_name,
                      inline_drag_accum_amount_, bipolar, stereo, bypass);
}

void ModulationManager::mouseUp(const MouseEvent& e) {
  (void)e;
  DragTargetKind kind = inline_drag_kind_;
  bool moved = inline_drag_moved_;
  std::string src = inline_drag_source_;
  std::string dst = inline_drag_dest_;
  Rectangle<int> anchor = inline_drag_anchor_bounds_;

  inline_drag_kind_ = DragTargetKind::kNone;
  inline_drag_conn_idx_ = -1;
  inline_drag_source_.clear();
  inline_drag_dest_.clear();
  inline_drag_moved_ = false;
  idle_static_frames_ = 0;

  // Intuitive zero-shortcut single-click actions:
  //   - Click a source-tray destination chip -> follow/jump straight to target knob (+ radial arrival pulse!)
  //   - Click a target knob's source badge   -> open interactive Target Inspector Popover for that knob!
  if (!moved) {
    if (kind == DragTargetKind::kChip && !dst.empty()) {
      jumpToDestination(dst, src);
    }
    else if (kind == DragTargetKind::kBadge && !dst.empty()) {
      openTargetPopover(dst, anchor);
    }
  }
}

void ModulationManager::mouseDoubleClick(const MouseEvent& e) {
  Point<float> pt = e.position;
  int conn_idx = -1;

  for (const auto& c : chip_hits_) {
    if (!c.is_overflow && c.bounds.contains(pt) && !c.close_bounds.contains(pt)) {
      conn_idx = c.connection_index;
      break;
    }
  }
  if (conn_idx < 0) {
    for (const auto& b : badge_hits_) {
      if (!b.is_overflow && b.bounds.contains(pt)) {
        conn_idx = b.connection_index;
        break;
      }
    }
  }
  if (conn_idx < 0 && popover_open_) {
    for (const auto& r : popover_rows_) {
      if (r.row_bounds.contains(pt)) {
        conn_idx = r.connection_index;
        break;
      }
    }
  }

  if (conn_idx < 0)
    return;

  if (e.mods.isAltDown()) {
    if (vital::ModulationConnection* conn = getConnection(conn_idx)) {
      setModulationValues(conn->source_name, conn->destination_name, mod_mgr_detail::kDefaultModulationRatio,
                          conn->modulation_processor->isBipolar(),
                          conn->modulation_processor->isStereo(),
                          false);
    }
  }
  else {
    // Reversible Bypass toggle (zero accidental deletes!)
    toggleConnectionBypass(conn_idx);
  }
}

void ModulationManager::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  int conn_idx = (hovered_chip_conn_idx_ >= 0) ? hovered_chip_conn_idx_ : hovered_badge_conn_idx_;
  if (conn_idx < 0)
    return;

  vital::ModulationConnection* conn = getConnection(conn_idx);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;

  float step = (e.mods.isShiftDown() ? 0.01f : 0.05f) * (wheel.deltaY >= 0.0f ? 1.0f : -1.0f);
  float next_amt = std::clamp(conn->modulation_processor->currentBaseValue() + step, -1.0f, 1.0f);
  setModulationValues(conn->source_name, conn->destination_name, next_amt,
                      conn->modulation_processor->isBipolar(),
                      conn->modulation_processor->isStereo(),
                      conn->modulation_processor->isBypassed());
}

// ============================================================================
// Connection Actions, Context Menu & Shared Text Entry
// ============================================================================

void ModulationManager::toggleConnectionBypass(int connection_index) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;
  setModulationValues(conn->source_name, conn->destination_name,
                      conn->modulation_processor->currentBaseValue(),
                      conn->modulation_processor->isBipolar(),
                      conn->modulation_processor->isStereo(),
                      !conn->modulation_processor->isBypassed());
}

void ModulationManager::toggleConnectionBipolar(int connection_index) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;
  setModulationValues(conn->source_name, conn->destination_name,
                      conn->modulation_processor->currentBaseValue(),
                      !conn->modulation_processor->isBipolar(),
                      conn->modulation_processor->isStereo(),
                      conn->modulation_processor->isBypassed());
}

void ModulationManager::toggleConnectionStereo(int connection_index) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;
  setModulationValues(conn->source_name, conn->destination_name,
                      conn->modulation_processor->currentBaseValue(),
                      conn->modulation_processor->isBipolar(),
                      !conn->modulation_processor->isStereo(),
                      conn->modulation_processor->isBypassed());
}

void ModulationManager::invertConnectionPolarity(int connection_index) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;
  setModulationValues(conn->source_name, conn->destination_name,
                      -conn->modulation_processor->currentBaseValue(),
                      conn->modulation_processor->isBipolar(),
                      conn->modulation_processor->isStereo(),
                      conn->modulation_processor->isBypassed());
}

void ModulationManager::showConnectionContextMenu(int connection_index, Point<int> pos) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
    return;

  bool bipolar = conn->modulation_processor->isBipolar();
  bool stereo = conn->modulation_processor->isStereo();
  bool bypass = conn->modulation_processor->isBypassed();

  PopupItems options;
  options.addItem(kMenuFollowTarget,
                  "Follow -> " + ModulationLabelFormatter::formatFullParamName(conn->destination_name));
  options.addItem(kMenuJumpSource,
                  "Jump to Source [" + ModulationPalette::getShortCode(conn->source_name) + "]");
  options.addItem(-1, "");
  options.addItem(kMenuToggleBipolar, bipolar ? "Make Unipolar" : "Make Bipolar (+/-)");
  options.addItem(kMenuToggleStereo, stereo ? "Make Mono" : "Make Stereo (L/R)");
  options.addItem(kMenuToggleBypass, bypass ? "Unbypass" : "Bypass");
  options.addItem(kMenuInvertPolarity, "Invert Depth");
  options.addItem(kMenuResetDepth, "Reset Depth (+25%)");
  options.addItem(kMenuEnterValue, "Enter Depth Value...");
  options.addItem(-1, "");
  options.addItem(kMenuInspectMatrix, "Inspect in Matrix (#" + std::to_string(connection_index + 1) + ")");
  options.addItem(kMenuDisconnect, "Remove Modulation");

  Rectangle<float> anchor(static_cast<float>(pos.x) - 34.0f, static_cast<float>(pos.y) - 10.0f, 68.0f, 22.0f);
  showPopupSelector(this, pos, options, [this, connection_index, anchor](int sel) {
    vital::ModulationConnection* c = getConnection(connection_index);
    if (c == nullptr)
      return;
    switch (sel) {
      case kMenuFollowTarget:   jumpToDestination(c->destination_name, c->source_name); break;
      case kMenuJumpSource:     jumpToSource(c->source_name); break;
      case kMenuToggleBipolar:  toggleConnectionBipolar(connection_index); break;
      case kMenuToggleStereo:   toggleConnectionStereo(connection_index); break;
      case kMenuToggleBypass:   toggleConnectionBypass(connection_index); break;
      case kMenuInvertPolarity: invertConnectionPolarity(connection_index); break;
      case kMenuResetDepth:
        setModulationValues(c->source_name, c->destination_name, mod_mgr_detail::kDefaultModulationRatio,
                            c->modulation_processor->isBipolar(), c->modulation_processor->isStereo(), false);
        break;
      case kMenuEnterValue:     showDepthTextEntry(connection_index, anchor); break;
      case kMenuInspectMatrix:  inspectModulationInMatrix(connection_index); break;
      case kMenuDisconnect:     removeModulation(c->source_name, c->destination_name); break;
      default: break;
    }
  });
}

void ModulationManager::showDepthTextEntry(int connection_index, Rectangle<float> anchor_rect) {
  vital::ModulationConnection* conn = getConnection(connection_index);
  if (conn == nullptr || depth_text_editor_ == nullptr)
    return;

  editing_depth_conn_idx_ = connection_index;
  Rectangle<int> bounds = anchor_rect.toNearestInt();
  bounds.setSize(std::max(64, bounds.getWidth()), std::max(22, bounds.getHeight()));
  bounds.setX(std::clamp(bounds.getX(), 4, std::max(4, getWidth() - bounds.getWidth() - 4)));
  bounds.setY(std::clamp(bounds.getY(), 4, std::max(4, getHeight() - bounds.getHeight() - 4)));

  depth_text_editor_->setColour(CaretComponent::caretColourId, findColour(Skin::kTextEditorCaret, true));
  depth_text_editor_->setColour(TextEditor::textColourId, findColour(Skin::kBodyText, true));
  depth_text_editor_->setColour(TextEditor::backgroundColourId, findColour(Skin::kTextEditorBackground, true));
  depth_text_editor_->setColour(TextEditor::highlightColourId, findColour(Skin::kTextEditorSelection, true));
  depth_text_editor_->setBounds(bounds);
  depth_text_editor_->setVisible(true);

  int pct = static_cast<int>(std::round(conn->modulation_processor->currentBaseValue() * 100.0f));
  depth_text_editor_->setText(String(pct));
  depth_text_editor_->selectAll();
  depth_text_editor_->redoImage();
  if (depth_text_editor_->isShowing())
    depth_text_editor_->grabKeyboardFocus();
}

void ModulationManager::commitDepthTextEntry() {
  if (editing_depth_conn_idx_ >= 0 && depth_text_editor_ != nullptr) {
    if (vital::ModulationConnection* conn = getConnection(editing_depth_conn_idx_)) {
      String txt = depth_text_editor_->getText().trim().removeCharacters("%");
      if (txt.isNotEmpty()) {
        float val = static_cast<float>(txt.getDoubleValue());
        if (std::fabs(val) > 1.0f)
          val *= 0.01f;
        setModulationValues(conn->source_name, conn->destination_name, std::clamp(val, -1.0f, 1.0f),
                            conn->modulation_processor->isBipolar(),
                            conn->modulation_processor->isStereo(),
                            conn->modulation_processor->isBypassed());
      }
    }
  }
  editing_depth_conn_idx_ = -1;
  if (depth_text_editor_)
    depth_text_editor_->setVisible(false);
}

void ModulationManager::textEditorReturnKeyPressed(TextEditor& editor) {
  if (&editor == depth_text_editor_.get())
    commitDepthTextEntry();
}

void ModulationManager::textEditorFocusLost(TextEditor& editor) {
  if (&editor == depth_text_editor_.get())
    commitDepthTextEntry();
}

void ModulationManager::textEditorEscapeKeyPressed(TextEditor& editor) {
  if (&editor == depth_text_editor_.get()) {
    editing_depth_conn_idx_ = -1;
    depth_text_editor_->setVisible(false);
  }
}

// ============================================================================
// Mode A ([MAP] Click-to-Arm) & Mode B (Right-Click Quick Connect)
// ============================================================================

void ModulationManager::modulationMapToggled(ModulationButton* source) {
  if (source == nullptr)
    return;

  closePopover();
  if (armed_map_source_ == source) {
    armed_map_source_->setMapArmed(false);
    armed_map_source_ = nullptr;
    hideDestinationHighlights();
  }
  else {
    if (armed_map_source_ != nullptr)
      armed_map_source_->setMapArmed(false);
    armed_map_source_ = source;
    armed_map_source_->setMapArmed(true);
    current_modulator_ = source;
    updateDestinationHighlights(source->getName().toStdString());
  }
  idle_static_frames_ = 0;
}

bool ModulationManager::isModMapArmedForSlider(SynthSlider* slider) const {
  if (armed_map_source_ == nullptr || slider == nullptr)
    return false;
  std::string name = slider->getName().toStdString();
  if (name == armed_map_source_->getName().toStdString())
    return false;
  return bindings_by_param_.count(name) > 0;
}

void ModulationManager::mapModeMouseDown(SynthSlider* slider, const MouseEvent& e) {
  if (armed_map_source_ == nullptr || slider == nullptr)
    return;

  std::string src_name = armed_map_source_->getName().toStdString();
  std::string dest_name = slider->getName().toStdString();
  vital::ModulationConnection* conn = getConnection(src_name, dest_name);

  map_drag_slider_ = slider;
  map_drag_last_pos_ = e.getScreenPosition();
  map_drag_moved_ = false;

  if (conn == nullptr) {
    if (!hasFreeConnection()) {
      map_drag_slider_ = nullptr;
      return;
    }
    bool default_bipolar = e.mods.isAltDown() ||
                           ModulationPalette::getFamilyForSource(src_name) == ModFamily::kLfo ||
                           ModulationPalette::getFamilyForSource(src_name) == ModFamily::kRandom;
    connectModulation(src_name, dest_name);
    setModulationValues(src_name, dest_name, 0.0f, default_bipolar, false, false);
    conn = getConnection(src_name, dest_name);
    map_drag_created_new_ = true;
    map_drag_accum_amount_ = 0.0f;
  }
  else {
    map_drag_created_new_ = false;
    map_drag_accum_amount_ = conn->modulation_processor->currentBaseValue();
  }

  map_drag_conn_idx_ = conn ? conn->modulation_processor->index() : -1;
  hovered_chip_conn_idx_ = map_drag_conn_idx_;
  idle_static_frames_ = 0;
}

void ModulationManager::mapModeMouseDrag(SynthSlider* slider, const MouseEvent& e) {
  (void)slider;
  if (map_drag_conn_idx_ < 0 || armed_map_source_ == nullptr)
    return;

  vital::ModulationConnection* conn = getConnection(map_drag_conn_idx_);
  if (conn == nullptr)
    return;

  Point<int> cur = e.getScreenPosition();
  float dy = static_cast<float>(map_drag_last_pos_.y - cur.y);
  float dx = static_cast<float>(cur.x - map_drag_last_pos_.x) * 0.25f;
  map_drag_last_pos_ = cur;

  if (std::fabs(dy) > 0.5f || std::fabs(dx) > 0.5f)
    map_drag_moved_ = true;

  float fine = (e.mods.isShiftDown() || e.mods.isCommandDown()) ? mod_mgr_detail::kFineDragMult : 1.0f;
  float delta = std::clamp(dy + dx, -40.0f, 40.0f) * fine / mod_mgr_detail::kDepthDragPixels;
  map_drag_accum_amount_ = std::clamp(map_drag_accum_amount_ + delta, -1.0f, 1.0f);

  bool bipolar = e.mods.isAltDown() ? true : conn->modulation_processor->isBipolar();
  setModulationValues(conn->source_name, conn->destination_name,
                      map_drag_accum_amount_, bipolar,
                      conn->modulation_processor->isStereo(),
                      false);
}

void ModulationManager::mapModeMouseUp(SynthSlider* slider, const MouseEvent& e) {
  (void)slider;
  (void)e;
  if (map_drag_conn_idx_ >= 0 && map_drag_created_new_ && !map_drag_moved_) {
    // Clean single click in [MAP] mode assigns a sensible musical +25% default!
    if (vital::ModulationConnection* conn = getConnection(map_drag_conn_idx_)) {
      setModulationValues(conn->source_name, conn->destination_name, mod_mgr_detail::kDefaultModulationRatio,
                          conn->modulation_processor->isBipolar(),
                          conn->modulation_processor->isStereo(), false);
    }
  }

  if (armed_map_source_ != nullptr)
    updateDestinationHighlights(armed_map_source_->getName().toStdString());

  map_drag_slider_ = nullptr;
  map_drag_conn_idx_ = -1;
  map_drag_created_new_ = false;
  map_drag_moved_ = false;
  hovered_chip_conn_idx_ = -1;
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::quickConnectModulation(SynthSlider* slider, const std::string& source_name, bool default_bipolar) {
  if (slider == nullptr || source_name.empty())
    return;

  std::string dest_name = slider->getName().toStdString();
  vital::ModulationConnection* existing = getConnection(source_name, dest_name);
  if (existing == nullptr) {
    if (!hasFreeConnection())
      return;
    connectModulation(source_name, dest_name);
    setModulationValues(source_name, dest_name, mod_mgr_detail::kDefaultModulationRatio,
                        default_bipolar, false, false);
    existing = getConnection(source_name, dest_name);
  }

  if (existing) {
    auto bit = bindings_by_param_.find(dest_name);
    if (bit != bindings_by_param_.end()) {
      for (size_t idx : bit->second) {
        if (slider_bindings_[idx].meter) {
          slider_bindings_[idx].meter->setModulated(true);
          slider_bindings_[idx].meter->setVisible(true);
        }
      }
    }
    triggerConfirmationFlash(existing->modulation_processor->index(), 900);
  }
  rebuildHitCaches();
}

void ModulationManager::inspectModulationInMatrix(int connection_index) {
  closePopover();
  if (inspect_matrix_callback_) {
    inspect_matrix_callback_(connection_index);
    return;
  }
  // Safe fallback if Wave 2 hasn't registered a custom callback yet
  if (FullInterface* fi = findParentComponentOfClass<FullInterface>())
    fi->tabSelected(3);
}

void ModulationManager::openTargetModInspector(SynthSlider* slider) {
  if (slider == nullptr)
    return;
  Rectangle<int> anchor = getLocalArea(slider, slider->getLocalBounds());
  openTargetPopover(slider->getName().toStdString(), anchor);
}

void ModulationManager::jumpToModSource(const std::string& source_name) {
  jumpToSource(source_name);
}

void ModulationManager::sliderValueDidChange(SynthSlider* slider) {
  (void)slider;
  // Immediately wake idle VBO cache so static modulation arcs track knob turns even while silent!
  idle_static_frames_ = 0;
}

void ModulationManager::modulationJumpRequested(ModulationButton* source, const std::string& destination_name) {
  jumpToDestination(destination_name, source ? source->getName().toStdString() : "");
}

// ============================================================================
// Mode C: Enhanced Drag-and-Drop & Source Button Callbacks
// ============================================================================

void ModulationManager::updateDestinationHighlights(const std::string& source_name) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  std::set<std::string> connected_dests;
  for (vital::ModulationConnection* c : parent->getSynth()->getSourceConnections(source_name))
    connected_dests.insert(c->destination_name);

  Colour fam_col = ModulationPalette::getPaletteForSource(source_name).primary;
  int widget_margin = static_cast<int>(findValue(Skin::kWidgetMargin));
  float full_w = static_cast<float>(getWidth());
  float full_h = static_cast<float>(getHeight());
  if (full_w <= 1.0f || full_h <= 1.0f)
    return;

  std::map<Viewport*, int> rot_idx;
  std::map<Viewport*, int> lin_idx;

  for (auto& binding : slider_bindings_) {
    const std::string& dest_name = binding.param_name;
    ModulationDestination* dest = binding.destination.get();
    SynthSlider* model = binding.slider;
    bool show = model && dest && model->isShowing() && model->getSectionParent() && model->getSectionParent()->isActive() &&
                dest_name != source_name;
    if (show) {
      Rectangle<float> sb = getLocalArea(model, model->getLocalBounds()).toFloat();
      if (!isRectVisibleInViewport(model, sb))
        show = false;
    }
    if (dest) {
      dest->setVisible(show);
      dest->setActive(connected_dests.count(dest_name) > 0);
      dest->setMargin(widget_margin);
    }

    if (!show)
      continue;

    Point<int> pos = getLocalPoint(model, Point<int>(0, 0));
    Rectangle<int> slider_bounds = model->getLocalBounds() + pos;
    dest->setBounds(slider_bounds);

    if (Component* extra = model->getExtraModulationTarget()) {
      Rectangle<int> bounds = dest->getFillBounds().toNearestInt() + pos;
      Point<int> tl = getLocalPoint(extra, Point<int>(0, 0));
      bounds = bounds.getUnion(Rectangle<int>(tl.x, tl.y, extra->getWidth(), extra->getHeight()));
      dest->setBounds(bounds);
    }

    Viewport* vp = binding.viewport;
    Rectangle<float> draw_rect = dest->hasExtraModulationTarget()
                                     ? dest->getBounds().toFloat()
                                     : (dest->getFillBounds() + dest->getBounds().getTopLeft().toFloat());
    bool already_conn = dest->isActive();

    if (dest->isRotary()) {
      auto it = rotary_destinations_.find(vp);
      if (it != rotary_destinations_.end()) {
        int q = rot_idx[vp];
        if (q < it->second->maxQuads()) {
          Rectangle<float> expanded = draw_rect.expanded(ModulationMeter::kHaloPadPx, ModulationMeter::kHaloPadPx);
          it->second->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
          it->second->setQuadPixelBounds(q, expanded, full_w, full_h);
          float a = SynthSlider::kRotaryAngle;
          it->second->setShaderValues(q, -a, a, 0.0f, 0.0f);
          it->second->setAuxValues(q, 0.0f, 0.0f, 0.0f, 0.0f);
          it->second->setQuadColor(q, fam_col.withAlpha(already_conn ? 0.90f : 0.45f));
          rot_idx[vp] = q + 1;
        }
      }
    }
    else {
      auto it = linear_destinations_.find(vp);
      if (it != linear_destinations_.end()) {
        int q = lin_idx[vp];
        if (q < it->second->maxQuads()) {
          it->second->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
          it->second->setQuadPixelBounds(q, draw_rect, full_w, full_h);
          it->second->setShaderValues(q, 0.0f, 0.0f, 0.0f, already_conn ? 1.0f : 0.4f);
          it->second->setAuxValues(q, 0.0f, 0.0f, 4.0f, 0.0f);
          it->second->setQuadColor(q, fam_col.withAlpha(already_conn ? 0.72f : 0.35f));
          lin_idx[vp] = q + 1;
        }
      }
    }
  }

  for (auto& kv : rotary_destinations_) {
    int count = rot_idx[kv.first];
    kv.second->setNumQuads(count);
    kv.second->setThickness(2.2f);
    kv.second->setAlpha(count > 0 ? 1.0f : 0.0f);
  }
  for (auto& kv : linear_destinations_) {
    int count = lin_idx[kv.first];
    kv.second->setNumQuads(count);
    kv.second->setAlpha(count > 0 ? 1.0f : 0.0f);
  }
}

void ModulationManager::hideDestinationHighlights() {
  for (auto& kv : rotary_destinations_) {
    kv.second->setNumQuads(0);
    kv.second->setAlpha(0.0f);
  }
  for (auto& kv : linear_destinations_) {
    kv.second->setNumQuads(0);
    kv.second->setAlpha(0.0f);
  }
  modulation_destinations_->setVisible(false);
}

void ModulationManager::startModulationMap(ModulationButton* source, const MouseEvent& e) {
  if (source == nullptr || !hasFreeConnection())
    return;

  closePopover();
  mouse_drag_position_ = getLocalPoint(source, e.getPosition());
  current_source_ = source;
  current_modulator_ = source;
  dragging_ = true;

  Rectangle<int> global_bounds = getLocalArea(source, source->getLocalBounds());
  mouse_drag_start_ = global_bounds.getCentre();
  modulation_destinations_->setVisible(true);
  updateDestinationHighlights(source->getName().toStdString());
  idle_static_frames_ = 0;
}

void ModulationManager::modulationDraggedToComponent(Component* component, bool bipolar) {
  if (component == nullptr || current_source_ == nullptr)
    return;

  auto* dest = dynamic_cast<ModulationDestination*>(component);
  if (dest == nullptr)
    return;
  std::string name = dest->getName().toStdString();
  if (bindings_by_param_.count(name) == 0)
    return;

  std::string source_name = current_source_->getName().toStdString();
  if (name == source_name)
    return;

  if (getConnection(source_name, name) == nullptr) {
    SynthSlider* slider = dest->getDestinationSlider();

    float pct = static_cast<float>(slider->valueToProportionOfLength(slider->getValue()));
    float mod_amt = 1.0f - pct;
    if (bipolar)
      mod_amt = std::min(mod_amt, pct) * 2.0f;
    mod_amt = std::max(mod_amt, mod_mgr_detail::kDefaultModulationRatio);

    temporarily_set_destination_ = dest;
    temporarily_set_synth_slider_ = slider;
    temporarily_set_bipolar_ = bipolar;

    connectModulation(source_name, name);
    setModulationValues(source_name, name, mod_amt, bipolar, false, false);
    setVisibleMeterBounds();
  }
}

void ModulationManager::setTemporaryModulationBipolar(Component* component, bool bipolar) {
  if (current_source_ == nullptr || component != temporarily_set_destination_ || component == nullptr)
    return;

  std::string source_name = current_source_->getName().toStdString();
  std::string name = component->getName().toStdString();
  SynthSlider* slider = temporarily_set_destination_->getDestinationSlider();
  float pct = static_cast<float>(slider->valueToProportionOfLength(slider->getValue()));
  float mod_amt = 1.0f - pct;
  if (bipolar)
    mod_amt = std::min(mod_amt, pct) * 2.0f;
  mod_amt = std::max(mod_amt, mod_mgr_detail::kDefaultModulationRatio);

  temporarily_set_bipolar_ = bipolar;
  setModulationValues(source_name, name, mod_amt, bipolar, false, false);
}

void ModulationManager::clearTemporaryModulation() {
  if (temporarily_set_destination_ && current_source_) {
    std::string source_name = current_source_->getName().toStdString();
    std::string dest_name = temporarily_set_synth_slider_->getName().toStdString();
    temporarily_set_destination_ = nullptr;
    temporarily_set_synth_slider_ = nullptr;
    removeModulation(source_name, dest_name);
  }
}

void ModulationManager::modulationDragged(const MouseEvent& e) {
  if (!dragging_ || current_source_ == nullptr)
    return;

  mouse_drag_position_ = getLocalPoint(current_source_, e.getPosition());

  // Seamless Drag-Over-Tab Auto-Switching: hover any other header tab for 260ms mid-drag to jump pages!
  int num_tabs = getHeaderTabCount();
  int cur_tab = getCurrentActiveTab();
  int hit_tab = -1;
  Point<float> pt_f = mouse_drag_position_.toFloat();
  for (int t = 0; t < num_tabs; ++t) {
    if (t == cur_tab)
      continue;
    Rectangle<float> tr = getHeaderTabRect(t);
    if (!tr.isEmpty() && tr.expanded(2.0f, 4.0f).contains(pt_f)) {
      hit_tab = t;
      break;
    }
  }
  if (hit_tab >= 0) {
    long long now = Time::currentTimeMillis();
    if (drag_hover_tab_ != hit_tab) {
      drag_hover_tab_ = hit_tab;
      drag_hover_tab_start_ms_ = now;
    }
    else if ((now - drag_hover_tab_start_ms_) >= mod_mgr_detail::kDragTabSwitchDwellMs) {
      clearTemporaryModulation();
      drag_hover_tab_ = -1;
      selectHeaderTab(hit_tab);
      modulation_destinations_->setVisible(true);
      updateDestinationHighlights(current_source_->getName().toStdString());
    }
    idle_static_frames_ = 0;
    return;
  }
  drag_hover_tab_ = -1;

  Component* component = modulation_destinations_->getComponentAt(mouse_drag_position_.x, mouse_drag_position_.y);
  if (component == modulation_destinations_.get())
    component = nullptr;

  bool bipolar = e.mods.isAnyModifierKeyDown();
  if (temporarily_set_destination_ && temporarily_set_destination_ != component)
    clearTemporaryModulation();
  else if (temporarily_set_synth_slider_ && temporarily_set_bipolar_ != bipolar)
    setTemporaryModulationBipolar(component, bipolar);

  modulationDraggedToComponent(component, bipolar);
  idle_static_frames_ = 0;
}

void ModulationManager::modulationWheelMoved(const MouseEvent& e, const MouseWheelDetails& wheel) {
  (void)e;
  if (!dragging_ || current_source_ == nullptr || temporarily_set_destination_ == nullptr)
    return;

  std::string src = current_source_->getName().toStdString();
  std::string dst = temporarily_set_destination_->getName().toStdString();
  vital::ModulationConnection* conn = getConnection(src, dst);
  if (conn == nullptr)
    return;

  float step = (wheel.deltaY >= 0.0f) ? 0.05f : -0.05f;
  float next_amt = std::clamp(conn->modulation_processor->currentBaseValue() + step, -1.0f, 1.0f);
  setModulationValues(src, dst, next_amt,
                      conn->modulation_processor->isBipolar(),
                      conn->modulation_processor->isStereo(), false);
}

void ModulationManager::endModulationMap() {
  int committed_idx = -1;
  if (temporarily_set_destination_ && current_source_) {
    committed_idx = getModulationIndex(current_source_->getName().toStdString(),
                                       temporarily_set_destination_->getName().toStdString());
  }

  temporarily_set_destination_ = nullptr;
  temporarily_set_synth_slider_ = nullptr;
  dragging_ = false;
  drag_hover_tab_ = -1;
  current_source_ = nullptr;

  if (armed_map_source_ != nullptr)
    updateDestinationHighlights(armed_map_source_->getName().toStdString());
  else
    hideDestinationHighlights();

  if (committed_idx >= 0)
    triggerConfirmationFlash(committed_idx, 350);

  setModulationAmounts();
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::modulationDisconnected(vital::ModulationConnection* connection, bool last) {
  if (connection) {
    auto bit = bindings_by_param_.find(connection->destination_name);
    if (bit != bindings_by_param_.end()) {
      for (size_t idx : bit->second) {
        if (slider_bindings_[idx].meter) {
          slider_bindings_[idx].meter->setModulated(!last);
          slider_bindings_[idx].meter->setVisible(!last);
        }
      }
    }
  }
  updateButtonConnectionCounts();
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::modulationSelected(ModulationButton* source) {
  for (auto& kv : modulation_buttons_)
    kv.second->setActiveModulation(kv.second == source);
  current_modulator_ = source;
  idle_static_frames_ = 0;
}

void ModulationManager::modulationClicked(ModulationButton* source) {
  if (source == nullptr)
    return;
  if (source->isCompactMpePill() && source->getConnectionCount() > 0) {
    Rectangle<int> bounds = getLocalArea(source, source->getLocalBounds());
    openSourcePopover(source->getName().toStdString(), bounds);
  }
  rebuildHitCaches();
}

void ModulationManager::modulationCleared() {
  rebuildHitCaches();
}

void ModulationManager::modulationLostFocus(ModulationButton* source) {
  if (source)
    source->setActiveModulation(false);
}

void ModulationManager::modulationHoverStarted(ModulationButton* source) {
  if (source == nullptr)
    return;
  hovered_source_name_ = source->getName().toStdString();
  hover_started_ms_ = Time::currentTimeMillis();
  idle_static_frames_ = 0;
}

void ModulationManager::modulationHoverEnded(ModulationButton* source) {
  if (source && hovered_source_name_ == source->getName().toStdString()) {
    hovered_source_name_.clear();
    idle_static_frames_ = 0;
  }
}

void ModulationManager::hoverStarted(SynthSlider* slider) {
  if (slider == nullptr)
    return;
  hovered_target_name_ = slider->getName().toStdString();
  hover_started_ms_ = Time::currentTimeMillis();
  idle_static_frames_ = 0;
}

void ModulationManager::hoverEnded(SynthSlider* slider) {
  if (slider && hovered_target_name_ == slider->getName().toStdString()) {
    hovered_target_name_.clear();
    idle_static_frames_ = 0;
  }
}

void ModulationManager::menuFinished(SynthSlider* slider) {
  (void)slider;
}

void ModulationManager::modulationsChanged(const std::string& destination) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent) {
    auto bit = bindings_by_param_.find(destination);
    if (bit != bindings_by_param_.end()) {
      int n = parent->getSynth()->getNumModulations(destination);
      for (size_t idx : bit->second) {
        if (slider_bindings_[idx].meter) {
          slider_bindings_[idx].meter->setModulated(n > 0);
          slider_bindings_[idx].meter->setVisible(n > 0);
        }
      }
    }
  }
  updateButtonConnectionCounts();
  rebuildHitCaches();
  idle_static_frames_ = 0;
}

void ModulationManager::modulationAmountChanged(SynthSlider* slider) {
  if (slider == nullptr || current_modulator_ == nullptr)
    return;
  setModulationValues(current_modulator_->getName().toStdString(), slider->getName().toStdString(),
                      slider->getModulationAmount(), slider->isModulationBipolar(),
                      slider->isModulationStereo(), slider->isModulationBypassed());
}

void ModulationManager::modulationRemoved(SynthSlider* slider) {
  if (slider == nullptr || current_modulator_ == nullptr)
    return;
  removeModulation(current_modulator_->getName().toStdString(), slider->getName().toStdString());
}

void ModulationManager::mouseDown(SynthSlider* slider) {
  (void)slider;
  if (popover_open_)
    closePopover();
}

void ModulationManager::mouseUp(SynthSlider* slider) {
  (void)slider;
}

void ModulationManager::doubleClick(SynthSlider* slider) {
  (void)slider;
}

// ============================================================================
// OpenGL Lifecycle & 7-Layer Render Pipeline
// ============================================================================

void ModulationManager::initOpenGlComponents(OpenGlWrapper& open_gl) {
  gl_initialized_ = true;
  for (auto& kv : rotary_meters_)       kv.second->init(open_gl);
  for (auto& kv : linear_meters_)       kv.second->init(open_gl);
  for (auto& kv : rotary_destinations_) kv.second->init(open_gl);
  for (auto& kv : linear_destinations_) kv.second->init(open_gl);

  source_meter_quads_->init(open_gl);
  chip_badge_quads_->init(open_gl);
  chip_badge_atlas_->init(open_gl);
  spotlight_scrim_->init(open_gl);
  bezier_rays_->init(open_gl);
  arrival_pulse_quads_->init(open_gl);
  overlay_quads_->init(open_gl);
  overlay_atlas_->init(open_gl);

  SynthSection::initOpenGlComponents(open_gl);
}

void ModulationManager::destroyOpenGlComponents(OpenGlWrapper& open_gl) {
  gl_initialized_ = false;
  SynthSection::destroyOpenGlComponents(open_gl);

  for (auto& kv : rotary_meters_)       kv.second->destroy(open_gl);
  for (auto& kv : linear_meters_)       kv.second->destroy(open_gl);
  for (auto& kv : rotary_destinations_) kv.second->destroy(open_gl);
  for (auto& kv : linear_destinations_) kv.second->destroy(open_gl);

  source_meter_quads_->destroy(open_gl);
  chip_badge_quads_->destroy(open_gl);
  chip_badge_atlas_->destroy(open_gl);
  spotlight_scrim_->destroy(open_gl);
  bezier_rays_->destroy(open_gl);
  arrival_pulse_quads_->destroy(open_gl);
  overlay_quads_->destroy(open_gl);
  overlay_atlas_->destroy(open_gl);
}

// PASS 1 (Z1): Dual-Layer Static Range Arcs + Concentric Multi-Source + 60 FPS Glowing Live Dots
void ModulationManager::renderMeters(OpenGlWrapper& open_gl, bool animate) {
  if (!animate)
    return;

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr || getWidth() <= 0 || getHeight() <= 0)
    return;

  int num_voices = 0;
  if (num_voices_readout_)
    num_voices = static_cast<int>(std::max<float>(0.0f, num_voices_readout_->value()[0]));
  const bool use_poly = (num_voices > 0);

  const float full_w = static_cast<float>(getWidth());
  const float full_h = static_cast<float>(getHeight());

  vital::ModulationConnectionBank& bank = parent->getSynth()->getModulationBank();

  // Group active connections by parameter name once, then render across ALL visible multi-view bindings!
  std::unordered_map<std::string, std::vector<int>> param_conns;
  param_conns.reserve(32);

  int focused_conn = (inline_drag_conn_idx_ >= 0) ? inline_drag_conn_idx_
                     : ((hovered_chip_conn_idx_ >= 0) ? hovered_chip_conn_idx_
                        : ((hovered_badge_conn_idx_ >= 0) ? hovered_badge_conn_idx_ : flash_conn_idx_));
  std::string focused_src = armed_map_source_ ? armed_map_source_->getName().toStdString()
                            : (dragging_ && current_source_ ? current_source_->getName().toStdString()
                                                            : hovered_source_name_);

  uint64_t frame_hash = static_cast<uint64_t>(num_voices);
  frame_hash = mod_mgr_detail::mixHash(frame_hash, static_cast<float>(focused_conn));
  frame_hash = mod_mgr_detail::mixHash(frame_hash, static_cast<float>(focused_src.size()));

  for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
    vital::ModulationConnection* conn = bank.atIndex(i);
    if (conn == nullptr || conn->source_name.empty() || conn->destination_name.empty())
      continue;
    auto bind_it = bindings_by_param_.find(conn->destination_name);
    if (bind_it == bindings_by_param_.end() || bind_it->second.empty())
      continue;

    bool any_visible = false;
    for (size_t bidx : bind_it->second) {
      SynthSlider* sl = slider_bindings_[bidx].slider;
      if (sl && mod_mgr_detail::isVisibleInHierarchy(sl) && sl->isActive()) {
        any_visible = true;
        // Include base knob value so turning a modulated knob while silent updates static arc immediately!
        frame_hash = mod_mgr_detail::mixHash(frame_hash, static_cast<float>(sl->getValue()));
      }
    }
    if (!any_visible)
      continue;

    param_conns[conn->destination_name].push_back(i);
    frame_hash = mod_mgr_detail::mixHash(frame_hash, conn->modulation_processor->currentBaseValue());
    if (connection_amount_readouts_[i]) {
      vital::poly_float v = connection_amount_readouts_[i]->value();
      if (!connection_amount_readouts_[i]->isClearValue(v))
        frame_hash = mod_mgr_detail::mixHash(frame_hash, v[0] + v[1] * 0.5f);
    }
  }

  // Idle power-saver: if nothing moved for 10 frames while silent, reuse existing GPU VBOs!
  bool spotlight_active = (scrim_alpha_ > 0.005f || dragging_ || armed_map_source_ != nullptr ||
                           inline_drag_kind_ != DragTargetKind::kNone ||
                           Time::currentTimeMillis() < arrival_until_ms_);
  if (!use_poly && !spotlight_active && frame_hash == last_meter_hash_) {
    idle_static_frames_++;
  }
  else {
    idle_static_frames_ = 0;
    last_meter_hash_ = frame_hash;
  }

  if (idle_static_frames_ < 10) {
    std::map<Viewport*, int> rot_counts;
    std::map<Viewport*, int> lin_counts;

    for (auto& kv : param_conns) {
      const std::string& dest_name = kv.first;
      auto& slots = kv.second;

      // Put focused source / focused connection on outermost ring (inset = 0)
      std::stable_sort(slots.begin(), slots.end(), [&](int a, int b) {
        bool af = (a == focused_conn) || (!focused_src.empty() && bank.atIndex(a)->source_name == focused_src);
        bool bf = (b == focused_conn) || (!focused_src.empty() && bank.atIndex(b)->source_name == focused_src);
        if (af != bf)
          return af;
        return std::fabs(bank.atIndex(a)->modulation_processor->currentBaseValue()) >
               std::fabs(bank.atIndex(b)->modulation_processor->currentBaseValue());
      });

      const auto& b_indices = bindings_by_param_[dest_name];
      for (size_t bidx : b_indices) {
        const SliderBinding& binding = slider_bindings_[bidx];
        SynthSlider* slider = binding.slider;
        ModulationMeter* meter = binding.meter.get();
        if (slider == nullptr || meter == nullptr || !mod_mgr_detail::isVisibleInHierarchy(slider) || !slider->isActive())
          continue;

        Viewport* vp = binding.viewport;
        float base_norm = 0.0f, comp_live_l = 0.0f, comp_live_r = 0.0f;
        meter->sampleLiveNormalized(use_poly, base_norm, comp_live_l, comp_live_r);

        int ring_limit = std::min<int>(3, static_cast<int>(slots.size()));
        for (int r = 0; r < ring_limit; ++r) {
          int slot_idx = slots[r];
          vital::ModulationConnection* conn = bank.atIndex(slot_idx);
          float amt = conn->modulation_processor->currentBaseValue();
          bool bipolar = conn->modulation_processor->isBipolar();
          bool stereo = conn->modulation_processor->isStereo();
          bool bypass = conn->modulation_processor->isBypassed();

          float s_min = 0.0f, s_max = 0.0f;
          mod_mgr_detail::computeStaticBounds(base_norm, amt, bipolar, s_min, s_max);

          // Per-connection lock-free live excursion from modulation_amount_1..64!
          float live_l = base_norm;
          float live_r = base_norm;
          bool has_live_sig = false;
          if (connection_amount_readouts_[slot_idx]) {
            vital::poly_float raw = connection_amount_readouts_[slot_idx]->value();
            if (!connection_amount_readouts_[slot_idx]->isClearValue(raw)) {
              live_l = std::clamp(base_norm + raw[0], 0.0f, 1.0f);
              live_r = std::clamp(base_norm + raw[1], 0.0f, 1.0f);
              has_live_sig = (std::fabs(raw[0]) > 0.002f || std::fabs(raw[1]) > 0.002f);
            }
          }
          else if (r == 0) {
            live_l = comp_live_l;
            live_r = comp_live_r;
            has_live_sig = (std::fabs(live_l - base_norm) > 0.002f);
          }

          const ModFamilyPalette& pal = bypass ? ModulationPalette::getBypassedPalette()
                                               : ModulationPalette::getPaletteForSource(conn->source_name);
          float alpha_scale = 1.0f;
          if (focused_conn >= 0 && slot_idx != focused_conn)
            alpha_scale = 0.25f;
          else if (!focused_src.empty() && conn->source_name != focused_src)
            alpha_scale = 0.25f;

          float dot_vis = bypass ? 0.0f : (has_live_sig ? 1.0f : 0.45f);
          float inset_px = static_cast<float>(r) * (meter->isRotary() ? 2.8f : 3.4f);

          if (meter->isRotary()) {
            auto it = rotary_meters_.find(vp);
            if (it != rotary_meters_.end()) {
              int q = rot_counts[vp];
              if (q < it->second->maxQuads()) {
                meter->writeDualLayerQuad(*it->second, q, full_w, full_h, s_min, s_max,
                                          base_norm, live_l, live_r, dot_vis, stereo, bypass,
                                          inset_px, pal.primary.withMultipliedAlpha(alpha_scale));
                rot_counts[vp] = q + 1;
              }
            }
          }
          else {
            auto it = linear_meters_.find(vp);
            if (it != linear_meters_.end()) {
              int q = lin_counts[vp];
              if (q < it->second->maxQuads()) {
                meter->writeDualLayerQuad(*it->second, q, full_w, full_h, s_min, s_max,
                                          base_norm, live_l, live_r, dot_vis, stereo, bypass,
                                          inset_px, pal.primary.withMultipliedAlpha(alpha_scale));
                lin_counts[vp] = q + 1;
              }
            }
          }
        }
      }
    }

    for (auto& kv : rotary_meters_)
      kv.second->setNumQuads(rot_counts[kv.first]);
    for (auto& kv : linear_meters_)
      kv.second->setNumQuads(lin_counts[kv.first]);
  }

  OpenGlComponent::setViewPort(this, open_gl);
  for (auto& kv : rotary_meters_)
    kv.second->render(open_gl, animate);
  for (auto& kv : linear_meters_)
    kv.second->render(open_gl, animate);
}

// ============================================================================
// Spotlight State Machine, Bezier Control Points & Pass 2 Rendering (Z3..Z6)
// ============================================================================

void ModulationManager::updateSpotlightAndTiming(float dt_sec) {
  long long now = Time::currentTimeMillis();

  if (flash_conn_idx_ >= 0 && now > flash_until_ms_)
    flash_conn_idx_ = -1;

  // Determine target spotlight state
  if (dragging_ && current_source_ != nullptr) {
    spotlight_state_ = SpotlightState::kDragging;
  }
  else if (armed_map_source_ != nullptr) {
    spotlight_state_ = SpotlightState::kMapArmed;
  }
  else if (inline_drag_kind_ == DragTargetKind::kBadge || hovered_badge_conn_idx_ >= 0) {
    if (inline_drag_kind_ == DragTargetKind::kBadge || (now - hover_started_ms_) >= mod_mgr_detail::kHoverBadgeDwellMs)
      spotlight_state_ = SpotlightState::kHoverTargetBadge;
    else
      spotlight_state_ = SpotlightState::kIdle;
  }
  else if (inline_drag_kind_ == DragTargetKind::kChip || inline_drag_kind_ == DragTargetKind::kPopoverRow ||
           hovered_chip_conn_idx_ >= 0) {
    if (inline_drag_kind_ != DragTargetKind::kNone || (now - hover_started_ms_) >= mod_mgr_detail::kHoverChipDwellMs)
      spotlight_state_ = SpotlightState::kHoverChip;
    else
      spotlight_state_ = SpotlightState::kIdle;
  }
  else if (!hovered_source_name_.empty() || !hovered_overflow_source_.empty()) {
    if ((now - hover_started_ms_) >= mod_mgr_detail::kHoverSourceDwellMs)
      spotlight_state_ = SpotlightState::kHoverSource;
    else
      spotlight_state_ = SpotlightState::kIdle;
  }
  else if (!hovered_target_name_.empty()) {
    bool alt_down = ComponentPeer::getCurrentModifiersRealtime().isAltDown();
    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    bool target_has_mods = parent && parent->getSynth()->getNumModulations(hovered_target_name_) > 0;
    if (target_has_mods && (alt_down || (now - hover_started_ms_) >= mod_mgr_detail::kHoverTargetKnobDwellMs))
      spotlight_state_ = SpotlightState::kHoverTargetKnob;
    else
      spotlight_state_ = SpotlightState::kIdle;
  }
  else if (flash_conn_idx_ >= 0) {
    spotlight_state_ = SpotlightState::kFlashConfirm;
  }
  else {
    spotlight_state_ = SpotlightState::kIdle;
  }

  float target_scrim = 0.0f;
  float target_ray = 0.0f;
  switch (spotlight_state_) {
    case SpotlightState::kIdle:             target_scrim = 0.0f;  target_ray = 0.0f; break;
    case SpotlightState::kHoverSource:      target_scrim = 0.36f; target_ray = 1.0f; break;
    case SpotlightState::kHoverChip:        target_scrim = 0.38f; target_ray = 1.0f; break;
    case SpotlightState::kHoverTargetBadge: target_scrim = 0.38f; target_ray = 1.0f; break;
    case SpotlightState::kHoverTargetKnob:  target_scrim = 0.34f; target_ray = 1.0f; break;
    case SpotlightState::kMapArmed:         target_scrim = 0.28f; target_ray = 1.0f; break;
    case SpotlightState::kDragging:         target_scrim = 0.28f; target_ray = 1.0f; break;
    case SpotlightState::kFlashConfirm:     target_scrim = 0.18f; target_ray = 1.0f; break;
  }

  // Smooth exponential Apple-fluid ease (tau_in = 65ms, tau_out = 95ms)
  float tau_scrim = (target_scrim > scrim_alpha_) ? 0.065f : 0.095f;
  float k_scrim = 1.0f - std::exp(-dt_sec / tau_scrim);
  scrim_alpha_ += (target_scrim - scrim_alpha_) * k_scrim;
  if (scrim_alpha_ < 0.002f && target_scrim == 0.0f)
    scrim_alpha_ = 0.0f;

  float tau_ray = (target_ray > ray_alpha_) ? 0.055f : 0.085f;
  float k_ray = 1.0f - std::exp(-dt_sec / tau_ray);
  ray_alpha_ += (target_ray - ray_alpha_) * k_ray;
  if (ray_alpha_ < 0.002f && target_ray == 0.0f)
    ray_alpha_ = 0.0f;

  // Advance traveling signal pulse & [MAP] breathing phase
  if (ray_alpha_ > 0.005f || armed_map_source_ != nullptr) {
    pulse_phase_ = std::fmod(pulse_phase_ + dt_sec * 0.72f, 1.0f);
    map_pulse_phase_ = std::fmod(map_pulse_phase_ + dt_sec * 1.25f, 1.0f);
  }

  // Smooth source readout decay
  float decay = std::clamp(mod_mgr_detail::kModSmoothDecay * dt_sec * 60.0f, 0.0f, 1.0f);
  for (auto& kv : modulation_source_readouts_) {
    if (kv.second == nullptr)
      continue;
    vital::poly_float raw = kv.second->value();
    bool active = !kv.second->isClearValue(raw);
    active_mod_values_[kv.first] = active;
    if (active) {
      vital::poly_float clamped = vital::utils::clamp(raw, 0.0f, 1.0f);
      smooth_mod_values_[kv.first] = vital::utils::interpolate(smooth_mod_values_[kv.first], clamped, decay);
    }
  }
}

void ModulationManager::buildSourceMetersPass(float full_w, float full_h) {
  int q = 0;
  for (auto& kv : modulation_source_readouts_) {
    auto btn_it = modulation_buttons_.find(kv.first);
    if (btn_it == modulation_buttons_.end() || kv.second == nullptr)
      continue;
    ModulationButton* btn = btn_it->second;
    if (!mod_mgr_detail::isVisibleInHierarchy(btn) || btn->isCompactMpePill())
      continue;
    if (!btn->isActiveModulation() && !btn->hasAnyModulation() && !btn->isMapArmed())
      continue;

    float raw = kv.second->value()[0];
    if (kv.second->isClearValue(raw))
      continue;
    float val = std::clamp(smooth_mod_values_[kv.first][0], 0.0f, 1.0f);
    if (val <= 0.01f)
      continue;

    Rectangle<int> m = getLocalArea(btn, btn->getMeterBounds());
    if (m.getWidth() <= 0 || m.getHeight() <= 2)
      continue;

    float fill_h = std::max(2.0f, static_cast<float>(m.getHeight()) * val);
    Rectangle<float> bar_rect(static_cast<float>(m.getX()),
                              static_cast<float>(m.getBottom()) - fill_h,
                              static_cast<float>(m.getWidth()),
                              fill_h);

    Colour fam_col = ModulationPalette::getPaletteForSource(kv.first).primary;
    if (q < source_meter_quads_->maxQuads()) {
      source_meter_quads_->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
      source_meter_quads_->setQuadPixelBounds(q, bar_rect, full_w, full_h);
      source_meter_quads_->setShaderValues(q, 0.0f, 1.0f, 0.0f, 1.0f);
      source_meter_quads_->setAuxValues(q, 0.0f, 0.0f, 1.5f, 0.0f);
      source_meter_quads_->setQuadColor(q, fam_col);
      q++;
    }
  }
  source_meter_quads_->setNumQuads(q);
}

void ModulationManager::buildChipsAndBadgesPass(float full_w, float full_h) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  // Fast dirty-hash check: skip redundant CPU formatting + GPU VBO uploads on steady-state idle frames!
  uint64_t cb_hash = 0xcbf29ce484222325ULL;
  cb_hash = mod_mgr_detail::mixHash(cb_hash, full_w);
  cb_hash = mod_mgr_detail::mixHash(cb_hash, full_h);
  cb_hash = mod_mgr_detail::mixHash(cb_hash, static_cast<float>(chip_hits_.size()));
  cb_hash = mod_mgr_detail::mixHash(cb_hash, static_cast<float>(badge_hits_.size()));
  cb_hash = mod_mgr_detail::mixHash(cb_hash, static_cast<float>(hovered_chip_conn_idx_));
  cb_hash = mod_mgr_detail::mixHash(cb_hash, static_cast<float>(hovered_badge_conn_idx_));
  cb_hash = mod_mgr_detail::mixHash(cb_hash, static_cast<float>(inline_drag_conn_idx_));
  cb_hash = mod_mgr_detail::mixHash(cb_hash, hovered_chip_close_x_ ? 1.0f : 0.0f);
  for (const auto& c : chip_hits_) {
    if (!c.is_overflow) {
      if (vital::ModulationConnection* conn = getConnection(c.connection_index)) {
        cb_hash = mod_mgr_detail::mixHash(cb_hash, conn->modulation_processor->currentBaseValue());
        cb_hash = mod_mgr_detail::mixHash(cb_hash, (conn->modulation_processor->isBipolar() ? 1.0f : 0.0f) +
                                                   (conn->modulation_processor->isBypassed() ? 2.0f : 0.0f));
      }
    }
  }
  for (const auto& b : badge_hits_) {
    if (!b.is_overflow) {
      if (vital::ModulationConnection* conn = getConnection(b.connection_index))
        cb_hash = mod_mgr_detail::mixHash(cb_hash, conn->modulation_processor->isBypassed() ? 1.0f : 0.0f);
    }
  }
  if (cb_hash == last_chip_badge_hash_ && last_chip_badge_hash_ != 0)
    return;
  last_chip_badge_hash_ = cb_hash;

  chip_badge_atlas_->clearDraws();
  int q = 0;
  int overflow_slot_cursor = 0;

  // 1. Source Tray Destination Pill Chips & +N / N MODS / N TARGETS Overflow Pills
  for (const auto& c : chip_hits_) {
    if (q >= chip_badge_quads_->maxQuads())
      break;

    ModFamily fam = ModulationPalette::getFamilyForSource(c.source_name);
    const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(fam);

    if (c.is_overflow) {
      chip_badge_quads_->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
      chip_badge_quads_->setQuadPixelBounds(q, c.bounds, full_w, full_h);
      chip_badge_quads_->setShaderValues(q, 0.0f, 1.0f, 0.0f, c.is_summary ? 0.28f : 0.35f);
      chip_badge_quads_->setAuxValues(q, 0.0f, 0.0f, 4.0f, 0.0f);
      chip_badge_quads_->setQuadColor(q, pal.primary);
      q++;

      // Dedicated overflow atlas pool (never collides with target-knob M1..M8 badge slots!)
      int ov_idx = overflow_slot_cursor++ % ModulationChipAtlas::kNumOverflowSlots;
      std::string ov_label = c.is_summary
                                 ? (std::to_string(c.overflow_count) + (c.narrow_mode ? " MODS" : " TARGETS"))
                                 : ("+" + std::to_string(c.overflow_count));
      chip_badge_atlas_->updateOverflowSlot(ov_idx, ov_label, fam, !c.is_summary,
                                            c.bounds.getWidth(), c.bounds.getHeight());
      chip_badge_atlas_->addSlotDraw(ModulationChipAtlas::kOverflowSlotStart + ov_idx, c.bounds, full_w, full_h);
      continue;
    }

    vital::ModulationConnection* conn = getConnection(c.connection_index);
    if (conn == nullptr)
      continue;

    float amt = conn->modulation_processor->currentBaseValue();
    bool bipolar = conn->modulation_processor->isBipolar();
    bool bypass = conn->modulation_processor->isBypassed();
    bool hovered = (hovered_chip_conn_idx_ == c.connection_index) || (inline_drag_conn_idx_ == c.connection_index);

    float f_min = 0.0f, f_max = 0.0f;
    mod_mgr_detail::computeChipFill(amt, bipolar, f_min, f_max);

    chip_badge_quads_->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
    chip_badge_quads_->setQuadPixelBounds(q, c.bounds, full_w, full_h);
    chip_badge_quads_->setShaderValues(q, f_min, f_max, 0.0f, hovered ? 1.0f : 0.0f);
    chip_badge_quads_->setAuxValues(q, bipolar ? 1.0f : 0.0f, bypass ? 1.0f : 0.0f, 4.0f,
                                    (hovered && hovered_chip_close_x_) ? 1.0f : 0.0f);
    chip_badge_quads_->setQuadColor(q, pal.primary);
    q++;

    FormattedChipLabel lbl = ModulationLabelFormatter::formatChipLabel(c.destination_name);
    std::string tag = c.narrow_mode ? lbl.narrow_tag : lbl.wide_tag;
    std::string pct = ModulationLabelFormatter::formatCompactPercent(amt, bipolar, !c.narrow_mode);

    chip_badge_atlas_->updateChipSlot(c.connection_index, tag, pct, fam, bipolar, bypass, hovered, c.narrow_mode,
                                      c.bounds.getWidth(), c.bounds.getHeight(),
                                      c.is_offpage ? c.offpage_tag : "");
    chip_badge_atlas_->addSlotDraw(ModulationChipAtlas::kChipSlotStart + c.connection_index,
                                   c.bounds, full_w, full_h);
  }

  // 2. Always-Visible Target Knob Source Micro-Badges ([M1][L1])
  for (const auto& b : badge_hits_) {
    if (q >= chip_badge_quads_->maxQuads())
      break;

    if (b.is_overflow) {
      chip_badge_quads_->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
      chip_badge_quads_->setQuadPixelBounds(q, b.bounds, full_w, full_h);
      chip_badge_quads_->setShaderValues(q, 0.0f, 0.0f, 0.0f, 0.35f);
      chip_badge_quads_->setAuxValues(q, 0.0f, 0.0f, 3.5f, 0.0f);
      chip_badge_quads_->setQuadColor(q, Colour(0xff9aa3b5));
      q++;

      int ov_idx = overflow_slot_cursor++ % ModulationChipAtlas::kNumOverflowSlots;
      chip_badge_atlas_->updateOverflowSlot(ov_idx, "+" + std::to_string(b.overflow_count),
                                            ModFamily::kMpeWheel, true,
                                            b.bounds.getWidth(), b.bounds.getHeight());
      chip_badge_atlas_->addSlotDraw(ModulationChipAtlas::kOverflowSlotStart + ov_idx, b.bounds, full_w, full_h);
      continue;
    }

    vital::ModulationConnection* conn = getConnection(b.connection_index);
    if (conn == nullptr)
      continue;

    ModFamily fam = ModulationPalette::getFamilyForSource(b.source_name);
    const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(fam);
    bool bypass = conn->modulation_processor->isBypassed();
    bool hovered = (hovered_badge_conn_idx_ == b.connection_index) || (inline_drag_conn_idx_ == b.connection_index);

    chip_badge_quads_->setCoordinates(q, -1.0f, -1.0f, 2.0f, 2.0f);
    chip_badge_quads_->setQuadPixelBounds(q, b.bounds, full_w, full_h);
    chip_badge_quads_->setShaderValues(q, 0.0f, 0.0f, 0.0f, hovered ? 1.0f : 0.15f);
    chip_badge_quads_->setAuxValues(q, 0.0f, bypass ? 1.0f : 0.0f, 3.5f, 0.0f);
    chip_badge_quads_->setQuadColor(q, pal.primary);
    q++;

    std::string code = ModulationPalette::getShortCode(b.source_name);
    chip_badge_atlas_->updateBadgeSlot(b.connection_index, code, fam, bypass, hovered,
                                       b.bounds.getWidth(), b.bounds.getHeight());
    chip_badge_atlas_->addSlotDraw(ModulationChipAtlas::kBadgeSlotStart + b.connection_index,
                                   b.bounds, full_w, full_h);
  }

  chip_badge_quads_->setNumQuads(q);
}

Point<float> ModulationManager::getSourceRayAnchor(const std::string& source_name,
                                                   Point<float>& out_tangent,
                                                   Rectangle<float>* out_source_cutout) const {
  auto it = modulation_buttons_.find(source_name);
  if (it != modulation_buttons_.end() && it->second != nullptr &&
      mod_mgr_detail::isVisibleInHierarchy(it->second)) {
    ModulationButton* btn = it->second;
    Rectangle<float> bounds = getLocalArea(btn, btn->getLocalBounds()).toFloat();
    if (out_source_cutout)
      *out_source_cutout = bounds.expanded(6.0f);
    if (btn->isHorizontalTray() || bounds.getY() > getHeight() * 0.72f) {
      out_tangent = Point<float>(0.0f, -1.0f);
      return Point<float>(bounds.getCentreX(), bounds.getY());
    }
    if (bounds.getX() > getWidth() * 0.50f) {
      out_tangent = Point<float>(-1.0f, 0.0f);
      return Point<float>(bounds.getX(), bounds.getCentreY());
    }
    out_tangent = Point<float>(0.45f, -0.89f);
    return Point<float>(bounds.getRight(), bounds.getCentreY());
  }

  // Off-page source (e.g. LFO/ENV on Mod tab while viewing Vocal & Pitch / FX Chain / Play):
  // anchor cleanly to the source's owning header tab!
  int src_tab = resolveSourceTab(source_name);
  Rectangle<float> tab_rect = (src_tab >= 0) ? getHeaderTabRect(src_tab) : Rectangle<float>();
  if (!tab_rect.isEmpty()) {
    if (out_source_cutout)
      *out_source_cutout = tab_rect.expanded(4.0f, 3.0f);
    out_tangent = Point<float>(0.0f, 1.0f);
    return Point<float>(tab_rect.getCentreX(), tab_rect.getBottom());
  }

  out_tangent = Point<float>(0.0f, -1.0f);
  return Point<float>(getWidth() * 0.5f, getHeight() * 0.85f);
}

bool ModulationManager::getTargetRayAnchor(const std::string& destination_name, Point<float> from_source,
                                           Point<float>& out_point, Point<float>& out_tangent,
                                           Rectangle<float>& out_cutout, float& out_cutout_radius,
                                           std::string& out_collapsed_prefix) const {
  out_collapsed_prefix.clear();

  const SliderBinding* binding = resolveVisibleBinding(destination_name);
  SynthSlider* slider = binding ? binding->slider : nullptr;

  // 1. Currently visible on active tab
  if (slider != nullptr && mod_mgr_detail::isVisibleInHierarchy(slider)) {
    Rectangle<float> sb = getLocalArea(slider, slider->getLocalBounds()).toFloat();

    // If inside a scrollable Viewport (e.g. FX Chain) and scrolled out of view, anchor cleanly to viewport edge!
    if (binding->viewport && !isRectVisibleInViewport(slider, sb)) {
      Rectangle<float> vp_rect = getLocalArea(binding->viewport, binding->viewport->getLocalBounds()).toFloat();
      bool above = sb.getCentreY() < vp_rect.getCentreY();
      float edge_x = std::clamp(sb.getCentreX(), vp_rect.getX() + 24.0f, vp_rect.getRight() - 24.0f);
      float edge_y = above ? vp_rect.getY() : vp_rect.getBottom();
      out_collapsed_prefix = above ? "SCROLL UP: " : "SCROLL DN: ";
      out_point = Point<float>(edge_x, edge_y);
      out_tangent = Point<float>(0.0f, above ? 1.0f : -1.0f);
      out_cutout = Rectangle<float>(edge_x - 36.0f, edge_y - 10.0f, 72.0f, 20.0f);
      out_cutout_radius = 8.0f;
      return true;
    }

    if (binding->meter && binding->meter->isRotary()) {
      Point<float> center = binding->meter->getCenterInParent();
      float r = binding->meter->getOuterRadiusPx() + 3.0f;
      Point<float> dir = mod_mgr_detail::safeUnit(from_source - center, Point<float>(0.0f, 1.0f));
      out_point = center + dir * r;
      out_tangent = dir;
      out_cutout = Rectangle<float>(center.x - r - 6.0f, center.y - r - 6.0f, (r + 6.0f) * 2.0f, (r + 6.0f) * 2.0f);
      out_cutout_radius = r + 6.0f;
      return true;
    }

    Point<float> center = sb.getCentre();
    Point<float> dir = mod_mgr_detail::safeUnit(from_source - center, Point<float>(0.0f, 1.0f));
    out_point = Point<float>(std::clamp(center.x + dir.x * (sb.getWidth() * 0.5f), sb.getX(), sb.getRight()),
                             std::clamp(center.y + dir.y * (sb.getHeight() * 0.5f), sb.getY(), sb.getBottom()));
    out_tangent = dir;
    out_cutout = sb.expanded(6.0f, 6.0f);
    out_cutout_radius = 8.0f;
    return true;
  }

  // 2. Dynamic All-Tab Cross-Page Routing (works for ALL tabs: Play, Synth/Vocal, FX Chain, Mod, Setup, 6+ tabs!)
  int cur_tab = getCurrentActiveTab();
  int target_tab = resolveSliderTab(slider, destination_name);
  if (target_tab >= 0 && target_tab != cur_tab) {
    Rectangle<float> tab_rect = getHeaderTabRect(target_tab);
    if (!tab_rect.isEmpty()) {
      out_collapsed_prefix = getHeaderTabName(target_tab) + ": ";
      out_point = Point<float>(tab_rect.getCentreX(), tab_rect.getBottom());
      out_tangent = Point<float>(0.0f, 1.0f);
      out_cutout = tab_rect.expanded(4.0f, 3.0f);
      out_cutout_radius = 8.0f;
      return true;
    }
  }

  // 3. Collapsed module graceful fallback on the current tab (e.g. collapsed OSC 3 / SMP / FILTER 2 dock strip)
  if (slider != nullptr) {
    Component* p = slider->getParentComponent();
    while (p && p != getParentComponent()) {
      if (p->isVisible() && p->getWidth() > 20 && p->getHeight() > 14) {
        Rectangle<float> pb = getLocalArea(p, p->getLocalBounds()).toFloat();
        out_collapsed_prefix = "EXPAND: ";
        out_point = Point<float>(pb.getCentreX(), pb.getBottom());
        out_tangent = Point<float>(0.0f, 1.0f);
        out_cutout = pb.expanded(4.0f, 4.0f);
        out_cutout_radius = 8.0f;
        return true;
      }
      p = p->getParentComponent();
    }
  }
  return false;
}

void ModulationManager::syncHeaderTabBadges(const std::string& active_source,
                                            float full_w, float full_h,
                                            int& oq, int& overflow_cursor) {
  tab_badge_hits_.clear();
  FullInterface* fi = findParentComponentOfClass<FullInterface>();

  auto clearNativeIfNeeded = [&]() {
    if (native_tab_badges_active_ || !last_pushed_tab_badges_.empty()) {
      mod_mgr_detail::fiClearTabModBadgesImpl(fi, 0);
      native_tab_badges_active_ = false;
      last_pushed_tab_badges_.clear();
    }
  };

  if (active_source.empty()) {
    clearNativeIfNeeded();
    return;
  }

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  SynthBase* synth = parent->getSynth();
  int cur_tab = getCurrentActiveTab();
  int num_tabs = getHeaderTabCount();

  std::map<int, int> tab_counts;
  std::map<int, std::string> tab_first_dest;
  for (vital::ModulationConnection* c : synth->getSourceConnections(active_source)) {
    if (c == nullptr || c->destination_name.empty())
      continue;
    const SliderBinding* vis_b = resolveVisibleBinding(c->destination_name);
    if (vis_b && vis_b->slider && mod_mgr_detail::isVisibleInHierarchy(vis_b->slider))
      continue;
    int dst_tab = resolveSliderTab(vis_b ? vis_b->slider : nullptr, c->destination_name);
    if (dst_tab >= 0 && dst_tab < num_tabs && dst_tab != cur_tab) {
      tab_counts[dst_tab]++;
      if (tab_first_dest.count(dst_tab) == 0)
        tab_first_dest[dst_tab] = c->destination_name;
    }
  }

  if (tab_counts.empty()) {
    clearNativeIfNeeded();
    return;
  }

  ModFamily fam = ModulationPalette::getFamilyForSource(active_source);
  const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(fam);
  float ratio = std::max(0.85f, getSizeRatio());

  // Only push native TabSelector badge updates on actual state diff (zero 60Hz redoImage churn!).
  std::map<int, std::pair<int, uint32_t>> desired_badges;
  for (const auto& kv : tab_counts)
    desired_badges[kv.first] = { kv.second, pal.primary.getARGB() };

  bool handled_natively = native_tab_badges_active_;
  if (fi && desired_badges != last_pushed_tab_badges_) {
    handled_natively = false;
    mod_mgr_detail::fiClearTabModBadgesImpl(fi, 0);
    for (const auto& kv : tab_counts) {
      if (mod_mgr_detail::fiSetTabModBadgeImpl(fi, kv.first, kv.second, pal.primary, 0))
        handled_natively = true;
    }
    native_tab_badges_active_ = handled_natively;
    last_pushed_tab_badges_ = desired_badges;
  }

  int badge_idx = 0;
  for (const auto& kv : tab_counts) {
    Rectangle<float> tr = getHeaderTabRect(kv.first);
    if (tr.isEmpty())
      continue;

    float bw = std::round((kv.second >= 10 ? 22.0f : 17.0f) * ratio);
    float bh = std::round(15.0f * ratio);
    Rectangle<float> br(tr.getRight() - bw - 2.0f * ratio, tr.getY() + 1.0f * ratio, bw, bh);

    TabBadgeHitItem hit;
    hit.bounds = br.expanded(3.0f, 3.0f);
    hit.tab_index = kv.first;
    hit.count = kv.second;
    hit.source_name = active_source;
    hit.first_dest_name = tab_first_dest[kv.first];
    tab_badge_hits_.push_back(std::move(hit));

    // Only draw GPU overlay pill badge when TabSelector isn't already painting native badges (zero double-draw!)
    if (!handled_natively && oq < overlay_quads_->maxQuads()) {
      bool hov = (hovered_tab_badge_idx_ == badge_idx);
      overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
      overlay_quads_->setQuadPixelBounds(oq, br, full_w, full_h);
      overlay_quads_->setShaderValues(oq, 0.0f, 1.0f, 0.0f, hov ? 1.0f : 0.85f);
      overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, bh * 0.5f, 0.0f);
      overlay_quads_->setQuadColor(oq, pal.primary);
      oq++;

      int ov_slot = overflow_cursor++ % ModulationChipAtlas::kNumOverflowSlots;
      overlay_atlas_->updateOverflowSlot(ov_slot, std::to_string(kv.second), fam, true,
                                         br.getWidth(), br.getHeight());
      overlay_atlas_->addSlotDraw(ModulationChipAtlas::kOverflowSlotStart + ov_slot, br, full_w, full_h);
    }
    badge_idx++;
  }
}

void ModulationManager::buildSpotlightAndOverlayPass(float full_w, float full_h) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  SynthBase* synth = parent->getSynth();
  vital::ModulationConnectionBank& bank = synth->getModulationBank();

  spotlight_scrim_->setScrimAlpha(scrim_alpha_);
  spotlight_scrim_->clearCutouts();
  bezier_rays_->clearRays();
  bezier_rays_->setAlpha(ray_alpha_);
  arrival_pulse_quads_->setNumQuads(0);

  overlay_atlas_->clearDraws();
  int oq = 0;
  int pill_slot = 0;
  int overflow_cursor = 0;

  // Resolve currently focused source for live off-page header tab badges
  std::string badge_source;
  if (armed_map_source_ != nullptr)
    badge_source = armed_map_source_->getName().toStdString();
  else if (dragging_ && current_source_ != nullptr)
    badge_source = current_source_->getName().toStdString();
  else if (popover_open_ && !popover_is_target_mode_)
    badge_source = popover_key_;
  else if (!hovered_source_name_.empty())
    badge_source = hovered_source_name_;
  else if (!hovered_overflow_source_.empty())
    badge_source = hovered_overflow_source_;
  else if (hovered_chip_conn_idx_ >= 0) {
    if (vital::ModulationConnection* c = getConnection(hovered_chip_conn_idx_))
      badge_source = c->source_name;
  }
  syncHeaderTabBadges(badge_source, full_w, full_h, oq, overflow_cursor);

  auto addFloatingPill = [&](Rectangle<float> rect, const std::string& text, Colour accent, Colour txt_col) {
    if (oq >= overlay_quads_->maxQuads() || pill_slot >= ModulationChipAtlas::kNumPillSlots)
      return;
    rect.setX(std::clamp(rect.getX(), 6.0f, std::max(6.0f, full_w - rect.getWidth() - 6.0f)));
    rect.setY(std::clamp(rect.getY(), 6.0f, std::max(6.0f, full_h - rect.getHeight() - 6.0f)));

    overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
    overlay_quads_->setQuadPixelBounds(oq, rect, full_w, full_h);
    overlay_quads_->setShaderValues(oq, 0.0f, 0.0f, 0.0f, 0.85f);
    overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 6.0f, 0.0f);
    overlay_quads_->setQuadColor(oq, accent);
    oq++;

    overlay_atlas_->updatePillSlot(pill_slot, text, accent, txt_col, true,
                                   rect.getWidth(), rect.getHeight());
    overlay_atlas_->addSlotDraw(ModulationChipAtlas::kPillSlotStart + pill_slot, rect, full_w, full_h);
    pill_slot++;
  };

  // --- Collect Spotlight Connections & Build Cutouts + Bezier Signal Rays + Real-Unit Pills ---
  if (ray_alpha_ > 0.005f) {
    struct ActiveRayItem {
      int conn_index = -1;
      bool focused = true;
    };
    std::vector<ActiveRayItem> ray_items;

    int single_focus_conn = (inline_drag_conn_idx_ >= 0) ? inline_drag_conn_idx_
                            : ((map_drag_conn_idx_ >= 0) ? map_drag_conn_idx_
                               : ((hovered_chip_conn_idx_ >= 0) ? hovered_chip_conn_idx_
                                  : ((hovered_badge_conn_idx_ >= 0) ? hovered_badge_conn_idx_ : flash_conn_idx_)));

    if (single_focus_conn >= 0) {
      if (vital::ModulationConnection* c = getConnection(single_focus_conn)) {
        if (!c->source_name.empty() && !c->destination_name.empty()) {
          ray_items.push_back({ single_focus_conn, true });
          // Add faint sibling context rays from same source
          for (vital::ModulationConnection* sib : synth->getSourceConnections(c->source_name)) {
            int sidx = sib->modulation_processor->index();
            if (sidx != single_focus_conn && ray_items.size() < 8)
              ray_items.push_back({ sidx, false });
          }
        }
      }
    }
    else if (armed_map_source_ != nullptr) {
      std::string src = armed_map_source_->getName().toStdString();
      for (vital::ModulationConnection* c : synth->getSourceConnections(src))
        ray_items.push_back({ c->modulation_processor->index(), true });
      Rectangle<float> sb = getLocalArea(armed_map_source_, armed_map_source_->getLocalBounds()).toFloat().expanded(6.0f);
      spotlight_scrim_->addCutout(sb, full_h, 8.0f);
    }
    else if (dragging_ && current_source_ != nullptr) {
      Rectangle<float> sb = getLocalArea(current_source_, current_source_->getLocalBounds()).toFloat().expanded(6.0f);
      spotlight_scrim_->addCutout(sb, full_h, 8.0f);

      std::string src = current_source_->getName().toStdString();
      Colour fam_col = ModulationPalette::getPaletteForSource(src).primary;
      Point<float> t0;
      Point<float> p0 = getSourceRayAnchor(src, t0);
      Point<float> p3 = mouse_drag_position_.toFloat();
      Point<float> t3 = mod_mgr_detail::safeUnit(p0 - p3, Point<float>(0.0f, 1.0f));
      bool snapped = false;
      std::string pill_txt = mod_mgr_detail::formatSourceTitle(synth, src) + " -> DROP ON KNOB";

      if (temporarily_set_destination_ && temporarily_set_synth_slider_) {
        std::string dest = temporarily_set_destination_->getName().toStdString();
        Rectangle<float> cut;
        float cut_r = 12.0f;
        std::string col_pref;
        if (getTargetRayAnchor(dest, p0, p3, t3, cut, cut_r, col_pref)) {
          spotlight_scrim_->addCutout(cut, full_h, cut_r);
          snapped = true;
        }
        if (vital::ModulationConnection* c = getConnection(src, dest)) {
          float amt = c->modulation_processor->currentBaseValue();
          bool bip = c->modulation_processor->isBipolar();
          std::string tag = ModulationLabelFormatter::formatChipLabel(dest).wide_tag;
          std::string unit = ModulationLabelFormatter::formatUnitDelta(temporarily_set_synth_slider_, dest, amt, bip);
          pill_txt = ModulationPalette::getShortCode(src) + " -> " + tag + " " + unit + " [WHEEL]";
        }
      }

      // Drag-over-tab dwell progress bar & clear preview pill
      if (drag_hover_tab_ >= 0) {
        Rectangle<float> tr = getHeaderTabRect(drag_hover_tab_);
        if (!tr.isEmpty() && oq < overlay_quads_->maxQuads()) {
          float elapsed = static_cast<float>(Time::currentTimeMillis() - drag_hover_tab_start_ms_);
          float prog = std::clamp(elapsed / static_cast<float>(mod_mgr_detail::kDragTabSwitchDwellMs), 0.0f, 1.0f);
          overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
          overlay_quads_->setQuadPixelBounds(oq, tr.expanded(2.0f, 2.0f), full_w, full_h);
          overlay_quads_->setShaderValues(oq, 0.0f, prog, 0.0f, 0.95f);
          overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 6.0f, 0.0f);
          overlay_quads_->setQuadColor(oq, fam_col);
          oq++;
          spotlight_scrim_->addCutout(tr.expanded(4.0f, 3.0f), full_h, 8.0f);
          pill_txt = "HOLD TO OPEN " + getHeaderTabName(drag_hover_tab_) + "...";
        }
      }

      BezierRaySpec drag_ray;
      drag_ray.p0 = p0;
      drag_ray.p3 = p3;
      drag_ray.t0 = t0;
      drag_ray.t3 = t3;
      drag_ray.color = fam_col;
      drag_ray.pulse_phase = pulse_phase_;
      drag_ray.activity = 1.0f;
      drag_ray.dashed = !snapped;
      drag_ray.focused = true;
      bezier_rays_->addRay(drag_ray);

      // Cursor-following live drag preview pill
      float ratio = std::max(0.85f, getSizeRatio());
      float pill_h = std::round(24.0f * ratio);
      float text_w = Fonts::instance()->proportional_regular()
                         .withPointHeight(std::clamp(pill_h * 0.56f, 11.5f, 26.0f))
                         .getStringWidthFloat(NovaType::ascii(String(pill_txt)));
      float pw = std::clamp(text_w + 26.0f * ratio, 120.0f * ratio, 256.0f * ratio);
      Rectangle<float> preview_rect(mouse_drag_position_.x + 14.0f * ratio,
                                    mouse_drag_position_.y - pill_h - 4.0f * ratio, pw, pill_h);
      addFloatingPill(preview_rect, pill_txt, fam_col, Colour(0xfff2f5f9));
    }
    else if (spotlight_state_ == SpotlightState::kHoverSource &&
             (!hovered_source_name_.empty() || !hovered_overflow_source_.empty())) {
      const std::string& hsrc = !hovered_source_name_.empty() ? hovered_source_name_ : hovered_overflow_source_;
      for (vital::ModulationConnection* c : synth->getSourceConnections(hsrc))
        ray_items.push_back({ c->modulation_processor->index(), true });
    }
    else if (spotlight_state_ == SpotlightState::kHoverTargetKnob && !hovered_target_name_.empty()) {
      for (vital::ModulationConnection* c : synth->getDestinationConnections(hovered_target_name_))
        ray_items.push_back({ c->modulation_processor->index(), true });
    }

    int total_rays = static_cast<int>(ray_items.size());
    std::set<std::string> cutout_sources;
    int header_pill_stack = 0;

    for (int i = 0; i < total_rays && i < BezierRayRenderer::kMaxVisibleRays; ++i) {
      vital::ModulationConnection* c = bank.atIndex(ray_items[i].conn_index);
      if (c == nullptr || c->source_name.empty() || c->destination_name.empty())
        continue;

      Point<float> t0;
      Rectangle<float> src_cutout;
      Point<float> p0 = getSourceRayAnchor(c->source_name, t0, &src_cutout);
      if (cutout_sources.insert(c->source_name).second && !src_cutout.isEmpty())
        spotlight_scrim_->addCutout(src_cutout, full_h, 8.0f);

      Point<float> p3, t3;
      Rectangle<float> cut;
      float cut_r = 12.0f;
      std::string collapsed_prefix;
      if (!getTargetRayAnchor(c->destination_name, p0, p3, t3, cut, cut_r, collapsed_prefix))
        continue;

      spotlight_scrim_->addCutout(cut, full_h, cut_r);

      bool bypass = c->modulation_processor->isBypassed();
      float amt = c->modulation_processor->currentBaseValue();
      bool bip = c->modulation_processor->isBipolar();
      const ModFamilyPalette& pal = bypass ? ModulationPalette::getBypassedPalette()
                                           : ModulationPalette::getPaletteForSource(c->source_name);

      float live_act = 0.45f;
      if (connection_amount_readouts_[ray_items[i].conn_index]) {
        vital::poly_float v = connection_amount_readouts_[ray_items[i].conn_index]->value();
        if (!connection_amount_readouts_[ray_items[i].conn_index]->isClearValue(v))
          live_act = std::clamp(0.25f + std::fabs(v[0]) * 1.4f, 0.25f, 1.0f);
      }

      BezierRaySpec ray;
      ray.p0 = p0;
      ray.p3 = p3;
      ray.t0 = t0;
      ray.t3 = t3;
      ray.color = pal.primary.withMultipliedAlpha(ray_items[i].focused ? 1.0f : 0.26f);
      ray.pulse_phase = pulse_phase_;
      ray.activity = bypass ? 0.15f : live_act;
      ray.fan_offset = (static_cast<float>(i) - 0.5f * static_cast<float>(total_rays - 1)) * 14.0f;
      ray.dashed = bypass;
      ray.focused = ray_items[i].focused;
      bezier_rays_->addRay(ray);

      // Real-unit readout pill on focused targets (+2.8 kHz, -12 ct, +/-28%)
      if (ray_items[i].focused && pill_slot < 10) {
        const SliderBinding* vis_b = resolveVisibleBinding(c->destination_name);
        SynthSlider* sl = vis_b ? vis_b->slider : nullptr;
        std::string unit = ModulationLabelFormatter::formatUnitDelta(sl, c->destination_name, amt, bip);
        std::string label = collapsed_prefix.empty()
                                ? (ModulationPalette::getShortCode(c->source_name) + " " + unit)
                                : (collapsed_prefix + ModulationLabelFormatter::formatChipLabel(c->destination_name).wide_tag + " " + unit);
        if (bypass)
          label += " (OFF)";

        float ratio = std::max(0.85f, getSizeRatio());
        float pill_h = std::round(22.0f * ratio);
        float text_w = Fonts::instance()->proportional_regular()
                           .withPointHeight(std::clamp(pill_h * 0.56f, 11.5f, 26.0f))
                           .getStringWidthFloat(NovaType::ascii(String(label)));
        float pw = std::clamp(text_w + 26.0f * ratio, 72.0f * ratio, 256.0f * ratio);
        float pill_x = cut.getCentreX() - pw * 0.5f;
        float pill_y = cut.getY() - pill_h - 3.0f * ratio;
        if (!collapsed_prefix.empty() || pill_y < 10.0f) {
          // Anchor cleanly below header tabs / top-edge controls so track pill & tab labels are never occluded
          pill_y = cut.getBottom() + 8.0f * ratio;
          if (!collapsed_prefix.empty()) {
            float min_x = std::max(6.0f, cut.getX() - 48.0f * ratio);
            pill_x = std::max(pill_x, min_x);
            pill_y += static_cast<float>(header_pill_stack) * (pill_h + 4.0f * ratio);
            header_pill_stack++;
          }
        }
        Rectangle<float> pill_rect(pill_x, pill_y, pw, pill_h);
        addFloatingPill(pill_rect, label, pal.primary, Colour(0xfff2f5f9));
      }
    }
  }

  // --- Arrival Radial Spotlight Pulse (60fps expanding double-ring after cross-page jump!) ---
  long long now_ms = Time::currentTimeMillis();
  if (now_ms < arrival_until_ms_ && arrival_until_ms_ > arrival_start_ms_) {
    float t = std::clamp(static_cast<float>(now_ms - arrival_start_ms_) /
                             static_cast<float>(arrival_until_ms_ - arrival_start_ms_),
                         0.0f, 1.0f);
    // Smooth cubic ease-out radius expansion + graceful fade
    float ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    float fade = (t < 0.15f) ? (t / 0.15f) : (1.0f - (t - 0.15f) / 0.85f);
    fade = std::clamp(fade, 0.0f, 1.0f);

    Point<float> pulse_center;
    float base_radius = 24.0f * std::max(0.85f, getSizeRatio());
    bool have_pulse = false;
    if (!arrival_param_name_.empty()) {
      const SliderBinding* ab = resolveVisibleBinding(arrival_param_name_);
      if (ab && ab->slider && mod_mgr_detail::isVisibleInHierarchy(ab->slider)) {
        if (ab->meter && ab->meter->isRotary()) {
          pulse_center = ab->meter->getCenterInParent();
          base_radius = std::max(16.0f, ab->meter->getOuterRadiusPx() + 4.0f);
        }
        else {
          Rectangle<float> sb = getLocalArea(ab->slider, ab->slider->getLocalBounds()).toFloat();
          pulse_center = sb.getCentre();
          base_radius = std::max(16.0f, std::min(sb.getWidth(), sb.getHeight()) * 0.55f);
        }
        have_pulse = true;
      }
    }
    else if (!arrival_source_name_.empty() && modulation_buttons_.count(arrival_source_name_)) {
      ModulationButton* btn = modulation_buttons_[arrival_source_name_];
      if (btn && mod_mgr_detail::isVisibleInHierarchy(btn)) {
        Rectangle<float> bb = getLocalArea(btn, btn->getLocalBounds()).toFloat();
        pulse_center = bb.getCentre();
        base_radius = std::max(18.0f, std::min(bb.getWidth(), bb.getHeight()) * 0.6f);
        have_pulse = true;
      }
    }

    if (have_pulse) {
      int aq = 0;
      float r1 = base_radius + ease * 28.0f * std::max(0.85f, getSizeRatio());
      Rectangle<float> ring1(pulse_center.x - r1, pulse_center.y - r1, r1 * 2.0f, r1 * 2.0f);
      arrival_pulse_quads_->setCoordinates(aq, -1.0f, -1.0f, 2.0f, 2.0f);
      arrival_pulse_quads_->setQuadPixelBounds(aq, ring1.expanded(ModulationMeter::kHaloPadPx), full_w, full_h);
      arrival_pulse_quads_->setShaderValues(aq, -vital::kPi, vital::kPi, 0.0f, 0.0f);
      arrival_pulse_quads_->setAuxValues(aq, 0.0f, 0.0f, 0.0f, 0.0f);
      arrival_pulse_quads_->setQuadColor(aq, arrival_color_.withAlpha(0.92f * fade));
      aq++;

      // Second delayed echo ring for tactile Apple-like ripple polish
      float t2 = std::clamp((t - 0.18f) / 0.82f, 0.0f, 1.0f);
      if (t2 > 0.0f && t2 < 1.0f) {
        float ease2 = 1.0f - (1.0f - t2) * (1.0f - t2) * (1.0f - t2);
        float fade2 = (1.0f - t2) * 0.65f;
        float r2 = base_radius + ease2 * 40.0f * std::max(0.85f, getSizeRatio());
        Rectangle<float> ring2(pulse_center.x - r2, pulse_center.y - r2, r2 * 2.0f, r2 * 2.0f);
        arrival_pulse_quads_->setCoordinates(aq, -1.0f, -1.0f, 2.0f, 2.0f);
        arrival_pulse_quads_->setQuadPixelBounds(aq, ring2.expanded(ModulationMeter::kHaloPadPx), full_w, full_h);
        arrival_pulse_quads_->setShaderValues(aq, -vital::kPi, vital::kPi, 0.0f, 0.0f);
        arrival_pulse_quads_->setAuxValues(aq, 0.0f, 0.0f, 0.0f, 0.0f);
        arrival_pulse_quads_->setQuadColor(aq, arrival_color_.withAlpha(fade2));
        aq++;
      }
      arrival_pulse_quads_->setNumQuads(aq);
    }
  }

  // --- Clickable [< BACK TO <PREV TAB>] Breadcrumb Pill ---
  if (isBackBreadcrumbActive()) {
    Rectangle<float> back_rect = getBackBreadcrumbBounds();
    long long rem_ms = return_breadcrumb_until_ms_ - now_ms;
    float back_alpha = (rem_ms < 800) ? std::clamp(static_cast<float>(rem_ms) / 800.0f, 0.0f, 1.0f) : 1.0f;
    Colour accent = hovered_back_pill_ ? Colour(0xff64d2ff) : Colour(0xff33c2ff);
    std::string txt = "< BACK TO " + return_tab_label_;
    addFloatingPill(back_rect, txt, accent.withMultipliedAlpha(back_alpha),
                    Colour(hovered_back_pill_ ? 0xffffffff : 0xffe4e7eb).withMultipliedAlpha(back_alpha));
  }

  // --- [MAP] Mode Active Top Banner Pill ---
  if (armed_map_source_ != nullptr) {
    std::string src = armed_map_source_->getName().toStdString();
    Colour fam_col = ModulationPalette::getPaletteForSource(src).primary;
    Rectangle<float> banner = getMapBannerBounds();
    Rectangle<float> done_btn = getMapDoneButtonBounds();
    std::string msg = "MAP " + mod_mgr_detail::formatSourceTitle(synth, src) + " | DRAG ANY KNOB | ESC";
    if (oq < overlay_quads_->maxQuads() && pill_slot < ModulationChipAtlas::kNumPillSlots) {
      overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
      overlay_quads_->setQuadPixelBounds(oq, banner, full_w, full_h);
      overlay_quads_->setShaderValues(oq, 0.0f, 0.0f, 0.0f, 0.35f);
      overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 5.0f, 0.0f);
      overlay_quads_->setQuadColor(oq, fam_col);
      oq++;

      Rectangle<float> text_rect = banner.withTrimmedRight(done_btn.getWidth() + 6.0f);
      overlay_atlas_->updatePillSlot(pill_slot, msg, fam_col.withAlpha(0.0f), Colour(0xfff2f5f9), false,
                                     text_rect.getWidth(), text_rect.getHeight());
      overlay_atlas_->addSlotDraw(ModulationChipAtlas::kPillSlotStart + pill_slot, text_rect, full_w, full_h);
      pill_slot++;
    }
    if (oq < overlay_quads_->maxQuads() && pill_slot < ModulationChipAtlas::kNumPillSlots) {
      overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
      overlay_quads_->setQuadPixelBounds(oq, done_btn, full_w, full_h);
      overlay_quads_->setShaderValues(oq, 0.0f, 1.0f, 0.0f, 1.0f);
      overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 4.0f, 0.0f);
      overlay_quads_->setQuadColor(oq, fam_col);
      oq++;

      overlay_atlas_->updatePillSlot(pill_slot, "DONE", fam_col, Colour(0xffffffff), false,
                                     done_btn.getWidth(), done_btn.getHeight());
      overlay_atlas_->addSlotDraw(ModulationChipAtlas::kPillSlotStart + pill_slot, done_btn, full_w, full_h);
      pill_slot++;
    }
  }

  // --- Overflow / Target Inspector Popover ---
  if (popover_open_ && !popover_rows_.empty()) {
    Colour accent = popover_is_target_mode_
                        ? Colour(0xff64d2ff)
                        : ModulationPalette::getPaletteForSource(popover_key_).primary;

    if (oq < overlay_quads_->maxQuads()) {
      overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
      overlay_quads_->setQuadPixelBounds(oq, popover_bounds_, full_w, full_h);
      overlay_quads_->setShaderValues(oq, 0.0f, 0.0f, 0.0f, 0.45f);
      overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 8.0f, 0.0f);
      overlay_quads_->setQuadColor(oq, accent);
      oq++;
    }

    // Popover header
    if (pill_slot < ModulationChipAtlas::kNumPillSlots) {
      std::string hdr = popover_is_target_mode_
                            ? ("MODS -> " + ModulationLabelFormatter::formatChipLabel(popover_key_).wide_tag)
                            : (mod_mgr_detail::formatSourceTitle(synth, popover_key_) + " ROUTES");
      float pop_ratio = std::max(0.85f, getSizeRatio());
      Rectangle<float> hdr_rect(popover_bounds_.getX() + 4.0f * pop_ratio, popover_bounds_.getY() + 3.0f * pop_ratio,
                                popover_bounds_.getWidth() - 8.0f * pop_ratio, std::round(20.0f * pop_ratio));
      overlay_atlas_->updatePillSlot(pill_slot, hdr, accent, Colour(0xffe4e7eb), true,
                                     hdr_rect.getWidth(), hdr_rect.getHeight());
      overlay_atlas_->addSlotDraw(ModulationChipAtlas::kPillSlotStart + pill_slot, hdr_rect, full_w, full_h);
      pill_slot++;
    }

    for (int i = 0; i < static_cast<int>(popover_rows_.size()); ++i) {
      const auto& r = popover_rows_[i];
      vital::ModulationConnection* conn = getConnection(r.connection_index);
      if (conn == nullptr)
        continue;

      ModFamily fam = ModulationPalette::getFamilyForSource(r.source_name);
      const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(fam);
      float amt = conn->modulation_processor->currentBaseValue();
      bool bip = conn->modulation_processor->isBipolar();
      bool str = conn->modulation_processor->isStereo();
      bool byp = conn->modulation_processor->isBypassed();
      bool hov = (hovered_popover_row_idx_ == i);

      float f0 = 0.0f, f1 = 0.0f;
      mod_mgr_detail::computeChipFill(amt, bip, f0, f1);

      if (oq < overlay_quads_->maxQuads()) {
        overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
        overlay_quads_->setQuadPixelBounds(oq, r.row_bounds, full_w, full_h);
        overlay_quads_->setShaderValues(oq, f0, f1, 0.0f, hov ? 0.9f : 0.1f);
        overlay_quads_->setAuxValues(oq, bip ? 1.0f : 0.0f, byp ? 1.0f : 0.0f, 4.0f, 0.0f);
        overlay_quads_->setQuadColor(oq, pal.primary);
        oq++;
      }

      // Row text (uses chip slot in overlay_atlas_)
      std::string title = popover_is_target_mode_
                              ? ModulationPalette::getShortCode(r.source_name)
                              : ModulationLabelFormatter::formatChipLabel(r.destination_name).wide_tag;
      std::string pct = ModulationLabelFormatter::formatCompactPercent(amt, bip, true);
      std::string off_tag;
      if (!popover_is_target_mode_) {
        const SliderBinding* vis_b = resolveVisibleBinding(r.destination_name);
        if (!(vis_b && vis_b->slider && mod_mgr_detail::isVisibleInHierarchy(vis_b->slider))) {
          int dst_tab = resolveSliderTab(vis_b ? vis_b->slider : nullptr, r.destination_name);
          if (dst_tab >= 0 && dst_tab != getCurrentActiveTab())
            off_tag = mod_mgr_detail::shortTabCode(dst_tab);
        }
      }
      Rectangle<float> text_rect(r.row_bounds.getX(), r.row_bounds.getY(),
                                 std::max(40.0f, r.jump_bounds.getX() - r.row_bounds.getX() - 2.0f),
                                 r.row_bounds.getHeight());
      overlay_atlas_->updateChipSlot(r.connection_index, title, pct, fam, bip, byp, false, false,
                                     text_rect.getWidth(), text_rect.getHeight(), off_tag);
      overlay_atlas_->addSlotDraw(ModulationChipAtlas::kChipSlotStart + r.connection_index, text_rect, full_w, full_h);

      // Inline mini-buttons: [->] [+/-] [LR] [ON] [x]
      auto drawMiniBtn = [&](Rectangle<float> br, const std::string& label, bool active, int badge_slot) {
        if (oq >= overlay_quads_->maxQuads())
          return;
        overlay_quads_->setCoordinates(oq, -1.0f, -1.0f, 2.0f, 2.0f);
        overlay_quads_->setQuadPixelBounds(oq, br, full_w, full_h);
        overlay_quads_->setShaderValues(oq, 0.0f, active ? 1.0f : 0.0f, 0.0f, active ? 0.85f : 0.15f);
        overlay_quads_->setAuxValues(oq, 0.0f, 0.0f, 3.0f, 0.0f);
        overlay_quads_->setQuadColor(oq, active ? pal.primary : Colour(0xff6e7687));
        oq++;

        int bs = std::clamp(badge_slot, 0, ModulationChipAtlas::kNumBadgeSlots - 1);
        overlay_atlas_->updateBadgeSlot(bs, label, fam, !active, active,
                                        br.getWidth(), br.getHeight());
        overlay_atlas_->addSlotDraw(ModulationChipAtlas::kBadgeSlotStart + bs, br, full_w, full_h);
      };

      int b_base = (i * 5) % 55;
      drawMiniBtn(r.jump_bounds,    "->",  hov, b_base);
      drawMiniBtn(r.bipolar_bounds, "+/-", bip, b_base + 1);
      drawMiniBtn(r.stereo_bounds,  "LR",  str, b_base + 2);
      drawMiniBtn(r.bypass_bounds,  byp ? "OFF" : "ON", !byp, b_base + 3);
      drawMiniBtn(r.remove_bounds,  "x",   hov, b_base + 4);
    }
  }

  overlay_quads_->setNumQuads(oq);
}

// PASS 2 (Z3..Z6): Source Meters, Chips, Target Badges, SDF Scrim, Bezier Rays, Arrival Pulse, Floating Pills
void ModulationManager::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  if (!animate || getWidth() <= 0 || getHeight() <= 0)
    return;

  // Auto-detect tab switches even if FullInterface hasn't wired onTabChanged() explicitly
  int cur_tab = getCurrentActiveTab();
  if (last_known_tab_ >= 0 && cur_tab != last_known_tab_)
    onTabChanged(cur_tab);
  else if (last_known_tab_ < 0)
    last_known_tab_ = cur_tab;

  // Auto-detect sub-panel knob visibility swaps (e.g. Beat Flip SHIMMER<->SHUFFLE, EQ band switch, collapsed modules)
  // so orphaned badges NEVER linger on swapped-out knobs!
  if (SynthGuiInterface* gui_parent = findParentComponentOfClass<SynthGuiInterface>()) {
    SynthBase* synth = gui_parent->getSynth();
    uint64_t vis_sig = static_cast<uint64_t>(cur_tab + 17);
    for (const auto& b : slider_bindings_) {
      if (b.slider == nullptr || synth->getNumModulations(b.param_name) == 0)
        continue;
      bool vis = mod_mgr_detail::isVisibleInHierarchy(b.slider);
      vis_sig = mod_mgr_detail::mixHash(vis_sig, vis ? 1.0f : 0.0f);
      if (vis) {
        Rectangle<int> lb = getLocalArea(b.slider, b.slider->getLocalBounds());
        vis_sig = mod_mgr_detail::mixHash(vis_sig, static_cast<float>(lb.getX() + lb.getY() * 4096));
      }
    }
    if (vis_sig != last_visibility_sig_) {
      last_visibility_sig_ = vis_sig;
      setVisibleMeterBounds();
    }
  }

  long long now = Time::currentTimeMillis();
  float dt_sec = std::clamp(static_cast<float>(now - last_frame_ms_) * 0.001f, 0.001f, 0.05f);
  last_frame_ms_ = now;

  updateSpotlightAndTiming(dt_sec);

  float full_w = static_cast<float>(getWidth());
  float full_h = static_cast<float>(getHeight());

  OpenGlComponent::setViewPort(this, open_gl);

  // Z3: Family-colored 3px live source bars + Destination Pill Chips + Target Micro-Badges
  buildSourceMetersPass(full_w, full_h);
  source_meter_quads_->render(open_gl, animate);

  buildChipsAndBadgesPass(full_w, full_h);
  chip_badge_quads_->render(open_gl, animate);
  chip_badge_atlas_->render(open_gl, animate);

  // Z4: Single-Pass SDF Cutout Spotlight Scrim (0 draw calls when idle!)
  buildSpotlightAndOverlayPass(full_w, full_h);
  spotlight_scrim_->render(open_gl, animate);

  // Z5A: [MAP] / Drag Valid Destination Pulse Rings (0 draw calls when idle!)
  if (armed_map_source_ != nullptr || dragging_) {
    float pulse = 0.65f + 0.35f * std::sin(map_pulse_phase_ * 2.0f * vital::kPi);
    for (auto& kv : rotary_destinations_) {
      if (kv.second->numQuads() > 0) {
        kv.second->setAlpha(pulse);
        kv.second->render(open_gl, animate);
      }
    }
    for (auto& kv : linear_destinations_) {
      if (kv.second->numQuads() > 0) {
        kv.second->setAlpha(pulse);
        kv.second->render(open_gl, animate);
      }
    }
  }

  // Z5B: Single-Draw-Call GPU Cubic Bezier Signal Rays + Arrival Radial Spotlight Pulse
  bezier_rays_->render(open_gl, animate);
  if (arrival_pulse_quads_->numQuads() > 0)
    arrival_pulse_quads_->render(open_gl, animate);

  // Z6: Floating Unit Readout Pills, Drag Preview Pill, [MAP] Banner, Back Breadcrumb, Tab Badges, Popover & Depth Editor
  overlay_quads_->render(open_gl, animate);
  overlay_atlas_->render(open_gl, animate);

  SynthSection::renderOpenGlComponents(open_gl, animate);
}
