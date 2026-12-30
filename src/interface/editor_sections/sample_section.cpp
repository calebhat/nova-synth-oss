/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Expandable 760x360 Logic Quick Sampler Drawer,
 * Per-Slice Pitch/Gain/Reverse Inspector, 1-Click Key Lock, Transient Sensitivity,
 * and RMS Slice Level Matching (pure 7-bit ASCII).
 */

#include "sample_section.h"

#include "fonts.h"
#include "load_save.h"
#include "nova_session_key.h"
#include "nova_type.h"
#include "paths.h"
#include "sample_viewer.h"
#include "skin.h"
#include "synth_button.h"
#include "synth_gui_interface.h"
#include "synth_slider.h"
#include "synth_strings.h"
#include "text_look_and_feel.h"

#include <algorithm>
#include <cmath>

namespace {
  String midiRootLabel(int midi) {
    static const char* kNotes[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    int oct = (midi / 12) - 1;
    return String(kNotes[((midi % 12) + 12) % 12]) + String(oct);
  }
} // namespace

SampleSection::SampleSection(String name)
    : SynthSection(std::move(name)),
      chop_mode_(0),
      slice_count_(16),
      slice_root_midi_(36),
      snap_enabled_(true),
      drawer_expanded_(false),
      syncing_slice_controls_(false),
      sample_(nullptr) {
  transpose_quantize_button_ = std::make_unique<TransposeQuantizeButton>();
  addOpenGlComponent(transpose_quantize_button_.get());
  transpose_quantize_button_->addQuantizeListener(this);

  transpose_ = std::make_unique<SynthSlider>("sample_transpose");
  addSlider(transpose_.get());
  transpose_->setLookAndFeel(TextLookAndFeel::instance());
  transpose_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  transpose_->setSensitivity(kTransposeMouseSensitivity);
  transpose_->setTextEntrySizePercent(1.0f, 0.7f);
  transpose_->setShiftIndexAmount(vital::kNotesPerOctave);
  transpose_->overrideValue(Skin::kTextComponentOffset, 0.0f);
  transpose_->setModulationBarRight(false);

  tune_ = std::make_unique<SynthSlider>("sample_tune");
  addSlider(tune_.get());
  tune_->setLookAndFeel(TextLookAndFeel::instance());
  tune_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
  tune_->setMaxDisplayCharacters(3);
  tune_->setMaxDecimalPlaces(0);
  tune_->setTextEntrySizePercent(1.0f, 0.7f);
  tune_->overrideValue(Skin::kTextComponentOffset, 0.0f);

  level_ = std::make_unique<SynthSlider>("sample_level");
  addSlider(level_.get());
  level_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);

  pan_ = std::make_unique<SynthSlider>("sample_pan");
  addSlider(pan_.get());
  pan_->setBipolar();
  pan_->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);

  sample_viewer_ = std::make_unique<SampleViewer>();
  addOpenGlComponent(sample_viewer_.get());
  addAndMakeVisible(sample_viewer_.get());
  sample_viewer_->addListener(this);

  preset_selector_ = std::make_unique<PresetSelector>();
  addSubSection(preset_selector_.get());
  preset_selector_->addListener(this);
  setPresetSelector(preset_selector_.get());

  destination_selector_ = std::make_unique<ShapeButton>("Destination", Colour(0xff666666),
                                                        Colour(0xffaaaaaa), Colour(0xff888888));

  current_destination_ = 0;
  destination_control_name_ = "sample_destination";
  destination_text_ = std::make_unique<PlainTextComponent>("Destination Text", "---");
  destination_text_->setDropdownArrow(true);
  destination_text_->setBuffer(4);
  addOpenGlComponent(destination_text_.get());

  addAndMakeVisible(destination_selector_.get());
  destination_selector_->addListener(this);
  destination_selector_->setTriggeredOnMouseDown(true);
  destination_selector_->setShape(Path(), true, true, true);
  destination_selector_->setMouseCursor(MouseCursor::PointingHandCursor);

  // Select-input default: hide < > arrow-cyclers (full clickable dropdown Select with chevron).
  prev_destination_ = std::make_unique<OpenGlShapeButton>("Prev Destination");
  addChildComponent(prev_destination_.get());
  addOpenGlComponent(prev_destination_->getGlComponent());
  prev_destination_->addListener(this);
  prev_destination_->setShape(Paths::prev());
  prev_destination_->setVisible(false);
  prev_destination_->getGlComponent()->setVisible(false);

  next_destination_ = std::make_unique<OpenGlShapeButton>("Next Destination");
  addChildComponent(next_destination_.get());
  addOpenGlComponent(next_destination_->getGlComponent());
  next_destination_->addListener(this);
  next_destination_->setShape(Paths::next());
  next_destination_->setVisible(false);
  next_destination_->getGlComponent()->setVisible(false);

  keytrack_ = std::make_unique<OpenGlShapeButton>("sample_keytrack");
  keytrack_->useOnColors(true);
  keytrack_->setClickingTogglesState(true);
  addButton(keytrack_.get());
  keytrack_->addListener(this);
  keytrack_->setShape(Paths::keyboard());

  random_phase_ = std::make_unique<OpenGlShapeButton>("sample_random_phase");
  random_phase_->useOnColors(true);
  random_phase_->setClickingTogglesState(true);
  addButton(random_phase_.get());
  random_phase_->addListener(this);
  random_phase_->setShape(Paths::shuffle());

  loop_ = std::make_unique<OpenGlShapeButton>("sample_loop");
  loop_->useOnColors(true);
  loop_->setClickingTogglesState(true);
  addButton(loop_.get());
  loop_->addListener(this);
  loop_->setShape(Paths::loop());

  bounce_ = std::make_unique<OpenGlShapeButton>("sample_bounce");
  bounce_->useOnColors(true);
  bounce_->setClickingTogglesState(true);
  addButton(bounce_.get());
  bounce_->addListener(this);
  bounce_->setShape(Paths::bounce());

  auto makePillBtn = [&](const String& label, bool dropdown = false) {
    auto btn = std::make_unique<OpenGlToggleButton>(label);
    btn->setDropdownArrow(dropdown);
    btn->setUiButton(false);
    btn->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    btn->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    btn->setColour(Skin::kUiButtonPressed, Colour(0xff121418));
    btn->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
    btn->addListener(this);
    addAndMakeVisible(btn.get());
    addOpenGlComponent(btn->getGlComponent());
    return btn;
  };

  chop_mode_btn_ = makePillBtn("OFF", true);
  snap_btn_ = makePillBtn("SNAP", false);
  snap_btn_->setToggleState(true, dontSendNotification);
  zoom_out_btn_ = makePillBtn("-", false);
  zoom_in_btn_ = makePillBtn("+", false);
  zoom_reset_btn_ = makePillBtn("1:1", false);
  expand_btn_ = makePillBtn("EXPAND", false);

  slice_count_btn_ = makePillBtn("16 SL", true);
  root_note_btn_ = makePillBtn("C2", true);
  key_lock_btn_ = makePillBtn("KEY LOCK", false);
  key_lock_btn_->addMouseListener(this, false);

  slice_rev_btn_ = makePillBtn("REV", false);
  slice_del_btn_ = makePillBtn("DEL", false);
  rms_match_btn_ = makePillBtn("RMS MATCH", false);

  auto makeTextScrubSlider = [&](const String& id, double min_v, double max_v, double step_v,
                                 double def_v, const String& suffix) {
    auto sl = std::make_unique<OpenGlSlider>(id);
    sl->setLookAndFeel(TextLookAndFeel::instance());
    sl->setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
    sl->setTextBoxStyle(Slider::NoTextBox, true, 0, 0);
    sl->setRange(min_v, max_v, step_v);
    sl->setDoubleClickReturnValue(true, def_v);
    sl->setValue(def_v, dontSendNotification);
    sl->setTextValueSuffix(suffix);
    sl->addListener(this);
    addAndMakeVisible(sl.get());
    addOpenGlComponent(sl->getImageComponent());
    return sl;
  };

  transient_sens_ = makeTextScrubSlider("transient_sens", 5.0, 100.0, 1.0, 50.0, "%");
  slice_pitch_ = makeTextScrubSlider("slice_pitch_st", -24.0, 24.0, 0.5, 0.0, " st");
  slice_gain_ = makeTextScrubSlider("slice_gain_db", -18.0, 12.0, 0.1, 0.0, " dB");

  on_ = std::make_unique<SynthButton>("sample_on");
  addButton(on_.get());
  setActivator(on_.get());
  setSkinOverride(Skin::kSample);
}

SampleSection::~SampleSection() = default;

void SampleSection::parentHierarchyChanged() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();

  if (sample_ == nullptr && parent) {
    sample_ = parent->getSynth()->getSample();
    sample_viewer_->setSample(sample_);
    if (sample_)
      transient_sens_->setValue(std::round(sample_->getTransientSensitivity() * 100.0f), dontSendNotification);
    sample_viewer_->repaintAudio();
    reset();
  }
}

void SampleSection::setDrawerExpanded(bool expanded) {
  if (drawer_expanded_ == expanded)
    return;
  drawer_expanded_ = expanded;
  if (sample_viewer_)
    sample_viewer_->setDrawerExpanded(drawer_expanded_);
  updateExpandButton();
  syncSelectedSliceControls();
  for (Listener* listener : listeners_)
    listener->sampleDrawerToggled(this, drawer_expanded_);
  resized();
  repaintBackground();
}

void SampleSection::paintBackground(Graphics& g) {
  if (getWidth() == 0 || getHeight() == 0)
    return;

  paintContainer(g);
  paintHeadingText(g);

  int title_width = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  float label_rounding = findValue(Skin::kLabelBackgroundRounding);
  float well_rounding = findValue(Skin::kWellRounding);

  if (drawer_expanded_) {
    // Expanded 360px Quick Sampler Workspace background
    g.setColour(findColour(Skin::kWellBackground, true));
    g.fillRoundedRectangle(sample_viewer_->getBounds().toFloat(), well_rounding);
    g.setColour(findColour(Skin::kWellHighlight, true));
    g.drawRoundedRectangle(sample_viewer_->getBounds().toFloat(), well_rounding, 1.0f);

    // Bottom Inspector strip container
    int insp_y = sample_viewer_->getBottom() + widget_margin;
    int insp_h = std::max(24, getHeight() - insp_y - widget_margin);
    Rectangle<float> left_insp(static_cast<float>(title_width + widget_margin),
                               static_cast<float>(insp_y),
                               static_cast<float>((getWidth() - title_width) * 0.50f - 1.5f * widget_margin),
                               static_cast<float>(insp_h));
    g.setColour(findColour(Skin::kZoneBackground, true));
    g.fillRoundedRectangle(left_insp, label_rounding);

    auto drawScrubBox = [&](OpenGlSlider* sl, const String& top_lbl) {
      if (!sl || !sl->isVisible())
        return;
      g.setColour(findColour(Skin::kWellBackground, true));
      g.fillRoundedRectangle(sl->getBounds().toFloat(), 4.0f);
      g.setColour(findColour(Skin::kLabelText, true));
      g.setFont(NovaType::paramLabel(9.0f * size_ratio_));
      g.drawText(top_lbl, sl->getX(), sl->getY() - static_cast<int>(12 * size_ratio_),
                 sl->getWidth(), static_cast<int>(12 * size_ratio_), Justification::centred, false);
    };

    drawScrubBox(transient_sens_.get(), "SENS");
    drawScrubBox(slice_pitch_.get(), "SL PITCH");
    drawScrubBox(slice_gain_.get(), "SL GAIN");

    // Selected slice badge text inside left inspector
    int sel_idx = sample_viewer_ ? sample_viewer_->getSelectedSlice() : 0;
    int sel_midi = slice_root_midi_ + sel_idx;
    if (sample_) {
      auto slices = sample_->getSlices();
      if (sel_idx >= 0 && sel_idx < static_cast<int>(slices.size()))
        sel_midi = slices[static_cast<size_t>(sel_idx)].midi_note;
    }
    String sl_badge = "SL " + String(sel_idx + 1).paddedLeft('0', 2) + " (" + midiRootLabel(sel_midi) + ")";
    g.setColour(findColour(Skin::kBodyText, true));
    g.setFont(NovaType::paramLabel(10.0f * size_ratio_));
    g.drawFittedText(sl_badge, static_cast<int>(left_insp.getX() + 5 * size_ratio_), insp_y,
                     std::max(24, static_cast<int>(76 * size_ratio_)), insp_h,
                     Justification::centredLeft, 1, 0.72f);

    // Right Global Sample controls in bottom bar
    paintKnobShadows(g);
    setLabelFont(g);
    drawLabelForComponent(g, TRANS("LEVEL"), level_.get());
    drawLabelForComponent(g, TRANS("PAN"), pan_.get());

    paintJointControl(g, transpose_->getX(), transpose_->getY() - static_cast<int>(10 * size_ratio_),
                      transpose_->getWidth() + tune_->getWidth(),
                      transpose_->getHeight() + static_cast<int>(10 * size_ratio_), "");
    g.setColour(findColour(Skin::kTextComponentBackground, true));
    g.fillRoundedRectangle(destination_selector_->getBounds().toFloat(), label_rounding);
    g.setColour(Colour(0x22ffffff));
    g.drawRoundedRectangle(destination_selector_->getBounds().toFloat().reduced(0.5f), label_rounding, 1.0f);

    paintChildrenBackgrounds(g);
    paintBorder(g);
    return;
  }

  // Compact (~138px) Sample Strip background
  paintKnobShadows(g);

  setLabelFont(g);
  drawLabelForComponent(g, TRANS("PAN"), pan_.get());
  drawLabelForComponent(g, TRANS("LEVEL"), level_.get());

  int section_width = static_cast<int>(getWidth() * 0.19f);
  int component_width = section_width - 2 * widget_margin;

  int pitch_x = title_width;
  int section2_x = getWidth() - 2 * section_width + widget_margin;
  int label_height = findValue(Skin::kLabelBackgroundHeight);
  int top_row_y = widget_margin;
  int text_component_height = destination_selector_->getY() - top_row_y - widget_margin;
  paintJointControl(g, pitch_x + widget_margin, top_row_y, component_width, text_component_height, "");

  g.drawText("PITCH", pitch_x + widget_margin, widget_margin, component_width, label_height,
             Justification::centred, false);

  g.setColour(findColour(Skin::kTextComponentBackground, true));
  g.fillRoundedRectangle(destination_selector_->getBounds().toFloat(), label_rounding);
  g.setColour(Colour(0x22ffffff));
  g.drawRoundedRectangle(destination_selector_->getBounds().toFloat().reduced(0.5f), label_rounding, 1.0f);

  int buttons_x = section2_x + section_width;
  g.fillRoundedRectangle(static_cast<float>(buttons_x), static_cast<float>(widget_margin),
                         static_cast<float>(component_width), static_cast<float>(getHeight() - 2 * widget_margin),
                         label_rounding);

  g.setColour(findColour(Skin::kWellBackground, true));
  g.fillRoundedRectangle(static_cast<float>(sample_viewer_->getX()), static_cast<float>(widget_margin),
                         static_cast<float>(sample_viewer_->getWidth()),
                         static_cast<float>(getHeight() - 2 * widget_margin),
                         findValue(Skin::kWidgetRoundedCorner));

  paintChildrenBackgrounds(g);
  paintBorder(g);
}

void SampleSection::setActive(bool active) {
  sample_viewer_->setActive(active);
  SynthSection::setActive(active);
  for (Listener* listener : listeners_)
    listener->sampleActiveChanged(this, active);
}

void SampleSection::resized() {
  SynthSection::resized();

  preset_selector_->setColour(Skin::kIconButtonOff, findColour(Skin::kUiButton, true));
  preset_selector_->setColour(Skin::kIconButtonOffHover, findColour(Skin::kUiButtonHover, true));
  preset_selector_->setColour(Skin::kIconButtonOffPressed, findColour(Skin::kUiButtonPressed, true));

  destination_text_->setColor(findColour(Skin::kBodyText, true));

  bool show_drawer = drawer_expanded_;
  slice_count_btn_->setVisible(show_drawer);
  root_note_btn_->setVisible(show_drawer);
  key_lock_btn_->setVisible(show_drawer);
  transient_sens_->setVisible(show_drawer);
  transient_sens_->getImageComponent()->setVisible(show_drawer);
  slice_pitch_->setVisible(show_drawer);
  slice_pitch_->getImageComponent()->setVisible(show_drawer);
  slice_gain_->setVisible(show_drawer);
  slice_gain_->getImageComponent()->setVisible(show_drawer);
  slice_rev_btn_->setVisible(show_drawer);
  slice_del_btn_->setVisible(show_drawer);
  rms_match_btn_->setVisible(show_drawer);

  int title_width = getTitleWidth();
  int widget_margin = findValue(Skin::kWidgetMargin);
  int gap = std::max(2, static_cast<int>(std::round(3.0f * size_ratio_)));

  if (drawer_expanded_) {
    // 1. Top 34px Quick Sampler Command Bar
    int content_x = title_width + widget_margin;
    int content_w = std::max(40, getWidth() - content_x - widget_margin);
    int top_h = std::max(14, static_cast<int>(std::round(26.0f * size_ratio_)));
    int top_y = widget_margin + static_cast<int>(std::round(12.0f * size_ratio_));

    int exp_w = static_cast<int>(62 * size_ratio_);
    int zrst_w = static_cast<int>(28 * size_ratio_);
    int zbtn_w = static_cast<int>(20 * size_ratio_);
    int klock_w = static_cast<int>(84 * size_ratio_);
    int snap_w = static_cast<int>(40 * size_ratio_);
    int sens_w = static_cast<int>(44 * size_ratio_);
    int root_w = static_cast<int>(42 * size_ratio_);
    int cnt_w = static_cast<int>(44 * size_ratio_);
    int chop_w = static_cast<int>(54 * size_ratio_);

    int rx = content_x + content_w;
    rx -= exp_w;
    expand_btn_->setBounds(rx, top_y, exp_w, top_h);
    rx -= (zrst_w + gap);
    zoom_reset_btn_->setBounds(rx, top_y, zrst_w, top_h);
    rx -= (zbtn_w + gap);
    zoom_in_btn_->setBounds(rx, top_y, zbtn_w, top_h);
    rx -= (zbtn_w + gap);
    zoom_out_btn_->setBounds(rx, top_y, zbtn_w, top_h);
    rx -= (klock_w + gap);
    key_lock_btn_->setBounds(rx, top_y, klock_w, top_h);
    rx -= (snap_w + gap);
    snap_btn_->setBounds(rx, top_y, snap_w, top_h);
    rx -= (sens_w + gap);
    transient_sens_->setBounds(rx, top_y + static_cast<int>(2 * size_ratio_), sens_w,
                               std::max(10, top_h - static_cast<int>(2 * size_ratio_)));
    transient_sens_->redoImage();
    rx -= (root_w + gap);
    root_note_btn_->setBounds(rx, top_y, root_w, top_h);
    rx -= (cnt_w + gap);
    slice_count_btn_->setBounds(rx, top_y, cnt_w, top_h);
    rx -= (chop_w + gap);
    chop_mode_btn_->setBounds(rx, top_y, chop_w, top_h);

    int sel_w = std::max(28, rx - content_x - gap * 2);
    preset_selector_->setBounds(content_x, top_y, sel_w, top_h);

    // 2. Center Full-Width Waveform + Key Ribbon + Minimap Well
    int bottom_h = std::max(28, static_cast<int>(std::round(60.0f * size_ratio_)));
    int viewer_y = top_y + top_h + widget_margin;
    int viewer_h = std::max(24, getHeight() - viewer_y - bottom_h - 2 * widget_margin);
    sample_viewer_->setBounds(content_x, viewer_y, content_w, viewer_h);

    // 3. Bottom 60px Selected Slice & Global Voice Inspector (strictly contained inside left_w!)
    int insp_y = viewer_y + viewer_h + widget_margin;
    int left_w = std::max(40, static_cast<int>(content_w * 0.50f) - gap);
    int left_end = content_x + left_w - gap;
    int pill_h = std::max(12, static_cast<int>(std::round(24.0f * size_ratio_)));
    int ctrl_y = insp_y + (bottom_h - pill_h) / 2 + static_cast<int>(4 * size_ratio_);

    int lx = content_x + static_cast<int>(82 * size_ratio_);
    int rem_w = std::max(20, left_end - lx);
    int scrub_w = std::min(static_cast<int>(50 * size_ratio_), rem_w / 4);
    slice_pitch_->setBounds(lx, ctrl_y, scrub_w, pill_h);
    slice_pitch_->redoImage();
    lx += scrub_w + gap;
    slice_gain_->setBounds(lx, ctrl_y, scrub_w, pill_h);
    slice_gain_->redoImage();
    lx += scrub_w + gap;

    int rev_w = std::min(static_cast<int>(34 * size_ratio_), std::max(12, (left_end - lx - 2 * gap) / 3));
    int del_w = rev_w;
    slice_rev_btn_->setBounds(lx, ctrl_y - static_cast<int>(1 * size_ratio_), rev_w, pill_h);
    lx += rev_w + gap;
    slice_del_btn_->setBounds(lx, ctrl_y - static_cast<int>(1 * size_ratio_), del_w, pill_h);
    lx += del_w + gap;
    int rms_w = std::max(12, left_end - lx);
    rms_match_btn_->setBounds(lx, ctrl_y - static_cast<int>(1 * size_ratio_), rms_w, pill_h);

    // Right half: Global PITCH/TUNE, LEVEL/PAN, DESTINATION, and 4 icons
    int right_x = content_x + left_w + 2 * gap;
    int right_w = content_x + content_w - right_x;
    int pitch_box_w = static_cast<int>(right_w * 0.30f);
    int label_h = findValue(Skin::kLabelBackgroundHeight);
    placeJointControls(right_x, insp_y + static_cast<int>(8 * size_ratio_), pitch_box_w,
                       std::max(22, bottom_h - label_h - static_cast<int>(10 * size_ratio_)),
                       transpose_.get(), tune_.get(), transpose_quantize_button_.get());

    destination_selector_->setBounds(right_x, insp_y + bottom_h - label_h, pitch_box_w, label_h);
    destination_text_->setBounds(destination_selector_->getBounds());
    destination_text_->setTextSize(findValue(Skin::kLabelHeight));

    int knobs_x = right_x + pitch_box_w + gap;
    int icons_w = static_cast<int>(56 * size_ratio_);
    int knobs_w = std::max(72, right_w - pitch_box_w - icons_w - 2 * gap);
    placeKnobsInArea(Rectangle<int>(knobs_x, insp_y - static_cast<int>(4 * size_ratio_), knobs_w,
                                    bottom_h + static_cast<int>(6 * size_ratio_)),
                     { level_.get(), pan_.get() });

    int icons_x = knobs_x + knobs_w + gap;
    int btn_sz = std::max(16, std::min(icons_w / 2 - 2, bottom_h / 2 - 2));
    keytrack_->setBounds(icons_x, insp_y + 2, btn_sz, btn_sz);
    random_phase_->setBounds(icons_x + btn_sz + 3, insp_y + 2, btn_sz, btn_sz);
    loop_->setBounds(icons_x, insp_y + btn_sz + 4, btn_sz, btn_sz);
    bounce_->setBounds(icons_x + btn_sz + 3, insp_y + btn_sz + 4, btn_sz, btn_sz);

    updateChopButton();
    updateSnapButton();
    updateZoomButtons();
    updateExpandButton();
    updateSliceCountButton();
    updateRootNoteButton();
    updateKeyLockButton();
    syncSelectedSliceControls();
    return;
  }

  // Compact (~138px) layout
  int pitch_x = title_width;
  int pitch_width = static_cast<int>(getWidth() * 0.19f);
  int sample_x = pitch_x + pitch_width;
  int section2_x = getWidth() - 2 * pitch_width + widget_margin;
  int slider_x = section2_x + widget_margin - getSliderWidth() + getSliderOverlapWithSpace();

  int sample_width = slider_x - sample_x + getSliderOverlapWithSpace();
  int label_height = findValue(Skin::kLabelBackgroundHeight);
  int top_row_y = widget_margin;
  int level_pan_width = pitch_width;

  int destination_x = pitch_x + widget_margin;
  int destination_y = getHeight() - label_height - widget_margin;
  destination_selector_->setBounds(destination_x, destination_y, pitch_width - 2 * widget_margin, label_height);
  destination_text_->setBounds(destination_selector_->getBounds());
  destination_text_->setTextSize(findValue(Skin::kLabelHeight));

  int text_component_height = destination_selector_->getY() - top_row_y - widget_margin;
  placeJointControls(pitch_x + widget_margin, top_row_y, pitch_width - 2 * widget_margin, text_component_height,
                     transpose_.get(), tune_.get(), transpose_quantize_button_.get());

  placeKnobsInArea(Rectangle<int>(section2_x, 0, level_pan_width, getHeight()), { level_.get(), pan_.get() });

  int exp_w = static_cast<int>(54 * size_ratio_);
  int chop_w = static_cast<int>(58 * size_ratio_);
  int snap_w = static_cast<int>(36 * size_ratio_);
  bool show_zoom_btns = (sample_width >= static_cast<int>(300 * size_ratio_));
  int zbtn_w = show_zoom_btns ? static_cast<int>(18 * size_ratio_) : 0;
  int zrst_w = show_zoom_btns ? static_cast<int>(24 * size_ratio_) : 0;
  int header_h = std::max(static_cast<int>(std::round(22.0f * size_ratio_)), title_width - widget_margin);
  int pill_h = std::max(static_cast<int>(std::round(20.0f * size_ratio_)),
                        header_h - static_cast<int>(std::round(2.0f * size_ratio_)));
  int pill_y = std::max(2, (title_width - pill_h) / 2);
  int viewer_y = std::max(title_width, pill_y + pill_h + 2);
  int right_controls_w = exp_w + chop_w + snap_w + (show_zoom_btns ? (2 * zbtn_w + zrst_w + 3 * gap) : 0) + 3 * gap;

  sample_viewer_->setBounds(sample_x, viewer_y, sample_width, std::max(14, getHeight() - viewer_y - widget_margin / 2));
  preset_selector_->setBounds(sample_x, pill_y, std::max(28, sample_width - right_controls_w), pill_h);

  int cx = sample_x + sample_width - exp_w;
  expand_btn_->setBounds(cx, pill_y, exp_w, pill_h);
  zoom_reset_btn_->setVisible(show_zoom_btns);
  zoom_in_btn_->setVisible(show_zoom_btns);
  zoom_out_btn_->setVisible(show_zoom_btns);
  if (show_zoom_btns) {
    cx -= (zrst_w + gap);
    zoom_reset_btn_->setBounds(cx, pill_y, zrst_w, pill_h);
    cx -= (zbtn_w + gap);
    zoom_in_btn_->setBounds(cx, pill_y, zbtn_w, pill_h);
    cx -= (zbtn_w + gap);
    zoom_out_btn_->setBounds(cx, pill_y, zbtn_w, pill_h);
  }
  cx -= (snap_w + gap);
  snap_btn_->setBounds(cx, pill_y, snap_w, pill_h);
  cx -= (chop_w + gap);
  chop_mode_btn_->setBounds(cx, pill_y, chop_w, pill_h);

  updateChopButton();
  updateSnapButton();
  updateZoomButtons();
  updateExpandButton();

  int buttons_x = section2_x + level_pan_width;
  int buttons_width = getWidth() - buttons_x - widget_margin;
  int buttons_height = getHeight() - 2 * widget_margin;
  int button_width = std::min(buttons_height / 2, buttons_width / 2);
  int button_padding_x = (buttons_width - 2 * button_width) / 3;

  int button_x1 = buttons_x + button_padding_x;
  int button_x2 = buttons_x + buttons_width - button_width - button_padding_x;
  keytrack_->setBounds(button_x1, widget_margin, button_width, button_width);
  loop_->setBounds(button_x1, widget_margin + buttons_height / 2, button_width, button_width);
  random_phase_->setBounds(button_x2, widget_margin, button_width, button_width);
  bounce_->setBounds(button_x2, widget_margin + buttons_height / 2, button_width, button_width);
}

void SampleSection::reset() {
  SynthSection::reset();
  preset_selector_->setText(sample_viewer_->getName());
  updateChopButton();
  updateZoomButtons();
  updateExpandButton();
  updateSliceCountButton();
  updateRootNoteButton();
  updateKeyLockButton();
  sample_viewer_->setChopMode(chop_mode_);
  sample_viewer_->repaintAudio();
  syncSelectedSliceControls();
}

void SampleSection::updateChopButton() {
  static const char* kLabels[4] = { "OFF", "AUTO", "GRID 16", "CUSTOM" };
  int idx = std::clamp(chop_mode_, 0, 3);
  String lbl = (idx == 2 && slice_count_ != 16) ? ("GRID " + String(slice_count_)) : String(kLabels[idx]);
  chop_mode_btn_->setText(lbl);
  bool active = idx > 0;
  chop_mode_btn_->setUiButton(active);
  if (active) {
    Colour bg = (idx == 1) ? Colour(0xff00e5ff) : (idx == 2 ? Colour(0xff38bdf8) : Colour(0xff2ee696));
    chop_mode_btn_->setColour(Skin::kUiActionButton, bg);
    chop_mode_btn_->setColour(Skin::kUiActionButtonHover, bg.brighter(0.15f));
    chop_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    chop_mode_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    chop_mode_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    chop_mode_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
  }
  chop_mode_btn_->setToggleState(active, dontSendNotification);
  chop_mode_btn_->getGlComponent()->setColors();
}

void SampleSection::updateSnapButton() {
  snap_btn_->setText("SNAP");
  snap_btn_->setUiButton(snap_enabled_);
  if (snap_enabled_) {
    snap_btn_->setColour(Skin::kUiActionButton, Colour(0xff2ee696));
    snap_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff5cfad0));
    snap_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    snap_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    snap_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    snap_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  snap_btn_->setToggleState(snap_enabled_, dontSendNotification);
  snap_btn_->getGlComponent()->setColors();
}

void SampleSection::updateZoomButtons() {
  double zf = sample_viewer_ ? sample_viewer_->getZoomFactor() : 1.0;
  bool is_zoomed = zf > 1.02;
  zoom_out_btn_->setText("-");
  zoom_out_btn_->setToggleState(false, dontSendNotification);
  zoom_out_btn_->getGlComponent()->setColors();
  zoom_in_btn_->setText("+");
  zoom_in_btn_->setToggleState(false, dontSendNotification);
  zoom_in_btn_->getGlComponent()->setColors();

  String ztxt = is_zoomed
      ? ((zf >= 10.0) ? (String(static_cast<int>(std::round(zf))) + "x") : (String(zf, 1) + "x"))
      : "1:1";
  zoom_reset_btn_->setText(ztxt);
  zoom_reset_btn_->setUiButton(is_zoomed);
  if (is_zoomed) {
    zoom_reset_btn_->setColour(Skin::kUiActionButton, Colour(0xff00e5ff));
    zoom_reset_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff67efff));
    zoom_reset_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    zoom_reset_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    zoom_reset_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    zoom_reset_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  zoom_reset_btn_->setToggleState(is_zoomed, dontSendNotification);
  zoom_reset_btn_->getGlComponent()->setColors();
}

void SampleSection::updateExpandButton() {
  expand_btn_->setText(drawer_expanded_ ? "COLLAPSE" : "EXPAND");
  expand_btn_->setUiButton(drawer_expanded_);
  if (drawer_expanded_) {
    expand_btn_->setColour(Skin::kUiActionButton, Colour(0xff00e5ff));
    expand_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff5ceeff));
    expand_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    expand_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    expand_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    expand_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
  }
  expand_btn_->setToggleState(drawer_expanded_, dontSendNotification);
  expand_btn_->getGlComponent()->setColors();
}

void SampleSection::updateSliceCountButton() {
  slice_count_btn_->setText(String(slice_count_) + " SL");
  slice_count_btn_->setToggleState(false, dontSendNotification);
  slice_count_btn_->getGlComponent()->setColors();
}

void SampleSection::updateRootNoteButton() {
  root_note_btn_->setText(midiRootLabel(slice_root_midi_));
  root_note_btn_->setToggleState(false, dontSendNotification);
  root_note_btn_->getGlComponent()->setColors();
}

void SampleSection::updateKeyLockButton() {
  float snap_val = 0.0f;
  int kroot = 0;
  int kscale = 0;
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent && parent->getSynth()) {
    auto& ctrls = parent->getSynth()->getControls();
    if (ctrls.count("nova_pitch_snap"))
      snap_val = ctrls["nova_pitch_snap"]->value();
    if (ctrls.count("nova_key_root"))
      kroot = static_cast<int>(std::lround(ctrls["nova_key_root"]->value()));
    if (ctrls.count("nova_key_scale"))
      kscale = static_cast<int>(std::lround(ctrls["nova_key_scale"]->value()));
  }

  bool locked = snap_val >= 0.10f;
  String kbadge = NovaType::ascii(String(nova_key::rootName(kroot)) + " " + String(nova_key::scaleShortName(kscale)));
  key_lock_btn_->setText(locked ? ("LOCK " + kbadge) : "KEY LOCK");
  key_lock_btn_->setUiButton(locked);
  if (locked) {
    key_lock_btn_->setColour(Skin::kUiActionButton, Colour(0xff2ee696));
    key_lock_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff5cfad0));
    key_lock_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
  }
  else {
    key_lock_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
    key_lock_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
    key_lock_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  }
  key_lock_btn_->setToggleState(locked, dontSendNotification);
  key_lock_btn_->getGlComponent()->setColors();
}

void SampleSection::syncSelectedSliceControls() {
  if (!sample_ || !sample_viewer_)
    return;
  syncing_slice_controls_ = true;
  auto slices = sample_->getSlices();
  int sel = sample_viewer_->getSelectedSlice();
  if (!slices.empty() && sel >= 0 && sel < static_cast<int>(slices.size())) {
    const auto& sl = slices[static_cast<size_t>(sel)];
    slice_pitch_->setValue(sl.pitch_st, dontSendNotification);
    slice_gain_->setValue(sl.gain_db, dontSendNotification);
    slice_rev_btn_->setUiButton(sl.reverse);
    if (sl.reverse) {
      slice_rev_btn_->setColour(Skin::kUiActionButton, Colour(0xffffb340));
      slice_rev_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xffffca70));
      slice_rev_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
    }
    else {
      slice_rev_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
      slice_rev_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
      slice_rev_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
    }
    slice_rev_btn_->setToggleState(sl.reverse, dontSendNotification);
  }
  else {
    slice_pitch_->setValue(0.0, dontSendNotification);
    slice_gain_->setValue(0.0, dontSendNotification);
    slice_rev_btn_->setUiButton(false);
    slice_rev_btn_->setToggleState(false, dontSendNotification);
  }
  slice_pitch_->redoImage();
  slice_gain_->redoImage();
  slice_rev_btn_->getGlComponent()->setColors();
  syncing_slice_controls_ = false;
}

void SampleSection::applySelectedSliceEdits() {
  if (syncing_slice_controls_ || !sample_ || !sample_viewer_)
    return;
  auto slices = sample_->getSlices();
  if (slices.empty()) {
    sample_->autoSliceEqual(slice_count_, slice_root_midi_);
    slices = sample_->getSlices();
  }
  int sel = sample_viewer_->getSelectedSlice();
  if (sel < 0 || sel >= static_cast<int>(slices.size()))
    return;
  slices[static_cast<size_t>(sel)].pitch_st = static_cast<float>(slice_pitch_->getValue());
  slices[static_cast<size_t>(sel)].gain_db = static_cast<float>(slice_gain_->getValue());
  sample_->setSlices(slices, slices.front().midi_note);
  if (chop_mode_ == 0 || chop_mode_ == 2)
    chopSlicesEdited(3);
  else
    sample_viewer_->redrawSlices();
}

void SampleSection::zoomChanged(double) {
  updateZoomButtons();
}

void SampleSection::sliceSelected(int) {
  syncSelectedSliceControls();
  repaintBackground();
}

void SampleSection::sliceAuditionRequested(int midi_note, bool note_on) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (!parent || !parent->getSynth() || !parent->getSynth()->getKeyboardState())
    return;
  MidiKeyboardState* ks = parent->getSynth()->getKeyboardState();
  int note = std::clamp(midi_note, 0, 127);
  if (note_on)
    ks->noteOn(1, note, 0.85f);
  else
    ks->noteOff(1, note, 0.0f);
}

void SampleSection::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  if (sample_viewer_ && sample_viewer_->getBounds().expanded(4).contains(e.getPosition())) {
    sample_viewer_->mouseWheelMove(e.getEventRelativeTo(sample_viewer_.get()), wheel);
    return;
  }
  SynthSection::mouseWheelMove(e, wheel);
}

void SampleSection::mouseDown(const MouseEvent& e) {
  if (e.eventComponent == key_lock_btn_.get() && e.mods.isPopupMenu()) {
    showKeyLockMenu();
    return;
  }
  SynthSection::mouseDown(e);
}

void SampleSection::showKeyLockMenu() {
  PopupItems options;
  options.addItem(1, "Hard Chop (100% Snap)");
  options.addItem(2, "Natural Vocal (75% Snap)");
  options.addItem(3, "Off (Raw Pitch)");
  Point<int> pos(key_lock_btn_->getX(), key_lock_btn_->getBottom() + 2);
  showPopupSelector(this, pos, options, [this](int selection) {
    if (selection < 1 || selection > 3)
      return;
    float snap = (selection == 1) ? 1.0f : (selection == 2 ? 0.75f : 0.0f);
    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    if (parent && parent->getSynth()) {
      SynthBase* s = parent->getSynth();
      auto& ctrls = s->getControls();
      int kroot = ctrls.count("nova_key_root") ? static_cast<int>(std::lround(ctrls["nova_key_root"]->value())) : 0;
      int kscale = ctrls.count("nova_key_scale") ? static_cast<int>(std::lround(ctrls["nova_key_scale"]->value())) : 0;
      int qmask = (snap > 0.0f) ? nova_key::vitalTransposeQuantizeMask(kroot, kscale) : 0;
      s->beginChangeGesture("nova_pitch_snap");
      s->valueChangedInternal("nova_pitch_snap", snap);
      s->endChangeGesture("nova_pitch_snap");
      s->valueChangedInternal("sample_transpose_quantize", static_cast<vital::mono_float>(qmask));
      transpose_quantize_button_->setValue(qmask);
    }
    updateKeyLockButton();
  });
}

void SampleSection::sliderValueChanged(Slider* moved_slider) {
  if (moved_slider == transient_sens_.get()) {
    if (sample_) {
      float sens = static_cast<float>(transient_sens_->getValue() * 0.01);
      sample_->detectTransients(sens);
      if (chop_mode_ == 1)
        sample_->autoSliceTransients(slice_count_, slice_root_midi_);
      sample_viewer_->redrawSlices();
      syncSelectedSliceControls();
    }
    return;
  }
  if (moved_slider == slice_pitch_.get() || moved_slider == slice_gain_.get()) {
    applySelectedSliceEdits();
    return;
  }
  SynthSection::sliderValueChanged(moved_slider);
}

void SampleSection::chopSlicesEdited(int new_chop_mode) {
  chop_mode_ = std::clamp(new_chop_mode, 0, 3);
  updateChopButton();
  syncSelectedSliceControls();
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent && parent->getSynth()) {
    parent->getSynth()->valueChangedExternal("nova_chop_mode", static_cast<vital::mono_float>(chop_mode_));
    parent->getSynth()->setValueNotifyHost("nova_chop_mode", static_cast<vital::mono_float>(chop_mode_));
  }
}

void SampleSection::loadFile(const File& file) {
  static constexpr int kMaxFileSamples = 17640000;
  preset_selector_->setText(file.getFileNameWithoutExtension());
  sample_->setLastBrowsedFile(file.getFullPathName().toStdString());

  std::unique_ptr<AudioFormatReader> format_reader(sample_viewer_->formatManager().createReaderFor(file));

  if (format_reader) {
    int num_samples = (int)std::min<long long>(format_reader->lengthInSamples, kMaxFileSamples);
    sample_buffer_.setSize(format_reader->numChannels, num_samples);
    format_reader->read(&sample_buffer_, 0, num_samples, 0, true, true);
    if (sample_buffer_.getNumChannels() > 1) {
      sample_->loadSample(sample_buffer_.getReadPointer(0), sample_buffer_.getReadPointer(1),
                          num_samples, format_reader->sampleRate);
    }
    else
      sample_->loadSample(sample_buffer_.getReadPointer(0), num_samples, format_reader->sampleRate);
    sample_->setName(file.getFileNameWithoutExtension().toStdString());
    if (chop_mode_ == 1)
      sample_->autoSliceTransients(slice_count_, slice_root_midi_);
    else if (chop_mode_ == 2)
      sample_->autoSliceEqual(slice_count_, slice_root_midi_);

    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    if (parent && parent->getSynth()) {
      parent->getSynth()->valueChangedExternal("sample_on", 1.0f);
      parent->getSynth()->setValueNotifyHost("sample_on", 1.0f);
      if (on_)
        on_->setToggleState(true, dontSendNotification);
      setActive(true);
    }
    if (chop_mode_ > 0 && !drawer_expanded_)
      setDrawerExpanded(true);
  }

  preset_selector_->setText(sample_viewer_->getName());
  sample_viewer_->setChopMode(chop_mode_);
  sample_viewer_->repaintAudio();
  updateZoomButtons();
  syncSelectedSliceControls();
}

void SampleSection::setAllValues(vital::control_map& controls) {
  preset_selector_->setText(sample_viewer_->getName());
  transpose_quantize_button_->setValue(static_cast<int>(controls["sample_transpose_quantize"]->value()));
  if (controls.count("nova_chop_mode"))
    chop_mode_ = std::clamp(static_cast<int>(std::lround(controls["nova_chop_mode"]->value())), 0, 3);
  if (sample_) {
    const auto& st = sample_->getActiveSliceTable();
    if (st.count > 0) {
      slice_root_midi_ = st.root_midi;
      if (st.count == 8 || st.count == 16 || st.count == 32)
        slice_count_ = st.count;
    }
    transient_sens_->setValue(std::round(sample_->getTransientSensitivity() * 100.0f), dontSendNotification);
  }
  SynthSection::setAllValues(controls);

  current_destination_ = controls[destination_control_name_]->value();
  setupDestination();
  updateChopButton();
  updateSnapButton();
  updateSliceCountButton();
  updateRootNoteButton();
  updateKeyLockButton();
  sample_viewer_->setChopMode(chop_mode_);
  sample_viewer_->setSnapEnabled(snap_enabled_);
  sample_viewer_->redrawSlices();
  syncSelectedSliceControls();
}

void SampleSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == expand_btn_.get()) {
    setDrawerExpanded(!drawer_expanded_);
    return;
  }
  if (clicked_button == zoom_in_btn_.get()) {
    sample_viewer_->zoomBy(0.5, 0.5);
    return;
  }
  if (clicked_button == zoom_out_btn_.get()) {
    sample_viewer_->zoomBy(2.0, 0.5);
    return;
  }
  if (clicked_button == zoom_reset_btn_.get()) {
    sample_viewer_->resetZoom();
    return;
  }
  if (clicked_button == snap_btn_.get()) {
    snap_enabled_ = !snap_enabled_;
    sample_viewer_->setSnapEnabled(snap_enabled_);
    updateSnapButton();
    return;
  }
  if (clicked_button == slice_count_btn_.get()) {
    static const int kCounts[3] = { 8, 16, 32 };
    PopupItems options;
    for (int i = 0; i < 3; ++i)
      options.addItem(i + 1, std::to_string(kCounts[i]) + " Slices", slice_count_ == kCounts[i]);
    Point<int> pos(slice_count_btn_->getX(), slice_count_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 3)
        return;
      static const int kC[3] = { 8, 16, 32 };
      slice_count_ = kC[selection - 1];
      updateSliceCountButton();
      if (sample_) {
        if (chop_mode_ == 1)
          sample_->autoSliceTransients(slice_count_, slice_root_midi_);
        else {
          chop_mode_ = 2;
          sample_->autoSliceEqual(slice_count_, slice_root_midi_);
          chopSlicesEdited(2);
        }
        sample_viewer_->redrawSlices();
        syncSelectedSliceControls();
      }
      updateChopButton();
    });
    return;
  }
  if (clicked_button == root_note_btn_.get()) {
    static const int kRoots[3] = { 24, 36, 48 };
    static const char* kRootLabels[3] = { "C1 (MIDI 24)", "C2 (MIDI 36)", "C3 (MIDI 48)" };
    PopupItems options;
    for (int i = 0; i < 3; ++i)
      options.addItem(i + 1, kRootLabels[i], slice_root_midi_ == kRoots[i]);
    Point<int> pos(root_note_btn_->getX(), root_note_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 3)
        return;
      static const int kR[3] = { 24, 36, 48 };
      slice_root_midi_ = kR[selection - 1];
      updateRootNoteButton();
      if (sample_) {
        auto slices = sample_->getSlices();
        for (size_t i = 0; i < slices.size(); ++i)
          slices[i].midi_note = std::clamp(slice_root_midi_ + static_cast<int>(i), 0, 127);
        if (!slices.empty())
          sample_->setSlices(slices, slice_root_midi_);
        sample_viewer_->redrawSlices();
        repaintBackground();
      }
    });
    return;
  }
  if (clicked_button == key_lock_btn_.get()) {
    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    if (parent && parent->getSynth()) {
      SynthBase* s = parent->getSynth();
      auto& ctrls = s->getControls();
      float cur_snap = ctrls.count("nova_pitch_snap") ? ctrls["nova_pitch_snap"]->value() : 0.0f;
      float next_snap = (cur_snap >= 0.10f) ? 0.0f : 0.85f;
      int kroot = ctrls.count("nova_key_root") ? static_cast<int>(std::lround(ctrls["nova_key_root"]->value())) : 0;
      int kscale = ctrls.count("nova_key_scale") ? static_cast<int>(std::lround(ctrls["nova_key_scale"]->value())) : 0;
      int qmask = (next_snap > 0.0f) ? nova_key::vitalTransposeQuantizeMask(kroot, kscale) : 0;
      s->beginChangeGesture("nova_pitch_snap");
      s->valueChangedInternal("nova_pitch_snap", next_snap);
      s->endChangeGesture("nova_pitch_snap");
      s->valueChangedInternal("sample_transpose_quantize", static_cast<vital::mono_float>(qmask));
      transpose_quantize_button_->setValue(qmask);
    }
    updateKeyLockButton();
    return;
  }
  if (clicked_button == slice_rev_btn_.get()) {
    if (sample_ && sample_viewer_) {
      auto slices = sample_->getSlices();
      if (slices.empty()) {
        sample_->autoSliceEqual(slice_count_, slice_root_midi_);
        slices = sample_->getSlices();
      }
      int sel = sample_viewer_->getSelectedSlice();
      if (sel >= 0 && sel < static_cast<int>(slices.size())) {
        slices[static_cast<size_t>(sel)].reverse = !slices[static_cast<size_t>(sel)].reverse;
        sample_->setSlices(slices, slices.front().midi_note);
        chopSlicesEdited(3);
      }
    }
    return;
  }
  if (clicked_button == slice_del_btn_.get()) {
    if (sample_ && sample_viewer_) {
      auto slices = sample_->getSlices();
      int sel = sample_viewer_->getSelectedSlice();
      if (sel > 0 && sel < static_cast<int>(slices.size())) {
        slices[static_cast<size_t>(sel - 1)].end_sample = slices[static_cast<size_t>(sel)].end_sample;
        slices.erase(slices.begin() + sel);
        int root = slices.empty() ? slice_root_midi_ : slices.front().midi_note;
        for (size_t i = 0; i < slices.size(); ++i)
          slices[i].midi_note = std::clamp(root + static_cast<int>(i), 0, 127);
        sample_->setSlices(slices, root);
        sample_viewer_->setSelectedSlice(sel - 1, false);
        chopSlicesEdited(3);
      }
    }
    return;
  }
  if (clicked_button == rms_match_btn_.get()) {
    if (sample_) {
      if (sample_->getSlices().empty())
        sample_->autoSliceEqual(slice_count_, slice_root_midi_);
      sample_->rmsMatchSlices();
      syncSelectedSliceControls();
      sample_viewer_->redrawSlices();
    }
    return;
  }
  if (clicked_button == chop_mode_btn_.get()) {
    static const char* kChopMenuLabels[4] = {
      "Off (Full Sample)",
      "Auto Transient Slices",
      "Equal Grid Slices",
      "Manual Markers"
    };
    PopupItems options;
    for (int i = 0; i < 4; ++i)
      options.addItem(i + 1, kChopMenuLabels[i], i == chop_mode_);
    Point<int> pos(chop_mode_btn_->getX(), chop_mode_btn_->getBottom() + 2);
    showPopupSelector(this, pos, options, [this](int selection) {
      if (selection < 1 || selection > 4)
        return;
      int prev_mode = chop_mode_;
      chop_mode_ = selection - 1;
      if (sample_) {
        if (chop_mode_ == 1)
          sample_->autoSliceTransients(slice_count_, slice_root_midi_);
        else if (chop_mode_ == 2)
          sample_->autoSliceEqual(slice_count_, slice_root_midi_);
      }
      updateChopButton();
      sample_viewer_->setChopMode(chop_mode_);
      sample_viewer_->redrawSlices();
      syncSelectedSliceControls();
      SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
      if (parent && parent->getSynth()) {
        SynthBase* s = parent->getSynth();
        s->beginChangeGesture("nova_chop_mode");
        s->valueChangedInternal("nova_chop_mode", static_cast<vital::mono_float>(chop_mode_));
        s->endChangeGesture("nova_chop_mode");
      }
      if (prev_mode == 0 && chop_mode_ > 0 && !drawer_expanded_)
        setDrawerExpanded(true);
    });
    return;
  }
  if (clicked_button == destination_selector_.get()) {
    PopupItems options;
    int num_source_destinations = vital::constants::kNumSourceDestinations;
    for (int i = 0; i < num_source_destinations; ++i)
      options.addItem(i, strings::kDestinationMenuNames[i], i == current_destination_);

    showPopupSelector(this, Point<int>(clicked_button->getX(), clicked_button->getBottom() + 2), options,
                      [=](int selection) { setDestinationSelected(selection); });
  }
  else if (clicked_button == prev_destination_.get()) {
    int new_destination = current_destination_ - 1 + vital::constants::kNumSourceDestinations;
    setDestinationSelected(new_destination % vital::constants::kNumSourceDestinations);
  }
  else if (clicked_button == next_destination_.get()) {
    int new_destination = (current_destination_ + 1) % vital::constants::kNumSourceDestinations;
    setDestinationSelected(new_destination);
  }
  else
    SynthSection::buttonClicked(clicked_button);
}

void SampleSection::setDestinationSelected(int selection) {
  current_destination_ = selection;
  setupDestination();

  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent)
    parent->getSynth()->valueChangedInternal(destination_control_name_, current_destination_);
}

void SampleSection::setupDestination() {
  for (Listener* listener : listeners_)
    listener->sampleDestinationChanged(this, current_destination_);

  destination_text_->setText(strings::kDestinationNames[current_destination_]);
}

void SampleSection::toggleFilterInput(int filter_index, bool on) {
  vital::constants::SourceDestination current_destination = (vital::constants::SourceDestination)current_destination_;
  if (filter_index == 0)
    setDestinationSelected(vital::constants::toggleFilter1(current_destination, on));
  else
    setDestinationSelected(vital::constants::toggleFilter2(current_destination, on));
}

void SampleSection::prevClicked() {
  File sample_file = LoadSave::getShiftedFile(LoadSave::kSampleFolderName, vital::kSampleExtensionsList,
                                              LoadSave::kAdditionalSampleFoldersName, getCurrentFile(), -1);
  if (sample_file.exists())
    loadFile(sample_file);

  updatePopupBrowser(this);
}

void SampleSection::nextClicked() {
  File sample_file = LoadSave::getShiftedFile(LoadSave::kSampleFolderName, vital::kSampleExtensionsList,
                                              LoadSave::kAdditionalSampleFoldersName, getCurrentFile(), 1);
  if (sample_file.exists())
    loadFile(sample_file);

  updatePopupBrowser(this);
}

void SampleSection::textMouseDown(const MouseEvent&) {
  static constexpr int kBrowserWidth = 450;
  static constexpr int kBrowserHeight = 300;

  Rectangle<int> bounds(preset_selector_->getRight(), preset_selector_->getY(),
                        kBrowserWidth * size_ratio_, kBrowserHeight * size_ratio_);
  bounds = getLocalArea(this, bounds);
  showPopupBrowser(this, bounds, LoadSave::getSampleDirectories(), vital::kSampleExtensionsList,
                   LoadSave::kSampleFolderName, LoadSave::kAdditionalSampleFoldersName);
}

void SampleSection::quantizeUpdated() {
  int value = transpose_quantize_button_->getValue();
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent)
    parent->getSynth()->valueChangedInternal("sample_transpose_quantize", value);
}
