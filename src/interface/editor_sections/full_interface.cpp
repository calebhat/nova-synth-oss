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

#include "full_interface.h"

#include "about_section.h"
#include "bank_exporter.h"
#include "bend_section.h"
#include "delete_section.h"
#include "download_section.h"
#include "expired_section.h"
#include "extra_mod_section.h"
#include "filter_picker_modal.h"
#include "skin.h"
#include "effects_interface.h"
#include "fonts.h"
#include "sound_engine.h"
#include "keyboard_interface.h"
#include "linux_window_helper.h"
#include "nova_bus_section.h"
#include "nova_transport_toggle.h"
#include "load_save.h"
#include "master_controls_interface.h"
#include "modulation_interface.h"
#include "modulation_manager.h"
#include "modulation_matrix.h"
#include "modulation_meter.h"
#include "wavetable_edit_section.h"
#include "overlay.h"
#include "paths.h"
#include "perform_section.h"
#include "portamento_section.h"
#include "synth_base.h"
#include "synth_button.h"
#include "preset_browser.h"
#include "synthesis_interface.h"
#include "synth_gui_interface.h"
#include "text_look_and_feel.h"
#include "tab_selector.h"
#include "update_check_section.h"
#include "voice_section.h"

namespace {
  template <typename T>
  auto callModManagerTabChanged(T* mgr, int index, int) -> decltype(mgr->onTabChanged(index), void()) {
    mgr->onTabChanged(index);
  }
  template <typename T>
  void callModManagerTabChanged(T*, int, long) { }

  template <typename T>
  auto callModInterfaceSelectSource(T* mod_if, const std::string& source_name, int)
      -> decltype(mod_if->selectSourceByName(source_name), bool()) {
    return mod_if->selectSourceByName(source_name);
  }
  template <typename T>
  bool callModInterfaceSelectSource(T*, const std::string&, long) { return false; }
} // namespace

FullInterface::FullInterface(SynthGuiData* synth_data) : SynthSection("full_interface"), width_(0), resized_width_(0),
                                                         last_render_scale_(0.0f), display_scale_(1.0f),
                                                         pixel_multiple_(1), setting_all_values_(false),
                                                         unsupported_(false), animate_(true),
                                                         enable_redo_background_(true), needs_download_(false),
                                                         open_gl_(open_gl_context_) {
  full_screen_section_ = nullptr;
  synth_base_ = synth_data->synth;
  Skin default_skin;
  setSkinValues(default_skin, true);
  default_skin.copyValuesToLookAndFeel(DefaultLookAndFeel::instance());

  bool synth = synth_data->wavetable_creators[0];
  if (synth) {
    synthesis_interface_ = std::make_unique<SynthesisInterface>(&auth_,
                                                                synth_data->mono_modulations,
                                                                synth_data->poly_modulations);

    for (int i = 0; i < vital::kNumOscillators; ++i) {
      wavetable_edits_[i] = std::make_unique<WavetableEditSection>(i, synth_data->wavetable_creators[i]);
      addSubSection(wavetable_edits_[i].get());
      wavetable_edits_[i]->setVisible(false);
      wavetable_edits_[i]->setWaveFrameSlider(synthesis_interface_->getWaveFrameSlider(i));
    }

    addSubSection(synthesis_interface_.get());
  }

  // Unified Tab 0 ("Play") hero well on BOTH Instrument and FX Rack:
  // zero extra sliders; bound to Filter 1 on Instrument, live spectrum + FX telemetry on FX Rack.
  perform_section_ = std::make_unique<PerformSection>(synth_data->mono_modulations, synth_data->poly_modulations);
  addSubSection(perform_section_.get());
  perform_section_->setVisible(false);
  if (synthesis_interface_)
    perform_section_->bindFilter(synthesis_interface_->getFilterSection1());

#if NOVA_FX_PLUGIN
  // Must be added BEFORE effects_interface_ / nova_bus_section_: SynthSection::addSubSection keeps
  // the first-inserted SynthSlider* per name, and the console owns the primary FX controls.
  nova_fx_console_ = std::make_unique<NovaFxConsole>(synth_data->mono_modulations);
  addSubSection(nova_fx_console_.get());
  nova_fx_console_->addListener(this);
#endif

  effects_interface_ = std::make_unique<EffectsInterface>(synth_data->mono_modulations);
  addSubSection(effects_interface_.get());
#if NOVA_FX_PLUGIN
  effects_interface_->setVisible(false);
#else
  effects_interface_->setVisible(!synth);
#endif
  effects_interface_->addListener(this);

  master_controls_interface_ = std::make_unique<MasterControlsInterface>(synth_data->mono_modulations,
                                                                         synth_data->poly_modulations,
                                                                         synth);
  addSubSection(master_controls_interface_.get());
  master_controls_interface_->setVisible(false);

  if (synthesis_interface_) {
    for (int i = 0; i < vital::kNumOscillators; ++i)
      master_controls_interface_->passOscillatorSection(i, synthesis_interface_->getOscillatorSection(i));
  }

  header_ = std::make_unique<HeaderSection>();
  addSubSection(header_.get());
  header_->addListener(this);

  modulation_interface_ = std::make_unique<ModulationInterface>(synth_data);
  addSubSection(modulation_interface_.get());

  extra_mod_section_ = std::make_unique<ExtraModSection>("extra_mod_section", synth_data);
  addSubSection(extra_mod_section_.get());

  keyboard_interface_ = std::make_unique<KeyboardInterface>(synth_data->synth->getKeyboardState());
  addSubSection(keyboard_interface_.get());

  // 24px ribbon <-> 64px keyboard toggle (state lives in the global UI config only).
  keyboard_toggle_ = std::make_unique<OpenGlShapeButton>("keyboard_toggle");
  addAndMakeVisible(keyboard_toggle_.get());
  addOpenGlComponent(keyboard_toggle_->getGlComponent());
  keyboard_toggle_->addListener(this);
  {
    json config = LoadSave::getConfigJson();
    if (config.is_object() && config.count("nova_ui") && config["nova_ui"].is_object() &&
        config["nova_ui"].count("keyboard_ribbon_expanded") && config["nova_ui"]["keyboard_ribbon_expanded"].is_boolean())
      keyboard_expanded_ = config["nova_ui"]["keyboard_ribbon_expanded"].get<bool>();
  }

  nova_bus_section_ = std::make_unique<NovaBusSection>("NOVA BUS");
  addSubSection(nova_bus_section_.get());

  bend_section_ = std::make_unique<BendSection>("BEND");
  addSubSection(bend_section_.get());

  portamento_section_ = std::make_unique<PortamentoSection>("PORTAMENTO");
  addSubSection(portamento_section_.get());

  voice_section_ = std::make_unique<VoiceSection>("VOICE");
  addSubSection(voice_section_.get());

  modulation_matrix_ = std::make_unique<ModulationMatrix>(synth_data->modulation_sources, synth_data->mono_modulations);
  addSubSection(modulation_matrix_.get());
  modulation_matrix_->setVisible(false);
  modulation_matrix_->addListener(this);
  createModulationSliders(synth_data->mono_modulations, synth_data->poly_modulations);

  // Unified 5-tab navigation hooks: "Inspect in Matrix" -> Tab 3 (Mod), FX chips -> Tab 2 (FX Chain).
  modulation_manager_->setInspectMatrixCallback([this](int index) {
    if (header_)
      header_->selectTab(3);
    if (modulation_matrix_)
      modulation_matrix_->focusRow(index);
  });
  modulation_manager_->setSwitchToEffectsCallback([this]() {
    if (header_)
      header_->selectTab(2);
  });

  preset_browser_ = std::make_unique<PresetBrowser>();
  addSubSection(preset_browser_.get());
  preset_browser_->setVisible(false);

  popup_browser_ = std::make_unique<PopupBrowser>();
  addSubSection(popup_browser_.get());
  popup_browser_->setVisible(false);

  popup_selector_ = std::make_unique<SinglePopupSelector>();
  addSubSection(popup_selector_.get());
  popup_selector_->setVisible(false);
  popup_selector_->setAlwaysOnTop(true);
  popup_selector_->setWantsKeyboardFocus(true);

  dual_popup_selector_ = std::make_unique<DualPopupSelector>();
  addSubSection(dual_popup_selector_.get());
  dual_popup_selector_->setVisible(false);
  dual_popup_selector_->setAlwaysOnTop(true);
  dual_popup_selector_->setWantsKeyboardFocus(true);

  filter_picker_modal_ = std::make_unique<FilterPickerModal>();
  addSubSection(filter_picker_modal_.get());
  filter_picker_modal_->setVisible(false);
  filter_picker_modal_->setAlwaysOnTop(true);
  filter_picker_modal_->setWantsKeyboardFocus(true);

  popup_display_1_ = std::make_unique<PopupDisplay>();
  addSubSection(popup_display_1_.get());
  popup_display_1_->setVisible(false);
  popup_display_1_->setAlwaysOnTop(true);
  popup_display_1_->setWantsKeyboardFocus(false);

  popup_display_2_ = std::make_unique<PopupDisplay>();
  addSubSection(popup_display_2_.get());
  popup_display_2_->setVisible(false);
  popup_display_2_->setAlwaysOnTop(true);
  popup_display_2_->setWantsKeyboardFocus(false);

  bank_exporter_ = std::make_unique<BankExporter>();
  addSubSection(bank_exporter_.get());
  bank_exporter_->setVisible(false);
  header_->setBankExporter(bank_exporter_.get());

  save_section_ = std::make_unique<SaveSection>("save_section");
  addSubSection(save_section_.get(), false);
  addChildComponent(save_section_.get());
  preset_browser_->setSaveSection(save_section_.get());
  header_->setSaveSection(save_section_.get());
  header_->setBrowser(preset_browser_.get());

  delete_section_ = std::make_unique<DeleteSection>("delete_section");
  addSubSection(delete_section_.get(), false);
  addChildComponent(delete_section_.get());
  preset_browser_->setDeleteSection(delete_section_.get());

  download_section_ = std::make_unique<DownloadSection>("download_section", &auth_);
  addSubSection(download_section_.get(), false);
  addChildComponent(download_section_.get());
  download_section_->setAlwaysOnTop(true);
  download_section_->addListener(this);

  about_section_ = std::make_unique<AboutSection>("about");
  addSubSection(about_section_.get(), false);
  addChildComponent(about_section_.get());

  if (synthesis_interface_)
    synthesis_interface_->toFront(true);
  if (perform_section_)
    perform_section_->toFront(true);
#if NOVA_FX_PLUGIN
  nova_fx_console_->toFront(true);
#endif

  master_controls_interface_->toFront(true);
  effects_interface_->toFront(true);
  modulation_interface_->toFront(true);
  extra_mod_section_->toFront(true);
  keyboard_interface_->toFront(true);
  keyboard_toggle_->toFront(true);
  nova_bus_section_->toFront(true);
  bend_section_->toFront(true);
  portamento_section_->toFront(true);
  voice_section_->toFront(true);
  header_->toFront(false);
  modulation_manager_->toFront(false);
  preset_browser_->toFront(false);
  bank_exporter_->toFront(false);
  about_section_->toFront(true);
  save_section_->toFront(true);
  delete_section_->toFront(true);
  popup_browser_->toFront(true);
  popup_selector_->toFront(true);
  dual_popup_selector_->toFront(true);
  filter_picker_modal_->toFront(true);
  popup_display_1_->toFront(true);
  popup_display_2_->toFront(true);
  download_section_->toFront(true);

  update_check_section_ = std::make_unique<UpdateCheckSection>("update_check");
  addSubSection(update_check_section_.get(), false);
  addChildComponent(update_check_section_.get());
  update_check_section_->setAlwaysOnTop(true);
  update_check_section_->addListener(this);

  if (LoadSave::isExpired()) { 
    expired_section_ = std::make_unique<ExpiredSection>("expired");
    addSubSection(expired_section_.get());
    expired_section_->setAlwaysOnTop(true);
  }

#if NDEBUG && !NO_AUTH
  bool authenticated = LoadSave::authenticated();
  bool work_offline = LoadSave::shouldWorkOffline();
  authentication_ = std::make_unique<AuthenticationSection>(&auth_);
  authentication_->addListener(this);
  addSubSection(authentication_.get(), false);
  addChildComponent(authentication_.get());
  authentication_->setVisible(!authenticated && !work_offline);
  authentication_->init();
  if (!work_offline)
    authentication_->create();
#endif

  setAllValues(synth_data->controls);
  setOpaque(true);
  setSkinValues(default_skin, true);
  setWantsKeyboardFocus(true);
  addKeyListener(this);

  if (synthesis_interface_) {
    // Progressive disclosure relayouts must refresh the modulation meters + the synthesis bake.
    synthesis_interface_->setLayoutChangedCallback([this]() {
      refreshModulationLayout();
      repaintSynthesisSection();
    });
  }

  if (synth_base_) {
    // Unified 5-tab startup: default to Tab 1 (Synth / Vocal & Pitch), or Tab 0 (Play) if saved as perform.
    view_mode_ = synth_base_->getUiView() == "perform" ? kPerformView : kDesignView;
    header_->setViewMode(view_mode_);
    extra_mod_section_->setPerformLayout(view_mode_ == kPerformView);
    nova_bus_section_->setLayoutMode(view_mode_ == kPerformView ? NovaBusSection::kPerformCard
                                                                 : NovaBusSection::kConsole);
    Component::SafePointer<FullInterface> safe_this(this);
    synth_base_->setUiViewChangeCallback([safe_this](const std::string& mode) {
      MessageManager::callAsync([safe_this, mode]() {
        if (FullInterface* full = safe_this.getComponent())
          full->setViewMode(mode == "perform" ? kPerformView : kDesignView, false);
      });
    });
  }
  tabSelected(currentTab());

  needs_download_ = UpdateMemory::getInstance()->incrementChecker();

  open_gl_context_.setContinuousRepainting(true);
  open_gl_context_.setOpenGLVersionRequired(OpenGLContext::openGL3_2);
  open_gl_context_.setSwapInterval(1);
  open_gl_context_.setRenderer(this);
  open_gl_context_.setComponentPaintingEnabled(false);
  open_gl_context_.attachTo(*this);
}

FullInterface::FullInterface() : SynthSection("EMPTY"), open_gl_(open_gl_context_) {
  Skin default_skin;
  setSkinValues(default_skin, true);

  open_gl_context_.setContinuousRepainting(true);
  open_gl_context_.setOpenGLVersionRequired(OpenGLContext::openGL3_2);
  open_gl_context_.setSwapInterval(1);
  open_gl_context_.setRenderer(this);
  open_gl_context_.setComponentPaintingEnabled(false);
  open_gl_context_.attachTo(*this);

  reset();
  setOpaque(true);
}

FullInterface::~FullInterface() {
  if (synth_base_)
    synth_base_->setUiViewChangeCallback(nullptr);
  UpdateMemory::getInstance()->decrementChecker();

  open_gl_context_.detach();
  open_gl_context_.setRenderer(nullptr);
}

void FullInterface::paintBackground(Graphics& g) {
  g.fillAll(findColour(Skin::kBackground, true));
  paintChildrenShadows(g);

  if (effects_interface_ == nullptr)
    return;

  // NOVA 2.0 T1 zones (borderless soft grouping) baked once into the background image.
  Colour zone = findColour(Skin::kZoneBackground, true);
  float zone_rounding = findValue(Skin::kZoneRounding);
  if (!zone.isTransparent()) {
    g.setColour(zone);
    for (const Rectangle<int>& rect : zone_rects_) {
      if (!rect.isEmpty())
        g.fillRoundedRectangle(rect.toFloat(), zone_rounding);
    }
  }

  paintKnobShadows(g);
  paintChildrenBackgrounds(g);
}

void FullInterface::copySkinValues(const Skin& skin) {
  ScopedLock open_gl_lock(open_gl_critical_section_);
  skin.copyValuesToLookAndFeel(DefaultLookAndFeel::instance());
  setSkinValues(skin, true);
}

void FullInterface::reloadSkin(const Skin& skin) {
  copySkinValues(skin);
  Rectangle<int> bounds = getBounds();
  setBounds(0, 0, bounds.getWidth() / 4, bounds.getHeight() / 4);
  setBounds(bounds);
}

void FullInterface::dataDirectoryChanged() {
  preset_browser_->loadPresets();
}

void FullInterface::noDownloadNeeded() {
#if !NO_AUTH
  update_check_section_->startCheck();
#endif
}

void FullInterface::needsUpdate() {
#if !NO_AUTH
  if (!download_section_->isVisible() && !update_check_section_->isVisible())
    update_check_section_->setVisible(true);  
#endif
}

void FullInterface::loggedIn() {
#if !defined(NO_TEXT_ENTRY) && !NO_AUTH
  if (needs_download_)
    download_section_->triggerDownload();
#endif
}

void FullInterface::repaintChildBackground(SynthSection* child) {
  if (!background_image_.isValid() || setting_all_values_)
    return; 

  if (child->getParentComponent() == synthesis_interface_.get()) {
    repaintSynthesisSection();
    return;
  }

  if (effects_interface_ != nullptr && effects_interface_->isParentOf(child))
    child = effects_interface_.get();

  background_.lock();
  Graphics g(background_image_);
  paintChildBackground(g, child);
  background_.updateBackgroundImage(background_image_);
  background_.unlock();
}

void FullInterface::repaintSynthesisSection() {
  if (synthesis_interface_ == nullptr || !synthesis_interface_->isVisible() || !background_image_.isValid())
    return;

  background_.lock();
  Graphics g(background_image_);
  Rectangle<int> zone_rect = zone_rects_[0].isEmpty()
                             ? synthesis_interface_->getBounds().expanded(findValue(Skin::kZonePadding))
                             : zone_rects_[0];
  g.setColour(findColour(Skin::kBackground, true));
  g.fillRect(zone_rect);
  Colour zone = findColour(Skin::kZoneBackground, true);
  if (!zone.isTransparent()) {
    g.setColour(zone);
    g.fillRoundedRectangle(zone_rect.toFloat(), findValue(Skin::kZoneRounding));
  }
  paintChildShadow(g, synthesis_interface_.get());
  paintChildBackground(g, synthesis_interface_.get());

  background_.updateBackgroundImage(background_image_);
  background_.unlock();
}

void FullInterface::repaintOpenGlBackground(OpenGlComponent* component) {
  if (!background_image_.isValid())
    return;

  background_.lock();
  Graphics g(background_image_);
  paintOpenGlBackground(g, component);
  background_.updateBackgroundImage(background_image_);
  background_.unlock();
}

void FullInterface::redoBackground() {
  int width = std::ceil(display_scale_ * getWidth());
  int height = std::ceil(display_scale_ * getHeight());
  if (width < vital::kMinWindowWidth || height < vital::kMinWindowHeight)
    return;

  ScopedLock open_gl_lock(open_gl_critical_section_);

  background_.lock();
  background_image_ = Image(Image::RGB, width, height, true);
  Graphics g(background_image_);
  paintBackground(g);
  background_.updateBackgroundImage(background_image_);
  background_.unlock();
}

void FullInterface::checkShouldReposition(bool resize) {
  float old_scale = display_scale_;
  int old_pixel_multiple = pixel_multiple_;
  display_scale_ = getDisplayScale();
  pixel_multiple_ = std::max<int>(1, display_scale_);

  if (resize && (old_scale != display_scale_ || old_pixel_multiple != pixel_multiple_))
    resized();
}

void FullInterface::resized() {
  checkShouldReposition(false);

  width_ = getWidth();
  if (!enable_redo_background_)
    return;

  resized_width_ = width_;

  ScopedLock lock(open_gl_critical_section_);

  if (effects_interface_ == nullptr)
    return;

  int left = 0;
  int top = 0;
  int width = std::ceil(getWidth() * display_scale_);
  int height = std::ceil(getHeight() * display_scale_);
  Rectangle<int> bounds(0, 0, width, height);

  float width_ratio = getWidth() / (1.0f * vital::kDefaultWindowWidth);
  float ratio = width_ratio * display_scale_;
  float height_ratio = getHeight() / (1.0f * vital::kDefaultWindowHeight);
  if (width_ratio > height_ratio + 1.0f / vital::kDefaultWindowHeight) {
    ratio = height_ratio * display_scale_;
    width = static_cast<int>(std::ceil(height_ratio * vital::kDefaultWindowWidth * display_scale_));
    left = (static_cast<int>(std::ceil(getWidth() * display_scale_)) - width) / 2;
  }
  if (height_ratio > width_ratio + 1.0f / vital::kDefaultWindowHeight) {
    ratio = width_ratio * display_scale_;
    height = static_cast<int>(std::ceil(width_ratio * vital::kDefaultWindowHeight * display_scale_));
    top = (static_cast<int>(std::ceil(getHeight() * display_scale_)) - height) / 2;
  }

  setSizeRatio(ratio);

  if (expired_section_)
    expired_section_->setBounds(bounds);

  if (authentication_)
    authentication_->setBounds(bounds);

  popup_browser_->setBounds(bounds);
  if (filter_picker_modal_)
    filter_picker_modal_->setBounds(bounds);

#if NOVA_FX_PLUGIN
  Rectangle<int> main_bounds = layoutFx(left, top, width, height, ratio);
#else
  Rectangle<int> main_bounds = layoutSynth(left, top, width, height, ratio);
#endif

  about_section_->setBounds(bounds);
  update_check_section_->setBounds(bounds);
  save_section_->setBounds(bounds);
  delete_section_->setBounds(bounds);
  download_section_->setBounds(bounds);
  SynthSection::resized();

  modulation_manager_->setBounds(bounds);
  
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    if (wavetable_edits_[i])
      wavetable_edits_[i]->setBounds(left, 0, width, height);
  }

  master_controls_interface_->setBounds(main_bounds);

  if (full_screen_section_ && synthesis_interface_) {
    Rectangle<float> relative = synthesis_interface_->getOscillatorSection(0)->getWavetableRelativeBounds();
    int total_width = getWidth() / relative.getWidth();
    full_screen_section_->setBounds(-total_width * relative.getX(), 0, total_width, getHeight());
  }

  if (getWidth() && getHeight())
    redoBackground();
}

Rectangle<int> FullInterface::layoutSynth(int left, int top, int width, int height, float ratio) {
  // NOVA 2.0 rect table at 1440x900 (01-opus S3.3 / S9.3.2). All values are logical px * ratio.
  auto px = [ratio](float value) { return static_cast<int>(std::round(value * ratio)); };
  int margin = px(16);
  int gutter = px(16);
  int padding = getPadding();
  int zone_padding = std::max(1, static_cast<int>(findValue(Skin::kZonePadding)));
  int header_height = std::max(px(40), static_cast<int>(findValue(Skin::kHeaderHeight)));
  int console_height = std::max(px(96), static_cast<int>(findValue(Skin::kConsoleHeight)));
  int ribbon_height = std::max(px(16), static_cast<int>(findValue(keyboard_expanded_ ? Skin::kKeyboardExpandedHeight
                                                                                      : Skin::kKeyboardRibbonHeight)));
  int knob_section_height = getKnobSectionHeight();

  header_->setTabOffset(px(124) + 2 * margin);
  header_->setBounds(left, top, width, header_height);

  int content_top = top + header_height + px(12);
  int ribbon_y = top + height - px(12) - ribbon_height;
  int toggle_size = px(24);
  keyboard_toggle_->setBounds(left + margin, ribbon_y + (ribbon_height - toggle_size) / 2, toggle_size, toggle_size);
  int keyboard_x = keyboard_toggle_->getRight() + px(8);
  keyboard_interface_->setRibbonMode(!keyboard_expanded_);
  keyboard_interface_->setBounds(keyboard_x, ribbon_y, left + width - margin - keyboard_x, ribbon_height);
  {
    Path chevron;
    chevron.startNewSubPath(0.3f, keyboard_expanded_ ? 0.42f : 0.58f);
    chevron.lineTo(0.5f, keyboard_expanded_ ? 0.6f : 0.4f);
    chevron.lineTo(0.7f, keyboard_expanded_ ? 0.42f : 0.58f);
    Path shape;
    PathStrokeType(0.08f, PathStrokeType::curved, PathStrokeType::rounded).createStrokedPath(shape, chevron);
    shape.addLineSegment(Line<float>(0.0f, 0.0f, 0.0f, 0.0f), 0.2f);
    shape.addLineSegment(Line<float>(1.0f, 1.0f, 1.0f, 1.0f), 0.2f);
    keyboard_toggle_->setShape(shape);
  }
  int content_bottom = ribbon_y - px(10);
  int content_width = width - 2 * margin;
  int content_x = left + margin;

  // ---- Design rects (always computed so hidden Design sections keep sane bounds) ----
  int console_y = content_bottom - console_height;
  int main_height = std::max(px(200), console_y - gutter - content_top);
  int synth_width = px(728);
  Rectangle<int> synth_zone(content_x, content_top, synth_width, main_height);
  Rectangle<int> mod_zone(synth_zone.getRight() + gutter, content_top,
                          content_width - synth_width - gutter, main_height);
  Rectangle<int> synth_inner = synth_zone.reduced(zone_padding);
  Rectangle<int> mod_inner = mod_zone.reduced(zone_padding);

  if (synthesis_interface_)
    synthesis_interface_->setBounds(synth_inner);
  effects_interface_->setBounds(synth_inner);
  modulation_matrix_->setBounds(synth_inner);

  modulation_interface_->setBounds(mod_inner.getX(), mod_inner.getY(), mod_inner.getWidth(),
                                   mod_inner.getHeight() - knob_section_height - padding);
  int voice_y = mod_inner.getBottom() - knob_section_height;
  int portamento_width = px(232);
  portamento_section_->setBounds(mod_inner.getRight() - portamento_width, voice_y, portamento_width, knob_section_height);
  voice_section_->setBounds(mod_inner.getX(), voice_y, mod_inner.getWidth() - portamento_width - padding,
                            knob_section_height);

  int bend_width = px(56);
  int bus_width = px(472);
  int console_gap = px(12);
  bend_section_->setBounds(content_x, console_y, bend_width, console_height);
  extra_mod_section_->setBounds(bend_section_->getRight() + console_gap, console_y,
                                content_width - bend_width - bus_width - 2 * console_gap, console_height);
  nova_bus_section_->setBounds(content_x + content_width - bus_width, console_y, bus_width, console_height);

  int tab = currentTab();
  bool play_tab = (tab == 0);
  bool setup_tab = (tab == 4);

  Rectangle<int> full_content_bounds(content_x, content_top, content_width, main_height);
  zone_rects_[0] = setup_tab ? Rectangle<int>() : synth_zone;
  zone_rects_[1] = setup_tab ? Rectangle<int>() : mod_zone;
  Rectangle<int> browse_bounds(content_x, content_top, content_width, main_height);

  if (perform_section_)
    perform_section_->setBounds(synth_inner);

  // ---- Tab 0 (Play): hero well + Snapshot/Output card on top, tall 1x8 macro row below ----
  if (play_tab && perform_section_) {
    int macro_height = std::min(px(274), std::max(px(160), (content_bottom - content_top) / 3));
    int macro_y = content_bottom - macro_height;
    int hero_height = std::max(px(160), macro_y - gutter - content_top);
    int snapshot_width = px(472);
    Rectangle<int> hero_zone(content_x, content_top, content_width - snapshot_width - gutter, hero_height);
    perform_section_->setBounds(hero_zone.reduced(zone_padding));
    nova_bus_section_->setBounds(hero_zone.getRight() + gutter, content_top, snapshot_width, hero_height);
    bend_section_->setBounds(content_x, macro_y, bend_width, macro_height);
    extra_mod_section_->setBounds(bend_section_->getRight() + gutter, macro_y,
                                  content_width - bend_width - gutter, macro_height);
    zone_rects_[0] = hero_zone;
    zone_rects_[1] = Rectangle<int>();
    browse_bounds = Rectangle<int>(content_x, content_top, content_width, hero_height);

    // Guarantee non-Play panels stay hidden before FullInterface::resized() bakes background_image_.
    if (synthesis_interface_)
      synthesis_interface_->setVisible(false);
    effects_interface_->setVisible(false);
    modulation_matrix_->setVisible(false);
    master_controls_interface_->setVisible(false);
    modulation_interface_->setVisible(false);
    voice_section_->setVisible(false);
    portamento_section_->setVisible(false);
    perform_section_->setVisible(isMainContentAllowed());
  }

  preset_browser_->setBounds(browse_bounds);
  bank_exporter_->setBounds(browse_bounds);
  // MasterControlsInterface (Setup tab) spans the full content width so zero controls clip or overlap.
  return full_content_bounds;
}

Rectangle<int> FullInterface::layoutFx(int left, int top, int width, int height, float ratio) {
  // Unified 1440x900 NOVA FX Rack shell: identical header, 5 tabs, and fixed bottom dock as Synth.
  auto px = [ratio](float value) { return static_cast<int>(std::round(value * ratio)); };
  int margin = px(16);
  int gutter = px(16);
  int zone_padding = std::max(1, static_cast<int>(findValue(Skin::kZonePadding)));
  int header_height = std::max(px(40), static_cast<int>(findValue(Skin::kHeaderHeight)));
  int console_height = std::max(px(96), static_cast<int>(findValue(Skin::kConsoleHeight)));

  header_->setTabOffset(px(164) + 2 * margin);
  header_->setBounds(left, top, width, header_height);

  int content_top = top + header_height + px(12);
  int content_bottom = top + height - px(12);
  int row_y = content_bottom - console_height;
  int content_height = std::max(px(200), row_y - gutter - content_top);
  int content_x = left + margin;
  int content_width = width - 2 * margin;
  fx_content_bounds_ = Rectangle<int>(content_x, content_top, content_width, content_height);
  fx_bottom_row_ = Rectangle<int>(content_x, row_y, content_width, console_height);

#if NOVA_FX_PLUGIN
  nova_fx_console_->setBounds(fx_content_bounds_);
#endif
  effects_interface_->setBounds(fx_content_bounds_);
  master_controls_interface_->setBounds(fx_content_bounds_);
  int half = (content_width - gutter) / 2;
  modulation_matrix_->setBounds(content_x, content_top, half, content_height);
  modulation_interface_->setBounds(content_x + half + gutter, content_top, content_width - half - gutter, content_height);

  // Synth-only sections stay parked (hidden) in FX.
  keyboard_interface_->setBounds(Rectangle<int>());
  keyboard_toggle_->setBounds(Rectangle<int>());
  bend_section_->setBounds(Rectangle<int>());
  voice_section_->setBounds(Rectangle<int>());
  portamento_section_->setBounds(Rectangle<int>());

  Rectangle<int> browse_bounds(content_x, content_top, content_width, content_height);
  zone_rects_[0] = Rectangle<int>();
  zone_rects_[1] = Rectangle<int>();

  if (currentTab() == 0 && perform_section_) {
    // Tab 0 (Play): identical hero spectrum + Snapshot/Output card + tall 1x8 macro row as Synth!
    int macro_height = std::min(px(274), std::max(px(160), (content_bottom - content_top) / 3));
    int macro_y = content_bottom - macro_height;
    int hero_height = std::max(px(160), macro_y - gutter - content_top);
    int snapshot_width = px(472);
    Rectangle<int> hero_zone(content_x, content_top, content_width - snapshot_width - gutter, hero_height);
    perform_section_->setBounds(hero_zone.reduced(zone_padding));
    nova_bus_section_->setBounds(hero_zone.getRight() + gutter, content_top, snapshot_width, hero_height);
    extra_mod_section_->setBounds(content_x, macro_y, content_width, macro_height);
    zone_rects_[0] = hero_zone;
    browse_bounds = Rectangle<int>(content_x, content_top, content_width, hero_height);
  }
  else {
    if (perform_section_)
      perform_section_->setBounds(fx_content_bounds_);
    layoutFxBottomRow();
  }

  preset_browser_->setBounds(browse_bounds);
  bank_exporter_->setBounds(browse_bounds);
  return fx_content_bounds_;
}

void FullInterface::layoutFxBottomRow() {
  if (fx_bottom_row_.isEmpty())
    return;
  // Fixed bottom dock across Tabs 1..4 (never shifts widths or overlaps when narrow).
  float r = getSizeRatio();
  int gap = std::max(2, static_cast<int>(std::round(12.0f * r)));
  int bus_width = std::min(static_cast<int>(std::round(472.0f * r)),
                           std::max(1, (fx_bottom_row_.getWidth() - gap) / 2));
  int macro_w = std::max(1, fx_bottom_row_.getWidth() - bus_width - gap);
  extra_mod_section_->setBounds(fx_bottom_row_.withWidth(macro_w));
  nova_bus_section_->setBounds(fx_bottom_row_.withTrimmedLeft(fx_bottom_row_.getWidth() - bus_width));
}

void FullInterface::refreshModulationLayout() {
  if (modulation_manager_ == nullptr)
    return;
  ScopedLock lock(open_gl_critical_section_);
  modulation_manager_->resized();
  modulation_manager_->setVisibleMeterBounds();
  modulation_manager_->hideUnusedHoverModulations();
}

bool FullInterface::isMainContentAllowed() const {
  return !(preset_browser_ && preset_browser_->isVisible()) && !(bank_exporter_ && bank_exporter_->isVisible());
}

int FullInterface::currentTab() const {
  return header_ ? header_->getCurrentTab() : 0;
}

int FullInterface::getNumTabs() const {
  if (header_ && header_->getTabSelector())
    return header_->getTabSelector()->getNumTabs();
  return 5;
}

String FullInterface::getTabName(int tab) const {
  if (header_ && header_->getTabSelector())
    return header_->getTabSelector()->getTabName(tab);
  return {};
}

Rectangle<int> FullInterface::getHeaderTabBounds(int tab) const {
  if (!header_ || !header_->getTabSelector())
    return {};
  TabSelector* ts = header_->getTabSelector();
  Rectangle<int> local = ts->getTabBounds(tab);
  if (local.isEmpty())
    return {};
  return getLocalArea(ts, local);
}

int FullInterface::resolveTabForComponent(const Component* comp) const {
  if (comp == nullptr)
    return -1;
  // Persistent bottom dock sections stay visible across tabs.
  if (extra_mod_section_ && (comp == extra_mod_section_.get() || extra_mod_section_->isParentOf(comp)))
    return -1;
  if (nova_bus_section_ && (comp == nova_bus_section_.get() || nova_bus_section_->isParentOf(comp)))
    return -1;
  if (bend_section_ && (comp == bend_section_.get() || bend_section_->isParentOf(comp)))
    return -1;
  if (header_ && (comp == header_.get() || header_->isParentOf(comp)))
    return -1;

  if (perform_section_ && (comp == perform_section_.get() || perform_section_->isParentOf(comp)))
    return 0;
#if NOVA_FX_PLUGIN
  if (nova_fx_console_ && (comp == nova_fx_console_.get() || nova_fx_console_->isParentOf(comp)))
    return 1;
#else
  if (synthesis_interface_ && (comp == synthesis_interface_.get() || synthesis_interface_->isParentOf(comp)))
    return 1;
#endif
  if (effects_interface_ && (comp == effects_interface_.get() || effects_interface_->isParentOf(comp)))
    return 2;
  if (modulation_matrix_ && (comp == modulation_matrix_.get() || modulation_matrix_->isParentOf(comp)))
    return 3;
  if (modulation_interface_ && (comp == modulation_interface_.get() || modulation_interface_->isParentOf(comp))) {
#if NOVA_FX_PLUGIN
    return 3;
#else
    return (currentTab() >= 1 && currentTab() <= 3) ? currentTab() : 1;
#endif
  }
  if (voice_section_ && (comp == voice_section_.get() || voice_section_->isParentOf(comp)))
    return (currentTab() >= 1 && currentTab() <= 3) ? currentTab() : 1;
  if (portamento_section_ && (comp == portamento_section_.get() || portamento_section_->isParentOf(comp)))
    return (currentTab() >= 1 && currentTab() <= 3) ? currentTab() : 1;
  if (master_controls_interface_ && (comp == master_controls_interface_.get() || master_controls_interface_->isParentOf(comp)))
    return 4;
  return -1;
}

void FullInterface::setTabModBadge(int tab, int count, Colour accent) {
  if (header_)
    header_->setTabModBadge(tab, count, accent);
}

void FullInterface::clearTabModBadges() {
  if (header_)
    header_->clearTabModBadges();
}

bool FullInterface::navigateToModTarget(const std::string& param_name) {
  auto all_sliders = getAllSliders();
  auto it = all_sliders.find(param_name);
  SynthSlider* target = (it != all_sliders.end()) ? it->second : nullptr;
  if (target == nullptr)
    return false;

  int tab = resolveTabForComponent(target);
  if (tab >= 0 && tab != currentTab()) {
    if (header_)
      header_->selectTab(tab);
    else
      tabSelected(tab);
  }

  // Auto-expand collapsed Synth module (peek mode, without forcing power on if off) so target is visible.
  if (synthesis_interface_ && synthesis_interface_->isParentOf(target)) {
    for (int i = 0; i < vital::kNumOscillators; ++i) {
      if (synthesis_interface_->getOscillatorSection(i)->isParentOf(target)) {
        if (!synthesis_interface_->isModuleExpanded(SynthesisInterface::kOsc1 + i))
          synthesis_interface_->expandModule(SynthesisInterface::kOsc1 + i, false);
        break;
      }
    }
    if (synthesis_interface_->getSampleSection()->isParentOf(target) &&
        !synthesis_interface_->isModuleExpanded(SynthesisInterface::kSample)) {
      synthesis_interface_->expandModule(SynthesisInterface::kSample, false);
    }
    if (synthesis_interface_->getFilterSection1()->isParentOf(target) &&
        !synthesis_interface_->isModuleExpanded(SynthesisInterface::kFilter1)) {
      synthesis_interface_->expandModule(SynthesisInterface::kFilter1, false);
    }
    if (synthesis_interface_->getFilterSection2()->isParentOf(target) &&
        !synthesis_interface_->isModuleExpanded(SynthesisInterface::kFilter2)) {
      synthesis_interface_->expandModule(SynthesisInterface::kFilter2, false);
    }
  }

  if (effects_interface_ && effects_interface_->isParentOf(target))
    effects_interface_->scrollToComponent(target);

  refreshModulationLayout();
  return true;
}

bool FullInterface::navigateToModSource(const std::string& source_name) {
  // Macros and wheels live in the persistent bottom dock; other sources live in ModulationInterface.
  bool is_dock_source = (source_name.rfind("macro_control_", 0) == 0 ||
                         source_name == "pitch_wheel" || source_name == "mod_wheel");
  if (!is_dock_source && modulation_interface_) {
#if NOVA_FX_PLUGIN
    int target_tab = 3;
#else
    int cur = currentTab();
    int target_tab = (cur >= 1 && cur <= 3) ? cur : 1;
#endif
    if (currentTab() != target_tab) {
      if (header_)
        header_->selectTab(target_tab);
      else
        tabSelected(target_tab);
    }
    callModInterfaceSelectSource(modulation_interface_.get(), source_name, 0);
  }
  refreshModulationLayout();
  return true;
}

void FullInterface::viewModeSelected(int mode) {
  setViewMode(mode, true);
}

void FullInterface::setViewMode(int mode, bool persist) {
  int new_mode = (mode == kPerformView) ? kPerformView : kDesignView;
  if (persist && synth_base_)
    synth_base_->setUiView(new_mode == kPerformView ? "perform" : "design", true);

  // Close transient browser overlays when explicitly switching views.
  if (preset_browser_ && preset_browser_->isVisible()) {
    preset_browser_->setVisible(false);
    if (header_)
      header_->setTemporaryTab("");
  }
  if (bank_exporter_ && bank_exporter_->isVisible()) {
    bank_exporter_->setVisible(false);
    if (header_)
      header_->setTemporaryTab("");
  }

  int target_tab = (new_mode == kPerformView) ? 0 : ((currentTab() == 0) ? 1 : currentTab());
  view_mode_ = new_mode;
  if (header_)
    header_->selectTab(target_tab);
  else
    tabSelected(target_tab);
}

void FullInterface::setKeyboardExpanded(bool expanded, bool persist) {
  if (keyboard_expanded_ == expanded)
    return;
  keyboard_expanded_ = expanded;
  if (persist) {
    json config = LoadSave::getConfigJson();
    if (!config.is_object())
      config = json::object();
    if (!config.count("nova_ui") || !config["nova_ui"].is_object())
      config["nova_ui"] = json::object();
    config["nova_ui"]["keyboard_ribbon_expanded"] = expanded;
    LoadSave::saveJsonToConfig(config);
  }
  resized();
  refreshModulationLayout();
}

void FullInterface::buttonClicked(Button* clicked_button) {
  if (keyboard_toggle_ && clicked_button == keyboard_toggle_.get()) {
    setKeyboardExpanded(!keyboard_expanded_, true);
    return;
  }
  SynthSection::buttonClicked(clicked_button);
}

#if NOVA_FX_PLUGIN
void FullInterface::fxConsoleChainRequested() {
  if (header_)
    header_->selectTab(2);
}
#endif

void FullInterface::setOscilloscopeMemory(const vital::poly_float* memory) {
  if (header_)
    header_->setOscilloscopeMemory(memory);
  if (master_controls_interface_)
    master_controls_interface_->setOscilloscopeMemory(memory);
}

void FullInterface::setAudioMemory(const vital::StereoMemory* memory) {
  if (header_)
    header_->setAudioMemory(memory);
  if (master_controls_interface_)
    master_controls_interface_->setAudioMemory(memory);
  if (perform_section_)
    perform_section_->setAudioMemory(memory);
#if NOVA_FX_PLUGIN
  if (nova_fx_console_)
    nova_fx_console_->setAudioMemory(memory);
#endif
}

void FullInterface::createModulationSliders(const vital::output_map& mono_modulations,
                                            const vital::output_map& poly_modulations) {
  std::map<std::string, SynthSlider*> all_sliders = getAllSliders();
  std::map<std::string, SynthSlider*> modulatable_sliders;

  for (auto& destination : mono_modulations) {
    if (all_sliders.count(destination.first))
      modulatable_sliders[destination.first] = all_sliders[destination.first];
  }

  modulation_manager_ = std::make_unique<ModulationManager>(getAllModulationButtons(),
                                                            modulatable_sliders, mono_modulations, poly_modulations);
  modulation_manager_->setOpaque(false);
  addSubSection(modulation_manager_.get());
}

void FullInterface::animate(bool animate) {
  if (animate_ != animate)
    open_gl_context_.setContinuousRepainting(animate);

  animate_ = animate;
  SynthSection::animate(animate);
}

void FullInterface::reset() {
  ScopedLock lock(open_gl_critical_section_);

  if (modulation_interface_)
    modulation_interface_->reset();

  setting_all_values_ = true;
  hideDisplay(true);
  hideDisplay(false);
  SynthSection::reset();
  modulationChanged();
  if (effects_interface_ && effects_interface_->isVisible())
    effects_interface_->redoBackgroundImage();

  setWavetableNames();
  setting_all_values_ = false;
  repaintSynthesisSection();
}

void FullInterface::setAllValues(vital::control_map& controls) {
  ScopedLock lock(open_gl_critical_section_);
  setting_all_values_ = true;
  hideDisplay(true);
  hideDisplay(false);
  SynthSection::setAllValues(controls);
  setting_all_values_ = false;
}

void FullInterface::setWavetableNames() {
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    if (wavetable_edits_[i])
      synthesis_interface_->setWavetableName(i, wavetable_edits_[i]->getName());
  }
}

void FullInterface::startDownload() {
  if (auth_.loggedIn() || authentication_ == nullptr)
    download_section_->triggerDownload();
  else
    authentication_->setVisible(true);
}

void FullInterface::newOpenGLContextCreated() {
  double version_supported = OpenGLShaderProgram::getLanguageVersion();
  unsupported_ = version_supported < kMinOpenGlVersion;
  if (unsupported_) {
    NativeMessageBox::showMessageBoxAsync(AlertWindow::WarningIcon, "Unsupported OpenGl Version",
                                          String("NOVA Synth requires OpenGL version: ") + String(kMinOpenGlVersion) +
                                          String("\nSupported version: ") + String(version_supported));
    return;
  }

  shaders_ = std::make_unique<Shaders>(open_gl_context_);
  open_gl_.shaders = shaders_.get();
  open_gl_.display_scale = display_scale_;
  last_render_scale_ = display_scale_;

  background_.init(open_gl_);
  initOpenGlComponents(open_gl_);
}

void FullInterface::renderOpenGL() {
  if (unsupported_)
    return;

  float render_scale = open_gl_.context.getRenderingScale();
  if (render_scale != last_render_scale_) {
    last_render_scale_ = render_scale;
    MessageManager::callAsync([=] { checkShouldReposition(true); });
  }

  if (synth_base_) {
    uint32_t stop_epoch = synth_base_->getTransportStopEpoch();
    if (stop_epoch != last_transport_stop_epoch_) {
      last_transport_stop_epoch_ = stop_epoch;
      Component::SafePointer<FullInterface> safe_self(this);
      MessageManager::callAsync([safe_self]() mutable {
        if (safe_self)
          safe_self->handleHostTransportStop();
      });
    }
  }

  ScopedLock lock(open_gl_critical_section_);
  open_gl_.display_scale = display_scale_;
  background_.render(open_gl_);
  modulation_manager_->renderMeters(open_gl_, animate_);
  renderOpenGlComponents(open_gl_, animate_);
}

void FullInterface::openGLContextClosing() {
  if (unsupported_)
    return;

  background_.destroy(open_gl_);
  destroyOpenGlComponents(open_gl_);
  open_gl_.shaders = nullptr;
  shaders_ = nullptr;
}

void FullInterface::showAboutSection() {
  ScopedLock lock(open_gl_critical_section_);
  about_section_->setVisible(true);
}

void FullInterface::deleteRequested(File preset) {
  delete_section_->setFileToDelete(preset);
  delete_section_->setVisible(true);
}

void FullInterface::tabSelected(int index) {
  ScopedLock lock(open_gl_critical_section_);
  bool make_visible = isMainContentAllowed();
  bool play_tab = (index == 0);
  bool setup_tab = (index == 4);

  if (index >= 0) {
    int new_view_mode = play_tab ? kPerformView : kDesignView;
    if (new_view_mode != view_mode_) {
      view_mode_ = new_view_mode;
      if (synth_base_)
        synth_base_->setUiView(play_tab ? "perform" : "design", true);
    }
    extra_mod_section_->setPerformLayout(play_tab);
    nova_bus_section_->setLayoutMode(play_tab ? NovaBusSection::kPerformCard : NovaBusSection::kConsole);
  }

#if NOVA_FX_PLUGIN
  // Unified 5-Tab Bar: 0=Play | 1=Vocal & Pitch | 2=FX Chain | 3=Mod | 4=Setup
  if (perform_section_)
    perform_section_->setVisible(play_tab && make_visible);
  nova_fx_console_->setVisible(index == 1 && make_visible);
  effects_interface_->setVisible(index == 2 && make_visible);
  modulation_matrix_->setVisible(index == 3 && make_visible);
  modulation_interface_->setVisible(index == 3 && make_visible);
  master_controls_interface_->setVisible(setup_tab && make_visible);
  // Fixed bottom dock on Tabs 1..4; on Play (Tab 0) NovaBusSection sits beside the hero spectrum.
  bool perform_layout = (view_mode_ == kPerformView);
  nova_bus_section_->setVisible(!perform_layout || make_visible);
  bend_section_->setVisible(false);
  voice_section_->setVisible(false);
  portamento_section_->setVisible(false);
  keyboard_interface_->setVisible(false);
  keyboard_toggle_->setVisible(false);
#else
  // Unified 5-Tab Bar: 0=Play | 1=Synth | 2=FX Chain | 3=Mod | 4=Setup
  if (perform_section_)
    perform_section_->setVisible(play_tab && make_visible);
  if (synthesis_interface_)
    synthesis_interface_->setVisible(index == 1 && make_visible);
  effects_interface_->setVisible(index == 2 && make_visible);
  modulation_matrix_->setVisible(index == 3 && make_visible);
  master_controls_interface_->setVisible(setup_tab && make_visible);

  // Right modulation/voice rail shows on Tabs 1..3; hidden on Play (0) and full-width Setup (4).
  bool show_right_rail = (index >= 1 && index <= 3) && make_visible;
  modulation_interface_->setVisible(show_right_rail);
  voice_section_->setVisible(show_right_rail);
  portamento_section_->setVisible(show_right_rail);
  bool perform_layout = (view_mode_ == kPerformView);
  nova_bus_section_->setVisible(!perform_layout || make_visible);
#endif

  if (index >= 0 && getWidth() > 0 && getHeight() > 0)
    resized();

  callModManagerTabChanged(modulation_manager_.get(), index, 0);
  hideDisplay(true);
  hideDisplay(false);
  modulation_manager_->setModulationAmounts();
  modulation_manager_->resized();
  modulation_manager_->setVisibleMeterBounds();
  modulation_manager_->hideUnusedHoverModulations();
  redoBackground();
}

void FullInterface::clearTemporaryTab(int current_tab) {
  ScopedLock lock(open_gl_critical_section_);
  preset_browser_->setVisible(false);
  bank_exporter_->setVisible(false);
  tabSelected(current_tab);
}

void FullInterface::setPresetBrowserVisibility(bool visible, int current_tab) {
  ScopedLock lock(open_gl_critical_section_);
  preset_browser_->setVisible(visible);

  if (visible) {
    bank_exporter_->setVisible(false);
    tabSelected(-1);
    header_->setTemporaryTab("Preset Browser");
    preset_browser_->resized();
    preset_browser_->repaintBackground();
    preset_browser_->grabKeyboardFocus();
    redoBackground();
  }
  else {
    header_->setTemporaryTab("");
    tabSelected(current_tab);
  }
}

void FullInterface::setBankExporterVisibility(bool visible, int current_tab) {
  ScopedLock lock(open_gl_critical_section_);
  bank_exporter_->setVisible(visible);

  if (visible) {
    preset_browser_->setVisible(false);
    tabSelected(-1);
    header_->setTemporaryTab("Export Bank");
    bank_exporter_->resized();
    bank_exporter_->repaintBackground();
    redoBackground();
  }
  else {
    header_->setTemporaryTab("");
    tabSelected(current_tab);
  }
}

void FullInterface::bankImported() {
  preset_browser_->loadPresets();
}

void FullInterface::effectsMoved() {
  modulation_manager_->setVisibleMeterBounds();
}

void FullInterface::modulationsScrolled() {
  modulation_manager_->setVisibleMeterBounds();
}

void FullInterface::setFocus() {
  if (authentication_ && authentication_->isShowing())
    authentication_->setFocus();
  else if (synthesis_interface_ && synthesis_interface_->isShowing())
    synthesis_interface_->setFocus();
}

void FullInterface::notifyChange() {
  if (header_)
    header_->notifyChange();
}

void FullInterface::notifyFresh() {
  if (header_)
    header_->notifyFresh();
}

void FullInterface::externalPresetLoaded(const File& preset) {
  if (preset_browser_)
    preset_browser_->externalPresetLoaded(preset);
}

void FullInterface::showFullScreenSection(SynthSection* full_screen) {
  ScopedLock lock(open_gl_critical_section_);
  full_screen_section_ = full_screen;

  if (full_screen_section_) {
    addSubSection(full_screen_section_);
    full_screen_section_->setBounds(getLocalBounds());
  }

  for (int i = 0; i < vital::kNumOscillators; ++i)
    wavetable_edits_[i]->setVisible(false);

  bool show_rest = full_screen == nullptr;
  header_->setVisible(show_rest);
  if (synthesis_interface_)
    synthesis_interface_->setVisible(show_rest);
  modulation_interface_->setVisible(show_rest);
  keyboard_interface_->setVisible(show_rest);
  keyboard_toggle_->setVisible(show_rest);
  extra_mod_section_->setVisible(show_rest);
  modulation_manager_->setVisible(show_rest);
  voice_section_->setVisible(show_rest);
  bend_section_->setVisible(show_rest);
  portamento_section_->setVisible(show_rest);
  nova_bus_section_->setVisible(show_rest);
  if (perform_section_ && !show_rest)
    perform_section_->setVisible(false);
  if (!show_rest) {
    effects_interface_->setVisible(false);
    modulation_matrix_->setVisible(false);
    master_controls_interface_->setVisible(false);
#if NOVA_FX_PLUGIN
    if (nova_fx_console_)
      nova_fx_console_->setVisible(false);
#endif
  }
  if (show_rest)
    tabSelected(currentTab());   // re-applies Design / Perform / FX visibility rules
  else
    redoBackground();
}

void FullInterface::showWavetableEditSection(int index) {
  if (!wavetableEditorsInitialized())
    return;

  ScopedLock lock(open_gl_critical_section_);
  for (int i = 0; i < vital::kNumOscillators; ++i)
    wavetable_edits_[i]->setVisible(i == index);

  bool show_rest = index < 0;
  header_->setVisible(show_rest);
  if (synthesis_interface_)
    synthesis_interface_->setVisible(show_rest);
  modulation_interface_->setVisible(show_rest);
  keyboard_interface_->setVisible(show_rest);
  keyboard_toggle_->setVisible(show_rest);
  extra_mod_section_->setVisible(show_rest);
  modulation_manager_->setVisible(show_rest);
  voice_section_->setVisible(show_rest);
  bend_section_->setVisible(show_rest);
  portamento_section_->setVisible(show_rest);
  nova_bus_section_->setVisible(show_rest);
  if (perform_section_ && !show_rest)
    perform_section_->setVisible(false);
  if (!show_rest) {
    effects_interface_->setVisible(false);
    modulation_matrix_->setVisible(false);
    master_controls_interface_->setVisible(false);
#if NOVA_FX_PLUGIN
    if (nova_fx_console_)
      nova_fx_console_->setVisible(false);
#endif
  }
  if (show_rest)
    tabSelected(currentTab());
  else
    redoBackground();
}

std::string FullInterface::getLastBrowsedWavetable(int index) {
  return wavetable_edits_[index]->getLastBrowsedWavetable();
}

std::string FullInterface::getWavetableName(int index) {
  return wavetable_edits_[index]->getName();
}

std::string FullInterface::getSignedInName() {
  if (authentication_ == nullptr || !auth_.loggedIn())
    return "";
  
  return authentication_->getSignedInName();
}

void FullInterface::signOut() {
  if (authentication_)
    authentication_->signOut();
}

void FullInterface::signIn() {
  if (authentication_) {
    authentication_->create();
    authentication_->setVisible(true);
  }
}

void FullInterface::hideWavetableEditSection() {
  showWavetableEditSection(-1);
}

void FullInterface::loadWavetableFile(int index, const File& wavetable) {
  if (wavetable_edits_[index])
    wavetable_edits_[index]->loadFile(wavetable);
}

void FullInterface::loadWavetable(int index, json& wavetable_data) {
  if (wavetable_edits_[index])
    wavetable_edits_[index]->loadWavetable(wavetable_data);
}

void FullInterface::loadDefaultWavetable(int index) {
  if (wavetable_edits_[index])
    wavetable_edits_[index]->loadDefaultWavetable();
}

void FullInterface::resynthesizeToWavetable(int index) {
  if (wavetable_edits_[index])
    wavetable_edits_[index]->resynthesizeToWavetable();
}

void FullInterface::saveWavetable(int index) {
  save_section_->setIsPreset(false);
  save_section_->setSaveBounds();
  save_section_->setFileExtension(vital::kWavetableExtension);
  save_section_->setFileType("Wavetable");
  File destination = LoadSave::getUserWavetableDirectory();
  if (!destination.exists())
    destination.createDirectory();
  save_section_->setDirectory(destination);
  save_section_->setFileData(getWavetableJson(index));
  save_section_->setVisible(true);
}

void FullInterface::saveLfo(const json& data) {
  save_section_->setIsPreset(false);
  save_section_->setFileExtension(vital::kLfoExtension);
  save_section_->setFileType("LFO");
  save_section_->setDirectory(LoadSave::getUserLfoDirectory());
  save_section_->setFileData(data);
  save_section_->setVisible(true);
}

json FullInterface::getWavetableJson(int index) {
  if (wavetable_edits_[index])
    return wavetable_edits_[index]->getWavetableJson();
  return json();
}

bool FullInterface::loadAudioAsWavetable(int index, const String& name, InputStream* audio_stream,
                                         WavetableCreator::AudioFileLoadStyle style) {
  if (wavetable_edits_[index])
    return wavetable_edits_[index]->loadAudioAsWavetable(name, audio_stream, style);

  delete audio_stream;
  return true;
}

void FullInterface::popupBrowser(SynthSection* owner, Rectangle<int> bounds, std::vector<File> directories,
                                 String extensions, std::string passthrough_name,
                                 std::string additional_folders_name) {
  popup_browser_->setIgnoreBounds(getLocalArea(owner, owner->getLocalBounds()));
  popup_browser_->setBrowserBounds(getLocalArea(owner, bounds));
  popup_browser_->setVisible(true);
  popup_browser_->grabKeyboardFocus();
  popup_browser_->setOwner(owner);
  popup_browser_->loadPresets(directories, extensions, passthrough_name, additional_folders_name);
}

void FullInterface::popupBrowserUpdate(SynthSection* owner) {
  if (popup_browser_)
    popup_browser_->setOwner(owner);
}

void FullInterface::popupSelector(Component* source, Point<int> position, const PopupItems& options,
                                  std::function<void(int)> callback, std::function<void()> cancel,
                                  std::function<void(int)> preview) {
  popup_selector_->setCallback(std::move(callback));
  popup_selector_->setCancelCallback(std::move(cancel));
  popup_selector_->setPreviewCallback(std::move(preview));
  popup_selector_->showSelections(options);
  Rectangle<int> bounds(0, 0, std::ceil(display_scale_ * getWidth()), std::ceil(display_scale_ * getHeight()));
  popup_selector_->setPosition(getLocalPoint(source, position), bounds);
  popup_selector_->armOpenGuard();
  popup_selector_->setVisible(true);
  popup_selector_->toFront(true);
  nova_x11::claimFocusFromHostWrapper(this);
  popup_selector_->grabKeyboardFocus();
}

void FullInterface::dualPopupSelector(Component* source, Point<int> position, int width,
                                      const PopupItems& options, std::function<void(int)> callback) {
  dual_popup_selector_->setCallback(std::move(callback));
  dual_popup_selector_->setCancelCallback({});
  dual_popup_selector_->showSelections(options);
  Rectangle<int> bounds(0, 0, std::ceil(display_scale_ * getWidth()), std::ceil(display_scale_ * getHeight()));
  dual_popup_selector_->setPosition(getLocalPoint(source, position), width, bounds);
  dual_popup_selector_->armOpenGuard();
  dual_popup_selector_->setVisible(true);
  dual_popup_selector_->toFront(true);
  nova_x11::claimFocusFromHostWrapper(this);
  dual_popup_selector_->grabKeyboardFocus();
}

void FullInterface::openFilterPickerModal(FilterSection* section) {
  if (!filter_picker_modal_ || section == nullptr)
    return;
  if (popup_selector_ && popup_selector_->isVisible())
    popup_selector_->cancelAndClose();
  if (dual_popup_selector_ && dual_popup_selector_->isVisible())
    dual_popup_selector_->cancelAndClose();
  filter_picker_modal_->setBounds(0, 0, std::ceil(display_scale_ * getWidth()), std::ceil(display_scale_ * getHeight()));
  filter_picker_modal_->openFor(section);
}

bool FullInterface::hasActivePopupOrModal() const {
  if (popup_selector_ && popup_selector_->isVisible())
    return true;
  if (dual_popup_selector_ && dual_popup_selector_->isVisible())
    return true;
  if (filter_picker_modal_ && filter_picker_modal_->isVisible())
    return true;
  if (popup_browser_ && popup_browser_->isVisible())
    return true;
  if (save_section_ && save_section_->isVisible())
    return true;
  if (delete_section_ && delete_section_->isVisible())
    return true;
  if (preset_browser_ && preset_browser_->isVisible())
    return true;
  if (modulation_manager_ && modulation_manager_->isPopoverOrEditorActive())
    return true;
  return false;
}

void FullInterface::popupDisplay(Component* source, const std::string& text,
                                 BubbleComponent::BubblePlacement placement, bool primary) {
  if (setting_all_values_ || source == nullptr || !source->isShowing())
    return;
  PopupDisplay* display = primary ? popup_display_1_.get() : popup_display_2_.get();
  display->setContent(text, getLocalArea(source, source->getLocalBounds()), placement);
  display->setVisible(true);
}

void FullInterface::hideDisplay(bool primary) {
  PopupDisplay* display = primary ? popup_display_1_.get() : popup_display_2_.get();
  if (display)
    display->setVisible(false);
}

void FullInterface::modulationChanged() {
  if (modulation_matrix_)
    modulation_matrix_->updateModulations();
  if (modulation_interface_)
    modulation_interface_->checkNumShown();
  if (modulation_manager_)
    modulation_manager_->reset();
}

void FullInterface::modulationValueChanged(int index) {
  if (modulation_matrix_)
    modulation_matrix_->updateModulationValue(index);
  if (modulation_manager_)
    modulation_manager_->setModulationAmounts();
}

bool FullInterface::handleEscapeKey() {
  auto restoreFocus = [this]() {
    if (isShowing())
      grabKeyboardFocus();
    return true;
  };
  if (modulation_manager_ && modulation_manager_->cancelActiveModMode())
    return restoreFocus();
  if (filter_picker_modal_ && filter_picker_modal_->isVisible()) {
    filter_picker_modal_->cancelAndClose();
    return restoreFocus();
  }
  if (popup_selector_ && popup_selector_->isVisible()) {
    popup_selector_->cancelAndClose();
    return restoreFocus();
  }
  if (dual_popup_selector_ && dual_popup_selector_->isVisible()) {
    dual_popup_selector_->cancelAndClose();
    return restoreFocus();
  }
  if (popup_browser_ && popup_browser_->isVisible()) {
    popup_browser_->setVisible(false);
    return restoreFocus();
  }
  if (save_section_ && save_section_->isVisible()) {
    save_section_->setVisible(false);
    return restoreFocus();
  }
  if (delete_section_ && delete_section_->isVisible()) {
    delete_section_->setVisible(false);
    return restoreFocus();
  }
  if (about_section_ && about_section_->isVisible()) {
    about_section_->setVisible(false);
    return restoreFocus();
  }
  if (download_section_ && download_section_->isVisible()) {
    download_section_->setVisible(false);
    return restoreFocus();
  }
  if (update_check_section_ && update_check_section_->isVisible()) {
    update_check_section_->setVisible(false);
    return restoreFocus();
  }
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    if (wavetable_edits_[i] && wavetable_edits_[i]->isVisible()) {
      hideWavetableEditSection();
      return restoreFocus();
    }
  }
  if (preset_browser_ && preset_browser_->isVisible()) {
    clearTemporaryTab(header_ ? header_->getCurrentTab() : 0);
    if (header_)
      header_->setTemporaryTab("");
    return restoreFocus();
  }
  if (bank_exporter_ && bank_exporter_->isVisible()) {
    clearTemporaryTab(header_ ? header_->getCurrentTab() : 0);
    if (header_)
      header_->setTemporaryTab("");
    return restoreFocus();
  }
  if (full_screen_section_ != nullptr) {
    showFullScreenSection(nullptr);
    return restoreFocus();
  }

  if (!nova_x11::closePluginWindow(this)) {
    if (DocumentWindow* doc = findParentComponentOfClass<DocumentWindow>())
      doc->closeButtonPressed();
  }
  return true;
}

bool FullInterface::handleTransportToggleKey(const KeyPress& key, Component* origin) {
  return nova_transport::handleSpacebarToggle(key, origin);
}

void FullInterface::handleHostTransportStop() {
  if (preset_browser_)
    preset_browser_->stopPresetAudition();
  if (synthesis_interface_) {
    if (SampleSection* ss = synthesis_interface_->getSampleSection())
      ss->stopSampleAudition();
  }
  if (synth_base_) {
    if (MidiKeyboardState* ks = synth_base_->getKeyboardState())
      ks->allNotesOff(0);
  }
}

bool FullInterface::keyPressed(const KeyPress& key) {
  if (key.getKeyCode() == KeyPress::escapeKey)
    return handleEscapeKey();
  if (key.getKeyCode() == KeyPress::spaceKey)
    return handleTransportToggleKey(key, nullptr);
#if !NOVA_FX_PLUGIN
  if (key.getModifiers().isAltDown() && (key.getKeyCode() == 'P' || key.getKeyCode() == 'p')) {
    setViewMode(view_mode_ == kPerformView ? kDesignView : kPerformView, true);
    return true;
  }
#endif
  return false;
}

bool FullInterface::keyPressed(const KeyPress& key, Component* origin) {
  if (key.getKeyCode() == KeyPress::spaceKey)
    return handleTransportToggleKey(key, origin);
  return keyPressed(key);
}

void FullInterface::toggleOscillatorZoom(int index) {
  if (full_screen_section_) {
    showFullScreenSection(nullptr);
    return;
  }
  if (synthesis_interface_ == nullptr)
    return;
  if (view_mode_ == kPerformView)
    setViewMode(kDesignView, true);
  if (!synthesis_interface_->isModuleExpanded(SynthesisInterface::kOsc1 + index))
    synthesis_interface_->expandModule(SynthesisInterface::kOsc1 + index, false);
  showFullScreenSection(synthesis_interface_->getOscillatorSection(index));
}

void FullInterface::toggleFilter1Zoom() {
  if (full_screen_section_)
    showFullScreenSection(nullptr);
  else
    showFullScreenSection(synthesis_interface_->getFilterSection1());
}

void FullInterface::toggleFilter2Zoom() {
  if (full_screen_section_)
    showFullScreenSection(nullptr);
  else
    showFullScreenSection(synthesis_interface_->getFilterSection2());
}
