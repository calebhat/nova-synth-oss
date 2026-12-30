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

#include "save_section.h"

#include "skin.h"
#include "fonts.h"
#include "load_save.h"
#include "nova_type.h"
#include "synth_gui_interface.h"
#include "synth_strings.h"

namespace {
  // NOVA 2.0 Apple sheet palette (section 9.7 of the campaign-08 design system).
  const Colour kScrimColor(0x8c000000);
  const Colour kSheetFill(0xff24272d);        // kPopupBackground
  const Colour kSheetBorder(0x1affffff);      // 1 px at 0.10 white
  const Colour kPrimaryText(0xffe4e7eb);
  const Colour kPillText(0xffc9cdd3);
  const Colour kPillTextHover(0xffe4e7eb);
  const Colour kPillTextPressed(0xff8e939b);
  const Colour kAccent(0xff64d2ff);
  const Colour kAccentHover(0xff80dbff);
  const Colour kAccentPressed(0xff4cbde8);
  const Colour kAccentInk(0xff06121a);
  const Colour kSecondaryFill(0xff22262c);
  const Colour kSecondaryHover(0xff2b3038);
  const Colour kSecondaryPressed(0xff1a1d22);
  const Colour kGhostFill(0x00ffffff);
  const Colour kGhostHover(0x14ffffff);
  const Colour kGhostPressed(0x0dffffff);
  const Colour kSelectionColor(0x5964d2ff);

  // Token fallbacks in case a legacy skin does not define the NOVA 2.0 ids.
  const Colour kWellFallback(0xff0a0b0d);
  const Colour kLabelFallback(0xff8e939b);
  const Colour kTertiaryFallback(0xff5c6169);
  const Colour kAccentSoftFallback(0x2e64d2ff);

  const char* kSectionValues[SaveSection::kNumSections] = { "any", "verse", "build", "drop", "fill" };
  const char* kSectionLabels[SaveSection::kNumSections] = { "ANY", "VERSE", "BUILD", "DROP", "FILL/WUB" };

  Colour tokenColour(const Component* component, Skin::ColorId id, Colour fallback) {
    for (const Component* c = component; c != nullptr; c = c->getParentComponent()) {
      if (c->isColourSpecified(id))
        return c->findColour(id);
    }
    return fallback;
  }
} // namespace

class FileNameInputFilter : public TextEditor::InputFilter {
  public:
    FileNameInputFilter() : TextEditor::InputFilter() { }

    String filterNewText(TextEditor& editor, const String& new_input) override {
      return new_input.removeCharacters("<>?*/|\\[]\":");
    }
};

SaveSection::SaveSection(String name) : Overlay(name), overwrite_(false), saving_preset_(true),
                                        body_(Shaders::kRoundedRectangleFragment),
                                        border_(Shaders::kRoundedRectangleBorderFragment),
                                        name_well_(Shaders::kRoundedRectangleFragment),
                                        author_well_(Shaders::kRoundedRectangleFragment),
                                        comments_well_(Shaders::kRoundedRectangleFragment),
                                        style_selection_(Shaders::kRoundedRectangleFragment),
                                        section_selection_(Shaders::kRoundedRectangleFragment),
                                        focus_ring_(Shaders::kRoundedRectangleBorderFragment) {
  // Draw order: sheet, border, wells, pill selections, focus ring, then editors/buttons/text.
  addOpenGlComponent(&body_);
  addOpenGlComponent(&border_);
  addOpenGlComponent(&name_well_);
  addOpenGlComponent(&author_well_);
  addOpenGlComponent(&comments_well_);
  addOpenGlComponent(&style_selection_);
  addOpenGlComponent(&section_selection_);
  addOpenGlComponent(&focus_ring_);
  name_well_.setInterceptsMouseClicks(false, false);
  author_well_.setInterceptsMouseClicks(false, false);
  comments_well_.setInterceptsMouseClicks(false, false);
  style_selection_.setInterceptsMouseClicks(false, false);
  section_selection_.setInterceptsMouseClicks(false, false);
  focus_ring_.setInterceptsMouseClicks(false, false);
  style_selection_.setVisible(false);
  section_selection_.setVisible(false);
  focus_ring_.setVisible(false);

#if !defined(NO_TEXT_ENTRY)
  name_ = std::make_unique<OpenGlTextEditor>("Name");
  name_->addListener(this);
  name_->setInputFilter(new FileNameInputFilter(), true);
  addAndMakeVisible(name_.get());
  addOpenGlComponent(name_->getImageComponent());

  author_ = std::make_unique<OpenGlTextEditor>("Author");
  author_->addListener(this);
  author_->setText(LoadSave::getAuthor());
  addAndMakeVisible(author_.get());
  addOpenGlComponent(author_->getImageComponent());

  comments_ = std::make_unique<OpenGlTextEditor>("Comments");
  comments_->addListener(this);
  comments_->setReturnKeyStartsNewLine(true);
  comments_->setInputRestrictions(LoadSave::kMaxCommentLength);
  addAndMakeVisible(comments_.get());
  addOpenGlComponent(comments_->getImageComponent());
  comments_->setMultiLine(true);

  // Borderless editors: the rounded T3 well behind each one is an OpenGlQuad.
  for (OpenGlTextEditor* editor : { name_.get(), author_.get(), comments_.get() }) {
    editor->setColour(Skin::kTextEditorBackground, Colours::transparentBlack);
    editor->setColour(Skin::kTextEditorBorder, Colours::transparentBlack);
    editor->setColour(TextEditor::backgroundColourId, Colours::transparentBlack);
    editor->setColour(TextEditor::outlineColourId, Colours::transparentBlack);
    editor->setColour(TextEditor::focusedOutlineColourId, Colours::transparentBlack);
  }
#endif

  save_button_ = std::make_unique<OpenGlToggleButton>(TRANS("Save"));
  save_button_->setButtonText("Save");
  save_button_->addListener(this);
  addAndMakeVisible(save_button_.get());
  addOpenGlComponent(save_button_->getGlComponent());
  styleActionButton(save_button_.get(), kPrimaryAction);

  update_button_ = std::make_unique<OpenGlToggleButton>(TRANS("Update Preset"));
  update_button_->setButtonText("Update Preset");
  update_button_->addListener(this);
  addAndMakeVisible(update_button_.get());
  addOpenGlComponent(update_button_->getGlComponent());
  styleActionButton(update_button_.get(), kPrimaryAction);
  update_button_->setVisible(false);

  overwrite_button_ = std::make_unique<OpenGlToggleButton>(TRANS("Overwrite"));
  overwrite_button_->setButtonText("Overwrite");
  overwrite_button_->addListener(this);
  addAndMakeVisible(overwrite_button_.get());
  addOpenGlComponent(overwrite_button_->getGlComponent());
  styleActionButton(overwrite_button_.get(), kPrimaryAction);

  cancel_button_ = std::make_unique<OpenGlToggleButton>(TRANS("Cancel"));
  cancel_button_->setButtonText("Cancel");
  cancel_button_->addListener(this);
  addAndMakeVisible(cancel_button_.get());
  addOpenGlComponent(cancel_button_->getGlComponent());
  styleActionButton(cancel_button_.get(), kGhostAction);

  title_text_ = std::make_unique<PlainTextComponent>("Title", "Save Preset");
  addOpenGlComponent(title_text_.get());
  title_text_->setFontType(PlainTextComponent::kRegular);
  title_text_->setTextSize(kTitleFontSize * size_ratio_);
  title_text_->setJustification(Justification::centredLeft);

  preset_text_ = std::make_unique<PlainTextComponent>("Preset", "NAME");
  addOpenGlComponent(preset_text_.get());
  styleLabel(preset_text_.get());

  author_text_ = std::make_unique<PlainTextComponent>("Author", "AUTHOR");
  addOpenGlComponent(author_text_.get());
  styleLabel(author_text_.get());

  style_text_ = std::make_unique<PlainTextComponent>("Style", "STYLE");
  addOpenGlComponent(style_text_.get());
  styleLabel(style_text_.get());

  section_text_ = std::make_unique<PlainTextComponent>("Section", "SECTION");
  addOpenGlComponent(section_text_.get());
  styleLabel(section_text_.get());

  comments_text_ = std::make_unique<PlainTextComponent>("Comments", "COMMENTS");
  addOpenGlComponent(comments_text_.get());
  styleLabel(comments_text_.get());

  overwrite_text_ = std::make_unique<PlainTextComponent>("overwrite", "Overwrite existing file?");
  addOpenGlComponent(overwrite_text_.get());
  overwrite_text_->setFontType(PlainTextComponent::kRegular);
  overwrite_text_->setTextSize(kCommentsFontSize * size_ratio_);
  overwrite_text_->setJustification(Justification::centred);

  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    style_buttons_[i] = std::make_unique<OpenGlToggleButton>(strings::kPresetStyleNames[i]);
    style_buttons_[i]->addListener(this);
    addAndMakeVisible(style_buttons_[i].get());
    addOpenGlComponent(style_buttons_[i]->getGlComponent());
    stylePillButton(style_buttons_[i].get());
  }

  for (int i = 0; i < kNumSections; ++i) {
    section_buttons_[i] = std::make_unique<OpenGlToggleButton>(kSectionValues[i]);
    section_buttons_[i]->setButtonText(kSectionLabels[i]);
    section_buttons_[i]->addListener(this);
    addAndMakeVisible(section_buttons_[i].get());
    addOpenGlComponent(section_buttons_[i]->getGlComponent());
    stylePillButton(section_buttons_[i].get());
  }
  section_buttons_[0]->setToggleState(true, dontSendNotification);

  Desktop::getInstance().addFocusChangeListener(this);
}

SaveSection::~SaveSection() {
  Desktop::getInstance().removeFocusChangeListener(this);
}

void SaveSection::styleActionButton(OpenGlToggleButton* button, ActionButtonKind kind) {
  // Per-button colour overrides win over the skin (findColour checks the button first).
  if (kind == kPrimaryAction) {
    button->setUiButton(true);
    button->setColour(Skin::kUiActionButton, kAccent);
    button->setColour(Skin::kUiActionButtonHover, kAccentHover);
    button->setColour(Skin::kUiActionButtonPressed, kAccentPressed);
    button->setColour(Skin::kUiButtonText, kAccentInk);
  }
  else if (kind == kSecondaryAction) {
    button->setUiButton(false);
    button->setColour(Skin::kUiButton, kSecondaryFill);
    button->setColour(Skin::kUiButtonHover, kSecondaryHover);
    button->setColour(Skin::kUiButtonPressed, kSecondaryPressed);
    button->setColour(Skin::kUiButtonText, kPrimaryText);
  }
  else {
    button->setUiButton(false);
    button->setColour(Skin::kUiButton, kGhostFill);
    button->setColour(Skin::kUiButtonHover, kGhostHover);
    button->setColour(Skin::kUiButtonPressed, kGhostPressed);
    button->setColour(Skin::kUiButtonText, kPillText);
  }
  button->getGlComponent()->setColors();
}

void SaveSection::stylePillButton(OpenGlToggleButton* button) {
  // Text-style toggle: transparent fill, selection wash is a shared OpenGlQuad behind it.
  button->setColour(Skin::kTextComponentBackground, Colours::transparentBlack);
  button->setColour(Skin::kIconButtonOn, kAccent);
  button->setColour(Skin::kIconButtonOnHover, kAccent);
  button->setColour(Skin::kIconButtonOnPressed, kAccentPressed);
  button->setColour(Skin::kIconButtonOff, kPillText);
  button->setColour(Skin::kIconButtonOffHover, kPillTextHover);
  button->setColour(Skin::kIconButtonOffPressed, kPillTextPressed);
  button->getGlComponent()->setColors();
}

void SaveSection::styleLabel(PlainTextComponent* label) {
  label->setFontType(PlainTextComponent::kRegular);
  label->setTextSize(kLabelFontSize * size_ratio_);
  label->setJustification(Justification::centredLeft);
}

void SaveSection::resized() {
  Colour well = tokenColour(this, Skin::kWellBackground, kWellFallback);
  Colour label = tokenColour(this, Skin::kLabelText, kLabelFallback);
  Colour accent_soft = tokenColour(this, Skin::kAccentSoft, kAccentSoftFallback);

  body_.setColor(kSheetFill);
  border_.setColor(kSheetBorder);
  name_well_.setColor(well);
  author_well_.setColor(well);
  comments_well_.setColor(well);
  style_selection_.setColor(accent_soft);
  section_selection_.setColor(accent_soft);
  focus_ring_.setColor(kAccent);

  title_text_->setColor(kPrimaryText);
  preset_text_->setColor(label);
  author_text_->setColor(label);
  style_text_->setColor(label);
  section_text_->setColor(label);
  comments_text_->setColor(label);
  overwrite_text_->setColor(kPrimaryText);

  Overlay::resized();
  background_.setColor(kScrimColor);

  float label_size = kLabelFontSize * size_ratio_;
  title_text_->setTextSize(kTitleFontSize * size_ratio_);
  preset_text_->setTextSize(label_size);
  author_text_->setTextSize(label_size);
  style_text_->setTextSize(label_size);
  section_text_->setTextSize(label_size);
  comments_text_->setTextSize(label_size);
  overwrite_text_->setTextSize(kCommentsFontSize * size_ratio_);

  if (overwrite_)
    setOverwriteBounds();
  else
    setSaveBounds();

  if (name_) {
    name_->redoImage();
    author_->redoImage();
    comments_->redoImage();
  }
}

void SaveSection::setSheetBounds(Rectangle<int> sheet_rect) {
  body_.setBounds(sheet_rect);
  body_.setRounding(kSheetRounding * size_ratio_);
  border_.setBounds(sheet_rect);
  border_.setRounding(kSheetRounding * size_ratio_);
  border_.setThickness(1.0f, true);
}

void SaveSection::setSaveBounds() {
  Rectangle<int> save_rect = getSaveRect();
  setSheetBounds(save_rect);

  auto scaled = [this](float value) { return static_cast<int>(std::round(value * size_ratio_)); };
  int padding_x = scaled(kPaddingX);
  int group_gap = scaled(kPaddingY);
  int label_height = scaled(kLabelHeight);
  int label_gap = scaled(kLabelGap);
  int style_padding_x = scaled(kStylePaddingX);
  int style_padding_y = scaled(kStylePaddingY);
  int button_height = scaled(kButtonHeight);
  int button_gap = scaled(kButtonGap);
  int style_button_height = scaled(kStyleButtonHeight);
  int editor_height = scaled(kTextEditorHeight);
  int well_rounding = scaled(kWellRounding);

  int content_x = save_rect.getX() + padding_x + scaled(kDivision);
  int content_width = save_rect.getWidth() - 2 * padding_x - scaled(kDivision);

  // Action row, right-aligned: Cancel (ghost) | Save As New (secondary) | Update Preset (primary).
  save_button_->setVisible(true);
  overwrite_button_->setVisible(false);
  int btn_y = save_rect.getBottom() - scaled(kBottomPadding) - button_height;
  int right = save_rect.getRight() - padding_x;
  bool can_update = saving_preset_ && existing_preset_file_.existsAsFile();
  if (can_update) {
    save_button_->setText("Save As New");
    save_button_->setButtonText("Save As New");
    styleActionButton(save_button_.get(), kSecondaryAction);
    update_button_->setText("Update Preset");
    update_button_->setButtonText("Update Preset");
    styleActionButton(update_button_.get(), kPrimaryAction);
    update_button_->setVisible(true);

    int update_width = scaled(kUpdateWidth);
    int save_width = scaled(kSaveAsNewWidth);
    int cancel_width = scaled(kCancelWidth);
    update_button_->setBounds(right - update_width, btn_y, update_width, button_height);
    int save_x = right - update_width - button_gap - save_width;
    save_button_->setBounds(save_x, btn_y, save_width, button_height);
    cancel_button_->setBounds(save_x - button_gap - cancel_width, btn_y, cancel_width, button_height);
  }
  else {
    update_button_->setVisible(false);
    save_button_->setText("Save");
    save_button_->setButtonText("Save");
    styleActionButton(save_button_.get(), kPrimaryAction);

    int save_width = scaled(kUpdateWidth);
    int cancel_width = scaled(kCancelWidth);
    save_button_->setBounds(right - save_width, btn_y, save_width, button_height);
    cancel_button_->setBounds(right - save_width - button_gap - cancel_width, btn_y, cancel_width, button_height);
  }
  styleActionButton(cancel_button_.get(), kGhostAction);

  title_text_->setVisible(true);
  title_text_->setText(String("Save ") + (file_type_.isEmpty() ? String("Preset") : file_type_));
  preset_text_->setVisible(true);
  author_text_->setVisible(true);
  style_text_->setVisible(saving_preset_);
  section_text_->setVisible(saving_preset_);
  comments_text_->setVisible(saving_preset_);
  overwrite_text_->setVisible(false);

  int y = save_rect.getY() + scaled(kTitleTop);
  title_text_->setBounds(content_x, y, content_width, scaled(kTitleHeight));
  y += scaled(kTitleHeight + kTitleGap);

  int name_label_y = y;
  int name_y = name_label_y + label_height + label_gap;
  int author_label_y = name_y + editor_height + group_gap;
  int author_y = author_label_y + label_height + label_gap;
  int style_label_y = author_y + editor_height + group_gap;
  int style_y = style_label_y + label_height + label_gap;
  int style_height = 3 * style_button_height + 2 * style_padding_y;
  int section_label_y = style_y + style_height + group_gap;
  int section_y = section_label_y + label_height + label_gap;
  int comments_label_y = section_y + style_button_height + group_gap;
  int comments_y = comments_label_y + label_height + label_gap;
  int comments_height = std::max(editor_height, btn_y - scaled(kButtonRowGap) - comments_y);

  preset_text_->setBounds(content_x, name_label_y, content_width, label_height);
  author_text_->setBounds(content_x, author_label_y, content_width, label_height);
  style_text_->setBounds(content_x, style_label_y, content_width, label_height);
  section_text_->setBounds(content_x, section_label_y, content_width, label_height);
  comments_text_->setBounds(content_x, comments_label_y, content_width, label_height);

  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i)
    style_buttons_[i]->setVisible(saving_preset_);
  for (int i = 0; i < kNumSections; ++i)
    section_buttons_[i]->setVisible(saving_preset_);

  float pill_font = kPillFontSize * size_ratio_;
  int num_in_row = LoadSave::kNumPresetStyles / 3;
  int style_width = content_width + style_padding_x;
  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    int column = i % num_in_row;
    int x = content_x + (style_width * column) / num_in_row;
    int next_x = content_x + (style_width * (column + 1)) / num_in_row;
    int width = next_x - x - style_padding_x;
    int pill_y = style_y + (i / num_in_row) * (style_button_height + style_padding_y);
    style_buttons_[i]->setBounds(x, pill_y, width, style_button_height);
    style_buttons_[i]->getGlComponent()->text().setTextSize(pill_font);
  }

  for (int i = 0; i < kNumSections; ++i) {
    int x = content_x + (style_width * i) / kNumSections;
    int next_x = content_x + (style_width * (i + 1)) / kNumSections;
    section_buttons_[i]->setBounds(x, section_y, next_x - x - style_padding_x, style_button_height);
    section_buttons_[i]->getGlComponent()->text().setTextSize(pill_font);
  }

  name_well_.setVisible(name_ != nullptr);
  author_well_.setVisible(author_ != nullptr);
  comments_well_.setVisible(name_ != nullptr && saving_preset_);
  name_well_.setRounding(well_rounding);
  author_well_.setRounding(well_rounding);
  comments_well_.setRounding(well_rounding);
  name_well_.setBounds(content_x, name_y, content_width, editor_height);
  author_well_.setBounds(content_x, author_y, content_width, editor_height);
  comments_well_.setBounds(content_x, comments_y, content_width, comments_height);

  updateSelectionQuads();

  if (name_ == nullptr || author_ == nullptr || comments_ == nullptr) {
    updateFocusRing();
    return;
  }

  name_->setVisible(true);
  author_->setVisible(true);
  comments_->setVisible(saving_preset_);

  // Lato Regular at 0.42 x field height (comments at 13 pt), applied on every resize/show.
  float editor_font_height = editor_height * kEditorFontMult;
  float comments_font_height = kCommentsFontSize * size_ratio_;
  name_->setFontHeight(editor_font_height);
  author_->setFontHeight(editor_font_height);
  comments_->setFontHeight(comments_font_height);

  name_->setBounds(content_x, name_y, content_width, editor_height);
  author_->setBounds(content_x, author_y, content_width, editor_height);
  comments_->setBounds(content_x, comments_y, content_width, comments_height);

  Font editor_font = Fonts::instance()->proportional_regular().withPointHeight(editor_font_height);
  int inset_x = scaled(12);
  int inset_y = std::max(0, static_cast<int>(std::round((editor_height - editor_font.getHeight()) * 0.5f)));
  name_->setIndents(inset_x, inset_y);
  author_->setIndents(inset_x, inset_y);
  comments_->setIndents(inset_x, scaled(9));

  setTextColors(name_.get(), (file_type_.isEmpty() ? String("Preset") : file_type_) + " " + TRANS("Name"));
  setTextColors(author_.get(), TRANS("Author"));
  setTextColors(comments_.get(), TRANS("Comments"));
  name_->applyFont();
  author_->applyFont();
  comments_->applyFont();

  updateFocusRing();
}

void SaveSection::setOverwriteBounds() {
  title_text_->setVisible(false);
  preset_text_->setVisible(false);
  author_text_->setVisible(false);
  style_text_->setVisible(false);
  section_text_->setVisible(false);
  comments_text_->setVisible(false);
  overwrite_text_->setVisible(true);
  name_well_.setVisible(false);
  author_well_.setVisible(false);
  comments_well_.setVisible(false);
  style_selection_.setVisible(false);
  section_selection_.setVisible(false);
  focus_ring_.setVisible(false);
  if (name_) {
    name_->setVisible(false);
    author_->setVisible(false);
    comments_->setVisible(false);
  }

  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i)
    style_buttons_[i]->setVisible(false);
  for (int i = 0; i < kNumSections; ++i)
    section_buttons_[i]->setVisible(false);

  Rectangle<int> overwrite_rect = getOverwriteRect();
  setSheetBounds(overwrite_rect);

  save_button_->setVisible(false);
  update_button_->setVisible(false);
  overwrite_button_->setVisible(true);
  styleActionButton(overwrite_button_.get(), kPrimaryAction);
  styleActionButton(cancel_button_.get(), kGhostAction);

  String clean_pending = name_ ? NovaType::ascii(LoadSave::stripStarPrefix(name_->getText())).trim() : String();
  if (clean_pending.isNotEmpty())
    overwrite_text_->setText(String("Overwrite '") + clean_pending + String("'?"));
  else
    overwrite_text_->setText(String("Overwrite existing file?"));

  auto scaled = [this](float value) { return static_cast<int>(std::round(value * size_ratio_)); };
  int padding_x = scaled(kPaddingX);
  int button_height = scaled(kButtonHeight);
  int button_gap = scaled(kButtonGap);
  overwrite_text_->setBounds(overwrite_rect.getX() + padding_x,
                             overwrite_rect.getY() + scaled(kTitleTop + kExtraTopPadding),
                             overwrite_rect.getWidth() - 2 * padding_x, scaled(24));
  overwrite_text_->redrawImage(true);

  int btn_y = overwrite_rect.getBottom() - scaled(kBottomPadding) - button_height;
  int right = overwrite_rect.getRight() - padding_x;
  int overwrite_width = scaled(kUpdateWidth);
  int cancel_width = scaled(kCancelWidth);
  overwrite_button_->setBounds(right - overwrite_width, btn_y, overwrite_width, button_height);
  cancel_button_->setBounds(right - overwrite_width - button_gap - cancel_width, btn_y, cancel_width, button_height);
}

void SaveSection::setTextColors(OpenGlTextEditor* editor, String empty_string) {
  editor->setColour(CaretComponent::caretColourId, kAccent);
  editor->setColour(TextEditor::textColourId, kPrimaryText);
  editor->setColour(TextEditor::highlightedTextColourId, kPrimaryText);
  editor->setColour(TextEditor::highlightColourId, kSelectionColor);
  editor->setTextToShowWhenEmpty(empty_string, tokenColour(this, Skin::kTertiaryText, kTertiaryFallback));
  editor->redoImage();
}

void SaveSection::selectSection(const String& section) {
  String normalized = LoadSave::normalizeSectionName(section);
  int selected = 0;
  for (int i = 0; i < kNumSections; ++i) {
    if (normalized == kSectionValues[i])
      selected = i;
  }
  for (int i = 0; i < kNumSections; ++i)
    section_buttons_[i]->setToggleState(i == selected, dontSendNotification);
  updateSelectionQuads();
}

void SaveSection::updateSelectionQuads() {
  bool show_pills = saving_preset_ && !overwrite_;

  OpenGlToggleButton* selected_style = nullptr;
  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    if (style_buttons_[i]->getToggleState())
      selected_style = style_buttons_[i].get();
  }
  if (show_pills && selected_style) {
    style_selection_.setBounds(selected_style->getBounds());
    style_selection_.setRounding(selected_style->getHeight() * 0.5f);
    style_selection_.setVisible(true);
  }
  else
    style_selection_.setVisible(false);

  OpenGlToggleButton* selected_section = nullptr;
  for (int i = 0; i < kNumSections; ++i) {
    if (section_buttons_[i]->getToggleState())
      selected_section = section_buttons_[i].get();
  }
  if (show_pills && selected_section) {
    section_selection_.setBounds(selected_section->getBounds());
    section_selection_.setRounding(selected_section->getHeight() * 0.5f);
    section_selection_.setVisible(true);
  }
  else
    section_selection_.setVisible(false);
}

void SaveSection::updateFocusRing() {
  OpenGlTextEditor* focused = nullptr;
  if (!overwrite_ && isVisible()) {
    for (OpenGlTextEditor* editor : { name_.get(), author_.get(), comments_.get() }) {
      if (editor && editor->isVisible() && editor->hasKeyboardFocus(true))
        focused = editor;
    }
  }

  if (focused == nullptr) {
    focus_ring_.setVisible(false);
    return;
  }

  // 1.5 px UI Accent ring drawn just outside the focused well.
  int offset = std::max(2, static_cast<int>(std::round(kFocusRingOffset * size_ratio_)));
  focus_ring_.setBounds(focused->getBounds().expanded(offset));
  focus_ring_.setRounding(kWellRounding * size_ratio_ + offset);
  focus_ring_.setThickness(kFocusRingThickness * size_ratio_, true);
  focus_ring_.setVisible(true);
}

void SaveSection::globalFocusChanged(Component* focused_component) {
  updateFocusRing();
}

void SaveSection::setVisible(bool should_be_visible) {
  overwrite_ = false;
  pending_save_file_ = File();

  if (should_be_visible) {
    SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
    if (parent && saving_preset_) {
      String raw_name = parent->getSynth()->getPresetName();
      original_had_star_ = raw_name.containsChar(0x2605);
      original_clean_name_ = LoadSave::stripStarPrefix(raw_name).trim();
      existing_preset_file_ = LoadSave::findExistingPresetFile(raw_name, parent->getSynth()->getActiveFile());
      selectSection(parent->getSynth()->getSection());
    }
    else {
      original_had_star_ = false;
      original_clean_name_ = "";
      existing_preset_file_ = File();
    }
    setSaveBounds();
    if (parent && name_) {
      if (saving_preset_) {
        name_->setText(original_clean_name_);
        String cur_author = parent->getSynth()->getAuthor().trim();
        if (cur_author.isNotEmpty())
          author_->setText(cur_author);
        comments_->setText(parent->getSynth()->getComments());
        String style = LoadSave::normalizeStyleName(parent->getSynth()->getStyle(), original_clean_name_);
        for (int i = 0; i < LoadSave::kNumPresetStyles; ++i)
          style_buttons_[i]->setToggleState(style == String(strings::kPresetStyleNames[i]), dontSendNotification);
        updateSelectionQuads();
      }
      else {
        name_->setText(LoadSave::stripStarPrefix(parent->getSynth()->getPresetName()));
      }
    }
  }

  Image image(Image::ARGB, 1, 1, false);
  Graphics g(image);
  paintOpenGlChildrenBackgrounds(g);

  Overlay::setVisible(should_be_visible);

  if (should_be_visible) {
    if (name_ && name_->isShowing())
      name_->grabKeyboardFocus();
    updateFocusRing();
  }
  else {
    focus_ring_.setVisible(false);
    if (Component* parent_ui = getParentComponent()) {
      if (parent_ui->isShowing())
        parent_ui->grabKeyboardFocus();
    }
  }
}

void SaveSection::mouseUp(const MouseEvent &e) {
  Rectangle<int> active_rect = overwrite_ ? getOverwriteRect() : getSaveRect();
  if (!active_rect.contains(e.getPosition()))
    setVisible(false);
}

void SaveSection::textEditorReturnKeyPressed(TextEditor& editor) {
  bool same_existing = saving_preset_ && existing_preset_file_.existsAsFile() && name_ &&
                       LoadSave::stripStarPrefix(name_->getText()).trim().equalsIgnoreCase(original_clean_name_);
  save(same_existing);
}

void SaveSection::textEditorEscapeKeyPressed(TextEditor& editor) {
  setVisible(false);
}

void SaveSection::buttonClicked(Button* clicked_button) {
  if (clicked_button == update_button_.get())
    save(true);
  else if (clicked_button == save_button_.get() || clicked_button == overwrite_button_.get())
    save(false);
  else if (clicked_button == cancel_button_.get())
    setVisible(false);
  else {
    for (int s = 0; s < kNumSections; ++s) {
      if (section_buttons_[s].get() != clicked_button)
        continue;

      // Radio: the clicked pill always ends up selected.
      for (int i = 0; i < kNumSections; ++i)
        section_buttons_[i]->setToggleState(i == s, dontSendNotification);
      if (SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>())
        parent->getSynth()->setSection(kSectionValues[s]);
      updateSelectionQuads();
      return;
    }

    for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
      if (style_buttons_[i].get() != clicked_button)
        style_buttons_[i]->setToggleState(false, dontSendNotification);
    }
    updateSelectionQuads();
  }
}

Rectangle<int> SaveSection::getSaveRect() {
  int save_width = kSaveWidth * size_ratio_;
  int save_height = kSavePresetHeight * size_ratio_;
  if (!saving_preset_) {
    // Title + NAME + AUTHOR + action row (STYLE, SECTION and COMMENTS are hidden).
    int field_group = kLabelHeight + kLabelGap + kTextEditorHeight;
    save_height = (kTitleTop + kTitleHeight + kTitleGap + field_group + kPaddingY + field_group +
                   kButtonRowGap + kButtonHeight + kBottomPadding) * size_ratio_;
  }

  int x = (getWidth() - save_width) / 2;
  int y = (getHeight() - save_height) / 2;
  return Rectangle<int>(x, y, save_width, save_height);
}

Rectangle<int> SaveSection::getOverwriteRect() {
  int x = (getWidth() - kOverwriteWidth * size_ratio_) / 2;
  int y = (getHeight() - kOverwriteHeight * size_ratio_) / 2;
  return Rectangle<int>(x, y, kOverwriteWidth * size_ratio_, kOverwriteHeight * size_ratio_);
}

void SaveSection::commitPresetSave(const File& target_file, const String& clean_display_name, bool preserve_star_prefix) {
  LoadSave::saveAuthor(author_->getText().trim().toStdString());
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent) {
    String clean = LoadSave::stripStarPrefix(clean_display_name).trim();
    String stored_name = preserve_star_prefix ? (String::fromUTF8("\xe2\x98\x85 ") + clean) : clean;
    parent->getSynth()->setPresetName(stored_name.removeCharacters("\""));
    parent->getSynth()->setAuthor(author_->getText().trim().removeCharacters("\""));
    parent->getSynth()->setComments(comments_->getText().trim().removeCharacters("\""));
    String style = "";
    for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
      if (style_buttons_[i]->getToggleState())
        style = style_buttons_[i]->getName();
    }
    parent->getSynth()->setStyle(style.removeCharacters("\""));
    for (int i = 0; i < kNumSections; ++i) {
      if (section_buttons_[i]->getToggleState())
        parent->getSynth()->setSection(kSectionValues[i]);
    }
    parent->getSynth()->setTags({}); // Refresh auto-inferred sonic tags cleanly on save
    parent->getSynth()->saveToFile(target_file);

    for (Listener* listener : listeners_)
      listener->save(target_file);
  }
  setVisible(false);
}

void SaveSection::save(bool force_update) {
  if (name_ == nullptr)
    return;

  String clean = LoadSave::stripStarPrefix(name_->getText()).trim();
  if (clean.isEmpty())
    return;

  if (saving_preset_ && force_update && existing_preset_file_.existsAsFile()) {
    commitPresetSave(existing_preset_file_, clean, original_had_star_);
    return;
  }

  File save_file;
  if (overwrite_ && pending_save_file_.existsAsFile()) {
    save_file = pending_save_file_;
  }
  else {
    String file_name = clean + String(".") + file_extension_;
    save_file = file_directory_.getChildFile(File::createLegalFileName(file_name));
    if (saving_preset_) {
      File matched = LoadSave::findExistingPresetFile(clean);
      if (matched.existsAsFile() && matched.getParentDirectory() == file_directory_)
        save_file = matched;
      else if (existing_preset_file_.existsAsFile() && clean.equalsIgnoreCase(original_clean_name_))
        save_file = existing_preset_file_;
    }
  }

  if (!overwrite_ && save_file.existsAsFile()) {
    overwrite_ = true;
    pending_save_file_ = save_file;
    setOverwriteBounds();
    repaint();
    return;
  }

  if (saving_preset_) {
    bool keep_star = original_had_star_ && existing_preset_file_.existsAsFile() && save_file == existing_preset_file_;
    commitPresetSave(save_file, clean, keep_star);
  }
  else {
    file_data_["name"] = clean.toStdString();
    file_data_["author"] = author_->getText().trim().toStdString();
    save_file.replaceWithText(file_data_.dump());
    for (Listener* listener : listeners_)
      listener->save(save_file);
    setVisible(false);
  }
}
