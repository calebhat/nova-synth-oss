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

#include "synth_section.h"

class PresetSelector : public SynthSection {
  public:
    static constexpr float kDefaultFontHeightRatio = 0.52f;

    class Listener {
      public:
        virtual ~Listener() { }

        virtual void prevClicked() = 0;
        virtual void nextClicked() = 0;
        virtual void textMouseUp(const MouseEvent& e) { }
        virtual void textMouseDown(const MouseEvent& e) { }
    };

    PresetSelector();
    ~PresetSelector();

    void paintBackground(Graphics& g) override;
    void renderOpenGlComponents(OpenGlWrapper& open_gl, bool animate) override;
    void resized() override;
    void mouseDown(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void buttonClicked(Button* clicked_button) override;
    void mouseEnter(const MouseEvent& e) override { hover_ = true; }
    void mouseExit(const MouseEvent& e) override { hover_ = false; }

    void setText(String text);
    void setText(String left, String center, String right);
    String getText() { return two_tone_ ? raw_text_ : text_->getText(); }
    void setFontRatio(float ratio) { font_height_ratio_ = ratio; }
    void setRoundAmount(float round_amount) { round_amount_ = round_amount; }
    // NOVA 2.0 header mode: "Reference - Patch" drawn two-tone (muted prefix, bright patch name)
    // with prefix-first truncation and zero glyph squash (NovaType::fitTitle).
    void setTwoTone(bool two_tone);
    // Select-input default: hide < > arrow-cyclers and render full-width Select with chevron.
    void setShowArrows(bool show_arrows);

    void addListener(Listener* listener) { listeners_.push_back(listener); }

    void clickPrev();
    void clickNext();
    void setTextComponent(bool text_component) { text_component_ = text_component; }

  private:
    void textMouseDown(const MouseEvent& e);
    void textMouseUp(const MouseEvent& e);
    void layoutTwoTone();
    Rectangle<int> getTextArea() const;

    std::vector<Listener*> listeners_;

    float font_height_ratio_;
    float round_amount_;
    bool hover_;
    float hover_amount_ = 0.0f;
    bool down_ = false;
    bool text_component_;
    bool two_tone_ = false;
    bool show_arrows_ = false;
    String raw_text_;

    OpenGlQuad hover_quad_;
    std::unique_ptr<PlainTextComponent> text_;
    std::unique_ptr<PlainTextComponent> prefix_text_;
    std::unique_ptr<OpenGlShapeButton> prev_preset_;
    std::unique_ptr<OpenGlShapeButton> next_preset_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PresetSelector)
};

