/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth 2.0 (GPLv3): Semantic Modulator Source Rail / Tray.
 */

#include "modulation_button.h"

#include "default_look_and_feel.h"
#include "fonts.h"
#include "modulation_label_formatter.h"
#include "modulation_matrix.h"
#include "modulation_palette.h"
#include "nova_type.h"
#include "skin.h"
#include "synth_gui_interface.h"
#include "synth_section.h"

#include <algorithm>
#include <cmath>

ModulationButton::ModulationButton(String name)
    : PlainShapeComponent(std::move(name)),
      parent_(nullptr),
      mouse_state_(kNone),
      selected_(false),
      connect_right_(false),
      draw_border_(false),
      active_modulation_(false),
      map_armed_(false),
      map_hovered_(false),
      external_map_button_(false),
      connection_count_(0),
      font_size_(11.0f),
      show_drag_drop_(false),
      drag_drop_alpha_(0.0f) {
  setWantsKeyboardFocus(true);
  setShape(Paths::dragDropArrows());
  setComponent(&drag_drop_area_);
  setActive(false);
  setUseAlpha(true);
  setInterceptsMouseClicks(true, false);
  addAndMakeVisible(drag_drop_area_);
  drag_drop_area_.setInterceptsMouseClicks(false, false);
  setColor(Colours::transparentWhite);
}

ModulationButton::~ModulationButton() {
  if (parent_)
    parent_->getSynth()->forceShowModulation(getName().toStdString(), false);
}

bool ModulationButton::hasAnyModulation() {
  if (parent_)
    return parent_->getSynth()->isSourceConnected(getName().toStdString());
  return false;
}

void ModulationButton::setMapArmed(bool armed) {
  if (map_armed_ == armed)
    return;
  map_armed_ = armed;
  repaintBackground();
}

void ModulationButton::setConnectionCount(int count, bool repaint_bg) {
  if (connection_count_ == count)
    return;
  bool zero_edge = (connection_count_ == 0) != (count == 0);
  connection_count_ = count;
  if (repaint_bg || zero_edge)
    repaintBackground();
}

namespace mod_btn_detail {
  inline float getButtonSizeRatio(const Component* comp) {
    if (const auto* sec = comp->findParentComponentOfClass<SynthSection>())
      return std::max(0.52f, sec->getSizeRatio());
    return 1.0f;
  }
} // namespace mod_btn_detail

bool ModulationButton::isCompactMpePill() const {
  if (isHorizontalTray() || getHeight() <= 0)
    return false;
  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  return getHeight() <= static_cast<int>(std::round(28.0f * ratio));
}

int ModulationButton::getMaxVisibleChips() const {
  if (isCompactMpePill())
    return 0;

  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  if (isHorizontalTray()) {
    int h = getHeight();
    return (h >= std::max(30, static_cast<int>(std::round(34.0f * ratio)))) ? 2 : 1;
  }

  // Vertical tab rail (e.g. 76px wide ENV/LFO/RND or Wheel tile)
  int avail_h = std::max(0, getHeight() - static_cast<int>(std::round(21.0f * ratio)));
  if (avail_h >= static_cast<int>(std::round(58.0f * ratio)))
    return 3;
  if (avail_h >= static_cast<int>(std::round(36.0f * ratio)))
    return 2;
  return (avail_h >= static_cast<int>(std::round(16.0f * ratio))) ? 1 : 0;
}

int ModulationButton::getMaxInlineModulations() const {
  return std::max(1, getMaxVisibleChips());
}

Rectangle<int> ModulationButton::getMapButtonBounds() const {
  if (external_map_button_ || isCompactMpePill())
    return Rectangle<int>();

  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  if (isHorizontalTray()) {
    int w = getWidth();
    int h = getHeight();
    if (connection_count_ == 0) {
      int btn_w = std::clamp(w / 3, static_cast<int>(std::round(28.0f * ratio)),
                             static_cast<int>(std::round(38.0f * ratio)));
      int btn_h = std::clamp(h - static_cast<int>(std::round(14.0f * ratio)),
                             static_cast<int>(std::round(14.0f * ratio)),
                             static_cast<int>(std::round(19.0f * ratio)));
      return Rectangle<int>(w - btn_w - static_cast<int>(std::round(4.0f * ratio)), (h - btn_h) / 2, btn_w, btn_h);
    }
    int btn_w = static_cast<int>(std::round(18.0f * ratio));
    int btn_h = std::min(static_cast<int>(std::round(17.0f * ratio)),
                         std::max(static_cast<int>(std::round(13.0f * ratio)), h - 4));
    return Rectangle<int>(w - btn_w - 2, (h - btn_h) / 2, btn_w, btn_h);
  }

  // Vertical rail tab: compact [M] button at top-right of header row
  int btn_w = static_cast<int>(std::round(16.0f * ratio));
  int btn_h = static_cast<int>(std::round(13.0f * ratio));
  int pad = static_cast<int>(std::round(3.0f * ratio));
  return Rectangle<int>(std::max(4, getWidth() - btn_w - pad), pad, btn_w, btn_h);
}

Rectangle<int> ModulationButton::getMeterBounds() {
  if (isCompactMpePill())
    return Rectangle<int>(0, 0, 0, 0);

  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  int meter_width = std::max(3, static_cast<int>(std::round(3.0f * ratio)));
  int meter_height = std::max(4, getHeight() - 4);
  return Rectangle<int>(2, 2, meter_width, meter_height);
}

Rectangle<int> ModulationButton::getModulationAreaBounds() {
  if (isCompactMpePill())
    return getLocalBounds().reduced(2, 2);

  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  int meter_r = getMeterBounds().getRight();
  int pad = std::max(2, static_cast<int>(std::round(3.0f * ratio)));
  if (isHorizontalTray()) {
    int right_pad = (!external_map_button_ && connection_count_ > 0) ? static_cast<int>(std::round(22.0f * ratio)) : pad;
    int avail_w = std::max(16, getWidth() - meter_r - right_pad - pad);
    int avail_h = std::max(14, getHeight() - 4);
    return Rectangle<int>(meter_r + pad, 2, avail_w, avail_h);
  }

  int header_h = static_cast<int>(std::round(19.0f * ratio));
  int avail_w = std::max(16, getWidth() - meter_r - static_cast<int>(std::round(5.0f * ratio)));
  int avail_h = std::max(12, getHeight() - header_h - pad);
  return Rectangle<int>(meter_r + pad, header_h, avail_w, avail_h);
}

Rectangle<int> ModulationButton::getChipSlotBounds(int slot_index, int total_connections, bool& out_narrow) const {
  auto* self = const_cast<ModulationButton*>(this);
  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  Rectangle<int> area = self->getModulationAreaBounds();
  int max_slots = getMaxVisibleChips();
  out_narrow = (area.getWidth() < static_cast<int>(std::round(86.0f * ratio)));

  if (max_slots <= 0 || slot_index < 0)
    return Rectangle<int>();

  bool overflow = (total_connections > max_slots);
  int gap = std::max(2, static_cast<int>(std::round(2.0f * ratio)));

  if (isHorizontalTray()) {
    int rows = (total_connections == 1) ? 1 : max_slots;
    if (slot_index >= rows)
      return Rectangle<int>();

    if (rows == 1) {
      int chip_h = std::min(static_cast<int>(std::round(22.0f * ratio)), area.getHeight());
      int y = area.getY() + (area.getHeight() - chip_h) / 2;
      int chip_w = area.getWidth();
      if (overflow) {
        int ov_w = static_cast<int>(std::round(26.0f * ratio));
        chip_w = std::max(28, area.getWidth() - ov_w - gap);
        out_narrow = (chip_w < static_cast<int>(std::round(86.0f * ratio)));
      }
      return Rectangle<int>(area.getX(), y, chip_w, chip_h);
    }

    int max_chip_h = static_cast<int>(std::round(23.0f * ratio));
    int chip_h = std::clamp((area.getHeight() - gap * (rows - 1)) / rows,
                            static_cast<int>(std::round(14.0f * ratio)), max_chip_h);
    int total_h = rows * chip_h + gap * (rows - 1);
    int base_y = area.getY() + std::max(0, (area.getHeight() - total_h) / 2);
    int y = base_y + slot_index * (chip_h + gap);
    int chip_w = area.getWidth();
    if (overflow && slot_index == rows - 1) {
      int ov_w = static_cast<int>(std::round(26.0f * ratio));
      chip_w = std::max(28, area.getWidth() - ov_w - gap);
      out_narrow = (chip_w < static_cast<int>(std::round(76.0f * ratio)));
    }
    return Rectangle<int>(area.getX(), y, chip_w, chip_h);
  }

  // Vertical tab rail stack
  // When only 1 chip row fits AND there are multiple connections, reserve it cleanly for the
  // full-width "N MODS" summary pill (never draw Chip 0 and "+1" on top of each other!).
  if (overflow && max_slots <= 1)
    return Rectangle<int>();

  int visible_chips = overflow ? std::max(1, max_slots - 1) : std::min(total_connections, max_slots);
  if (slot_index >= visible_chips)
    return Rectangle<int>();

  int rows = overflow ? max_slots : visible_chips;
  int chip_h = std::clamp((area.getHeight() - gap * std::max(0, rows - 1)) / std::max(1, rows),
                          static_cast<int>(std::round(14.0f * ratio)),
                          static_cast<int>(std::round(20.0f * ratio)));
  int y = area.getY() + slot_index * (chip_h + gap);
  out_narrow = (area.getWidth() < static_cast<int>(std::round(86.0f * ratio)));
  return Rectangle<int>(area.getX(), y, area.getWidth(), chip_h);
}

Rectangle<int> ModulationButton::getOverflowPillBounds(int total_connections) const {
  auto* self = const_cast<ModulationButton*>(this);
  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  int max_slots = getMaxVisibleChips();
  if (isCompactMpePill())
    return getLocalBounds();
  if (total_connections <= max_slots)
    return Rectangle<int>();

  Rectangle<int> area = self->getModulationAreaBounds();
  int gap = std::max(2, static_cast<int>(std::round(2.0f * ratio)));

  if (isHorizontalTray()) {
    int rows = max_slots;
    if (rows == 1) {
      // Compact single-row horizontal tray (2x4 bottom macro dock):
      // span the full tray width as a clean clickable "N TARGETS" summary pill (zero truncation or overlap!).
      int chip_h = std::min(static_cast<int>(std::round(22.0f * ratio)), area.getHeight());
      int y = area.getY() + (area.getHeight() - chip_h) / 2;
      return Rectangle<int>(area.getX(), y, area.getWidth(), chip_h);
    }
    int max_chip_h = static_cast<int>(std::round(23.0f * ratio));
    int chip_h = std::clamp((area.getHeight() - gap * (rows - 1)) / rows,
                            static_cast<int>(std::round(14.0f * ratio)), max_chip_h);
    int total_h = rows * chip_h + gap * (rows - 1);
    int base_y = area.getY() + std::max(0, (area.getHeight() - total_h) / 2);
    int y = base_y + (rows - 1) * (chip_h + gap);
    int ov_w = static_cast<int>(std::round(26.0f * ratio));
    return Rectangle<int>(area.getRight() - ov_w, y, ov_w, chip_h);
  }

  int rows = max_slots;
  int chip_h = std::clamp((area.getHeight() - gap * std::max(0, rows - 1)) / std::max(1, rows),
                          static_cast<int>(std::round(14.0f * ratio)),
                          static_cast<int>(std::round(20.0f * ratio)));
  int y = area.getY() + (rows - 1) * (chip_h + gap);
  return Rectangle<int>(area.getX(), y, area.getWidth(), chip_h);
}

Rectangle<int> ModulationButton::getModulationAmountBounds(int index, int total) {
  bool narrow = false;
  return getChipSlotBounds(index, total, narrow);
}

void ModulationButton::paintBackground(Graphics& g) {
  if (getWidth() <= 0 || getHeight() <= 0)
    return;

  const std::string src_name = getName().toStdString();
  const ModFamily family = ModulationPalette::getFamilyForSource(src_name);
  const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(family);

  SynthSection* parent = findParentComponentOfClass<SynthSection>();
  float rounding = parent ? parent->findValue(Skin::kWellRounding) : 6.0f;
  if (rounding <= 0.5f)
    rounding = 6.0f;

  const int width = getWidth();
  const int height = getHeight();

  // --- Mode 1: Compact 26px Horizontal MPE Strip Pill ---
  if (isCompactMpePill()) {
    Rectangle<float> pill = getLocalBounds().toFloat().reduced(1.0f, 1.0f);
    float r = std::min(rounding, pill.getHeight() * 0.45f);
    bool hovered = (mouse_state_ == kHover || mouse_state_ == kMouseDown);
    Colour bg = (selected_ || map_armed_)
                    ? pal.primary.withAlpha(0.26f)
                    : (connection_count_ > 0 ? pal.primary.withAlpha(hovered ? 0.20f : 0.13f)
                                             : (hovered ? pal.primary.withAlpha(0.10f)
                                                        : findColour(Skin::kWellBackground, true)));
    g.setColour(bg);
    g.fillRoundedRectangle(pill, r);

    if (selected_ || map_armed_ || connection_count_ > 0 || hovered) {
      float border_a = (selected_ || map_armed_) ? 0.90f : (hovered ? 0.65f : 0.44f);
      g.setColour(pal.primary.withAlpha(border_a));
      g.drawRoundedRectangle(pill.reduced(0.5f), r, 1.0f);
    }

    // Small family dot on left (scaled smoothly across 0.60x..2.0x)
    float pr = mod_btn_detail::getButtonSizeRatio(this);
    float dot_d = std::max(3.0f, 5.0f * pr);
    float dot_pad = std::max(3.0f, 6.0f * pr);
    g.setColour(connection_count_ > 0 || selected_ ? pal.primary : pal.primary.withAlpha(0.35f));
    g.fillEllipse(pill.getX() + dot_pad, pill.getCentreY() - dot_d * 0.5f, dot_d, dot_d);

    String text = text_override_.isNotEmpty() ? text_override_ : ModulationMatrix::getUiSourceDisplayName(getName());
    text = NovaType::ascii(text);
    if (connection_count_ > 0)
      text += " " + String(connection_count_);

    float text_x = pill.getX() + dot_pad + dot_d + std::max(2.0f, 3.0f * pr);
    float text_w = std::max(8.0f, pill.getRight() - text_x - std::max(2.0f, 4.0f * pr));
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::clamp(height * 0.42f, 6.0f, 22.0f)));
    g.setColour(connection_count_ > 0 || selected_ ? Colour(0xfff2f5f9) : findColour(Skin::kLabelText, true));
    g.drawFittedText(text,
                     Rectangle<int>(static_cast<int>(text_x), static_cast<int>(pill.getY()),
                                    static_cast<int>(text_w), static_cast<int>(pill.getHeight())),
                     Justification::centredLeft, 1, 0.70f);
    return;
  }

  // --- Mode 2 & 3: Horizontal Macro Tray OR Vertical ENV/LFO/RND/Wheel Rail ---
  float adjusted_width = connect_right_ ? static_cast<float>(width * 2) : static_cast<float>(width);
  Rectangle<float> bounds(0.0f, 0.0f, adjusted_width, static_cast<float>(height));

  bool hovered = (mouse_state_ == kHover || mouse_state_ == kMouseDown || mouse_state_ == kMouseDragging);
  if (isHorizontalTray()) {
    g.setColour(findColour(Skin::kWellBackground, true));
    g.fillRoundedRectangle(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), rounding);
    if (map_armed_) {
      g.setColour(pal.primary.withAlpha(0.90f));
      g.drawRoundedRectangle(0.5f, 0.5f, width - 1.0f, height - 1.0f, rounding, 1.35f);
    }
    else {
      float border_a = hovered ? 0.58f : (connection_count_ > 0 ? 0.26f : 0.14f);
      g.setColour(pal.primary.withAlpha(border_a));
      g.drawRoundedRectangle(0.5f, 0.5f, width - 1.0f, height - 1.0f, rounding, 1.0f);
    }
  }
  else {
    Colour bg = selected_ ? findColour(Skin::kModulationButtonSelected, true)
                          : findColour(Skin::kModulationButtonUnselected, true);
    if (hovered && !selected_)
      bg = bg.interpolatedWith(pal.primary, 0.09f);
    g.setColour(bg);
    g.fillRoundedRectangle(bounds, rounding);

    // Subtle top specular accent when selected, hovered, or armed
    if (selected_ || map_armed_ || hovered) {
      g.setColour(pal.primary.withAlpha(map_armed_ ? 0.90f : (selected_ ? 0.55f : 0.34f)));
      g.fillRect(0.0f, 0.0f, static_cast<float>(width), 1.5f);
    }

    if (draw_border_) {
      g.setColour(findColour(Skin::kBorder, true));
      g.drawRoundedRectangle(bounds.reduced(0.5f), rounding, 1.0f);
    }
  }

  // Left 3px live source meter well track
  Rectangle<float> meter_bounds = getMeterBounds().toFloat();
  if (meter_bounds.getWidth() > 0.0f) {
    g.setColour(pal.primary.withAlpha(0.18f));
    g.fillRoundedRectangle(meter_bounds, 1.5f);
  }

  float ratio = mod_btn_detail::getButtonSizeRatio(this);

  // Vertical tab header text + tiny vector family icon
  if (!isHorizontalTray()) {
    Rectangle<int> map_rect = getMapButtonBounds();
    int text_left = static_cast<int>(meter_bounds.getRight()) + static_cast<int>(std::round(4.0f * ratio));
    int text_right = map_rect.isEmpty() ? (width - 4) : (map_rect.getX() - 2);

    String text = text_override_.isNotEmpty() ? text_override_ : ModulationMatrix::getUiSourceDisplayName(getName());
    text = NovaType::ascii(text);

    g.setColour(selected_ ? pal.highlight : (connection_count_ > 0 ? Colour(0xffe4e7eb) : findColour(Skin::kLabelText, true)));
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(
        std::clamp(font_size_ * (font_size_ < 11.5f ? ratio : 1.0f), 6.2f * std::max(0.8f, ratio), 22.0f)));
    g.drawFittedText(text, text_left, static_cast<int>(std::round(2.0f * ratio)),
                     std::max(8, text_right - text_left), static_cast<int>(std::round(15.0f * ratio)),
                     Justification::centredLeft, 1, 0.72f);
  }
  else if (connection_count_ == 0) {
    // Empty horizontal tray hint (strictly 7-bit ASCII)
    Rectangle<int> map_rect = getMapButtonBounds();
    int hint_left = static_cast<int>(meter_bounds.getRight()) + static_cast<int>(std::round(4.0f * ratio));
    int hint_right = map_rect.isEmpty() ? (width - 4) : (map_rect.getX() - 3);
    g.setColour(pal.primary.withAlpha(0.68f));
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::clamp(9.2f * ratio, 5.8f, 20.0f)));
    g.drawFittedText("DRAG / MAP", hint_left, 0, std::max(8, hint_right - hint_left), height,
                     Justification::centredLeft, 1, 0.72f);
  }

  // Built-in [MAP] / [M] pill button
  Rectangle<int> map_rect = getMapButtonBounds();
  if (!map_rect.isEmpty()) {
    Rectangle<float> mf = map_rect.toFloat();
    float mr = std::min(4.0f * ratio, mf.getHeight() * 0.45f);
    if (map_armed_) {
      g.setColour(pal.primary);
      g.fillRoundedRectangle(mf, mr);
      g.setColour(pal.dark_ink);
    }
    else {
      g.setColour(pal.primary.withAlpha(map_hovered_ ? 0.28f : 0.14f));
      g.fillRoundedRectangle(mf, mr);
      g.setColour(pal.primary.withAlpha(map_hovered_ ? 0.85f : 0.45f));
      g.drawRoundedRectangle(mf.reduced(0.5f), mr, 1.0f);
      g.setColour(map_hovered_ ? Colour(0xffffffff) : pal.highlight);
    }
    String map_txt = (map_rect.getWidth() >= static_cast<int>(std::round(26.0f * ratio))) ? "MAP" : "M";
    g.setFont(Fonts::instance()->proportional_regular().withPointHeight(
        std::clamp(mf.getHeight() * 0.62f, 5.5f, 20.0f)));
    g.drawText(map_txt, map_rect, Justification::centred, false);
  }
}

void ModulationButton::parentHierarchyChanged() {
  if (parent_ == nullptr) {
    parent_ = findParentComponentOfClass<SynthGuiInterface>();
    setForceEnableModulationSource();
  }
}

void ModulationButton::resized() {
  static constexpr float kBorder = 0.22f;

  PlainShapeComponent::resized();
  Rectangle<float> meter_bounds = getMeterBounds().toFloat();
  int left = static_cast<int>(meter_bounds.getRight());
  int width = std::max(8, getWidth() - left);
  float ratio = mod_btn_detail::getButtonSizeRatio(this);
  int top = isHorizontalTray() ? std::max(1, static_cast<int>(std::round(2.0f * ratio)))
                               : static_cast<int>(std::round(19.0f * ratio));
  int height = std::max(8, getHeight() - top);

  float size_mult = 1.0f - 2.0f * kBorder;
  drag_drop_area_.setBounds(static_cast<int>(left + width * kBorder),
                            static_cast<int>(top + height * kBorder),
                            std::max(8, static_cast<int>(width * size_mult)),
                            std::max(8, static_cast<int>(height * size_mult)));
}

void ModulationButton::render(OpenGlWrapper& open_gl, bool animate) {
  static constexpr float kDeltaAlpha = 0.16f;

  float target = 0.0f;
  if (show_drag_drop_ && connection_count_ == 0 && !isCompactMpePill()) {
    target = 0.45f;
    if (mouse_state_ == kMouseDown || mouse_state_ == kMouseDragging)
      target = 0.85f;
  }

  if (drag_drop_alpha_ < target)
    drag_drop_alpha_ = std::min(drag_drop_alpha_ + kDeltaAlpha, target);
  else
    drag_drop_alpha_ = std::max(drag_drop_alpha_ - kDeltaAlpha, target);

  if (drag_drop_alpha_ <= 0.0f) {
    drag_drop_alpha_ = 0.0f;
    setActive(false);
  }

  setColor(drag_drop_color_.withMultipliedAlpha(drag_drop_alpha_));
  PlainShapeComponent::render(open_gl, animate);
}

void ModulationButton::mouseDown(const MouseEvent& e) {
  if (e.mods.isPopupMenu()) {
    if (parent_ == nullptr)
      return;

    std::vector<vital::ModulationConnection*> connections =
        parent_->getSynth()->getSourceConnections(getName().toStdString());

    mouse_state_ = kNone;

    PopupItems options;
    options.addItem(kToggleMapMode, map_armed_ ? "Exit Mod Map Mode" : "Arm Mod Map Mode [MAP]");

    if (!connections.empty()) {
      options.addItem(-1, "");
      for (int i = 0; i < static_cast<int>(connections.size()); ++i) {
        FormattedChipLabel lbl = ModulationLabelFormatter::formatChipLabel(connections[i]->destination_name);
        std::string destination = ModulationLabelFormatter::formatFullParamName(connections[i]->destination_name);
        std::string page_suffix = lbl.page_tag.empty() ? "" : (" [" + lbl.page_tag + "]");
        options.addItem(kFollowListBase + i, "Follow -> " + destination + page_suffix);
      }
      options.addItem(-1, "");
      for (int i = 0; i < static_cast<int>(connections.size()); ++i) {
        std::string destination = ModulationLabelFormatter::formatFullParamName(connections[i]->destination_name);
        options.addItem(kModulationList + i, "Disconnect from " + destination);
      }
      if (connections.size() > 1)
        options.addItem(kDisconnect, "Disconnect all");
    }

    SynthSection* parent = findParentComponentOfClass<SynthSection>();
    if (parent) {
      std::vector<std::string> dest_names;
      dest_names.reserve(connections.size());
      for (vital::ModulationConnection* c : connections)
        dest_names.push_back(c->destination_name);

      parent->showPopupSelector(this, e.getPosition(), options, [this, dest_names](int selection) {
        if (selection == kToggleMapMode) {
          for (Listener* listener : listeners_)
            listener->modulationMapToggled(this);
        }
        else if (selection >= kFollowListBase && selection < kModulationList) {
          int idx = selection - kFollowListBase;
          if (idx >= 0 && idx < static_cast<int>(dest_names.size())) {
            for (Listener* listener : listeners_)
              listener->modulationJumpRequested(this, dest_names[idx]);
          }
        }
        else {
          disconnectIndex(selection);
        }
      });
    }
    return;
  }

  // Clicking the built-in [MAP] / [M] button toggles Click-to-Arm Mod Map Mode directly
  Rectangle<int> map_rect = getMapButtonBounds();
  if (!map_rect.isEmpty() && map_rect.expanded(2, 2).contains(e.getPosition())) {
    mouse_state_ = kNone;
    for (Listener* listener : listeners_)
      listener->modulationMapToggled(this);
    return;
  }

  setActiveModulation(true);
  mouse_state_ = kMouseDown;

  for (Listener* listener : listeners_)
    listener->modulationSelected(this);
}

void ModulationButton::mouseDrag(const MouseEvent& e) {
  if (e.mods.isRightButtonDown())
    return;

  if (!getLocalBounds().contains(e.getPosition()) && mouse_state_ != kDraggingOut) {
    for (Listener* listener : listeners_)
      listener->startModulationMap(this, e);
    mouse_state_ = kDraggingOut;
    setMouseCursor(MouseCursor::DraggingHandCursor);
  }

  if (mouse_state_ == kDraggingOut) {
    for (Listener* listener : listeners_)
      listener->modulationDragged(e);
  }
  else if (mouse_state_ != kMouseDragging)
    mouse_state_ = kMouseDragging;
}

void ModulationButton::mouseUp(const MouseEvent& e) {
  if (!e.mods.isRightButtonDown() && mouse_state_ == kDraggingOut) {
    for (Listener* listener : listeners_)
      listener->endModulationMap();
  }
  else if (!e.mods.isRightButtonDown() && mouse_state_ != kNone) {
    for (Listener* listener : listeners_)
      listener->modulationClicked(this);
  }
  setMouseCursor(MouseCursor::ParentCursor);

  mouse_state_ = kHover;
}

void ModulationButton::mouseMove(const MouseEvent& e) {
  Rectangle<int> map_rect = getMapButtonBounds();
  bool over_map = !map_rect.isEmpty() && map_rect.expanded(2, 2).contains(e.getPosition());
  if (over_map != map_hovered_) {
    map_hovered_ = over_map;
    repaintBackground();
  }
}

void ModulationButton::mouseEnter(const MouseEvent& e) {
  mouse_state_ = kHover;
  const ModFamilyPalette& pal = ModulationPalette::getPaletteForSource(getName().toStdString());
  drag_drop_color_ = pal.primary;
  show_drag_drop_ = (parent_ != nullptr) &&
                    parent_->getSynth()->getSourceConnections(getName().toStdString()).empty() &&
                    !isCompactMpePill();
  setActive(show_drag_drop_);
  redrawImage(true);

  mouseMove(e);
  repaintBackground();
  for (Listener* listener : listeners_)
    listener->modulationHoverStarted(this);
}

void ModulationButton::mouseExit(const MouseEvent& e) {
  (void)e;
  mouse_state_ = kNone;
  show_drag_drop_ = false;
  map_hovered_ = false;
  repaintBackground();
  for (Listener* listener : listeners_)
    listener->modulationHoverEnded(this);
}

void ModulationButton::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) {
  for (Listener* listener : listeners_)
    listener->modulationWheelMoved(e, wheel);
}

void ModulationButton::focusLost(FocusChangeType cause) {
  (void)cause;
  for (Listener* listener : listeners_)
    listener->modulationLostFocus(this);
}

void ModulationButton::addListener(Listener* listener) {
  listeners_.push_back(listener);
}

void ModulationButton::disconnectIndex(int index) {
  if (parent_ == nullptr)
    return;

  std::vector<vital::ModulationConnection*> connections =
      parent_->getSynth()->getSourceConnections(getName().toStdString());

  if (index == kDisconnect) {
    for (vital::ModulationConnection* connection : connections)
      disconnectModulation(connection);
  }
  else if (index >= kModulationList) {
    int connection_index = index - kModulationList;
    if (connection_index >= 0 && connection_index < static_cast<int>(connections.size()))
      disconnectModulation(connections[connection_index]);
  }
}

void ModulationButton::select(bool select) {
  selected_ = select;
  setForceEnableModulationSource();
}

void ModulationButton::setActiveModulation(bool active) {
  active_modulation_ = active;
  setForceEnableModulationSource();
}

void ModulationButton::setForceEnableModulationSource() {
  if (parent_)
    parent_->getSynth()->forceShowModulation(getName().toStdString(), active_modulation_);
}

void ModulationButton::disconnectModulation(vital::ModulationConnection* connection) {
  int modulations_left = parent_->getSynth()->getNumModulations(connection->destination_name);

  for (Listener* listener : listeners_) {
    listener->modulationDisconnected(connection, modulations_left <= 1);
    listener->modulationConnectionChanged();
  }

  parent_->disconnectModulation(connection);

  if (modulations_left <= 1) {
    for (Listener* listener : listeners_)
      listener->modulationCleared();
  }
}
