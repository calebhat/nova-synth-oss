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

#include "preset_browser.h"

#include "fonts.h"
#include "load_save.h"
#include "nova_session_key.h"
#include "nova_transport_toggle.h"
#include "nova_type.h"
#include "open_gl_component.h"
#include "open_gl_image.h"
#include "paths.h"
#include "skin.h"
#include "synth_gui_interface.h"
#include "synth_section.h"
#include "synth_strings.h"
#include "text_look_and_feel.h"

namespace {
  template<class Comparator>
  void sortFileArray(Array<File>& file_array) {
    Comparator comparator;
    file_array.sort(comparator, true);
  }

  template<class Comparator>
  void sortFileArrayWithCache(Array<File>& file_array, PresetInfoCache* cache) {
    Comparator comparator(cache);
    file_array.sort(comparator, true);
  }

  const std::string kPresetStoreUrl = "";

  class FileNameFilter : public TextEditor::InputFilter {
    public:
      FileNameFilter() : TextEditor::InputFilter() { }

      String filterNewText(TextEditor& editor, const String& new_input) override {
        return new_input.removeCharacters("<>?*/|\\[]\":");
      }
  };
  const char* kVibeChipLabels[PresetBrowser::kNumVibeChips] = {
    "VERSE",
    "BUILD",
    "DROP",
    "FILL/WUB",
    "DARK/VELVET",
    "BRIGHT/AIR",
    "GRITTY",
    "WIDE/16V",
    "PUMPING",
    "VOX/FORMANT",
    "FAVORITES"
  };

  Colour stylePillColor(int rank) {
    static const uint32_t kColors[LoadSave::kNumPresetStyles] = {
      0xff3b82f6, // 0: Bass / Sub (Electric Blue)
      0xff00e5ff, // 1: Supersaw (Electric Cyan)
      0xffa855f7, // 2: Pad (Velvet Violet)
      0xff10f5b5, // 3: Pluck / Keys (Emerald)
      0xffffb020, // 4: Lead (Amber Gold)
      0xffa3e635, // 5: Wub / FX Hit (Electric Lime)
      0xfff43f5e, // 6: Vocal Chop (Coral/Rose)
      0xffec4899, // 7: Vocal FX (Fuchsia)
      0xff14b8a6  // 8: Bus / Pump FX (Teal)
    };
    if (rank >= 0 && rank < LoadSave::kNumPresetStyles)
      return Colour(kColors[rank]);
    return Colour(0xff94a3b8);
  }

  Colour sectionChipAccent(int chip_idx) {
    switch (chip_idx) {
      case 0: return Colour(0xff30d158); // VERSE (Apple Emerald)
      case 1: return Colour(0xffffb340); // BUILD (Macro Amber)
      case 2: return Colour(0xffff453a); // DROP (Apple Coral)
      case 3: return Colour(0xffa3e635); // FILL/WUB (Lime)
      default: return Colour(0xff00e5ff); // Vibe chips (NOVA Cyan)
    }
  }

  Colour sectionBadgeColor(const String& section) {
    String s = section.trim().toLowerCase();
    if (s == "verse") return Colour(0xff30d158);
    if (s == "build") return Colour(0xffffb340);
    if (s == "drop") return Colour(0xffff453a);
    if (s == "fill") return Colour(0xffa3e635);
    return Colour(0xff8e939b);
  }

  bool presetMatchesSectionChip(int chip_idx, const LoadSave::PresetMeta& meta, const File& file) {
    String sec = String(meta.section).trim().toLowerCase();
    String blob = (String(meta.display_name) + " " + String(meta.canonical_style) + " "
                 + String(meta.comments) + " " + file.getFileNameWithoutExtension()).toLowerCase();
    for (const std::string& t : meta.tags)
      blob += " " + String(t).toLowerCase();

    switch (chip_idx) {
      case 0: return sec == "verse" || blob.contains("verse") || blob.contains("breakdown") || blob.contains("intro");
      case 1: return sec == "build" || blob.contains("build") || blob.contains("riser") || blob.contains("pre-chorus");
      case 2: return sec == "drop" || blob.contains("drop") || blob.contains("chorus");
      case 3: return sec == "fill" || meta.style_rank == LoadSave::kWubFxHit ||
                     blob.contains("wub") || blob.contains("fill") || blob.contains("ear-candy") ||
                     blob.contains("one-shot") || blob.contains("fx hit");
      default: return true;
    }
  }

  bool presetMatchesVibeChip(int chip_idx, const LoadSave::PresetMeta& meta,
                             const File& file, bool is_favorite) {
    if (chip_idx < PresetBrowser::kNumSectionChips)
      return presetMatchesSectionChip(chip_idx, meta, file);

    String blob = (String(meta.display_name) + " " + String(meta.canonical_style) + " "
                 + String(meta.section) + " " + String(meta.author) + " " + String(meta.comments) + " "
                 + file.getFileNameWithoutExtension()).toLowerCase();
    for (const std::string& t : meta.tags)
      blob += " " + String(t).toLowerCase();

    auto hasAny = [&](std::initializer_list<const char*> keys) {
      for (const char* k : keys) {
        if (blob.contains(k))
          return true;
      }
      return false;
    };

    switch (chip_idx) {
      case 4: return hasAny({"dark", "velvet", "velvet-dbl", "warm", "lush", "m83"});
      case 5: return hasAny({"bright", "air", "shimmer", "sparkle", "glass", "hyperpop", "bell"});
      case 6: return hasAny({"gritty", "growl", "punk", "distort", "bite", "drive", "overdrive", "shout"});
      case 7: return hasAny({"wide", "16v", "supersaw", "chorus", "stereo", "wall"});
      case 8: return hasAny({"pumping", "halftime", "pump", "sidechain", "quarter-pump"});
      case 9: return hasAny({"key-locked", "formant", "velvet-dbl", "chopper", "vocal", "vox", "custom-vox"});
      case 10: return is_favorite || hasAny({"custom", "custom-wt", "custom-vox", "signature"});
      default: return true;
    }
  }
}

PresetList::PresetList() : SynthSection("Preset List"),
    num_view_presets_(0), hover_preset_(-1), click_preset_(-1), cache_position_(0),
    highlight_(Shaders::kColorFragment), hover_(Shaders::kColorFragment),
    view_position_(0), sort_column_(kStyle), sort_ascending_(true) {
  addAndMakeVisible(browse_area_);
  browse_area_.setInterceptsMouseClicks(false, false);
  highlight_.setTargetComponent(&browse_area_);
  hover_.setTargetComponent(&browse_area_);

  scroll_bar_ = std::make_unique<OpenGlScrollBar>();
  addAndMakeVisible(scroll_bar_.get());
  addOpenGlComponent(scroll_bar_->getGlComponent());
  scroll_bar_->addListener(this);

#if !defined(NO_TEXT_ENTRY)
  rename_editor_ = std::make_unique<OpenGlTextEditor>("Search");
  rename_editor_->addListener(this);
  rename_editor_->setSelectAllWhenFocused(true);
  rename_editor_->setMultiLine(false, false);
  rename_editor_->setJustification(Justification::centredLeft);
  rename_editor_->setInputFilter(new FileNameFilter(), true);
  addChildComponent(rename_editor_.get());
  addOpenGlComponent(rename_editor_->getImageComponent());
#endif

  highlight_.setAdditive(true);
  hover_.setAdditive(true);

  favorites_ = LoadSave::getFavorites();
}

void PresetList::paintBackground(Graphics& g) {
  int title_width = getTitleWidth();
  g.setColour(findColour(Skin::kWidgetBackground, true));
  g.fillRoundedRectangle(getLocalBounds().toFloat(), findValue(Skin::kBodyRounding));

  int scroll_reserve = static_cast<int>(std::round(15.0f * getSizeRatio())) +
                       std::max(2, static_cast<int>(std::round(4.0f * getSizeRatio())));
  int content_w = std::max(1, getWidth() - scroll_reserve);
  int star_width = static_cast<int>(kStarWidthPercent * content_w);
  int name_width = static_cast<int>(kNameWidthPercent * content_w);
  int style_width = static_cast<int>(kStyleWidthPercent * content_w);
  int tags_width = static_cast<int>(kTagsWidthPercent * content_w);
  int date_width = static_cast<int>(kDateWidthPercent * content_w);
  int row_height = getRowHeight();
  int text_padding = std::max(4, row_height / 3);

  g.saveState();
  g.setColour(findColour(Skin::kBody, true));
  g.reduceClipRegion(getLocalBounds().removeFromTop(title_width));
  Rectangle<float> top = getLocalBounds().toFloat().removeFromTop(title_width * 2.0f);
  g.fillRoundedRectangle(top, findValue(Skin::kBodyRounding));
  g.restoreState();

  Colour lighten = findColour(Skin::kLightenScreen, true);
  scroll_bar_->setColor(lighten);
  g.setColour(Colour(0x16ffffff));
  g.fillRect(0, title_width - 1, getWidth(), 1);

  g.setColour(findColour(Skin::kLabelText, true));
  g.setFont(NovaType::paramLabel(title_width * 0.44f));

  Path star = Paths::star();
  float star_draw_width = title_width * 0.72f;
  float star_y = (title_width - star_draw_width) / 2.0f;
  Rectangle<float> star_bounds((star_width - star_draw_width) / 2.0f, star_y, star_draw_width, star_draw_width);
  if (sort_column_ == kStar)
    g.setColour(Colour(0xff00e5ff));
  g.fillPath(star, star.getTransformToScaleToFit(star_bounds, true));

  String arrow = sort_ascending_ ? String(" ^") : String(" v");
  auto colLabel = [&](Column c, const char* base) -> String {
    return (sort_column_ == c) ? (String(base) + arrow) : String(base);
  };
  auto setColColor = [&](Column c) {
    g.setColour(sort_column_ == c ? Colour(0xff00e5ff) : findColour(Skin::kTextComponentText, true));
  };

  setColColor(kName);
  g.drawText(colLabel(kName, "Name"), text_padding + star_width, 0, name_width - text_padding, title_width, Justification::centredLeft);
  int style_x = star_width + name_width + text_padding / 2;
  setColColor(kStyle);
  g.drawText(colLabel(kStyle, "Type"), style_x, 0, style_width - text_padding, title_width, Justification::centredLeft);
  int tags_x = star_width + name_width + style_width + text_padding / 2;
  setColColor(kTags);
  g.drawText(colLabel(kTags, "Tags"), tags_x, 0, tags_width - text_padding, title_width, Justification::centredLeft);
  setColColor(kDate);
  g.drawText(colLabel(kDate, "Date"), content_w - date_width, 0, std::max(10, date_width - text_padding), title_width, Justification::centredRight);

  paintBorder(g);
  setWantsKeyboardFocus(true);
  setMouseClickGrabsKeyboardFocus(true);
}

void PresetList::resized() {
  static constexpr float kScrollBarWidth = 15.0f;

  int scroll_bar_width = kScrollBarWidth * getSizeRatio();
  int title_width = getTitleWidth();
  int scroll_bar_height = getHeight() - title_width;
  scroll_bar_->setBounds(getWidth() - scroll_bar_width, title_width, scroll_bar_width, scroll_bar_height);
  setScrollBarRange();

  browse_area_.setBounds(0, title_width, getWidth(), getHeight() - title_width);
}

void PresetList::sort() {
  if (sort_column_ == kStar && sort_ascending_)
    sortFileArray<FavoriteAscendingComparator>(presets_);
  else if (sort_column_ == kStar && !sort_ascending_)
    sortFileArray<FavoriteDescendingComparator>(presets_);
  else if (sort_column_ == kName && sort_ascending_)
    sortFileArrayWithCache<FileNameAscendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kName && !sort_ascending_)
    sortFileArrayWithCache<FileNameDescendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kTags && sort_ascending_)
    sortFileArrayWithCache<TagsAscendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kTags && !sort_ascending_)
    sortFileArrayWithCache<TagsDescendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kStyle && sort_ascending_)
    sortFileArrayWithCache<StyleAscendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kStyle && !sort_ascending_)
    sortFileArrayWithCache<StyleDescendingComparator>(presets_, &preset_info_cache_);
  else if (sort_column_ == kDate && sort_ascending_)
    sortFileArray<FileDateAscendingComparator>(presets_);
  else if (sort_column_ == kDate && !sort_ascending_)
    sortFileArray<FileDateDescendingComparator>(presets_);

  filter(filter_string_, filter_styles_, filter_vibes_);
}

void PresetList::setPresets(Array<File> presets) {
  presets_ = presets;
  sort();
  redoCache();
}

void PresetList::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  view_position_ -= wheel.deltaY * kScrollSensitivity;
  view_position_ = std::max(0.0f, view_position_);
  int title_width = getTitleWidth();
  float scaled_height = getHeight() - title_width;
  int scrollable_range = getScrollableRange();
  view_position_ = std::min(view_position_, 1.0f * scrollable_range - scaled_height);
  viewPositionChanged();
  setScrollBarRange();
  finishRename();
}

int PresetList::getRowFromPosition(float mouse_position) {
  int title_width = getTitleWidth();
  
  return floorf((mouse_position + getViewPosition() - title_width) / getRowHeight());
}

void PresetList::mouseMove(const MouseEvent& e) {
  hover_preset_ = getRowFromPosition(e.position.y);
  if (hover_preset_ >= filtered_presets_.size())
    hover_preset_ = -1;
}

void PresetList::mouseExit(const MouseEvent& e) {
  hover_preset_ = -1;
}

void PresetList::respondToMenuCallback(int result) {
  if (click_preset_ < 0 || click_preset_ >= filtered_presets_.size())
    return;

  File preset = filtered_presets_[click_preset_];
  if (result == kOpenFileLocation)
    preset.revealToUser();
  else if (result == kRename && rename_editor_) {
    renaming_preset_ = preset;
    int y = getTitleWidth() + click_preset_ * getRowHeight() - getViewPosition();
    rename_editor_->setBounds(kStarWidthPercent * getWidth(), y, kNameWidthPercent * getWidth(), getRowHeight());
    rename_editor_->setColour(CaretComponent::caretColourId, findColour(Skin::kTextEditorCaret, true));
    rename_editor_->setColour(TextEditor::textColourId, findColour(Skin::kBodyText, true));
    rename_editor_->setColour(TextEditor::highlightedTextColourId, findColour(Skin::kBodyText, true));
    rename_editor_->setColour(TextEditor::highlightColourId, findColour(Skin::kTextEditorSelection, true));
    rename_editor_->setText(NovaType::ascii(LoadSave::stripStarPrefix(renaming_preset_.getFileNameWithoutExtension())));
    rename_editor_->setVisible(true);
    rename_editor_->grabKeyboardFocus();
    rename_editor_->selectAll();
  }
  else if (result == kDelete) {
    for (Listener* listener : listeners_)
      listener->deleteRequested(preset);
  }
}

void PresetList::menuClick(const MouseEvent& e) {
  float click_y_position = e.position.y;
  int row = getRowFromPosition(click_y_position);

  if (row >= 0 && hover_preset_ >= 0) {
    click_preset_ = hover_preset_;
    PopupItems options;
    options.addItem(kOpenFileLocation, "Open File Location");

    File preset = filtered_presets_[click_preset_];
    if (preset.exists() && preset.hasWriteAccess()) {
      options.addItem(kRename, "Rename");
      options.addItem(kDelete, "Delete");
    }

    showPopupSelector(this, e.getPosition(), options, [=](int selection) { respondToMenuCallback(selection); });
  }
}

void PresetList::leftClick(const MouseEvent& e) {
  int title_width = getTitleWidth();
  float click_y_position = e.position.y;
  float click_x_position = e.position.x;
  int row = getRowFromPosition(click_y_position);
  int scroll_reserve = static_cast<int>(std::round(15.0f * getSizeRatio())) +
                       std::max(2, static_cast<int>(std::round(4.0f * getSizeRatio())));
  int content_w = std::max(1, getWidth() - scroll_reserve);
  int star_right = static_cast<int>(kStarWidthPercent * content_w);

  if (click_y_position <= title_width) {
    int name_right = star_right + static_cast<int>(kNameWidthPercent * content_w);
    int style_right = name_right + static_cast<int>(kStyleWidthPercent * content_w);
    int tags_right = style_right + static_cast<int>(kTagsWidthPercent * content_w);
    Column clicked_column;

    if (click_x_position < star_right)
      clicked_column = kStar;
    else if (click_x_position < name_right)
      clicked_column = kName;
    else if (click_x_position < style_right)
      clicked_column = kStyle;
    else if (click_x_position < tags_right)
      clicked_column = kTags;
    else
      clicked_column = kDate;

    if (clicked_column == sort_column_)
      sort_ascending_ = !sort_ascending_;
    else
      sort_ascending_ = true;
    sort_column_ = clicked_column;
    sort();
    redoCache();
    repaintBackground();
  }
  else if (row < filtered_presets_.size() && row >= 0) {
    File preset = filtered_presets_[row];
    if (click_x_position < star_right) {
      std::string path = preset.getFullPathName().toStdString();
      if (favorites_.count(path)) {
        favorites_.erase(path);
        LoadSave::removeFavorite(preset);
      }
      else {
        favorites_.insert(path);
        LoadSave::addFavorite(preset);
      }
      redoCache();
    }
    else {
      selected_preset_ = preset;

      for (Listener* listener : listeners_)
        listener->newPresetSelected(preset);
    }
  }
}

void PresetList::mouseDown(const MouseEvent& e) {
  if (!rename_editor_ || !rename_editor_->isVisible())
    grabKeyboardFocus();
  if (e.mods.isPopupMenu())
    menuClick(e);
  else
    leftClick(e);
}

void PresetList::textEditorReturnKeyPressed(TextEditor& text_editor) {
  if (renaming_preset_.exists())
    finishRename();
}

void PresetList::textEditorFocusLost(TextEditor& text_editor) {
  if (renaming_preset_.exists())
    finishRename();
}

void PresetList::textEditorEscapeKeyPressed(TextEditor& editor) {
  rename_editor_->setVisible(false);
}

void PresetList::scrollBarMoved(ScrollBar* scroll_bar, double range_start) {
  view_position_ = range_start;
  viewPositionChanged();
}

void PresetList::setScrollBarRange() {
  static constexpr float kScrollStepRatio = 0.05f;

  int title_width = getTitleWidth();
  float scaled_height = getHeight() - title_width;
  scroll_bar_->setRangeLimits(0.0f, getScrollableRange());
  scroll_bar_->setCurrentRange(getViewPosition(), scaled_height, dontSendNotification);
  scroll_bar_->setSingleStepSize(scroll_bar_->getHeight() * kScrollStepRatio);
  scroll_bar_->cancelPendingUpdate();
}

void PresetList::finishRename() {
  String text = LoadSave::stripStarPrefix(rename_editor_->getText()).trim();
  rename_editor_->setVisible(false);
  if (text.isEmpty() || !renaming_preset_.exists())
    return;

  bool had_star = renaming_preset_.getFileNameWithoutExtension().containsChar(0x2605);
  String final_name = had_star ? (String::fromUTF8("\xe2\x98\x85 ") + text) : text;
  File parent = renaming_preset_.getParentDirectory();
  File new_file = parent.getChildFile(final_name + renaming_preset_.getFileExtension());
  if (new_file != renaming_preset_)
    renaming_preset_.moveFileTo(new_file);
  renaming_preset_ = File();

  reloadPresets();
}

void PresetList::reloadPresets() {
  presets_.clear();
  preset_info_cache_.clear();
  if (current_folder_.exists() && current_folder_.isDirectory())
    current_folder_.findChildFiles(presets_, File::findFiles, true, String(vital::kPresetExtensionsList));
  else
    LoadSave::getAllPresets(presets_);
  sort();
  redoCache();
}

void PresetList::shiftSelectedPreset(int indices) {
  int num_presets = static_cast<int>(filtered_presets_.size());
  if (num_presets == 0)
    return;

  int new_index = (getSelectedIndex() + num_presets + indices) % num_presets;
  selected_preset_ = filtered_presets_[new_index];
  for (Listener* listener : listeners_)
    listener->newPresetSelected(selected_preset_);
}

void PresetList::redoCache() {
  if (getWidth() <= 0 || getHeight() <= 0)
    return;

  int max = static_cast<int>(filtered_presets_.size()) - kNumCachedRows;
  int position = std::max(0, std::min<int>(cache_position_, max));
  loadBrowserCache(position, position + kNumCachedRows);
}

void PresetList::filter(String filter_string, const std::set<std::string>& styles,
                        const std::set<int>& vibe_chips) {
  filter_string_ = filter_string.toLowerCase();
  filter_styles_ = styles;
  filter_vibes_ = vibe_chips;
  StringArray tokens;
  tokens.addTokens(filter_string_, " ", "");
  filtered_presets_.clear();

  for (const File& preset : presets_) {
    bool match = true;
    const LoadSave::PresetMeta& meta = preset_info_cache_.getMeta(preset);
    bool is_fav = favorites_.count(preset.getFullPathName().toStdString()) > 0;

    if (!styles.empty()) {
      std::string style = String(meta.canonical_style).toLowerCase().toStdString();
      if (styles.count(style) == 0)
        match = false;
    }

    if (match && !vibe_chips.empty()) {
      bool has_section_filter = false;
      bool matched_any_section = false;
      for (int chip : vibe_chips) {
        if (chip < PresetBrowser::kNumSectionChips) {
          has_section_filter = true;
          if (presetMatchesSectionChip(chip, meta, preset))
            matched_any_section = true;
        }
        else if (!presetMatchesVibeChip(chip, meta, preset, is_fav)) {
          match = false;
          break;
        }
      }
      if (match && has_section_filter && !matched_any_section)
        match = false;
    }

    if (match && tokens.size()) {
      String haystack = (String(meta.display_name) + " "
                       + preset.getFileNameWithoutExtension() + " "
                       + String(meta.canonical_style) + " "
                       + String(meta.section) + " "
                       + String(meta.author) + " "
                       + String(meta.comments)).toLowerCase();
      for (const std::string& t : meta.tags)
        haystack += " " + String(t).toLowerCase();

      for (const String& token : tokens) {
        if (!haystack.contains(token)) {
          match = false;
          break;
        }
      }
    }
    if (match)
      filtered_presets_.push_back(preset);
  }
  num_view_presets_ = static_cast<int>(filtered_presets_.size());

  setScrollBarRange();
}

int PresetList::getSelectedIndex() {
  for (int i = 0; i < filtered_presets_.size(); ++i) {
    if (selected_preset_ == filtered_presets_[i])
      return i;
  }
  return -1;
}

int PresetList::getScrollableRange() {
  int row_height = getRowHeight();
  int title_width = getTitleWidth();
  int presets_height = row_height * static_cast<int>(filtered_presets_.size());
  return std::max(presets_height, getHeight() - title_width);
}

void PresetList::initOpenGlComponents(OpenGlWrapper& open_gl) {
  for (int i = 0; i < kNumCachedRows; ++i) {
    rows_[i].setScissor(true);
    rows_[i].init(open_gl);
    rows_[i].setColor(Colours::white);
  }

  highlight_.init(open_gl);
  hover_.init(open_gl);
  SynthSection::initOpenGlComponents(open_gl);
}

void PresetList::viewPositionChanged() {
  int row_height = getRowHeight();

  int last_cache_position = cache_position_;
  cache_position_ = getViewPosition() / row_height;
  int max = static_cast<int>(filtered_presets_.size() - kNumCachedRows);
  cache_position_ = std::max(0, std::min<int>(cache_position_, max));

  if (std::abs(cache_position_ - last_cache_position) >= kNumCachedRows)
    redoCache();
  else if (last_cache_position < cache_position_)
    loadBrowserCache(last_cache_position + kNumCachedRows, cache_position_ + kNumCachedRows);
  else if (last_cache_position > cache_position_)
    loadBrowserCache(cache_position_, last_cache_position);
}

void PresetList::loadBrowserCache(int start_index, int end_index) {
  int mult = std::max(1, getPixelMultiple());
  int row_height = getRowHeight() * mult;
  int image_width = getWidth() * mult;
  if (row_height <= 2 || image_width <= 4)
    return;

  int scroll_reserve = (static_cast<int>(std::round(15.0f * getSizeRatio())) +
                        std::max(2, static_cast<int>(std::round(4.0f * getSizeRatio())))) * mult;
  int content_w = std::max(1, image_width - scroll_reserve);
  int text_padding = std::max(4 * mult, row_height / 3);
  int star_width = static_cast<int>(kStarWidthPercent * content_w);
  int name_x = star_width + text_padding;
  int name_width = static_cast<int>(kNameWidthPercent * content_w);
  int style_x = star_width + name_width + text_padding / 2;
  int style_width = static_cast<int>(kStyleWidthPercent * content_w);
  int tags_x = star_width + name_width + style_width + text_padding / 2;
  int tags_width = static_cast<int>(kTagsWidthPercent * content_w);
  int date_width = static_cast<int>(kDateWidthPercent * content_w);
  int date_x = content_w - date_width;

  end_index = std::min(static_cast<int>(filtered_presets_.size()), end_index);
  Font name_font = Fonts::instance()->proportional_regular().withPointHeight(row_height * 0.48f);
  Font pill_font = Fonts::instance()->proportional_regular().withPointHeight(row_height * 0.43f);
  Font tag_font = Fonts::instance()->proportional_regular().withPointHeight(row_height * 0.41f);
  Font date_font = Fonts::instance()->proportional_regular().withPointHeight(row_height * 0.42f);

  Path star = Paths::star();
  float star_draw_width = row_height * 0.68f;
  float star_y = (row_height - star_draw_width) / 2.0f;
  Rectangle<float> star_bounds((star_width - star_draw_width) / 2.0f, star_y, star_draw_width, star_draw_width);
  star.applyTransform(star.getTransformToScaleToFit(star_bounds, true));
  PathStrokeType star_stroke(1.0f * mult, PathStrokeType::curved);

  Colour text_color = findColour(Skin::kBodyText, true);
  Colour label_color = findColour(Skin::kLabelText, true);
  Colour date_color = label_color.interpolatedWith(Colours::white, 0.22f);
  Colour star_unselected = label_color.withMultipliedAlpha(0.45f);
  Colour star_selected = Colour(0xff00e5ff);

  for (int i = start_index; i < end_index; ++i) {
    Image row_image(Image::ARGB, image_width, row_height, true);
    Graphics g(row_image);

    File preset = filtered_presets_[i];
    const LoadSave::PresetMeta& meta = preset_info_cache_.getMeta(preset);
    String name = NovaType::ascii(String(meta.display_name));
    String style = NovaType::ascii(String(meta.canonical_style));
    String date = NovaType::ascii(preset.getCreationTime().toString(true, false, false));

    if (favorites_.count(preset.getFullPathName().toStdString())) {
      g.setColour(star_selected);
      g.fillPath(star);
    }
    else {
      g.setColour(star_unselected);
    }
    g.strokePath(star, star_stroke);

    // 1. Clean Preset Name (40% width, zero zebra clutter)
    g.setColour(text_color);
    g.setFont(name_font);
    g.drawText(name, name_x, 0, std::max(10, name_width - text_padding - text_padding / 2), row_height,
               Justification::centredLeft, true);

    // 2. Clean Borderless Type Text (S9.6 declutter: eliminates 22 bordered Type boxes/page)
    if (!style.isEmpty()) {
      g.setFont(pill_font);
      g.setColour(text_color.withAlpha(0.86f));
      g.drawText(style, style_x, 0, std::max(16, style_width - text_padding), row_height,
                 Justification::centredLeft, true);
    }

    // 3. One Soft Borderless Section Capsule + Plain Comma-Joined Tags
    float tx = static_cast<float>(tags_x);
    float tags_right = static_cast<float>(tags_x + tags_width - text_padding);
    float tag_h = row_height * 0.62f;
    float tag_y = (row_height - tag_h) * 0.5f;
    g.setFont(tag_font);

    String sec = String(meta.section).trim().toLowerCase();
    if (!sec.isEmpty() && sec != "any") {
      String sec_label = (sec == "fill") ? String("FILL/WUB") : sec.toUpperCase();
      float sw = tag_font.getStringWidthFloat(sec_label) + 11.0f * mult;
      if (tx + sw <= tags_right) {
        Colour sc = sectionBadgeColor(sec);
        Rectangle<float> sr(tx, tag_y, sw, tag_h);
        g.setColour(sc.withAlpha(0.18f));
        g.fillRoundedRectangle(sr, 4.0f * mult);
        g.setColour(sc.interpolatedWith(Colours::white, 0.25f));
        g.drawText(sec_label, sr.toNearestInt(), Justification::centred, false);
        tx += sw + 6.0f * mult;
      }
    }

    StringArray plain_tags;
    for (const std::string& raw_tag : meta.tags) {
      if (plain_tags.size() >= 3)
        break;
      String t = NovaType::ascii(String(raw_tag)).trim();
      String tl = t.toLowerCase();
      if (t.isEmpty())
        continue;
      if (!sec.isEmpty() && sec != "any" && (tl == sec || (sec == "fill" && tl == "fill/wub")))
        continue;
      plain_tags.add(t);
    }
    if (plain_tags.size() > 0 && tx < tags_right - 12.0f * mult) {
      g.setColour(label_color);
      g.drawText(plain_tags.joinIntoString(", "),
                 static_cast<int>(std::round(tx)), 0,
                 std::max(8, static_cast<int>(std::round(tags_right - tx))), row_height,
                 Justification::centredLeft, true);
    }

    // 4. Readable Muted Date (cleanly left of scrollbar)
    g.setColour(date_color);
    g.setFont(date_font);
    g.drawText(date, date_x, 0, std::max(10, date_width - text_padding), row_height, Justification::centredRight, true);

    rows_[i % kNumCachedRows].setOwnImage(row_image);
  }
}

void PresetList::moveQuadToRow(OpenGlQuad& quad, int row, float y_offset) {
  int row_height = getRowHeight();
  float view_height = getHeight() - (int)getTitleWidth();
  float open_gl_row_height = 2.0f * row_height / view_height;
  float offset = row * open_gl_row_height;

  float y = 1.0f + y_offset - offset;
  quad.setQuad(0, -1.0f, y - open_gl_row_height, 2.0f, open_gl_row_height);
}

void PresetList::renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) {
  int title_width = getTitleWidth();
  float view_height = getHeight() - title_width;
  int row_height = getRowHeight();
  int num_presets = num_view_presets_;

  int view_position = getViewPosition();
  float y_offset = 2.0f * view_position / view_height;

  Rectangle<int> view_bounds(0, title_width, getWidth(), getHeight() - title_width);
  OpenGlComponent::setViewPort(this, view_bounds, open_gl);

  float image_width = vital::utils::nextPowerOfTwo(getWidth());
  float image_height = vital::utils::nextPowerOfTwo(row_height);
  float width_ratio = image_width / getWidth();
  float height_ratio = image_height / row_height;

  float open_gl_row_height = height_ratio * 2.0f * row_height / view_height;
  int cache_position = std::max(0, std::min(cache_position_, num_presets - kNumCachedRows));
  for (int i = 0; i < kNumCachedRows && i < num_presets; ++i) {
    int row = cache_position + i;
    int cache_index = row % kNumCachedRows;
    float offset = (2.0f * row_height * row) / view_height;
    float y = 1.0f + y_offset - offset;

    Rectangle<int> row_bounds(0, row_height * row - view_position + title_width, getWidth(), row_height);
    OpenGlComponent::setScissorBounds(this, row_bounds, open_gl);

    rows_[cache_index].setTopLeft(-1.0f, y);
    rows_[cache_index].setTopRight(-1.0f + 2.0f * width_ratio, y);
    rows_[cache_index].setBottomLeft(-1.0f, y - open_gl_row_height);
    rows_[cache_index].setBottomRight(-1.0f + 2.0f * width_ratio, y - open_gl_row_height);
    rows_[cache_index].drawImage(open_gl);
  }

  int selected_index = getSelectedIndex();
  if (selected_index >= 0) {
    moveQuadToRow(highlight_, selected_index, y_offset);
    highlight_.setColor(findColour(Skin::kWidgetPrimary1, true).darker(0.8f));
    highlight_.render(open_gl, animate);
  }

  if (hover_preset_ >= 0) {
    moveQuadToRow(hover_, hover_preset_, y_offset);
    hover_.setColor(findColour(Skin::kLightenScreen, true));
    hover_.render(open_gl, animate);
  }

  SynthSection::renderOpenGlComponents(open_gl, animate);
}

void PresetList::destroyOpenGlComponents(OpenGlWrapper& open_gl) {
  for (int i = 0; i < kNumCachedRows; ++i)
    rows_[i].destroy(open_gl);

  highlight_.destroy(open_gl);
  hover_.destroy(open_gl);
  SynthSection::destroyOpenGlComponents(open_gl);
}

PresetBrowser::PresetBrowser() : SynthSection("preset_browser") {
  save_section_ = nullptr;
  delete_section_ = nullptr;

  addKeyListener(this);

  preset_list_ = std::make_unique<PresetList>();
  preset_list_->addListener(this);
  addSubSection(preset_list_.get());

  folder_list_ = std::make_unique<SelectionList>();
  folder_list_->addFavoritesOption();
  folder_list_->addListener(this);
  addSubSection(folder_list_.get());
  folder_list_->setPassthroughFolderName(LoadSave::kPresetFolderName);
  // Defer preset directory scanning & folder cache rendering until PresetBrowser::loadPresets() on first open.

  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    style_buttons_[i] = std::make_unique<OpenGlToggleButton>(strings::kPresetStyleNames[i]);
    style_buttons_[i]->addListener(this);
    style_buttons_[i]->setLookAndFeel(TextLookAndFeel::instance());
    addAndMakeVisible(style_buttons_[i].get());
    addOpenGlComponent(style_buttons_[i]->getGlComponent());
  }

  for (int i = 0; i < kNumVibeChips; ++i) {
    bool is_section_chip = (i < kNumSectionChips);
    vibe_buttons_[i] = std::make_unique<OpenGlToggleButton>(String::fromUTF8(kVibeChipLabels[i]));
    vibe_buttons_[i]->setUiButton(false);
    vibe_buttons_[i]->setColour(Skin::kUiButton, is_section_chip ? Colour(0xff1c2538) : Colour(0xff172030));
    vibe_buttons_[i]->setColour(Skin::kUiButtonHover, Colour(0xff273752));
    vibe_buttons_[i]->setColour(Skin::kUiButtonPressed, Colour(0xff101824));
    vibe_buttons_[i]->setColour(Skin::kUiButtonText, is_section_chip ? Colour(0xffcbd5e1) : Colour(0xff94a3b8));
    vibe_buttons_[i]->addListener(this);
    addAndMakeVisible(vibe_buttons_[i].get());
    addOpenGlComponent(vibe_buttons_[i]->getGlComponent());
  }

  store_button_ = std::make_unique<OpenGlToggleButton>("Store");
  addButton(store_button_.get());
  store_button_->setUiButton(true);
  store_button_->setVisible(false);

  audition_btn_ = std::make_unique<OpenGlToggleButton>("> PLAY");
  audition_btn_->setUiButton(false);
  audition_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
  audition_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
  audition_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff121418));
  audition_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
  audition_btn_->addListener(this);
  addAndMakeVisible(audition_btn_.get());
  addOpenGlComponent(audition_btn_->getGlComponent());

  auto_audition_btn_ = std::make_unique<OpenGlToggleButton>("AUTO");
  auto_audition_btn_->setUiButton(false);
  auto_audition_btn_->setClickingTogglesState(true);
  auto_audition_btn_->setToggleState(false, dontSendNotification);
  auto_audition_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
  auto_audition_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
  auto_audition_btn_->setColour(Skin::kUiButtonPressed, Colour(0xff121418));
  auto_audition_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
  auto_audition_btn_->addListener(this);
  addAndMakeVisible(auto_audition_btn_.get());
  addOpenGlComponent(auto_audition_btn_->getGlComponent());

#if NOVA_FX_PLUGIN
  audition_btn_->setVisible(false);
  auto_audition_btn_->setVisible(false);
#endif

  preset_text_ = std::make_unique<PlainTextComponent>("Preset", "Preset name");
  addOpenGlComponent(preset_text_.get());
  preset_text_->setFontType(PlainTextComponent::kLight);
  preset_text_->setJustification(Justification::centredLeft);

  author_text_ = std::make_unique<PlainTextComponent>("Author", "Author");
  addOpenGlComponent(author_text_.get());
  author_text_->setFontType(PlainTextComponent::kLight);
  author_text_->setJustification(Justification::centredLeft);

#if !defined(NO_TEXT_ENTRY)
  search_box_ = std::make_unique<OpenGlTextEditor>("Search");
  search_box_->addListener(this);
  search_box_->setSelectAllWhenFocused(true);
  search_box_->setMultiLine(false, false);
  search_box_->setJustification(Justification::centredLeft);
  addAndMakeVisible(search_box_.get());
  addOpenGlComponent(search_box_->getImageComponent());

  comments_ = std::make_unique<OpenGlTextEditor>("Comments");
  comments_->setSelectAllWhenFocused(false);
  comments_->setJustification(Justification::topLeft);
  comments_->setReadOnly(true);
  comments_->setColour(TextEditor::backgroundColourId, Colours::transparentBlack);
  comments_->setColour(TextEditor::outlineColourId, Colours::transparentBlack);
  comments_->setColour(TextEditor::focusedOutlineColourId, Colours::transparentBlack);
  addAndMakeVisible(comments_.get());
  addOpenGlComponent(comments_->getImageComponent());
  comments_->setMultiLine(true, true);
#endif

  setWantsKeyboardFocus(true);
  setMouseClickGrabsKeyboardFocus(true);
  setSkinOverride(Skin::kPresetBrowser);
  restoreSavedFilters();
}

PresetBrowser::~PresetBrowser() {
  stopPresetAudition();
}

void PresetBrowser::paintBackground(Graphics& g) {
  Rectangle<int> search_rect = getSearchRect();
  Rectangle<int> info_rect = getInfoRect();
  paintBody(g, search_rect);
  paintBorder(g, search_rect);
  paintBody(g, info_rect);
  paintBorder(g, info_rect);

  if (comments_) {
    g.setColour(findColour(Skin::kWellBackground, true));
    int exp_x = std::max(3, static_cast<int>(std::round(6.0f * size_ratio_)));
    int exp_y = std::max(2, static_cast<int>(std::round(4.0f * size_ratio_)));
    g.fillRoundedRectangle(comments_->getBounds().expanded(exp_x, exp_y).toFloat(),
                           findValue(Skin::kWellRounding));
  }

  g.setColour(findColour(Skin::kWidgetBackground, true));
  int rounding = findValue(Skin::kWidgetRoundedCorner);
  Rectangle<float> folder_bounds = folder_list_->getBounds().toFloat().expanded(1);
  g.fillRoundedRectangle(folder_bounds, rounding);

  paintChildrenBackgrounds(g);
}

void PresetBrowser::paintBackgroundShadow(Graphics& g) {
  paintTabShadow(g, getSearchRect());
  paintTabShadow(g, getInfoRect());
}

void PresetBrowser::resized() {
  static constexpr float kBrowseWidthRatio = 0.68f;
  static constexpr float kSearchBoxRowHeightRatio = 1.3f;

  SynthSection::resized();

  Colour empty_color = findColour(Skin::kBodyText, true);
  empty_color = empty_color.withAlpha(0.5f * empty_color.getFloatAlpha());

  if (search_box_) {
    search_box_->setTextToShowWhenEmpty(TRANS("Search"), empty_color);
    search_box_->setColour(CaretComponent::caretColourId, findColour(Skin::kTextEditorCaret, true));
    search_box_->setColour(TextEditor::textColourId, findColour(Skin::kBodyText, true));
    search_box_->setColour(TextEditor::highlightedTextColourId, findColour(Skin::kBodyText, true));
    search_box_->setColour(TextEditor::highlightColourId, findColour(Skin::kTextEditorSelection, true));
  }
  if (comments_) {
    comments_->setColour(TextEditor::backgroundColourId, Colours::transparentBlack);
    comments_->setColour(TextEditor::outlineColourId, Colours::transparentBlack);
    comments_->setColour(TextEditor::focusedOutlineColourId, Colours::transparentBlack);
    comments_->setColour(TextEditor::highlightedTextColourId, findColour(Skin::kBodyText, true));
    comments_->setColour(TextEditor::highlightColourId, findColour(Skin::kTextEditorSelection, true));
  }

  int padding = std::max(static_cast<int>(std::round(12.0f * size_ratio_)),
                         static_cast<int>(findValue(Skin::kLargePadding)));
  int preset_list_width = getWidth() * kBrowseWidthRatio;
  preset_list_->setBounds(getWidth() - preset_list_width - padding, 0, preset_list_width, getHeight());
  if (isVisible())
    preset_list_->redoCache();

  Rectangle<int> search_rect = getSearchRect();
  Rectangle<int> info_rect = getInfoRect();
  int top_padding = kTopPadding * size_ratio_;
  int left_padding = kLeftPadding * size_ratio_;
  int middle_padding = kMiddlePadding * size_ratio_;

  int name_y = info_rect.getY() + top_padding;
  int name_height = kNameFontHeight * size_ratio_;
  int author_y = name_y + name_height + middle_padding;
  int author_height = kAuthorFontHeight * size_ratio_;
  int text_x = info_rect.getX() + left_padding;
  int text_width = info_rect.getWidth() - 2 * left_padding;
  preset_text_->setTextSize(name_height);
  preset_text_->setBounds(text_x, name_y - middle_padding, text_width, name_height + 2 * middle_padding);
  author_text_->setTextSize(author_height);
#if !NOVA_FX_PLUGIN
  int auto_w = std::max(40, static_cast<int>(std::round(52.0f * size_ratio_)));
  int play_w = std::max(50, static_cast<int>(std::round(66.0f * size_ratio_)));
  int aud_gap = std::max(4, static_cast<int>(std::round(6.0f * size_ratio_)));
  int aud_h = std::max(20, static_cast<int>(std::round(24.0f * size_ratio_)));
  int aud_y = author_y + (author_height + 2 * middle_padding - aud_h) / 2;
  int right_edge = text_x + text_width;
  float aud_font = std::max(8.5f, std::round(10.5f * size_ratio_));
  auto_audition_btn_->setBounds(right_edge - auto_w, aud_y, auto_w, aud_h);
  auto_audition_btn_->getGlComponent()->text().setTextSize(aud_font);
  audition_btn_->setBounds(right_edge - auto_w - aud_gap - play_w, aud_y, play_w, aud_h);
  audition_btn_->getGlComponent()->text().setTextSize(aud_font);
  author_text_->setBounds(text_x, author_y, std::max(48, text_width - play_w - auto_w - 2 * aud_gap),
                          author_height + 2 * middle_padding);
  updateAuditionButtons();
#else
  author_text_->setBounds(text_x, author_y, text_width, author_height + 2 * middle_padding);
#endif

  int style_filter_y = search_rect.getY() + top_padding;
  if (search_box_) {
    int search_box_height = kSearchBoxRowHeightRatio * preset_list_->getRowHeight();
    int search_box_x = search_rect.getX() + left_padding;
    search_box_->setBounds(search_box_x, search_rect.getY() + top_padding, text_width, search_box_height);

    style_filter_y = search_box_->getBottom() + top_padding;
  }

  int widget_margin = getWidgetMargin();
  int style_button_height = preset_list_->getRowHeight();
  int style_filter_x = search_rect.getX() + left_padding;
  int style_filter_width = search_rect.getWidth() - 2 * left_padding + widget_margin;

  int num_in_row = LoadSave::kNumPresetStyles / 3;
  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    int column = i % num_in_row;
    int x = style_filter_x + (style_filter_width * column) / num_in_row;
    int next_x = style_filter_x + (style_filter_width * (column + 1)) / num_in_row;
    int width = next_x - x - widget_margin;
    int y = style_filter_y + (i / num_in_row) * (style_button_height + widget_margin);
    style_buttons_[i]->setBounds(x, y, width, style_button_height);
  }

  // Compact 3-row strip: Row 0 = 4 Section chips (VERSE|BUILD|DROP|FILL/WUB),
  // Row 1 = 4 Vibe chips, Row 2 = 3 Vibe chips
  int vibe_y = style_filter_y + 3 * style_button_height + 2 * widget_margin + static_cast<int>(std::round(8.0f * size_ratio_));
  int vibe_h = std::max(16, static_cast<int>(std::round(std::max(style_button_height * 0.90f, 22.0f * size_ratio_))));
  int vibe_gap = std::max(4, static_cast<int>(std::round(5.0f * size_ratio_)));
  int vibe_total_w = text_width + vibe_gap;
  float chip_font = std::max(8.0f * size_ratio_, std::min(11.0f * size_ratio_, vibe_h * 0.46f));
  if (size_ratio_ >= 0.95f)
    chip_font = std::max(9.5f, chip_font);
  for (int i = 0; i < kNumVibeChips; ++i) {
    int row = (i < 4) ? 0 : (i < 8 ? 1 : 2);
    int cols_in_row = (row < 2) ? 4 : 3;
    int col = (row == 0) ? i : (row == 1 ? (i - 4) : (i - 8));
    int vx = style_filter_x + (vibe_total_w * col) / cols_in_row;
    int vnext = style_filter_x + (vibe_total_w * (col + 1)) / cols_in_row;
    int vy = vibe_y + row * (vibe_h + vibe_gap);
    int vw = std::max(32, vnext - vx - vibe_gap);
    vibe_buttons_[i]->setBounds(vx, vy, vw, vibe_h);
    float fitted_font = chip_font;
    Font probe = Fonts::instance()->proportional_regular().withPointHeight(chip_font);
    float label_w = probe.getStringWidthFloat(String::fromUTF8(kVibeChipLabels[i]));
    float max_label_w = std::max(20.0f, static_cast<float>(vw) - 6.0f * size_ratio_);
    if (label_w > max_label_w && label_w > 1.0f)
      fitted_font = std::max(6.5f * size_ratio_, chip_font * (max_label_w / label_w));
    vibe_buttons_[i]->getGlComponent()->text().setTextSize(fitted_font);
    vibe_buttons_[i]->getGlComponent()->setColors();
  }

  int folder_y = vibe_y + 3 * vibe_h + 2 * vibe_gap + static_cast<int>(8 * size_ratio_);
  folder_list_->setBounds(style_filter_x, folder_y, text_width,
                          std::max(40, search_rect.getBottom() - top_padding - folder_y - 1));

  setCommentsBounds();
}

void PresetBrowser::setCommentsBounds() {
  Rectangle<int> info_rect = getInfoRect();
  int left_padding = kLeftPadding * size_ratio_;
  int top_padding = kTopPadding * size_ratio_;
  int top_info_height = (kNameFontHeight + kAuthorFontHeight + kMiddlePadding * 4) * size_ratio_;
  int width = info_rect.getWidth() - 2 * left_padding;

  int comments_x = info_rect.getX() + left_padding;
  int comments_y = info_rect.getY() + top_info_height + top_padding;
  int comments_height = info_rect.getBottom() - comments_y - top_padding;
  if (store_button_->isVisible()) {
    int store_height = kStoreHeight * size_ratio_;
    int store_y = info_rect.getBottom() - store_height - top_padding;
    store_button_->setBounds(comments_x, store_y, width, store_height);
    comments_height -= store_height + top_padding / 2;
  }
  if (comments_) {
    comments_->setBounds(comments_x, comments_y, width, std::max(24, comments_height));
    refreshCommentsDisplay();
  }
}

void PresetBrowser::visibilityChanged() {
  SynthSection::visibilityChanged();
  if (search_box_)
    search_box_->setText("", false);

  if (isVisible()) {
    restoreSavedFilters();
    ensurePresetsLoaded();
    applyCurrentFilters(false);
    if (getWidth() > 0 && getHeight() > 0)
      resized();
    preset_list_->redoCache();
    folder_list_->redoCache();
    more_author_presets_.clear();

    try {
      json available = LoadSave::getAvailablePacks();
      json available_packs = available["packs"];
      for (auto& pack : available_packs) {
        if (pack.count("Presets") == 0)
          continue;

        bool purchased = false;
        if (pack.count("Purchased"))
          purchased = pack["Purchased"];
        if (purchased)
          continue;

        std::string author_data = pack["Author"];
        StringArray authors;
        authors.addTokens(author_data, ",", "");
        for (const String& author : authors)
          more_author_presets_.insert(author.removeCharacters(" ._").toLowerCase().toStdString());
      }
    }
    catch (const json::exception& e) {
    }
  }
  else {
    stopPresetAudition();
    if (Component* parent_ui = getParentComponent()) {
      if (parent_ui->isShowing())
        parent_ui->grabKeyboardFocus();
    }
  }

  loadPresetInfo();
}

Rectangle<int> PresetBrowser::getSearchRect() {
  Rectangle<int> info_rect = getInfoRect();
  int padding = findValue(Skin::kLargePadding);
  int y = info_rect.getBottom() + padding;
  return Rectangle<int>(0, y, info_rect.getWidth(), getHeight() - y);
}

Rectangle<int> PresetBrowser::getInfoRect() {
  static constexpr float kInfoHeightRatio = 0.43f;
  int width = preset_list_->getX() - findValue(Skin::kLargePadding);
  int height = getHeight() * kInfoHeightRatio;
  return Rectangle<int>(0, 0, width, height);
}

void PresetBrowser::ensurePresetsLoaded() {
  if (presets_loaded_)
    return;
  presets_loaded_ = true;
  Array<File> presets;
  LoadSave::getAllPresets(presets);
  preset_list_->setPresets(presets);
  applyCurrentFilters(false);
}

void PresetBrowser::loadPresets() {
  presets_loaded_ = true;
  if (search_box_)
    search_box_->setText("", false);
  preset_list_->reloadPresets();
  applyCurrentFilters(false);

  std::vector<File> directories = LoadSave::getPresetDirectories();
  Array<File> selections;
  for (const File& directory : directories)
    selections.add(directory);
  folder_list_->setSelections(selections);
}

void PresetBrowser::restoreSavedFilters() {
#if NOVA_FX_PLUGIN
  constexpr bool kFxMode = true;
#else
  constexpr bool kFxMode = false;
#endif
  LoadSave::PresetBrowserFilterState saved = LoadSave::loadPresetBrowserFilter(kFxMode);
#if NOVA_FX_PLUGIN
  // Default FX Rack preset browser to Vocal FX + Bus/Pump FX racks when no filter is saved yet.
  if (saved.styles.empty() && saved.vibes.empty()) {
    if (LoadSave::kVocalFx < LoadSave::kNumPresetStyles)
      saved.styles.insert(String(strings::kPresetStyleNames[LoadSave::kVocalFx]).toLowerCase().toStdString());
    if (LoadSave::kBusPumpFx < LoadSave::kNumPresetStyles)
      saved.styles.insert(String(strings::kPresetStyleNames[LoadSave::kBusPumpFx]).toLowerCase().toStdString());
  }
#endif
  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    if (!style_buttons_[i])
      continue;
    std::string style_key = String(strings::kPresetStyleNames[i]).toLowerCase().toStdString();
    bool on = saved.styles.count(style_key) > 0;
    style_buttons_[i]->setToggleState(on, dontSendNotification);
  }
  for (int i = 0; i < kNumVibeChips; ++i) {
    if (!vibe_buttons_[i])
      continue;
    bool active = saved.vibes.count(i) > 0;
    bool is_section_chip = (i < kNumSectionChips);
    vibe_buttons_[i]->setToggleState(active, dontSendNotification);
    vibe_buttons_[i]->setUiButton(active);
    if (active) {
      Colour accent = sectionChipAccent(i);
      vibe_buttons_[i]->setColour(Skin::kUiActionButton, accent);
      vibe_buttons_[i]->setColour(Skin::kUiActionButtonHover, accent.brighter(0.25f));
      vibe_buttons_[i]->setColour(Skin::kUiButtonText, Colour(0xff0b0e14));
    }
    else {
      vibe_buttons_[i]->setColour(Skin::kUiButton, is_section_chip ? Colour(0xff1c2538) : Colour(0xff172030));
      vibe_buttons_[i]->setColour(Skin::kUiButtonHover, Colour(0xff273752));
      vibe_buttons_[i]->setColour(Skin::kUiButtonText, is_section_chip ? Colour(0xffcbd5e1) : Colour(0xff94a3b8));
    }
    vibe_buttons_[i]->getGlComponent()->setColors();
  }
}

void PresetBrowser::applyCurrentFilters(bool persist) {
  std::set<std::string> styles;
  for (int i = 0; i < LoadSave::kNumPresetStyles; ++i) {
    if (style_buttons_[i] && style_buttons_[i]->getToggleState()) {
      String name = strings::kPresetStyleNames[i];
      styles.insert(name.toLowerCase().toStdString());
    }
  }

  std::set<int> vibes;
  for (int i = 0; i < kNumVibeChips; ++i) {
    bool active = vibe_buttons_[i] && vibe_buttons_[i]->getToggleState();
    bool is_section_chip = (i < kNumSectionChips);
    if (vibe_buttons_[i]) {
      vibe_buttons_[i]->setUiButton(active);
      if (active) {
        Colour accent = sectionChipAccent(i);
        vibe_buttons_[i]->setColour(Skin::kUiActionButton, accent);
        vibe_buttons_[i]->setColour(Skin::kUiActionButtonHover, accent.brighter(0.25f));
        vibe_buttons_[i]->setColour(Skin::kUiButtonText, Colour(0xff0b0e14));
      }
      else {
        vibe_buttons_[i]->setColour(Skin::kUiButton, is_section_chip ? Colour(0xff1c2538) : Colour(0xff172030));
        vibe_buttons_[i]->setColour(Skin::kUiButtonHover, Colour(0xff273752));
        vibe_buttons_[i]->setColour(Skin::kUiButtonText, is_section_chip ? Colour(0xffcbd5e1) : Colour(0xff94a3b8));
      }
      vibe_buttons_[i]->getGlComponent()->setColors();
    }
    if (active)
      vibes.insert(i);
  }

  if (persist) {
#if NOVA_FX_PLUGIN
    constexpr bool kFxMode = true;
#else
    constexpr bool kFxMode = false;
#endif
    LoadSave::PresetBrowserFilterState st;
    st.styles = styles;
    st.vibes = vibes;
    LoadSave::savePresetBrowserFilter(kFxMode, st);
  }

  String search_text = search_box_ ? search_box_->getText() : String();
  preset_list_->filter(search_text, styles, vibes);
  preset_list_->redoCache();
}

void PresetBrowser::filterPresets() {
  applyCurrentFilters(true);
}

void PresetBrowser::textEditorTextChanged(TextEditor& editor) {
  applyCurrentFilters(false);
}

void PresetBrowser::textEditorEscapeKeyPressed(TextEditor& editor) {
  if (editor.getText().isNotEmpty())
    editor.setText("");
  else {
    for (Listener* listener : listeners_)
      listener->hidePresetBrowser();
  }
}

void PresetBrowser::save(File preset) {
  loadPresets();
}

void PresetBrowser::fileDeleted(File saved_file) {
  loadPresets();
}

void PresetBrowser::buttonClicked(Button* clicked_button) {
  if (search_box_ && search_box_->hasKeyboardFocus(true))
    grabKeyboardFocus();
  if (clicked_button == audition_btn_.get()) {
    if (!active_audition_notes_.empty() || isTimerRunning())
      stopPresetAudition();
    else
      startPresetAudition();
    return;
  }
  if (clicked_button == auto_audition_btn_.get()) {
    updateAuditionButtons();
    if (auto_audition_btn_->getToggleState())
      startPresetAudition();
    else
      stopPresetAudition();
    return;
  }
  if (clicked_button == store_button_.get()) {
    String encoded_author = URL::addEscapeChars(author_text_->getText().toStdString(), true);
    encoded_author = encoded_author.replace("+", "%2B");

    URL url(String(kPresetStoreUrl) + encoded_author);
    url.launchInDefaultBrowser();
  }
  else
    filterPresets();
}

bool PresetBrowser::keyPressed(const KeyPress &key, Component *origin) {
  if (!isVisible())
    return search_box_->hasKeyboardFocus(true);

  const bool search_focused = search_box_->hasKeyboardFocus(true);
  if (key.getKeyCode() == KeyPress::spaceKey && !nova_transport::isTextInputFocused(origin))
    return nova_transport::handleSpacebarToggle(key, origin);
  if (key.getKeyCode() == KeyPress::escapeKey) {
    if (search_focused && search_box_->getText().isNotEmpty()) {
      search_box_->setText("");
      return true;
    }
    if (search_focused)
      Component::unfocusAllComponents();
    for (Listener* listener : listeners_)
      listener->hidePresetBrowser();
    return true;
  }
  if (key.getKeyCode() == KeyPress::upKey || (!search_focused && key.getKeyCode() == KeyPress::leftKey)) {
    loadPrevPreset();
    return true;
  }
  if (key.getKeyCode() == KeyPress::downKey || (!search_focused && key.getKeyCode() == KeyPress::rightKey)) {
    loadNextPreset();
    return true;
  }
  return search_focused;
}

bool PresetBrowser::keyStateChanged(bool is_key_down, Component *origin) {
  if (is_key_down)
    return search_box_->hasKeyboardFocus(true);
  return false;
}

void PresetBrowser::jumpToPreset(int indices) {
  static const LoadSave::FileSorterAscending kFileSorter;
  stopPresetAudition();
  ensurePresetsLoaded();

  File parent = external_preset_.getParentDirectory();
  if (parent.exists()) {
    Array<File> presets;
    parent.findChildFiles(presets, File::findFiles, false, String(vital::kPresetExtensionsList));
    presets.sort(kFileSorter);
    int index = presets.indexOf(external_preset_);
    index = (index + indices + presets.size()) % presets.size();

    File new_preset = presets[index];
    loadFromFile(new_preset);
    externalPresetLoaded(new_preset);
    if (auto_audition_btn_ && auto_audition_btn_->getToggleState())
      startPresetAudition();
  }
  else
    preset_list_->shiftSelectedPreset(indices);
}

void PresetBrowser::loadPrevPreset() {
  jumpToPreset(-1);
}

void PresetBrowser::loadNextPreset() {
  jumpToPreset(1);
}

void PresetBrowser::externalPresetLoaded(File file) {
  external_preset_ = file;
  setPresetInfo(file);
}

bool PresetBrowser::loadFromFile(File& preset) {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return false;

  SynthBase* synth = parent->getSynth();
  std::string error;
  if (synth->loadFromFile(preset, error)) {
    setPresetInfo(preset);
    if (synth->getPresetName().trim().isEmpty())
      synth->setPresetName(preset.getFileNameWithoutExtension());
    synth->setAuthor(author_);
    refreshCommentsDisplay();
    return true;
  }
  return false;
}

void PresetBrowser::refreshCommentsDisplay() {
  if (!comments_)
    return;
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = parent ? parent->getSynth() : nullptr;

  String raw_comments = synth ? NovaType::ascii(synth->getComments()).trim() : String();
  bool is_auto_recipe = raw_comments.isEmpty();
  String display_text = is_auto_recipe
                            ? NovaType::ascii(LoadSave::buildSonicRecipeSummary(synth))
                            : raw_comments;

  Colour txt_col = findColour(is_auto_recipe ? Skin::kLabelText : Skin::kBodyText, true);
  Font cfont = NovaType::value(std::max(11.0f, kCommentsFontHeight * size_ratio_));

  comments_->setColour(TextEditor::textColourId, txt_col);
  comments_->setFont(cfont);
  comments_->setText(display_text, false);
  comments_->applyFontToAllText(cfont, true);
  comments_->redoImage();
}

void PresetBrowser::updateAuditionButtons() {
#if !NOVA_FX_PLUGIN
  bool playing = !active_audition_notes_.empty() || isTimerRunning();
  if (audition_btn_) {
    audition_btn_->setText(playing ? "STOP" : "> PLAY");
    audition_btn_->setUiButton(playing);
    if (playing) {
      audition_btn_->setColour(Skin::kUiActionButton, Colour(0xff00e5ff));
      audition_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff5ceeff));
      audition_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
    }
    else {
      audition_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
      audition_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
      audition_btn_->setColour(Skin::kUiButtonText, Colour(0xfff2f4f7));
    }
    audition_btn_->setToggleState(playing, dontSendNotification);
    audition_btn_->getGlComponent()->setColors();
  }
  if (auto_audition_btn_) {
    bool on = auto_audition_btn_->getToggleState();
    auto_audition_btn_->setUiButton(on);
    if (on) {
      auto_audition_btn_->setColour(Skin::kUiActionButton, Colour(0xff2ee696));
      auto_audition_btn_->setColour(Skin::kUiActionButtonHover, Colour(0xff5cfad0));
      auto_audition_btn_->setColour(Skin::kUiButtonText, Colour(0xff0a0b0d));
    }
    else {
      auto_audition_btn_->setColour(Skin::kUiButton, Colour(0xff1c1f24));
      auto_audition_btn_->setColour(Skin::kUiButtonHover, Colour(0xff282d35));
      auto_audition_btn_->setColour(Skin::kUiButtonText, Colour(0xff8e939b));
    }
    auto_audition_btn_->getGlComponent()->setColors();
  }
#endif
}

void PresetBrowser::stopPresetAudition() {
  stopTimer();
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  MidiKeyboardState* ks = (parent && parent->getSynth()) ? parent->getSynth()->getKeyboardState() : nullptr;
  if (ks) {
    for (int n : active_audition_notes_)
      ks->noteOff(1, n, 0.0f);
  }
  active_audition_notes_.clear();
  audition_steps_.clear();
  audition_step_index_ = 0;
  updateAuditionButtons();
}

void PresetBrowser::startPresetAudition() {
#if !NOVA_FX_PLUGIN
  stopPresetAudition();
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  SynthBase* synth = parent ? parent->getSynth() : nullptr;
  MidiKeyboardState* ks = synth ? synth->getKeyboardState() : nullptr;
  if (!synth || !ks)
    return;

  auto& ctrls = synth->getControls();
  int kroot = ctrls.count("nova_key_root") ? static_cast<int>(std::lround(ctrls["nova_key_root"]->value())) : 0;
  int kscale = ctrls.count("nova_key_scale") ? static_cast<int>(std::lround(ctrls["nova_key_scale"]->value())) : 1;
  kroot = ((kroot % 12) + 12) % 12;
  int mask = nova_key::scaleBitmask(kroot, kscale);
  if (mask == 0 || mask == 0x0FFF)
    mask = nova_key::scaleBitmask(kroot, 2); // default minor triad when chromatic

  auto stepScaleDegrees = [&](int start_midi, int deg_steps) -> int {
    int cur = start_midi;
    int left = std::max(0, deg_steps);
    int guard = 0;
    while (left > 0 && guard < 36) {
      ++cur;
      ++guard;
      if ((mask & (1 << (((cur % 12) + 12) % 12))) != 0)
        --left;
    }
    return cur;
  };

  String style = LoadSave::normalizeStyleName(synth->getStyle(), synth->getPresetName());
  int step_ms = 1100;
  if (style == "Bass / Sub") {
    audition_steps_.push_back({ 36 + kroot });
    step_ms = 1100;
  }
  else if (style == "Vocal Chop") {
    audition_steps_.push_back({ 36 });
    audition_steps_.push_back({ 38 });
    audition_steps_.push_back({ 40 });
    step_ms = 320;
  }
  else if (style == "Supersaw" || style == "Pad" || style == "Pluck / Keys") {
    int r = 48 + kroot;
    if (r > 55)
      r -= 12;
    int n3 = stepScaleDegrees(r, 2);
    int n5 = stepScaleDegrees(r, 4);
    while (n5 > 65) { // Cap <= F4 (65)
      r -= 12;
      n3 -= 12;
      n5 -= 12;
    }
    audition_steps_.push_back({ std::max(36, r), std::max(36, n3), std::max(36, n5) });
    step_ms = 1250;
  }
  else {
    int r = 60 + kroot;
    if (r > 64)
      r -= 12;
    int n5 = std::min(65, stepScaleDegrees(r, 4));
    audition_steps_.push_back({ r });
    audition_steps_.push_back({ n5 });
    step_ms = 440;
  }

  if (audition_steps_.empty())
    return;

  audition_step_index_ = 0;
  active_audition_notes_ = audition_steps_[0];
  for (int n : active_audition_notes_)
    ks->noteOn(1, n, 0.80f);
  updateAuditionButtons();
  startTimer(step_ms);
#endif
}

void PresetBrowser::timerCallback() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  MidiKeyboardState* ks = (parent && parent->getSynth()) ? parent->getSynth()->getKeyboardState() : nullptr;
  if (ks) {
    for (int n : active_audition_notes_)
      ks->noteOff(1, n, 0.0f);
  }
  active_audition_notes_.clear();

  ++audition_step_index_;
  if (ks && audition_step_index_ < static_cast<int>(audition_steps_.size())) {
    active_audition_notes_ = audition_steps_[static_cast<size_t>(audition_step_index_)];
    for (int n : active_audition_notes_)
      ks->noteOn(1, n, 0.80f);
    updateAuditionButtons();
  }
  else {
    stopPresetAudition();
  }
}

void PresetBrowser::loadPresetInfo() {
  SynthGuiInterface* parent = findParentComponentOfClass<SynthGuiInterface>();
  if (parent == nullptr)
    return;

  Colour regular_text = findColour(Skin::kBodyText, true);
  Colour label_text = findColour(Skin::kLabelText, true);
  Colour tertiary_text = findColour(Skin::kTertiaryText, true);

  String preset = NovaType::ascii(LoadSave::stripStarPrefix(parent->getSynth()->getPresetName()));
  if (preset.isEmpty()) {
    preset_text_->setText("Preset name");
    preset_text_->setColor(tertiary_text);
  }
  else {
    preset_text_->setText(preset);
    preset_text_->setColor(regular_text);
  }

  String author = NovaType::ascii(parent->getSynth()->getAuthor());
  if (author.isEmpty()) {
    author_text_->setText("NOVA Vault");
    author_text_->setColor(tertiary_text);
  }
  else {
    author_text_->setText(author);
    author_text_->setColor(label_text);
  }

  refreshCommentsDisplay();
}

void PresetBrowser::setPresetInfo(File& preset) {
  if (preset.exists()) {
    try {
      json parsed_json_state = json::parse(preset.loadFileAsString().toStdString(), nullptr, false);
      author_ = LoadSave::getAuthorFromFile(preset);
      license_ = LoadSave::getLicense(parsed_json_state);
    }
    catch (const json::exception& e) {
    }
  }
}

void PresetBrowser::addListener(Listener* listener) {
  listeners_.push_back(listener);
}

void PresetBrowser::setSaveSection(SaveSection* save_section) {
  save_section_ = save_section;
  save_section_->addSaveListener(this);
}

void PresetBrowser::setDeleteSection(DeleteSection* delete_section) {
  delete_section_ = delete_section;
  delete_section_->addDeleteListener(this);
}

void PresetBrowser::newSelection(File selection) {
  if (selection.exists() && selection.isDirectory())
    preset_list_->setCurrentFolder(selection);
}

void PresetBrowser::allSelected() {
  Array<File> presets;
  LoadSave::getAllPresets(presets);
  preset_list_->setPresets(presets);
}

void PresetBrowser::favoritesSelected() {
  Array<File> presets;
  LoadSave::getAllPresets(presets);

  Array<File> favorites;
  std::set<std::string> favorite_lookup = LoadSave::getFavorites();

  for (const File& file : presets) {
    if (favorite_lookup.count(file.getFullPathName().toStdString()))
      favorites.add(file);
  }
  preset_list_->setPresets(favorites);
}
