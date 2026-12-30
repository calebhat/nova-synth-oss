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

#include "header_section.h"

#include "fonts.h"
#include "nova_session_key.h"
#include "nova_type.h"
#include "preset_selector.h"
#include "load_save.h"
#include "oscilloscope.h"
#include "synth_base.h"
#include "synth_gui_interface.h"
#include "tab_selector.h"
#include "volume_section.h"

class LogoButton : public Button {
  public:
    LogoButton(const String& name) : Button(name), signal_mode_(0) {
      image_component_.setComponent(this);
    }

    void setSignalMode(int mode) {
      int clamped = std::clamp(mode, 0, 3);
      if (signal_mode_ == clamped)
        return;
      signal_mode_ = clamped;
      redoImage();
    }

    void setPaths(const Path& letter, const Path& ring) {
      letter_ = letter;
      ring_ = ring;
    }

    void resized() override {
      const DropShadow shadow(Colours::white, 5, Point<int>(0, 0));

      if (shadow_.getWidth() == getWidth() && shadow_.getHeight() == getHeight())
        return;

      Rectangle<float> bounds = getLocalBounds().toFloat();
      letter_.applyTransform(letter_.getTransformToScaleToFit(bounds, true));
      ring_.applyTransform(ring_.getTransformToScaleToFit(bounds, true));

      shadow_ = Image(Image::SingleChannel, getWidth(), getHeight(), true);

      Graphics shadow_g(shadow_);
      shadow.drawForPath(shadow_g, letter_);
      shadow.drawForPath(shadow_g, ring_);

      redoImage();
    }

    void paintButton(Graphics& g, bool hover, bool down) override {
      // Unified "One NOVA" wordmark + unmistakable color-coded mode pill with live signal LED:
      //   Instrument: NOVA [ * SYNTH ] (Cyan)
      //   FX Rack:    NOVA [ * FX RACK ] (Amber)
      Rectangle<float> bounds = getLocalBounds().toFloat();
      Colour text_colour = hover ? Colour(0xffffffff) : Colour(0xffeef1f5);

      float h = bounds.getHeight();
      float w = bounds.getWidth();
      float word_sz = std::clamp(h * 0.46f, 6.5f, 18.0f);
      Font word_font = Fonts::instance()->proportional_title_regular()
                           .withPointHeight(word_sz)
                           .withExtraKerningFactor(0.10f);
      String word = "NOVA";
      float word_w = word_font.getStringWidthFloat(word);
      g.setColour(text_colour);
      g.setFont(word_font);
      g.drawText(word, Rectangle<float>(bounds.getX() + 1.0f, bounds.getY(), word_w + 2.0f, h),
                 Justification::centredLeft, false);

#if NOVA_FX_PLUGIN
      const String mode_label = "FX RACK";
      const Colour pill_accent(0xffffb340);
      const Colour pill_text(0xffffd479);
      Colour led_col = (signal_mode_ == 0) ? Colour(0x77ffb340)
                     : (signal_mode_ == 1) ? Colour(0xff00e5ff)
                     : (signal_mode_ == 2) ? Colour(0xff30d158)
                                           : Colour(0xffffb340);
#else
      const String mode_label = "SYNTH";
      const Colour pill_accent(0xff00e5ff);
      const Colour pill_text(0xff7eeeff);
      Colour led_col = (signal_mode_ == 0) ? Colour(0x7700e5ff)
                     : (signal_mode_ == 1) ? Colour(0xff00e5ff)
                     : (signal_mode_ == 2) ? Colour(0xff30d158)
                                           : Colour(0xffffb340);
#endif
      float gap_px = std::max(3.0f, h * 0.22f);
      float pill_x = bounds.getX() + word_w + gap_px;
      float pill_h = std::max(10.0f, h - std::max(2.0f, h * 0.14f));
      float pill_y = bounds.getCentreY() - pill_h * 0.5f;
      float pill_w = std::max(20.0f, w - (pill_x - bounds.getX()) - 1.0f);
      Rectangle<float> pill(pill_x, pill_y, pill_w, pill_h);
      float radius = pill_h * 0.5f;

      g.setColour(pill_accent.withAlpha(hover ? 0.24f : 0.16f));
      g.fillRoundedRectangle(pill, radius);
      g.setColour(pill_accent.withAlpha(hover ? 0.85f : 0.62f));
      g.drawRoundedRectangle(pill.reduced(0.5f), radius, 1.0f);

      float dot_r = std::clamp(pill_h * 0.16f, 1.6f, 4.0f);
      float dot_cx = pill.getX() + dot_r + std::max(3.5f, pill_h * 0.24f);
      float dot_cy = pill.getCentreY();
      if (signal_mode_ > 0) {
        g.setColour(led_col.withAlpha(0.32f));
        g.fillEllipse(dot_cx - dot_r * 1.9f, dot_cy - dot_r * 1.9f, dot_r * 3.8f, dot_r * 3.8f);
      }
      g.setColour(led_col);
      g.fillEllipse(dot_cx - dot_r, dot_cy - dot_r, dot_r * 2.0f, dot_r * 2.0f);

      float text_x = dot_cx + dot_r + std::max(2.5f, pill_h * 0.18f);
      float text_w = std::max(10.0f, pill.getRight() - text_x - std::max(2.0f, pill_h * 0.18f));
      float pill_font_sz = std::clamp(pill_h * 0.50f, 6.0f, 14.0f);
      Font pill_font = NovaType::paramLabel(pill_font_sz);
      float measured_w = pill_font.getStringWidthFloat(mode_label);
      if (measured_w > text_w && measured_w > 1.0f)
        pill_font = NovaType::paramLabel(std::max(5.5f, pill_font_sz * (text_w / measured_w)));
      g.setFont(pill_font);
      g.setColour(pill_text);
      g.drawFittedText(mode_label,
                       Rectangle<int>(static_cast<int>(std::floor(text_x)), static_cast<int>(std::floor(pill.getY())),
                                      std::max(8, static_cast<int>(std::ceil(text_w))),
                                      std::max(8, static_cast<int>(std::ceil(pill.getHeight())))),
                       Justification::centredLeft, 1, 0.72f);

      if (down) {
        g.setColour(Colour(0x14ffffff));
        g.fillRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
      }
    }

    void setLetterColors(Colour top, Colour bottom) {
      letter_top_color_ = top;
      letter_bottom_color_ = bottom;
      redoImage();
    }

    void setRingColors(Colour top, Colour bottom) {
      ring_top_color_ = top;
      ring_bottom_color_ = bottom;
      redoImage();
    }

    void mouseEnter(const MouseEvent& e) override {
      Button::mouseEnter(e);
      image_component_.setColor(Colour(0xffdddddd));
    }

    void mouseExit(const MouseEvent& e) override {
      Button::mouseExit(e);
      image_component_.setColor(Colours::white);
    }

    OpenGlImageComponent* getImageComponent() { return &image_component_; }
    void redoImage() { image_component_.redrawImage(true); }

  private:
    OpenGlImageComponent image_component_;

    Path letter_;
    Path ring_;

    Image shadow_;

    Colour letter_top_color_;
    Colour letter_bottom_color_;

    Colour ring_top_color_;
    Colour ring_bottom_color_;
    int signal_mode_;
};

void LogoSection::setSignalMode(int mode) {
  if (logo_button_)
    logo_button_->setSignalMode(mode);
}

LogoSection::LogoSection() : SynthSection("logo_section") {
#if !defined(NO_TEXT_ENTRY)
  logo_button_ = std::make_unique<LogoButton>("logo");
  logo_button_->setPaths(Paths::vitalV(), Paths::vitalRing());
  logo_button_->setInterceptsMouseClicks(false, false);
  addAndMakeVisible(logo_button_.get());
  addOpenGlComponent(logo_button_->getImageComponent());
  logo_button_->addListener(this);
#endif

  setSkinOverride(Skin::kLogo);
}

void LogoSection::resized() {
  int logo_padding_y = kLogoPaddingY * size_ratio_;
  int logo_height = getHeight() - 2 * logo_padding_y;
  if (logo_button_)
    logo_button_->setBounds(0, logo_padding_y, getWidth(), logo_height);
}

void LogoSection::paintBackground(Graphics& g) {
  if (logo_button_) {
    logo_button_->setInterceptsMouseClicks(false, false);
    logo_button_->setRingColors(findColour(Skin::kWidgetPrimary1, true), findColour(Skin::kWidgetPrimary2, true));
    logo_button_->setLetterColors(findColour(Skin::kWidgetSecondary1, true), findColour(Skin::kWidgetSecondary2, true));
  }
}

void LogoSection::mouseDown(const MouseEvent& e) {
  dragged_ = false;
  nova_x11::beginWindowDrag(this, e, drag_state_);
  if (HeaderSection* hs = findParentComponentOfClass<HeaderSection>())
    hs->notifyWindowDragStateChanged();
}

void LogoSection::mouseDrag(const MouseEvent& e) {
  nova_x11::continueWindowDrag(this, e, drag_state_);
  dragged_ = drag_state_.moved;
}

void LogoSection::mouseUp(const MouseEvent& e) {
  int64_t held_ms = Time::currentTimeMillis() - drag_state_.start_ms;
  nova_x11::continueWindowDrag(this, drag_state_);
  bool was_drag = dragged_ || drag_state_.moved;
  if (!was_drag && held_ms < 250 && !e.mods.isPopupMenu()) {
    nova_x11::endWindowDrag(drag_state_);
    if (HeaderSection* hs = findParentComponentOfClass<HeaderSection>())
      hs->notifyWindowDragStateChanged();
    dragged_ = false;
    for (Listener* listener : listeners_)
      listener->showAboutSection();
    return;
  }
  nova_x11::releaseWindowDrag(this, drag_state_);
  if (HeaderSection* hs = findParentComponentOfClass<HeaderSection>())
    hs->notifyWindowDragStateChanged();
  dragged_ = false;
}

void LogoSection::buttonClicked(Button* clicked_button) {
  for (Listener* listener : listeners_)
    listener->showAboutSection();
}

HeaderSection::HeaderSection() : SynthSection("header_section"), tab_offset_(0),
                                 current_key_root_(0), current_key_scale_(0),
                                 last_detected_mode_(-1) {
  logo_section_ = std::make_unique<LogoSection>();
  addSubSection(logo_section_.get());
  logo_section_->addListener(this);

  tab_selector_ = std::make_unique<TabSelector>("tab_selector");
  addAndMakeVisible(tab_selector_.get());
  addOpenGlComponent(tab_selector_->getImageComponent());
  tab_selector_->setSliderStyle(Slider::LinearBar);
  tab_selector_->setRange(0, 4);
#if NOVA_FX_PLUGIN
  // Unified 5-Tab Bar with Adaptive Tab 2: Play | Vocal & Pitch | FX Chain | Mod | Setup
  tab_selector_->setNames({"Play", "Vocal & Pitch", "FX Chain", "Mod", "Setup"});
#else
  // Unified 5-Tab Bar with Adaptive Tab 2: Play | Synth | FX Chain | Mod | Setup
  tab_selector_->setNames({"Play", "Synth", "FX Chain", "Mod", "Setup"});
#endif
  tab_selector_->setValue(1, dontSendNotification);
  tab_selector_->setFontHeightPercent(0.40f);
  tab_selector_->addListener(this);
  tab_selector_->setScrollWheelEnabled(false);

  key_badge_btn_ = std::make_unique<OpenGlToggleButton>("KEY: CHR");
  key_badge_btn_->setDropdownArrow(true);
  key_badge_btn_->setUiButton(false);
  key_badge_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
  key_badge_btn_->setColour(Skin::kUiButtonHover, Colour(0xff22262c));
  key_badge_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff15171b));
  key_badge_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f3f5));
  key_badge_btn_->addListener(this);
  addAndMakeVisible(key_badge_btn_.get());
  addOpenGlComponent(key_badge_btn_->getGlComponent());

  // Top-right close window button for floating VST3 windows on Linux/XWayland
  close_window_btn_ = std::make_unique<OpenGlShapeButton>("Close Window");
  close_window_btn_->setShape(Paths::exitX());
  close_window_btn_->setColour(Skin::kIconButtonOff, Colour(0xff8e939b));
  close_window_btn_->setColour(Skin::kIconButtonOffHover, Colour(0xffff453a));
  close_window_btn_->setColour(Skin::kIconButtonOffPressed, Colour(0xffd70015));
  close_window_btn_->addListener(this);
  addAndMakeVisible(close_window_btn_.get());
  addOpenGlComponent(close_window_btn_->getGlComponent());
  close_window_btn_->getGlComponent()->setInterceptsMouseClicks(false, false);
  startTimerHz(8);

  synth_preset_selector_ = std::make_unique<SynthPresetSelector>();
  addSubSection(synth_preset_selector_.get());
  synth_preset_selector_->addListener(this);

  
  volume_section_ = std::make_unique<VolumeSection>("VOLUME");
  addSubSection(volume_section_.get());

  oscilloscope_ = std::make_unique<Oscilloscope>();
  addOpenGlComponent(oscilloscope_.get());

  spectrogram_ = std::make_unique<Spectrogram>();
  addOpenGlComponent(spectrogram_.get());
  spectrogram_->setVisible(false);
  spectrogram_->paintBackgroundLines(false);
  spectrogram_->setMinDb(-40.0f);
  spectrogram_->setMaxDb(0.0f);

  view_spectrogram_ = std::make_unique<SynthButton>("view_spectrogram");
  addButton(view_spectrogram_.get());
  view_spectrogram_->getGlComponent()->setVisible(false);

  exit_temporary_button_ = std::make_unique<OpenGlShapeButton>("Exit");
  addChildComponent(exit_temporary_button_.get());
  addOpenGlComponent(exit_temporary_button_->getGlComponent());
  exit_temporary_button_->getGlComponent()->setInterceptsMouseClicks(false, false);
  exit_temporary_button_->addListener(this);
  exit_temporary_button_->setShape(Paths::exitX());

  temporary_tab_ = std::make_unique<PlainTextComponent>("Temporary", "");
  temporary_tab_->setInterceptsMouseClicks(false, false);
  addOpenGlComponent(temporary_tab_.get());
  temporary_tab_->setFontType(PlainTextComponent::kRegular);
  temporary_tab_->setJustification(Justification::centredLeft);
  temporary_tab_->setVisible(false);

  // 1.2s emerald "SAVED + BITWIG SYNCED" confirmation, drawn over the preset capsule (GPU only).
  save_toast_bg_ = std::make_unique<OpenGlQuad>(Shaders::kRoundedRectangleFragment);
  save_toast_bg_->setInterceptsMouseClicks(false, false);
  addOpenGlComponent(save_toast_bg_.get());
  save_toast_bg_->setVisible(false);
  save_toast_text_ = std::make_unique<PlainTextComponent>("save_toast", "");
  save_toast_text_->setInterceptsMouseClicks(false, false);
  save_toast_text_->setFontType(PlainTextComponent::kRegular);
  save_toast_text_->setJustification(Justification::centred);
  addOpenGlComponent(save_toast_text_.get());
  save_toast_text_->setVisible(false);

  setSkinOverride(Skin::kHeader);
}

HeaderSection::~HeaderSection() {
  stopTimer();
}

void HeaderSection::paintBackground(Graphics& g) {
  paintContainer(g);

  paintKnobShadows(g);
  paintChildrenBackgrounds(g);

  // [TRACK] identity pill (Bitwig track name + colour via set_track_meta), hidden when empty.
  if (track_name_.isNotEmpty() && !track_pill_bounds_.isEmpty()) {
    Colour track = Colour::fromString(("ff" + track_color_.removeCharacters("#")).substring(0, 8));
    if (track_color_.isEmpty() || track.isTransparent())
      track = Colour(0xff64d2ff);
    Rectangle<float> pill = track_pill_bounds_.toFloat();
    float radius = pill.getHeight() * 0.5f;
    g.setColour(track.withAlpha(0.16f));
    g.fillRoundedRectangle(pill, radius);
    g.setColour(track.withAlpha(0.55f));
    g.drawRoundedRectangle(pill.reduced(0.5f), radius, 1.0f);
    g.setColour(track.interpolatedWith(Colours::white, 0.35f));
    g.setFont(NovaType::paramLabel(10.0f * size_ratio_));
    g.drawText("[" + track_name_ + "]", track_pill_bounds_, Justification::centred, false);
  }

  g.saveState();
  Rectangle<int> bounds = getLocalArea(synth_preset_selector_.get(), synth_preset_selector_->getLocalBounds());
  g.reduceClipRegion(bounds);
  g.setOrigin(bounds.getTopLeft());
  synth_preset_selector_->paintBackground(g);
  g.restoreState();

  if (LoadSave::doesExpire()) {
    String countdown = "Beta expires in: " + String(LoadSave::getDaysToExpire()) + " days";
    int countdown_height = volume_section_->getY() + volume_section_->getBuffer();
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(countdown_height / 2.0f));
    g.setColour(findColour(Skin::kTextComponentText, true));
    g.drawText(countdown, volume_section_->getX(), 0,
               volume_section_->getWidth(), countdown_height, Justification::centred);
  }
}

void HeaderSection::resized() {
  // Unified "One NOVA" 5-tab header rect table (logical px at 1.0x, 1440px):
  //   [16 logo+mode pill 152..166] [track pill] [5 tabs 420] [preset capsule flex ~340+]
  //   ................................. [key 96] [volume 96 + scope 64] [close 28]
  oscilloscope_->setColour(Skin::kBody, findColour(Skin::kWellBackground, true));
  spectrogram_->setColour(Skin::kBody, findColour(Skin::kWellBackground, true));
  float r = size_ratio_;
  int height = getHeight();
  int width = getWidth();
  if (width <= 0 || height <= 0)
    return;
  bool compact = (width < static_cast<int>(1240 * std::max(0.5f, r)));
  int margin = static_cast<int>((compact ? 12 : 16) * r);
  int gap = static_cast<int>((compact ? 10 : 14) * r);
  auto centred = [height](int h) { return (height - h) / 2; };

#if NOVA_FX_PLUGIN
  int logo_w = static_cast<int>(176 * r);
#else
  int logo_w = static_cast<int>(158 * r);
#endif
  int logo_h = static_cast<int>(28 * r);
  logo_section_->setBounds(margin, centred(logo_h), logo_w, logo_h);
  int x = logo_section_->getRight() + gap;

  // Track identity pill (only when Bitwig has told us the track name).
  track_pill_bounds_ = Rectangle<int>();
  if (track_name_.isNotEmpty()) {
    int pill_h = static_cast<int>(22 * r);
    Font pill_font = NovaType::paramLabel(10.0f * r);
    int pill_max = static_cast<int>((compact ? 104 : 138) * r);
    int pill_w = std::min(pill_max,
                          static_cast<int>(pill_font.getStringWidthFloat("[" + track_name_ + "]") + 18 * r));
    track_pill_bounds_ = Rectangle<int>(x, centred(pill_h), pill_w, pill_h);
    x = track_pill_bounds_.getRight() + static_cast<int>((compact ? 8 : 12) * r);
  }

  int control_h = static_cast<int>(30 * r);
  int tabs_x = x;
#if NOVA_FX_PLUGIN
  int tabs_w = static_cast<int>((compact ? 426 : 500) * r);
#else
  int tabs_w = static_cast<int>((compact ? 386 : 454) * r);
#endif
  tab_selector_->setBounds(tabs_x, centred(control_h), tabs_w, control_h);
  bool tabs_visible = temporary_tab_->getText().isEmpty();
  tab_selector_->setVisible(tabs_visible);
  x = tab_selector_->getRight() + gap;

  // Right cluster, laid out from the right edge.
  int close_w = static_cast<int>(28 * r);
  int close_x = width - margin - close_w;
  close_window_btn_->setBounds(close_x, centred(close_w), close_w, close_w);

  int scope_w = static_cast<int>(64 * r);
  int volume_w = static_cast<int>(96 * r);
  int cluster_gap = static_cast<int>(8 * r);
  int well_h = static_cast<int>(28 * r);
  int scope_x = close_x - cluster_gap - scope_w;
  oscilloscope_->setBounds(scope_x, centred(well_h), scope_w, well_h);
  view_spectrogram_->setBounds(oscilloscope_->getBounds());
  spectrogram_->setBounds(oscilloscope_->getBounds());
  int volume_x = scope_x - cluster_gap - volume_w;
  volume_section_->setBounds(volume_x, 0, volume_w, height);

  int key_w = static_cast<int>(96 * r);
  int key_h = static_cast<int>(28 * r);
  int key_x = volume_x - gap - key_w;
  key_badge_btn_->setBounds(key_x, centred(key_h), key_w, key_h);
  updateKeyBadge();
  updateModeBadge(last_detected_mode_ < 0 ? 0 : last_detected_mode_);

  // Preset capsule takes the full remaining span between tabs and KEY pill.
  int preset_h = static_cast<int>(32 * r);
  int preset_right = key_x - gap;
  int preset_w = std::max(static_cast<int>(120 * r), preset_right - x);
  if (x + preset_w > key_x - static_cast<int>(6 * r))
    preset_w = std::max(static_cast<int>(72 * r), key_x - static_cast<int>(6 * r) - x);
  synth_preset_selector_->setBounds(x, centred(preset_h), preset_w, preset_h);

  // Save toast overlays the preset capsule.
  save_toast_bg_->setBounds(synth_preset_selector_->getBounds());
  save_toast_bg_->setRounding(preset_h * 0.5f);
  save_toast_text_->setBounds(synth_preset_selector_->getBounds());
  save_toast_text_->setTextSize(12.0f * r);

  // Temporary tab ("Preset Browser"): exit X + title in the tabs slot.
  exit_temporary_button_->setBounds(tabs_x, centred(control_h), control_h, control_h);
  temporary_tab_->setTextSize(12.5f * r);
  int temporary_x = exit_temporary_button_->getRight() + static_cast<int>(8 * r);
  temporary_tab_->setBounds(temporary_x, 0, std::max(0, synth_preset_selector_->getX() - temporary_x - gap), height);
  temporary_tab_->setColor(findColour(Skin::kHeadingText, true));

  SynthSection::resized();
}

void HeaderSection::setViewMode(int mode) {
  view_mode_ = mode == 1 ? 1 : 0;
  if (tab_selector_) {
    if (view_mode_ == 1)
      tab_selector_->setValue(0, dontSendNotification);
    else if (static_cast<int>(tab_selector_->getValue()) == 0)
      tab_selector_->setValue(1, dontSendNotification);
    tab_selector_->redoImage();
  }
  if (getWidth() > 0 && getHeight() > 0) {
    resized();
    repaintBackground();
  }
}

void HeaderSection::selectTab(int index) {
  if (tab_selector_)
    tab_selector_->setValue(index, sendNotificationSync);
}

void HeaderSection::setTabModBadge(int tab, int count, Colour accent) {
  if (tab_selector_)
    tab_selector_->setTabBadge(tab, count, accent);
}

void HeaderSection::clearTabModBadges() {
  if (tab_selector_)
    tab_selector_->clearTabBadges();
}

void HeaderSection::updateTrackPill() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (!gui || !gui->getSynth())
    return;
  String name = NovaType::ascii(String(gui->getSynth()->getTrackName())).trim().toUpperCase();
  String colour = String(gui->getSynth()->getTrackColor()).trim();
  if (name.length() > 18)
    name = name.substring(0, 17).trimEnd() + ".";
  if (name == track_name_ && colour == track_color_)
    return;
  track_name_ = name;
  track_color_ = colour;
  resized();
  repaintBackground();
}

void HeaderSection::updateSaveToast() {
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (!gui || !gui->getSynth())
    return;
  float alpha = gui->getSynth()->getSaveToastAlpha();
  bool show = alpha > 0.002f;
  if (show) {
    save_toast_bg_->setColor(Colour(0xff30d158).withAlpha(0.92f * alpha));
    save_toast_text_->setText(NovaType::ascii(String(gui->getSynth()->getSaveToastLabel())));
    save_toast_text_->setColor(Colour(0xff06121a).withAlpha(alpha));
  }
  if (show != toast_showing_) {
    toast_showing_ = show;
    save_toast_bg_->setVisible(show);
    save_toast_text_->setVisible(show);
  }
}

void HeaderSection::notifyWindowDragStateChanged() {
  bool active = drag_state_.active || (logo_section_ && logo_section_->isWindowDragActive());
  startTimerHz(active ? 60 : 8);
}

void HeaderSection::timerCallback() {
  if (logo_section_ && logo_section_->isWindowDragActive())
    logo_section_->pollWindowDrag();
  if (drag_state_.active)
    nova_x11::continueWindowDrag(this, drag_state_);
  bool dragging = drag_state_.active || (logo_section_ && logo_section_->isWindowDragActive());

  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (!gui || !gui->getSynth())
    return;
  int mode = gui->getSynth()->getDetectedMode();
  if (mode != last_detected_mode_)
    updateModeBadge(mode);

  updateTrackPill();
  updateSaveToast();

  // Keep Header key badge synced if Card 1 (or IPC/session-key) changed nova_key_root/scale.
  {
    auto& controls = gui->getSynth()->getControls();
    int kr = controls.count("nova_key_root")
                 ? std::clamp(static_cast<int>(std::lround(controls["nova_key_root"]->value())), 0, 11)
                 : current_key_root_;
    int ks = controls.count("nova_key_scale")
                 ? std::clamp(static_cast<int>(std::lround(controls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1)
                 : current_key_scale_;
    if (kr != current_key_root_ || ks != current_key_scale_) {
      current_key_root_ = kr;
      current_key_scale_ = ks;
      updateKeyBadge();
    }
  }

  // 60Hz while dragging the window, 30Hz while the save toast fades, otherwise 8Hz.
  int wanted_hz = dragging ? 60 : (toast_showing_ ? 30 : 8);
  if (getTimerInterval() != 1000 / wanted_hz)
    startTimerHz(wanted_hz);
}

void HeaderSection::updateModeBadge(int mode) {
  int m = std::clamp(mode, 0, 3);
  last_detected_mode_ = m;
  if (logo_section_)
    logo_section_->setSignalMode(m);
}

void HeaderSection::updateKeyBadge() {
  if (!key_badge_btn_)
    return;
  std::string badge = nova_key::formatKeyBadge(current_key_root_, current_key_scale_);
  bool locked = (current_key_scale_ > 0);
  key_badge_btn_->setText(NovaType::ascii(String(badge)));
  // Neutral T2 pill: bright value when a key is locked, muted when chromatic. No accent fill.
  key_badge_btn_->setUiButton(false);
  key_badge_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
  key_badge_btn_->setColour(Skin::kUiButtonHover, Colour(0xff22262c));
  key_badge_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff15171b));
  key_badge_btn_->setColour(Skin::kUiButtonText, locked ? Colour(0xfff2f3f5) : Colour(0xff8e939b));
  key_badge_btn_->setToggleState(locked, dontSendNotification);
  key_badge_btn_->getGlComponent()->setColors();
}

void HeaderSection::reset() {
  if (preset_selector_)
    synth_preset_selector_->resetText();
  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  if (gui && gui->getSynth()) {
    auto& controls = gui->getSynth()->getControls();
    if (controls.count("nova_key_root"))
      current_key_root_ = std::clamp(static_cast<int>(std::lround(controls["nova_key_root"]->value())), 0, 11);
    if (controls.count("nova_key_scale"))
      current_key_scale_ = std::clamp(static_cast<int>(std::lround(controls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1);
  }
  updateKeyBadge();
}

void HeaderSection::setAllValues(vital::control_map& controls) {
  SynthSection::setAllValues(controls);
  bool view_spectrogram = view_spectrogram_->getToggleState();
  oscilloscope_->setVisible(!view_spectrogram);
  spectrogram_->setVisible(view_spectrogram);
  if (controls.count("nova_key_root"))
    current_key_root_ = std::clamp(static_cast<int>(std::lround(controls["nova_key_root"]->value())), 0, 11);
  if (controls.count("nova_key_scale"))
    current_key_scale_ = std::clamp(static_cast<int>(std::lround(controls["nova_key_scale"]->value())), 0, nova_key::kNumScales - 1);
  updateKeyBadge();
}

void HeaderSection::mouseDown(const MouseEvent& e) {
  nova_x11::beginWindowDrag(this, e, drag_state_);
  notifyWindowDragStateChanged();
}

void HeaderSection::mouseDrag(const MouseEvent& e) {
  nova_x11::continueWindowDrag(this, e, drag_state_);
}

void HeaderSection::mouseUp(const MouseEvent&) {
  nova_x11::releaseWindowDrag(this, drag_state_);
  notifyWindowDragStateChanged();
}

void HeaderSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == close_window_btn_.get()) {
    if (!nova_x11::closePluginWindow(this)) {
      if (DocumentWindow* doc = findParentComponentOfClass<DocumentWindow>())
        doc->closeButtonPressed();
    }
    return;
  }
  if (clicked_button == key_badge_btn_.get()) {
    PopupItems options;
    PopupItems quick_menu("Quick Keys");
    quick_menu.addItem(301, "C# Minor", current_key_root_ == 1 && current_key_scale_ == 2);
    quick_menu.addItem(302, "D Minor", current_key_root_ == 2 && current_key_scale_ == 2);
    quick_menu.addItem(303, "F# Minor", current_key_root_ == 6 && current_key_scale_ == 2);
    quick_menu.addItem(304, "G Major", current_key_root_ == 7 && current_key_scale_ == 1);
    quick_menu.addItem(305, "C Major", current_key_root_ == 0 && current_key_scale_ == 1);
    quick_menu.addItem(306, "Chromatic (Free)", current_key_scale_ == 0);
    quick_menu.selected = true;
    options.addItem(quick_menu);

    PopupItems root_menu("Key Root");
    for (int r = 0; r < nova_key::kNumRoots; ++r)
      root_menu.addItem(100 + r, nova_key::rootName(r), r == current_key_root_);
    options.addItem(root_menu);

    PopupItems scale_menu("Scale");
    for (int s = 0; s < nova_key::kNumScales; ++s)
      scale_menu.addItem(200 + s, nova_key::scaleDisplayName(s), s == current_key_scale_);
    options.addItem(scale_menu);

    Point<int> pos(key_badge_btn_->getX(), key_badge_btn_->getBottom() + 2);
    showDualPopupSelector(this, pos, static_cast<int>(250 * size_ratio_), options, [this](int choice) {
      int new_root = current_key_root_;
      int new_scale = current_key_scale_;
      if (choice >= 100 && choice < 112) {
        new_root = choice - 100;
        if (new_scale == 0) new_scale = 2;
      }
      else if (choice >= 200 && choice < 200 + nova_key::kNumScales) {
        new_scale = choice - 200;
      }
      else if (choice == 301) { new_root = 1; new_scale = 2; }
      else if (choice == 302) { new_root = 2; new_scale = 2; }
      else if (choice == 303) { new_root = 6; new_scale = 2; }
      else if (choice == 304) { new_root = 7; new_scale = 1; }
      else if (choice == 305) { new_root = 0; new_scale = 1; }
      else if (choice == 306) { new_scale = 0; }
      else {
        updateKeyBadge();
        return;
      }

      current_key_root_ = new_root;
      current_key_scale_ = new_scale;
      updateKeyBadge();

      SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
      if (gui && gui->getSynth()) {
        SynthBase* synth = gui->getSynth();
        auto& controls = synth->getControls();
        if (controls.count("nova_key_root")) {
          synth->valueChangedExternal("nova_key_root", static_cast<vital::mono_float>(new_root));
          synth->setValueNotifyHost("nova_key_root", static_cast<vital::mono_float>(new_root));
        }
        if (controls.count("nova_key_scale")) {
          synth->valueChangedExternal("nova_key_scale", static_cast<vital::mono_float>(new_scale));
          synth->setValueNotifyHost("nova_key_scale", static_cast<vital::mono_float>(new_scale));
        }
        if (controls.count("sample_transpose_quantize")) {
          vital::mono_float qmask = static_cast<vital::mono_float>(
              nova_key::vitalTransposeQuantizeMask(new_root, new_scale));
          synth->valueChangedExternal("sample_transpose_quantize", qmask);
          synth->setValueNotifyHost("sample_transpose_quantize", qmask);
        }
      }
      nova_key::writeSessionContextAtomic(new_root, new_scale, "nova-synth-gui");
      if (gui)
        gui->updateFullGui();
    });
    return;
  }
  if (clicked_button == exit_temporary_button_.get()) {
    for (Listener* listener : listeners_)
      listener->clearTemporaryTab(tab_selector_->getValue());
    setTemporaryTab("");
  }
  else if (clicked_button == view_spectrogram_.get()) {
    bool view_spectrogram = view_spectrogram_->getToggleState();
    oscilloscope_->setVisible(!view_spectrogram);
    spectrogram_->setVisible(view_spectrogram);
    SynthSection::buttonClicked(clicked_button);
  }
  else
    SynthSection::buttonClicked(clicked_button);
}

void HeaderSection::sliderValueChanged(Slider* slider) {
  if (slider == tab_selector_.get()) {
    int index = static_cast<int>(tab_selector_->getValue());
    view_mode_ = (index == 0) ? 1 : 0;
    for (Listener* listener : listeners_)
      listener->tabSelected(index);
  }
  else
    SynthSection::sliderValueChanged(slider);
}

void HeaderSection::setPresetBrowserVisibility(bool visible) {
  for (Listener* listener : listeners_)
    listener->setPresetBrowserVisibility(visible, tab_selector_->getValue());
}

void HeaderSection::setBankExporterVisibility(bool visible) {
  for (Listener* listener : listeners_)
    listener->setBankExporterVisibility(visible, tab_selector_->getValue());
}

void HeaderSection::deleteRequested(File preset) {
  for (Listener* listener : listeners_)
    listener->deleteRequested(preset);
}

void HeaderSection::bankImported() {
  for (Listener* listener : listeners_)
    listener->bankImported();
}

void HeaderSection::save(File preset) {
  synth_preset_selector_->resetText();
  synth_preset_selector_->setModified(false);
}

void HeaderSection::setTemporaryTab(String name) {
  String clean = NovaType::ascii(name);
  bool has_temp = clean.isNotEmpty();
  temporary_tab_->setText(clean);
  temporary_tab_->setVisible(has_temp);
  tab_selector_->setVisible(!has_temp);
  exit_temporary_button_->setVisible(has_temp);
  if (getWidth() > 0 && getHeight() > 0)
    resized();
  repaint();
  repaintBackground();
}

void HeaderSection::setOscilloscopeMemory(const vital::poly_float* memory) {
  oscilloscope_->setOscilloscopeMemory(memory);
}

void HeaderSection::setAudioMemory(const vital::StereoMemory* memory) {
  spectrogram_->setAudioMemory(memory);
}

void HeaderSection::notifyChange() {
  synth_preset_selector_->setModified(true);
}

int HeaderSection::getCurrentTab() const {
  return tab_selector_ ? static_cast<int>(tab_selector_->getValue()) : 0;
}

void HeaderSection::notifyFresh() {
  synth_preset_selector_->resetText();
  synth_preset_selector_->setModified(false);
}
