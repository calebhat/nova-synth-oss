/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth (GPLv3): NOVA 2.0 Hardware Macro Bank
 *   kGrid2x4 (console):
 *     Top Row (Page A):    1:CUTOFF | 2:GRIT  | 3:ATTACK | 4:DECAY
 *     Bottom Row (Page B): 5:WIDTH  | 6:SPACE | 7:PUMP   | 8:AIR
 *   kRow1x8 (Perform): 8 tall tiles, big knob, live value readout, chip tray.
 *   Tiles are borderless; the parent card (ExtraModSection) paints the surface.
 *   Hardware touch halo: amber rounded quad per tile, fed at 15Hz from
 *   SynthBase::getHardwareMacroTouchAlpha (1.2s fade).
 */

#include "macro_knob_section.h"

#include "fonts.h"
#include "modulation_button.h"
#include "nova_type.h"
#include "synth_base.h"
#include "synth_slider.h"
#include "synth_gui_interface.h"

namespace {
  const Colour kMacroAmber(0xffffb340);
  const Colour kMacroNameText(0xffe4e7eb);
  const Colour kMacroValueText(0xfff2f3f5);
  const Colour kRowSeparator(0x0fffffff);  // rgba(255,255,255,0.06)
  constexpr float kHaloMaxAlpha = 0.28f;
  constexpr float kHaloThreshold = 0.001f;
  constexpr int kFastPollHz = 15;
  constexpr int kSlowPollMs = 500;
}

class MacroLabel : public OpenGlImageComponent {
  public:
    MacroLabel(String name, String text) : OpenGlImageComponent(name), text_(NovaType::ascii(text)),
                                           text_size_(1.0f), accent_(false),
                                           justification_(Justification::centredLeft) {
      setInterceptsMouseClicks(false, false);
    }

    void setText(const String& text) {
      String clean = NovaType::ascii(text);
      if (clean == text_)
        return;
      text_ = clean;
      redrawImage(true);
    }

    void setTextSize(float size) {
      if (size == text_size_)
        return;
      text_size_ = size;
      redrawImage(true);
    }

    void setAccent(bool accent) {
      if (accent == accent_)
        return;
      accent_ = accent;
      redrawImage(true);
    }

    void setJustification(Justification justification) {
      if (justification == justification_)
        return;
      justification_ = justification;
      redrawImage(true);
    }

    String getText() { return text_; }

    void paint(Graphics& g) override {
      g.setColour(accent_ ? kMacroAmber : kMacroNameText);
      g.setFont(NovaType::paramLabel(text_size_));
      g.drawText(text_, 0, 0, getWidth(), getHeight(), justification_, true);
    }

  private:
    String text_;
    float text_size_;
    bool accent_;
    Justification justification_;
};

class SingleMacroSection : public SynthSection, public TextEditor::Listener {
  public:
    SingleMacroSection(String name, int index) : SynthSection(name), index_(index), row_mode_(false),
                                                 halo_active_(false), last_percent_(-1), last_value_(-1.0e9) {
      std::string number = std::to_string(index_ + 1);
      std::string control_name = "macro_control_" + number;
      index_text_ = "M" + String(index_ + 1);

      halo_ = std::make_unique<OpenGlQuad>(Shaders::kRoundedRectangleFragment);
      halo_->setInterceptsMouseClicks(false, false);
      addOpenGlComponent(halo_.get(), true);
      halo_->setVisible(false);

      macro_knob_ = std::make_unique<SynthSlider>(control_name);
      addSlider(macro_knob_.get());
      macro_knob_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
      macro_knob_->setPopupPlacement(BubbleComponent::above);

      macro_source_ = std::make_unique<ModulationButton>(control_name);
      addModulationButton(macro_source_.get());
      macro_source_->overrideText("");
      // Keep the button's built-in [MAP] pill so the tile never shows two MAP pills.
      macro_source_->setExternalMapButton(false);

      macro_name_ = "MACRO " + String(index_ + 1);
      macro_label_ = std::make_unique<MacroLabel>("Macro Label " + number, macro_name_);
      addOpenGlComponent(macro_label_.get());

      value_readout_ = std::make_unique<PlainTextComponent>("Macro Value " + number, "");
      value_readout_->setFontType(PlainTextComponent::kRegular);
      value_readout_->setJustification(Justification::centred);
      value_readout_->setColor(kMacroValueText);
      addOpenGlComponent(value_readout_.get());
      value_readout_->setVisible(false);

      edit_label_ = std::make_unique<OpenGlShapeButton>("Edit " + number);
      addAndMakeVisible(edit_label_.get());
      addOpenGlComponent(edit_label_->getGlComponent());
      edit_label_->addListener(this);
      edit_label_->setShape(Paths::pencil());
      edit_label_->setTriggeredOnMouseDown(true);
      edit_label_->setVisible(false);

      setSkinOverride(Skin::kMacro);

#if !defined(NO_TEXT_ENTRY)
      macro_label_editor_ = std::make_unique<OpenGlTextEditor>("Search");
      macro_label_editor_->addListener(this);
      macro_label_editor_->setSelectAllWhenFocused(true);
      macro_label_editor_->setMultiLine(false, false);
      macro_label_editor_->setJustification(Justification::centredLeft);
      addChildComponent(macro_label_editor_.get());
      addOpenGlComponent(macro_label_editor_->getImageComponent());
#endif

      // Hover tracking for the pencil: receive enter/exit from nested children too.
      addMouseListener(this, true);
    }

    void setRowMode(bool row_mode) {
      if (row_mode_ == row_mode)
        return;
      row_mode_ = row_mode;
      value_readout_->setVisible(row_mode_);
      macro_label_->setJustification(row_mode_ ? Justification::centred : Justification::centredLeft);
      if (halo_active_)
        restoreLabel();
      halo_active_ = false;
      last_percent_ = -1;
      last_value_ = -1.0e9;
    }

    bool isRowMode() const { return row_mode_; }

    void resized() override {
      setSkinValue(Skin::kKnobOffset, 0.0f);
      macro_knob_->setKnobSizeScale(row_mode_ ? 1.42f : 0.90f);

      if (row_mode_)
        layoutRow();
      else
        layoutGrid();

      halo_->setBounds(getLocalBounds().reduced(1));
      halo_->setRounding(8.0f * size_ratio_);
      macro_source_->setFontSize(0.0f);
    }

    void paintBackground(Graphics& g) override {
      // Borderless: the parent card provides the surface (no paintBody / paintBorder).
      paintMacroSourceBackground(g);

      g.setColour(kMacroAmber);
      g.setFont(NovaType::paramLabel(9.0f * size_ratio_));
      g.drawText(index_text_, getIndexBounds(), Justification::centredLeft, false);

      paintKnobShadows(g);
      paintChildrenBackgrounds(g);
    }

    void paintBackgroundShadow(Graphics& g) override { }

    void paintMacroSourceBackground(Graphics& g) {
      g.saveState();
      Rectangle<int> bounds = getLocalArea(macro_source_.get(), macro_source_->getLocalBounds());
      g.reduceClipRegion(bounds);
      g.setOrigin(bounds.getTopLeft());
      macro_source_->paintBackground(g);
      g.restoreState();
    }

    void mouseEnter(const MouseEvent& e) override { updateHover(); }
    void mouseExit(const MouseEvent& e) override { updateHover(); }

    void updateHover() {
      bool editing = macro_label_editor_ && macro_label_editor_->isVisible();
      bool show = editing || isMouseOver(true);
      if (edit_label_->isVisible() != show)
        edit_label_->setVisible(show);
    }

    // Called by MacroKnobSection at 15Hz while showing. alpha is the 0..1 touch halo fade.
    void updateLive(float alpha) {
      bool active = alpha > kHaloThreshold;
      if (active) {
        halo_->setColor(kMacroAmber.withAlpha(jlimit(0.0f, 1.0f, alpha) * kHaloMaxAlpha));
        if (!halo_->isVisible())
          halo_->setVisible(true);
      }
      else if (halo_->isVisible())
        halo_->setVisible(false);

      double value = macro_knob_->getValue();
      bool editing = macro_label_editor_ && macro_label_editor_->isVisible();

      if (active) {
        double range = macro_knob_->getMaximum() - macro_knob_->getMinimum();
        double norm = range > 0.0 ? (value - macro_knob_->getMinimum()) / range : 0.0;
        int percent = static_cast<int>(std::round(jlimit(0.0, 1.0, norm) * 100.0));
        if (percent != last_percent_ || !halo_active_) {
          last_percent_ = percent;
          String text = String(percent) + "%";
          if (row_mode_)
            value_readout_->setText(text);
          else if (!editing) {
            macro_label_->setAccent(true);
            macro_label_->setText(text);
          }
        }
        halo_active_ = true;
        last_value_ = -1.0e9;
        return;
      }

      if (halo_active_) {
        halo_active_ = false;
        last_percent_ = -1;
        restoreLabel();
      }

      if (row_mode_ && value != last_value_) {
        last_value_ = value;
        value_readout_->setText(NovaType::ascii(macro_knob_->getTextFromValue(value)).trim());
      }
    }

    void clearLive() {
      if (halo_->isVisible())
        halo_->setVisible(false);
      if (halo_active_) {
        halo_active_ = false;
        last_percent_ = -1;
        restoreLabel();
      }
    }

    void buttonClicked(Button* clicked_button) override {
      if (macro_label_editor_) {
        if (macro_label_editor_->isVisible()) {
          saveMacroLabel();
          return;
        }

        restoreLabel();
        Rectangle<int> bounds = macro_label_->getBounds();
        macro_label_editor_->setFont(NovaType::paramLabel(label_point_height_));
        macro_label_editor_->setJustification(row_mode_ ? Justification::centred : Justification::centredLeft);
        macro_label_editor_->setText(macro_name_);
        macro_label_editor_->setBounds(bounds.translated(0, -1));
        macro_label_editor_->setVisible(true);
        macro_label_editor_->grabKeyboardFocus();
      }
    }

    void saveMacroLabel() {
      macro_label_editor_->setVisible(false);
      updateHover();
      String text = NovaType::ascii(macro_label_editor_->getText().trim().toUpperCase()).trim();
      if (text.isEmpty())
        return;

      macro_name_ = text;
      if (!halo_active_ || row_mode_)
        macro_label_->setText(macro_name_);

      SynthGuiInterface* synth_gui_interface = findParentComponentOfClass<SynthGuiInterface>();
      if (synth_gui_interface)
        synth_gui_interface->getSynth()->setMacroName(index_, text);
    }

    void textEditorReturnKeyPressed(TextEditor& text_editor) override {
      saveMacroLabel();
    }

    void textEditorFocusLost(TextEditor& text_editor) override {
      saveMacroLabel();
    }

    void textEditorEscapeKeyPressed(TextEditor& editor) override {
      macro_label_editor_->setVisible(false);
      updateHover();
    }

    void reset() override {
      SynthGuiInterface* synth_gui_interface = findParentComponentOfClass<SynthGuiInterface>();
      if (synth_gui_interface == nullptr)
        return;

      macro_name_ = NovaType::ascii(synth_gui_interface->getSynth()->getMacroName(index_));
      if (!halo_active_ || row_mode_)
        macro_label_->setText(macro_name_);
      last_value_ = -1.0e9;
    }

  private:
    void restoreLabel() {
      macro_label_->setAccent(false);
      macro_label_->setText(macro_name_);
    }

    Rectangle<int> getIndexBounds() const {
      int pad = std::max(4, static_cast<int>(std::round(4.0f * size_ratio_)));
      int w = static_cast<int>(std::round(20.0f * size_ratio_));
      int h = static_cast<int>(std::round(12.0f * size_ratio_));
      return Rectangle<int>(pad, std::max(1, pad / 2), w, h);
    }

    // 2x4 tile (about 192x52 at ratio 1): [ knob 36 | name + pencil / chip tray ].
    void layoutGrid() {
      int w = getWidth();
      int h = getHeight();
      int pad = std::max(3, static_cast<int>(std::round(3.5f * size_ratio_)));

      // Knob is bottom-aligned so the "Mn" index header keeps the top-left corner clear.
      int knob = static_cast<int>(std::round(36.0f * size_ratio_));
      knob = std::max(16, std::min(knob, std::min(h - pad, static_cast<int>(w * 0.30f))));
      int knob_y = std::max(0, std::min(h - pad / 2 - knob, h - knob));
      macro_knob_->setBounds(pad, knob_y, knob, knob);

      int right_x = macro_knob_->getRight() + pad;
      int right_margin = pad;
      int right_w = std::max(52, w - right_x - right_margin);

      label_point_height_ = 11.0f * size_ratio_;
      int top_h = std::max(14, static_cast<int>(std::round(16.0f * size_ratio_)));
      int edit_sz = std::max(12, static_cast<int>(std::round(13.0f * size_ratio_)));
      macro_label_->setBounds(right_x, pad / 2, std::max(24, right_w - edit_sz - 2), top_h);
      macro_label_->setTextSize(label_point_height_);
      edit_label_->setBounds(right_x + right_w - edit_sz, pad / 2 + (top_h - edit_sz) / 2, edit_sz, edit_sz);

      int mod_y = macro_label_->getBottom() + std::max(1, pad / 2);
      int mod_h = std::max(16, h - pad / 2 - mod_y);
      macro_source_->setBounds(right_x, mod_y, right_w, mod_h);

      value_readout_->setBounds(0, 0, 0, 0);
    }

    // 1x8 tile (about 157x250 at ratio 1): index, centred name, big knob, readout, chip tray.
    void layoutRow() {
      int w = getWidth();
      int h = getHeight();
      float r = size_ratio_;
      float vr = std::min(r, h / 250.0f);
      int side = std::max(4, static_cast<int>(std::round(8.0f * r)));

      label_point_height_ = 13.0f * r;
      int edit_sz = std::max(12, static_cast<int>(std::round(14.0f * r)));
      int name_y = static_cast<int>(std::round(14.0f * vr));
      int name_h = std::max(14, static_cast<int>(std::round(18.0f * r)));
      int name_inset = side + edit_sz + 2;
      macro_label_->setBounds(name_inset, name_y, std::max(24, w - 2 * name_inset), name_h);
      macro_label_->setTextSize(label_point_height_);
      edit_label_->setBounds(w - side - edit_sz, name_y + (name_h - edit_sz) / 2, edit_sz, edit_sz);

      int knob = static_cast<int>(std::round(80.0f * std::min(r, vr)));
      knob = std::max(24, std::min(knob, w - 2 * side));
      int knob_y = static_cast<int>(std::round(42.0f * vr));
      macro_knob_->setBounds((w - knob) / 2, knob_y, knob, knob);

      int readout_y = std::max(macro_knob_->getBottom() + 2, static_cast<int>(std::round(128.0f * vr)));
      int readout_h = std::max(14, static_cast<int>(std::round(20.0f * r)));
      value_readout_->setBounds(side, readout_y, std::max(24, w - 2 * side), readout_h);
      value_readout_->setTextSize(16.0f * r);

      int chips_y = std::max(value_readout_->getBottom() + 4, static_cast<int>(std::round(156.0f * vr)));
      int chips_h = std::max(16, h - side - chips_y);
      macro_source_->setBounds(side, chips_y, std::max(24, w - 2 * side), chips_h);
    }

    int index_;
    bool row_mode_;
    bool halo_active_;
    int last_percent_;
    double last_value_;
    float label_point_height_ = 11.0f;
    String index_text_;
    String macro_name_;
    std::unique_ptr<OpenGlQuad> halo_;
    std::unique_ptr<SynthSlider> macro_knob_;
    std::unique_ptr<ModulationButton> macro_source_;
    std::unique_ptr<MacroLabel> macro_label_;
    std::unique_ptr<PlainTextComponent> value_readout_;
    std::unique_ptr<OpenGlTextEditor> macro_label_editor_;
    std::unique_ptr<OpenGlShapeButton> edit_label_;
};

MacroKnobSection::MacroKnobSection(String name) : SynthSection(name), layout_mode_(kGrid2x4), fast_poll_(false) {
  setWantsKeyboardFocus(true);
  for (int i = 0; i < vital::kNumTotalMacros; ++i) {
    macros_[i] = std::make_unique<SingleMacroSection>(name + String(i), i);
    addSubSection(macros_[i].get());
  }

  setSkinOverride(Skin::kMacro);
}

MacroKnobSection::~MacroKnobSection() {
  stopTimer();
}

void MacroKnobSection::setLayoutMode(LayoutMode mode) {
  if (layout_mode_ == mode)
    return;

  layout_mode_ = mode;
  for (auto& macro : macros_)
    macro->setRowMode(layout_mode_ == kRow1x8);

  resized();
  repaintBackground();
  updateLiveState();
}

void MacroKnobSection::paintBackground(Graphics& g) {
  if (layout_mode_ == kGrid2x4 && getWidth() > 0 && getHeight() > 0) {
    // 1px hairline between the two macro rows, inset 12px from both sides.
    int inset = static_cast<int>(std::round(12.0f * size_ratio_));
    int sep_y = macros_[0]->getBottom() + (macros_[vital::kNumTotalMacros / 2]->getY() - macros_[0]->getBottom()) / 2;
    g.setColour(kRowSeparator);
    g.fillRect(inset, sep_y, std::max(0, getWidth() - 2 * inset), 1);
  }

  paintChildrenBackgrounds(g);
}

void MacroKnobSection::resized() {
  int total_width = getWidth();
  int total_height = getHeight();

  if (layout_mode_ == kRow1x8) {
    // Perform: 8 equal tall tiles with 12px (scaled) gaps.
    int gap = static_cast<int>(std::round(12.0f * size_ratio_));
    int n = vital::kNumTotalMacros;
    int tile_w = std::max(1, (total_width - (n - 1) * gap) / n);
    for (int i = 0; i < n; ++i) {
      int x = i * (tile_w + gap);
      int w = (i == n - 1) ? std::max(1, total_width - x) : tile_w;
      macros_[i]->setBounds(x, 0, w, total_height);
    }
  }
  else {
    int padding = getPadding();
    int rows = 2;
    int cols = 4;
    int col_w = (total_width - (cols - 1) * padding) / cols;
    int row_h = (total_height - (rows - 1) * padding) / rows;

    // Row-major 2x4 Hardware Macro Grid:
    //   Row 0 (Page A): 1:CUTOFF | 2:GRIT  | 3:ATTACK | 4:DECAY
    //   Row 1 (Page B): 5:WIDTH  | 6:SPACE | 7:PUMP   | 8:AIR
    for (int row = 0; row < rows; ++row) {
      int y = row * (row_h + padding);
      int h = (row == rows - 1) ? (total_height - y) : row_h;
      for (int col = 0; col < cols; ++col) {
        int idx = row * cols + col;
        if (idx >= vital::kNumTotalMacros)
          break;
        int x = col * (col_w + padding);
        int w = (col == cols - 1) ? (total_width - x) : col_w;
        macros_[idx]->setBounds(x, y, w, h);
      }
    }
  }

  reset();
  SynthSection::resized();
}

void MacroKnobSection::visibilityChanged() {
  SynthSection::visibilityChanged();
  updateTimerState();
}

void MacroKnobSection::parentHierarchyChanged() {
  SynthSection::parentHierarchyChanged();
  updateTimerState();
}

void MacroKnobSection::updateTimerState() {
  if (!isVisible()) {
    stopTimer();
    fast_poll_ = false;
    for (auto& macro : macros_)
      macro->clearLive();
    return;
  }

  bool showing = isShowing();
  if (showing && !fast_poll_) {
    fast_poll_ = true;
    startTimerHz(kFastPollHz);
  }
  else if (!showing && (fast_poll_ || !isTimerRunning())) {
    // An ancestor is hidden: no visibilityChanged() reaches us when it re-shows,
    // so idle-poll slowly just to notice that, without doing any halo work.
    fast_poll_ = false;
    startTimer(kSlowPollMs);
  }
}

void MacroKnobSection::timerCallback() {
  if (!isShowing()) {
    if (fast_poll_) {
      for (auto& macro : macros_)
        macro->clearLive();
    }
    updateTimerState();
    return;
  }

  if (!fast_poll_)
    updateTimerState();

  updateLiveState();
}

void MacroKnobSection::updateLiveState() {
  if (!isShowing())
    return;

  SynthGuiInterface* gui = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = gui ? gui->getSynth() : nullptr;
  for (int i = 0; i < vital::kNumTotalMacros; ++i) {
    float alpha = synth ? synth->getHardwareMacroTouchAlpha(i) : 0.0f;
    macros_[i]->updateLive(alpha);
  }
}
