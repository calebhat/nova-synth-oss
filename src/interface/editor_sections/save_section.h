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

#pragma once

#include "JuceHeader.h"

#include "load_save.h"
#include "open_gl_multi_quad.h"
#include "overlay.h"
#include "synth_constants.h"
#include "json/json.h"

using json = nlohmann::json;

// NOVA 2.0: Apple-style stacked save sheet (560 x 536). Labels sit above borderless T3 wells,
// STYLE and SECTION are pill radios, and the action row is right-aligned.
class SaveSection : public Overlay, public TextEditor::Listener, public FocusChangeListener {
  public:
    static constexpr int kSaveWidth = 560;
    static constexpr int kSavePresetHeight = 536;
    static constexpr int kStylePaddingX = 6;
    static constexpr int kStylePaddingY = 6;
    static constexpr int kStyleButtonHeight = 28;
    static constexpr int kOverwriteWidth = 340;
    static constexpr int kOverwriteHeight = 160;
    static constexpr int kTextEditorHeight = 34;
    static constexpr int kLabelHeight = 12;
    static constexpr int kButtonHeight = 32;
    static constexpr int kAddFolderHeight = 20;
    static constexpr int kDivision = 0;
    static constexpr int kPaddingX = 24;
    static constexpr int kPaddingY = 14;
    static constexpr int kExtraTopPadding = 10;

    // Sheet geometry (unscaled, multiplied by size_ratio_).
    static constexpr int kTitleTop = 24;
    static constexpr int kTitleHeight = 20;
    static constexpr int kTitleGap = 16;
    static constexpr int kLabelGap = 4;
    static constexpr int kButtonRowGap = 20;
    static constexpr int kBottomPadding = 24;
    static constexpr int kButtonGap = 8;
    static constexpr int kCancelWidth = 96;
    static constexpr int kSaveAsNewWidth = 120;
    static constexpr int kUpdateWidth = 132;
    static constexpr int kSheetRounding = 14;
    static constexpr int kWellRounding = 8;
    static constexpr int kFocusRingOffset = 2;
    static constexpr float kFocusRingThickness = 1.5f;
    static constexpr float kTitleFontSize = 16.0f;
    static constexpr float kLabelFontSize = 10.5f;
    static constexpr float kPillFontSize = 11.5f;
    static constexpr float kCommentsFontSize = 13.0f;
    static constexpr float kEditorFontMult = 0.42f;

    static constexpr int kNumSections = 5;

    class Listener {
      public:
        virtual ~Listener() = default;

        virtual void save(File preset) = 0;
    };

    SaveSection(String name);
    virtual ~SaveSection();
    void resized() override;
    void setVisible(bool should_be_visible) override;

    void setSaveBounds();
    void setOverwriteBounds();
    void setTextColors(OpenGlTextEditor* editor, String empty_string);

    void textEditorReturnKeyPressed(TextEditor& editor) override;
    void textEditorEscapeKeyPressed(TextEditor& editor) override;
    void buttonClicked(Button* clicked_button) override;
    void mouseUp(const MouseEvent& e) override;
    void globalFocusChanged(Component* focused_component) override;
    void setFileType(const String& type) { file_type_ = type; repaint(); }
    void setFileExtension(const String& extension) { file_extension_ = extension; }
    void setDirectory(const File& directory) { file_directory_ = directory; }
    void setFileData(const json& data) { file_data_ = data; }
    void setIsPreset(bool preset) {
      saving_preset_ = preset;

      if (preset) {
#if NOVA_FX_PLUGIN
        setFileExtension(vital::kFxPresetExtension);
#else
        setFileExtension(vital::kPresetExtension);
#endif
        setFileType("Preset");
        setDirectory(LoadSave::getUserPresetDirectory());
      }
    }

    Rectangle<int> getSaveRect();
    Rectangle<int> getOverwriteRect();

    void addSaveListener(Listener* listener) { listeners_.push_back(listener); }

  private:
    enum ActionButtonKind {
      kGhostAction,
      kSecondaryAction,
      kPrimaryAction
    };

    void save(bool force_update = false);
    void commitPresetSave(const File& target_file, const String& clean_display_name, bool preserve_star_prefix);

    void styleActionButton(OpenGlToggleButton* button, ActionButtonKind kind);
    void stylePillButton(OpenGlToggleButton* button);
    void styleLabel(PlainTextComponent* label);
    void setSheetBounds(Rectangle<int> sheet_rect);
    void selectSection(const String& section);
    void updateSelectionQuads();
    void updateFocusRing();

    bool overwrite_;
    bool saving_preset_;

    String file_type_;
    String file_extension_;
    File file_directory_;
    File existing_preset_file_;
    File pending_save_file_;
    String original_clean_name_;
    bool original_had_star_ = false;
    json file_data_;

    OpenGlQuad body_;
    OpenGlQuad border_;
    OpenGlQuad name_well_;
    OpenGlQuad author_well_;
    OpenGlQuad comments_well_;
    OpenGlQuad style_selection_;
    OpenGlQuad section_selection_;
    OpenGlQuad focus_ring_;

    std::unique_ptr<OpenGlTextEditor> name_;
    std::unique_ptr<OpenGlTextEditor> author_;
    std::unique_ptr<OpenGlTextEditor> comments_;

    std::unique_ptr<OpenGlToggleButton> save_button_;
    std::unique_ptr<OpenGlToggleButton> update_button_;
    std::unique_ptr<OpenGlToggleButton> overwrite_button_;
    std::unique_ptr<OpenGlToggleButton> cancel_button_;

    std::unique_ptr<OpenGlToggleButton> style_buttons_[LoadSave::kNumPresetStyles];
    std::unique_ptr<OpenGlToggleButton> section_buttons_[kNumSections];

    std::unique_ptr<PlainTextComponent> title_text_;
    std::unique_ptr<PlainTextComponent> preset_text_;
    std::unique_ptr<PlainTextComponent> author_text_;
    std::unique_ptr<PlainTextComponent> style_text_;
    std::unique_ptr<PlainTextComponent> section_text_;
    std::unique_ptr<PlainTextComponent> comments_text_;
    std::unique_ptr<PlainTextComponent> overwrite_text_;

    std::vector<Listener*> listeners_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SaveSection)
};

