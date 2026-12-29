/* Copyright 2026 NOVA Synth (GPLv3)
 *
 * CollapsedModulePill: the 30px "[+ OSC 3]" / "[+ SAMPLE CHOPPER]" / "[+ FILTER 2]" dock pill used by
 * SynthesisInterface's progressive-disclosure dock row (Campaign 08, 01-opus S9.1.2).
 *
 * The pill itself is a transparent hit-test Component. Its visuals are painted ONCE into the static
 * OpenGlBackground image by the owner (CollapsedModulePill::paintPill), so pills cost 0 per frame.
 * Hover feedback is a single shared OpenGlQuad wash owned by the owner (no background re-bake on hover).
 *
 * Hit zones:  [ + |  LABEL ............ summary ]
 *               ^ enable zone (x < height): turns the module on and expands it
 *                   ^ label zone: Peek (expand dimmed, stays off)
 *
 * All drawn strings are printable 7-bit ASCII; the "+" is a vector path.
 */

#pragma once

#include "JuceHeader.h"
#include "nova_type.h"

class CollapsedModulePill : public Component {
  public:
    class Listener {
      public:
        virtual ~Listener() { }
        virtual void pillEnableClicked(CollapsedModulePill* pill) = 0;
        virtual void pillPeekClicked(CollapsedModulePill* pill) = 0;
        virtual void pillHoverChanged(CollapsedModulePill* pill, bool hovering) { }
    };

    CollapsedModulePill(int module_index, const String& label) :
        Component("pill_" + String(module_index)), module_index_(module_index), label_(NovaType::ascii(label)) {
      setRepaintsOnMouseActivity(false);
      setMouseCursor(MouseCursor::PointingHandCursor);
    }

    int getModuleIndex() const { return module_index_; }
    const String& getLabel() const { return label_; }
    const String& getSummary() const { return summary_; }
    void setSummary(const String& summary) { summary_ = NovaType::ascii(summary).trim(); }
    bool isHovering() const { return hovering_; }
    void setListener(Listener* listener) { listener_ = listener; }

    bool isInEnableZone(Point<int> position) const { return position.x < getHeight(); }

    void paint(Graphics& g) override { }

    void mouseEnter(const MouseEvent& e) override { setHovering(true); }
    void mouseExit(const MouseEvent& e) override { setHovering(false); }

    void mouseUp(const MouseEvent& e) override {
      if (listener_ == nullptr || e.mods.isPopupMenu() || !getLocalBounds().contains(e.getPosition()))
        return;
      if (isInEnableZone(e.getPosition()))
        listener_->pillEnableClicked(this);
      else
        listener_->pillPeekClicked(this);
    }

    struct Style {
      Colour fill;          // T2 card (kBody)
      Colour hairline;      // kCardTopHighlight
      Colour plus;          // UI accent
      Colour label;         // kBodyText
      Colour summary;       // kTertiaryText
      float size_ratio = 1.0f;
    };

    // Paints a pill into the static background. `bounds` is in the owner's coordinate space.
    static void paintPill(Graphics& g, Rectangle<int> bounds, const String& label, const String& summary,
                          const Style& style) {
      if (bounds.getWidth() <= 0 || bounds.getHeight() <= 0)
        return;

      Rectangle<float> b = bounds.toFloat();
      float radius = b.getHeight() * 0.5f;
      g.setColour(style.fill);
      g.fillRoundedRectangle(b, radius);

      if (!style.hairline.isTransparent() && b.getWidth() > 2.0f * radius) {
        g.setColour(style.hairline);
        g.fillRect(b.getX() + radius, b.getY(), b.getWidth() - 2.0f * radius, 1.0f);
      }

      // Vector "+" centred in the leading square zone.
      float zone = b.getHeight();
      float cx = b.getX() + zone * 0.5f + 2.0f * style.size_ratio;
      float cy = b.getCentreY();
      float arm = std::max(3.0f, 5.0f * style.size_ratio);
      float thickness = std::max(1.0f, 1.5f * style.size_ratio);
      g.setColour(style.plus.withMultipliedAlpha(0.85f));
      g.fillRect(cx - arm, cy - thickness * 0.5f, 2.0f * arm, thickness);
      g.fillRect(cx - thickness * 0.5f, cy - arm, thickness, 2.0f * arm);

      float text_x = b.getX() + zone + 2.0f * style.size_ratio;
      float right_pad = radius;
      float text_w = b.getRight() - right_pad - text_x;
      if (text_w <= 4.0f)
        return;

      Font label_font = NovaType::paramLabel(10.0f * style.size_ratio);
      float label_w = std::min(text_w, label_font.getStringWidthFloat(label) + 2.0f);
      g.setColour(style.label);
      g.setFont(label_font);
      g.drawText(label, Rectangle<float>(text_x, b.getY(), label_w, b.getHeight()), Justification::centredLeft, false);

      float summary_x = text_x + label_w + 8.0f * style.size_ratio;
      float summary_w = b.getRight() - right_pad - summary_x;
      if (summary.isNotEmpty() && summary_w > 24.0f * style.size_ratio) {
        Font summary_font = NovaType::paramLabel(9.5f * style.size_ratio);
        String fitted = NovaType::truncateRightAscii(summary, summary_font, summary_w);
        g.setColour(style.summary);
        g.setFont(summary_font);
        g.drawText(fitted, Rectangle<float>(summary_x, b.getY(), summary_w, b.getHeight()),
                   Justification::centredRight, false);
      }
    }

  private:
    void setHovering(bool hovering) {
      if (hovering_ == hovering)
        return;
      hovering_ = hovering;
      if (listener_)
        listener_->pillHoverChanged(this, hovering_);
    }

    int module_index_;
    String label_;
    String summary_;
    bool hovering_ = false;
    Listener* listener_ = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CollapsedModulePill)
};
