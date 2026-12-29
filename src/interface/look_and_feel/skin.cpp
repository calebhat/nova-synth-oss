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

#include "skin.h"
#include "default_look_and_feel.h"
#include "full_interface.h"
#include "synth_constants.h"
#include "synth_section.h"
#include "wavetable_3d.h"

namespace {
  const std::string kOverrideNames[Skin::kNumSectionOverrides] = {
    "All",
    "Logo",
    "Header",
    "Overlays",
    "Oscillator",
    "Sample",
    "Sub",
    "Filter",
    "Envelope",
    "Lfo",
    "RandomLfo",
    "Voice",
    "Macro",
    "Keyboard",
    "All Effects",
    "Chorus",
    "Compressor",
    "Delay",
    "Distortion",
    "Equalizer",
    "Effects Filter",
    "Flanger",
    "Phaser",
    "Reverb",
    "Modulation Drag Drop",
    "Modulation Matrix",
    "Preset Browser",
    "Popup Browser",
    "Advanced",
    "Wavetable Editor",
  };

  const std::string kValueNames[Skin::kNumSkinValueIds] = {
    "Body Rounding",
    "Label Height",
    "Label Background Height",
    "Label Rounding",
    "Label Offset",
    "Text Component Label Offset",
    "Rotary Option X Offset",
    "Rotary Option Y Offset",
    "Rotary Option Width",
    "Title Width",
    "Padding",
    "Large Padding",
    "Slider Width",
    "Text Component Height",
    "Text Component Offset",
    "Text Component Font Size",
    "Text Button Height",
    "Button Font Size",
    "Knob Arc Size",
    "Knob Arc Thickness",
    "Knob Body Size",
    "Knob Handle Length",
    "Knob Mod Amount Arc Size",
    "Knob Mod Amount Arc Thickness",
    "Knob Mod Meter Arc Size",
    "Knob Mod Meter Arc Thickness",
    "Knob Offset",
    "Knob Section Height",
    "Knob Shadow Width",
    "Knob Shadow Offset",
    "Modulation Button Width",
    "Modulation Font Size",
    "Widget Margin",
    "Widget Rounded Corner",
    "Widget Line Width",
    "Widget Line Boost",
    "Widget Fill Center",
    "Widget Fill Fade",
    "Widget Fill Boost",
    "Wavetable Horizontal Angle",
    "Wavetable Vertical Angle",
    "Wavetable Draw Width",
    "Wavetable Draw Height",
    "Wavetable Y Offset",
    "Zone Rounding",
    "Zone Padding",
    "Well Rounding",
    "Header Height",
    "Pill Height",
    "MPE Strip Height",
    "Console Height",
    "Keyboard Ribbon Height",
    "Keyboard Expanded Height",
  };

  const std::string kColorNames[Skin::kNumColors] = {
    "Background",
    "Body",
    "Body Heading Background",
    "Heading Text",
    "Preset Text",
    "Body Text",
    "Border",
    "Label Background",
    "Label Connection",
    "Power Button On",
    "Power Button Off",

    "Overlay Screen",
    "Lighten Screen",
    "Shadow",
    "Popup Selector Background",
    "Popup Background",
    "Popup Border",

    "Text Component Background",
    "Text Component Text",

    "Rotary Arc",
    "Rotary Arc Disabled",
    "Rotary Arc Unselected",
    "Rotary Arc Unselected Disabled",
    "Rotary Hand",
    "Rotary Body",
    "Rotary Body Border",

    "Linear Slider",
    "Linear Slider Disabled",
    "Linear Slider Unselected",
    "Linear Slider Thumb",
    "Linear Slider Thumb Disabled",

    "Widget Center Line",
    "Widget Primary 1",
    "Widget Primary 2",
    "Widget Primary Disabled",
    "Widget Secondary 1",
    "Widget Secondary 2",
    "Widget Secondary Disabled",
    "Widget Accent 1",
    "Widget Accent 2",
    "Widget Background",

    "Modulation Meter",
    "Modulation Meter Left",
    "Modulation Meter Right",
    "Modulation Meter Control",
    "Modulation Button Selected",
    "Modulation Button Dragging",
    "Modulation Button Unselected",

    "Icon Selector Icon",

    "Icon Button Off",
    "Icon Button Off Hover",
    "Icon Button Off Pressed",
    "Icon Button On",
    "Icon Button On Hover",
    "Icon Button On Pressed",

    "UI Button",
    "UI Button Text",
    "UI Button Hover",
    "UI Button Press",
    "UI Action Button",
    "UI Action Button Hover",
    "UI Action Button Press",

    "Text Editor Background",
    "Text Editor Border",
    "Text Editor Caret",
    "Text Editor Selection",

    "Zone Background",
    "Card Top Highlight",
    "Well Background",
    "Well Shadow",
    "Well Highlight",
    "Label Text",
    "Tertiary Text",
    "Accent Soft"
  };

  float defaultFallbackValue(Skin::ValueId value_id) {
    switch (value_id) {
      case Skin::kZoneRounding:           return 14.0f;
      case Skin::kZonePadding:            return 8.0f;
      case Skin::kWellRounding:           return 8.0f;
      case Skin::kHeaderHeight:           return 52.0f;
      case Skin::kPillHeight:             return 30.0f;
      case Skin::kMpeStripHeight:         return 26.0f;
      case Skin::kConsoleHeight:          return 120.0f;
      case Skin::kKeyboardRibbonHeight:   return 24.0f;
      case Skin::kKeyboardExpandedHeight: return 64.0f;
      default:                            return 0.0f;
    }
  }

  void initNova2Defaults(Colour* colors, float* values) {
    colors[Skin::kZoneBackground - Skin::kInitialColor] = Colour(0xff15171b);
    colors[Skin::kCardTopHighlight - Skin::kInitialColor] = Colour(0x14ffffff);
    colors[Skin::kWellBackground - Skin::kInitialColor] = Colour(0xff0a0b0d);
    colors[Skin::kWellShadow - Skin::kInitialColor] = Colour(0x8c000000);
    colors[Skin::kWellHighlight - Skin::kInitialColor] = Colour(0x09ffffff);
    colors[Skin::kLabelText - Skin::kInitialColor] = Colour(0xff8e939b);
    colors[Skin::kTertiaryText - Skin::kInitialColor] = Colour(0xff5c6169);
    colors[Skin::kAccentSoft - Skin::kInitialColor] = Colour(0x2e64d2ff);
    for (int i = 0; i < Skin::kNumSkinValueIds; ++i) {
      float fb = defaultFallbackValue(static_cast<Skin::ValueId>(i));
      if (fb > 0.0f)
        values[i] = fb;
    }
  }
} // namespace

bool Skin::shouldScaleValue(ValueId value_id) {
  return value_id != kWidgetFillFade && value_id != kWidgetFillBoost &&
         value_id != kWidgetLineBoost && value_id != kKnobHandleLength &&
         value_id != kWidgetFillCenter && value_id != kFrequencyDisplay &&
         value_id != kWavetableHorizontalAngle && value_id != kWavetableVerticalAngle;
}

Skin::Skin() {
  for (int i = 0; i < kNumSkinValueIds; ++i)
    values_[i] = 0.0f;
  initNova2Defaults(colors_, values_);

  File default_skin = LoadSave::getDefaultSkin();
  if (default_skin.exists()) {
    if (!loadFromFile(default_skin))
      loadDefaultSkin();
  }
  else
    loadDefaultSkin();

  copyValuesToLookAndFeel(DefaultLookAndFeel::instance());
}

void Skin::clearSkin() {
  for (int i = 0; i < kNumSectionOverrides; ++i)
    color_overrides_[i].clear();
  for (int i = 0; i < kNumSectionOverrides; ++i)
    value_overrides_[i].clear();
}

void Skin::loadDefaultSkin() {
  static const char* kNovaGraphiteSkin = R"NOVA_SKIN({"Accent Soft":"2e64d2ff","Background":"ff0e0f12","Body":"ff1c1f24","Body Heading Background":"ff1c1f24","Body Rounding":10.0,"Body Text":"ffc9cdd3","Border":"14ffffff","Button Font Size":10.5,"Card Top Highlight":"14ffffff","Console Height":120.0,"Header Height":52.0,"Heading Text":"ffe4e7eb","Icon Button Off":"ff6e747e","Icon Button Off Hover":"ffa8aeb8","Icon Button Off Pressed":"ff6e747e","Icon Button On":"ff64d2ff","Icon Button On Hover":"ff8ce0ff","Icon Button On Pressed":"ff40b8e8","Icon Selector Icon":"ff8e939b","Keyboard Expanded Height":64.0,"Keyboard Ribbon Height":24.0,"Knob Arc Size":30.0,"Knob Arc Thickness":2.0,"Knob Body Size":36.0,"Knob Handle Length":0.42,"Knob Mod Amount Arc Size":36.0,"Knob Mod Amount Arc Thickness":1.5,"Knob Mod Meter Arc Size":44.0,"Knob Mod Meter Arc Thickness":2.5,"Knob Offset":-5.0,"Knob Section Height":70.0,"Label Background":"00000000","Label Background Height":16.0,"Label Connection":"00000000","Label Height":9.5,"Label Offset":2.0,"Label Rounding":8.0,"Label Text":"ff8e939b","Large Padding":16.0,"Lighten Screen":"0dffffff","Linear Slider":"ff7a828f","Linear Slider Disabled":"ff454a54","Linear Slider Thumb":"fff2f3f5","Linear Slider Thumb Disabled":"ff8e939b","Linear Slider Unselected":"ff0a0b0d","MPE Strip Height":26.0,"Modulation Button Dragging":"ff2ee696","Modulation Button Selected":"ff22262c","Modulation Button Unselected":"ff15171b","Modulation Button Width":76.0,"Modulation Font Size":10.0,"Modulation Meter":"ff2ee696","Modulation Meter Control":"ff33c2ff","Modulation Meter Left":"ff2ee696","Modulation Meter Right":"ffffb340","Overlay Screen":"b30e0f12","Padding":8.0,"Pill Height":30.0,"Popup Background":"ff24272d","Popup Border":"1affffff","Popup Selector Background":"ff22262c","Power Button Off":"ff454a54","Power Button On":"ff64d2ff","Preset Text":"fff2f3f5","Rotary Arc":"ff64d2ff","Rotary Arc Disabled":"ff454a54","Rotary Arc Unselected":"ff2a2e35","Rotary Arc Unselected Disabled":"ff22252b","Rotary Body":"ff23272e","Rotary Body Border":"00000000","Rotary Hand":"fff2f3f5","Rotary Option Width":20.0,"Rotary Option X Offset":24.0,"Rotary Option Y Offset":4.0,"Shadow":"00000000","Slider Width":22.0,"Tertiary Text":"ff5c6169","Text Button Height":22.0,"Text Component Background":"ff0a0b0d","Text Component Font Size":13.0,"Text Component Height":40.0,"Text Component Label Offset":0.0,"Text Component Offset":-6.0,"Text Component Text":"fff2f3f5","Text Editor Background":"ff0a0b0d","Text Editor Border":"ff64d2ff","Text Editor Caret":"ff64d2ff","Text Editor Selection":"4064d2ff","Title Width":28.0,"UI Action Button":"ff64d2ff","UI Action Button Hover":"ff8ce0ff","UI Action Button Press":"ff40b8e8","UI Button":"ff22262c","UI Button Hover":"ff2c313a","UI Button Press":"ff1a1d22","UI Button Text":"ff06121a","Wavetable Draw Height":0.11,"Wavetable Draw Width":0.74,"Wavetable Horizontal Angle":-0.24,"Wavetable Vertical Angle":1.22,"Wavetable Y Offset":0.05,"Well Background":"ff0a0b0d","Well Highlight":"09ffffff","Well Rounding":8.0,"Well Shadow":"8c000000","Widget Accent 1":"2864d2ff","Widget Accent 2":"2833c2ff","Widget Background":"ff0a0b0d","Widget Center Line":"fff2f3f5","Widget Fill Boost":1.4,"Widget Fill Center":0.0,"Widget Fill Fade":0.5,"Widget Line Boost":1.15,"Widget Line Width":1.75,"Widget Margin":8.0,"Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Primary Disabled":"ff353a44","Widget Rounded Corner":8.0,"Widget Secondary 1":"5564d2ff","Widget Secondary 2":"5533c2ff","Widget Secondary Disabled":"22454a54","Zone Background":"ff15171b","Zone Padding":8.0,"Zone Rounding":14.0,"overrides":{"Advanced":{"Text Button Height":28.0,"Widget Line Width":1.4,"Widget Primary 2":"6464d2ff"},"All":null,"All Effects":{"Power Button Off":"ff454a54"},"Chorus":{"Power Button On":"ff64d2ff","Rotary Arc":"ff64d2ff","Widget Fill Center":-1.0,"Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff"},"Compressor":{"Power Button On":"ff2ee696","Rotary Arc":"ff2ee696","Widget Primary 1":"ff2ee696","Widget Primary 2":"fff2f3f5","Widget Secondary 1":"ff0a6a50","Widget Secondary 2":"ff083f32","Widget Secondary Disabled":"11ffffff"},"Delay":{"Power Button On":"ff64d2ff","Rotary Arc":"ff64d2ff","Widget Fill Center":-1.0,"Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Secondary 1":"5564d2ff","Widget Secondary 2":"5533c2ff"},"Distortion":{"Power Button On":"ffff5c5c","Rotary Arc":"ffff5c5c","Widget Fill Center":-1.0,"Widget Primary 1":"ffff5c5c","Widget Primary 2":"ffff9f0a","Widget Secondary 1":"55ff5c5c","Widget Secondary 2":"55ff9f0a"},"Effects Filter":{"Power Button On":"ffff9f0a","Rotary Arc":"ffff9f0a","Widget Fill Center":-1.0,"Widget Primary 1":"ffff9f0a","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"55ff9f0a","Widget Secondary 2":"5564d2ff","Widget Secondary Disabled":"ff323640"},"Envelope":{"Rotary Arc":"ff2ee696","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ff2ee696","Widget Fill Center":-1.0,"Widget Primary 1":"ff2ee696","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"362ee696","Widget Secondary 2":"3664d2ff"},"Equalizer":{"Icon Button Off":"ff5c6169","Icon Button Off Hover":"ff8e939b","Icon Button On":"ff64d2ff","Icon Button On Hover":"ff8ce0ff","Icon Button On Pressed":"ff40b8e8","Power Button On":"ff64d2ff","Rotary Arc":"ff64d2ff","Text Component Height":28.0,"Text Component Text":"fff2f3f5","Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Primary Disabled":"ff454a54","Widget Secondary 1":"3364d2ff","Widget Secondary 2":"3333c2ff","Widget Secondary Disabled":"ff323640"},"Filter":{"Body Heading Background":"0","Icon Button On":"ffff9f0a","Icon Button On Hover":"ffffbd54","Icon Button On Pressed":"ffe08600","Power Button On":"ffff9f0a","Rotary Arc":"ffff9f0a","Widget Fill Center":-1.0,"Widget Primary 1":"ffff9f0a","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"55ff9f0a","Widget Secondary 2":"5564d2ff"},"Flanger":{"Power Button On":"ffffb340","Rotary Arc":"ffffb340","Widget Fill Center":-1.0,"Widget Primary 1":"ffffb340","Widget Primary 2":"ffff9f0a","Widget Primary Disabled":"ff454a54","Widget Secondary 1":"55ffb340","Widget Secondary 2":"55ff9f0a","Widget Secondary Disabled":"ff323640"},"Header":{"Body":"ff0e0f12","Body Heading Background":"0","Popup Selector Background":"ff1c1f24","Widget Accent 1":"ffff453a","Widget Accent 2":"ffff9f0a","Widget Background":"ff0a0b0d","Widget Line Width":1.5,"Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Secondary 1":"ff30d158","Widget Secondary 2":"ff64d2ff"},"Keyboard":{"Widget Accent 1":"ff5c6169","Widget Accent 2":"26ffffff","Widget Primary 1":"ff64d2ff","Widget Rounded Corner":3.0,"Widget Secondary 1":"ff2a2e35","Widget Secondary 2":"ff121418"},"Lfo":{"Icon Button On":"ff33c2ff","Icon Button On Hover":"ff85dbff","Icon Button On Pressed":"ff18a6e6","Rotary Arc":"ff33c2ff","Text Component Background":"ff0a0b0d","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ff33c2ff","Widget Fill Center":-1.0,"Widget Primary 1":"ff33c2ff","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"3633c2ff","Widget Secondary 2":"3664d2ff"},"Logo":{"Body Heading Background":"0","Shadow":"00000000","Widget Primary 1":"ff00e5ff","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"ffe4e7eb","Widget Secondary 2":"ff30d158"},"Macro":{"Knob Offset":0.0,"Label Background":"0","Label Offset":0.0,"Rotary Arc":"ffffb340","Rotary Option Width":22.0,"Rotary Option X Offset":25.0,"Rotary Option Y Offset":24.0,"Widget Primary 1":"ffffb340"},"Modulation Drag Drop":{"Label Rounding":4.0,"Lighten Screen":"4464d2ff","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ff2ee696","Widget Primary 1":"ff2ee696","Widget Primary 2":"ff33c2ff","Widget Secondary 1":"352ee696","Widget Secondary 2":"3533c2ff"},"Modulation Matrix":{"Button Font Size":12.0,"Icon Button On":"ff2ee696","Icon Button On Hover":"ff7affc8","Icon Button On Pressed":"ff1bc77d","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ff2ee696","Widget Primary 1":"ff2ee696","Widget Primary 2":"ff33c2ff","Widget Secondary 1":"362ee696","Widget Secondary 2":"3633c2ff"},"Oscillator":{"Button Font Size":12.0,"Overlay Screen":"b30e0f12","Rotary Option Width":24.0,"Rotary Option X Offset":36.0,"Rotary Option Y Offset":1.0,"Text Button Height":26.0,"Text Component Font Size":13.0,"Text Component Height":28.0,"UI Action Button":"ff64d2ff","Wavetable Draw Width":0.79},"Overlays":{"Body":"ff24272d","Overlay Screen":"8c000000","Shadow":"00000000","Widget Accent 1":"ff30d158","Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Secondary 1":"fff2f3f5","Widget Secondary 2":"ffc9cdd3"},"Phaser":{"Power Button On":"ff64d2ff","Rotary Arc":"ff64d2ff","Widget Fill Center":-1.0,"Widget Primary 1":"ff64d2ff","Widget Primary 2":"ff33c2ff","Widget Primary Disabled":"ff454a54","Widget Secondary 1":"5564d2ff","Widget Secondary 2":"5533c2ff","Widget Secondary Disabled":"ff323640"},"Popup Browser":{"Body":"ff24272d","Border":"1affffff","Icon Button Off":"ff8e939b","Icon Button Off Hover":"fff2f3f5","UI Action Button":"ff64d2ff","UI Action Button Hover":"ff8ce0ff","UI Action Button Press":"ff40b8e8","Widget Primary 1":"ff64d2ff"},"Preset Browser":{"Button Font Size":11.5,"UI Action Button":"ff64d2ff","UI Action Button Hover":"ff8ce0ff","UI Action Button Press":"ff40b8e8","Widget Rounded Corner":8.0},"RandomLfo":{"Icon Button On":"ffc774ff","Icon Button On Hover":"ffe0abff","Icon Button On Pressed":"ffa654e0","Popup Background":"ff24272d","Rotary Arc":"ffc774ff","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ffc774ff","Widget Fill Center":-1.0,"Widget Primary 1":"ffc774ff","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"36c774ff","Widget Secondary 2":"3664d2ff"},"Reverb":{"Power Button On":"ff8e9bff","Rotary Arc":"ff8e9bff","Widget Primary 1":"ff8e9bff","Widget Primary 2":"ff64d2ff","Widget Secondary 1":"558e9bff","Widget Secondary 2":"5564d2ff"},"Sample":{"Button Font Size":12.0,"Text Button Height":26.0,"Text Component Font Size":13.0,"Text Component Height":28.0,"UI Action Button":"ff2ee696","Widget Fill Boost":2.2},"Sub":{"Text Component Font Size":12.0,"Text Component Offset":0.0,"Widget Secondary Disabled":"ff323640"},"Voice":null,"Wavetable Editor":{"Label Rounding":10.0,"Lighten Screen":"14ffffff","Popup Selector Background":"ff15171b","Text Component Offset":0.0,"UI Button":"ff22262c","UI Button Hover":"ff2c313a","UI Button Press":"ff1a1d22","UI Button Text":"ff64d2ff","Widget Accent 1":"bbffffff","Widget Accent 2":"11ffffff","Widget Center Line":"ff64d2ff","Widget Primary Disabled":"ff5c6169","Widget Secondary Disabled":"555c6169"}},"synth_version":65541})NOVA_SKIN";

  try {
    json data = json::parse(kNovaGraphiteSkin, nullptr, false);
    jsonToState(data);
  }
  catch (const json::exception& e) {
  }
}

void Skin::setComponentColors(Component* component) const {
  for (int i = 0; i < Skin::kNumColors; ++i) {
    int color_id = i + Skin::kInitialColor;
    Colour color = getColor(static_cast<Skin::ColorId>(color_id));
    component->setColour(color_id, color);
  }
}

void Skin::setComponentColors(Component* component, SectionOverride section_override, bool top_level) const {
  if (top_level) {
    setComponentColors(component);
    return;
  }

  for (int i = kInitialColor; i < kFinalColor; ++i)
    component->removeColour(i);

  for (const auto& color : color_overrides_[section_override])
    component->setColour(color.first, color.second);
}

void Skin::setComponentValues(SynthSection* component) const {
  std::map<ValueId, float> values;
  for (int i = 0; i < kNumSkinValueIds; ++i)
    values[(ValueId)i] = values_[i];

  component->setSkinValues(values);
}

void Skin::setComponentValues(SynthSection* component, SectionOverride section_override, bool top_level) const {
  if (top_level) {
    setComponentValues(component);
    return;
  }
  component->setSkinValues(value_overrides_[section_override]);
}

bool Skin::overridesColor(int section, ColorId color_id) const {
  if (section == kNone)
    return true;

  return color_overrides_[section].count(color_id) > 0;
}

bool Skin::overridesValue(int section, ValueId value_id) const {
  if (section == kNone)
    return true;

  return value_overrides_[section].count(value_id) > 0;
}

void Skin::copyValuesToLookAndFeel(LookAndFeel* look_and_feel) const {
  look_and_feel->setColour(PopupMenu::backgroundColourId, getColor(Skin::kPopupBackground));
  look_and_feel->setColour(PopupMenu::textColourId, getColor(Skin::kBodyText));
  look_and_feel->setColour(TooltipWindow::textColourId, getColor(Skin::kBodyText));

  look_and_feel->setColour(BubbleComponent::backgroundColourId, getColor(Skin::kPopupBackground));
  look_and_feel->setColour(BubbleComponent::outlineColourId, getColor(Skin::kPopupBorder));

  for (int i = kInitialColor; i < kFinalColor; ++i)
    look_and_feel->setColour(i, getColor(static_cast<Skin::ColorId>(i)));
}

Colour Skin::getColor(int section, ColorId color_id) const {
  if (section == kNone)
    return getColor(color_id);

  if (color_overrides_[section].count(color_id))
    return color_overrides_[section].at(color_id);

  return Colours::black;
}

float Skin::getValue(int section, ValueId value_id) const {
  if (value_overrides_[section].count(value_id))
    return value_overrides_[section].at(value_id);

  return getValue(value_id);
}

void Skin::addOverrideColor(int section, ColorId color_id, Colour color) {
  if (section == kNone)
    setColor(color_id, color);
  else
    color_overrides_[section][color_id] = color;
}

void Skin::removeOverrideColor(int section, ColorId color_id) {
  if (section != kNone)
    color_overrides_[section].erase(color_id);
}

void Skin::addOverrideValue(int section, ValueId value_id, float value) {
  if (section == kNone)
    setValue(value_id, value);
  else
    value_overrides_[section][value_id] = value;
}

void Skin::removeOverrideValue(int section, ValueId color_id) {
  if (section != kNone)
    value_overrides_[section].erase(color_id);
}

json Skin::stateToJson() {
  json data;
  for (int i = 0; i < kNumColors; ++i)
    data[kColorNames[i]] = colors_[i].toString().toStdString();

  for (int i = 0; i < kNumSkinValueIds; ++i)
    data[kValueNames[i]] = values_[i];

  json overrides;
  for (int override_index = 0; override_index < kNumSectionOverrides; ++override_index) {
    json override_section;
    for (const auto& color : color_overrides_[override_index]) {
      int index = color.first - Skin::kInitialColor;
      override_section[kColorNames[index]] = color.second.toString().toStdString();
    }

    for (const auto& value : value_overrides_[override_index]) {
      int index = value.first;
      override_section[kValueNames[index]] = value.second;
    }

    overrides[kOverrideNames[override_index]] = override_section;
  }

  data["overrides"] = overrides;
  data["synth_version"] = ProjectInfo::versionNumber;

  return data;
}

String Skin::stateToString() {
  return stateToJson().dump();
}

void Skin::saveToFile(File destination) {
  destination.replaceWithText(stateToString());
}

json Skin::updateJson(json data) {
  int version = 0;
  if (data.count("synth_version"))
    version = data["synth_version"];

  if (version < 0x608) {
    data["Knob Arc Size"] = data["Knob Size"];
    data["Knob Arc Thickness"] = data["Knob Thickness"];
    data["Knob Handle Length"] = data["Knob Handle Radial Amount"];
    data["Knob Mod Amount Arc Size"] = data["Knob Mod Amount Size"];
    data["Knob Mod Amount Arc Thickness"] = data["Knob Mod Amount Thickness"];
    data["Knob Mod Meter Arc Size"] = data["Knob Mod Meter Size"];
    data["Knob Mod Meter Arc Thickness"] = data["Knob Mod Meter Thickness"];
  }

  if (data.count("Widget Fill Boost") == 0)
    data["Widget Fill Boost"] = 1.6f;
  if (data.count("Widget Line Boost") == 0)
    data["Widget Line Boost"] = 1.0f;

  if (version < 0x609)
    data["Modulation Meter"] = Colours::white.toString().toStdString();

  return data;
}

void Skin::jsonToState(json data) {
  clearSkin();
  initNova2Defaults(colors_, values_);
  data = updateJson(data);

  if (data.count("overrides")) {
    json overrides = data["overrides"];
    for (int override_index = 0; override_index < kNumSectionOverrides; ++override_index) {
      std::string name = kOverrideNames[override_index];
      color_overrides_[override_index].clear();
      value_overrides_[override_index].clear();

      if (overrides.count(name) == 0)
        continue;

      json override_section = overrides[name];
      for (int i = 0; i < kNumColors; ++i) {
        if (override_section.count(kColorNames[i])) {
          ColorId color_id = static_cast<Skin::ColorId>(i + Skin::kInitialColor);

          std::string color_string = override_section[kColorNames[i]];
          color_overrides_[override_index][color_id] = Colour::fromString(color_string);
        }
      }

      for (int i = 0; i < kNumSkinValueIds; ++i) {
        if (override_section.count(kValueNames[i])) {
          Skin::ValueId value_id = static_cast<Skin::ValueId>(i);
          float value = override_section[kValueNames[i]];
          value_overrides_[override_index][value_id] = value;
        }
      }
    }
  }

  for (int i = 0; i < kNumColors; ++i) {
    if (data.count(kColorNames[i])) {
      std::string color_string = data[kColorNames[i]];
      colors_[i] = Colour::fromString(color_string);
    }
  }

  for (int i = 0; i < kNumSkinValueIds; ++i) {
    float fb = defaultFallbackValue(static_cast<ValueId>(i));
    if (data.count(kValueNames[i])) {
      float v = data[kValueNames[i]];
      values_[i] = (fb > 0.0f) ? std::max(v, 1.0f) : v;
    }
    else
      values_[i] = fb;
  }
}

bool Skin::stringToState(String skin_string) {
  try {
    json data = json::parse(skin_string.toStdString(), nullptr, false);
    jsonToState(data);
  }
  catch (const json::exception& e) {
    return false;
  }
  return true;
}

bool Skin::loadFromFile(File source) {
  return stringToState(source.loadFileAsString());
}

class SkinColorPicker : public Component, public Button::Listener, public Slider::Listener, public ChangeListener {
  public:
    static constexpr int kLoadSaveHeight = 20;
    static constexpr int kButtonHeight = 30;

    SkinColorPicker(String name, Skin* skin, FullInterface* full_interface) :
        Component(name), load_button_("Load"), save_button_("Save"),
        override_index_(0), editing_index_(0), skin_(skin), full_interface_(full_interface) {
      addAndMakeVisible(&load_button_);
      load_button_.addListener(this);
      addAndMakeVisible(&save_button_);
      save_button_.addListener(this);

      for (int i = 0; i < Skin::kNumSectionOverrides; ++i)
        addOverrideSection(i);

      addAndMakeVisible(viewport_);
      container_ = new Component("Container");
      viewport_.setViewedComponent(container_);

      for (int i = 0; i < Skin::kNumColors; ++i)
        addColor(i);

      for (int i = 0; i < Skin::kNumSkinValueIds; ++i)
        addValueSlider(i);

      setSliderValues();
      setOverride(override_index_);
    }

    void setSliderValues() {
      for (int i = 0; i < Skin::kNumSkinValueIds; ++i) {
        float value = skin_->getValue(static_cast<Skin::ValueId>(i));
        value_sliders_[i]->setValue(value, NotificationType::dontSendNotification);
      }
    }

    void addOverrideSection(int override_index) {
      override_buttons_.push_back(std::make_unique<TextButton>(kOverrideNames[override_index]));
      size_t index = override_buttons_.size() - 1;
      addAndMakeVisible(override_buttons_[index].get());
      override_buttons_[index]->addListener(this);
    }

    void addColor(int color_index) {
      color_buttons_.push_back(std::make_unique<TextButton>(kColorNames[color_index]));
      size_t index = color_buttons_.size() - 1;
      container_->addAndMakeVisible(color_buttons_[index].get());
      color_buttons_[index]->addListener(this);

      override_toggle_buttons_.push_back(std::make_unique<ToggleButton>(kColorNames[color_index] + " Override"));
      container_->addAndMakeVisible(override_toggle_buttons_[index].get());
      override_toggle_buttons_[index]->addListener(this);
      override_toggle_buttons_[index]->setColour(ToggleButton::tickColourId, Colours::black);
      override_toggle_buttons_[index]->setColour(ToggleButton::tickDisabledColourId, Colours::black);
    }

    void addValueSlider(int value_index) {
      value_sliders_.push_back(std::make_unique<Slider>(kValueNames[value_index]));
      size_t index = value_sliders_.size() - 1;
      container_->addAndMakeVisible(value_sliders_[index].get());
      value_sliders_[index]->setRange(-10000.0f, 10000.0f);
      value_sliders_[index]->setValue(0.0f);
      value_sliders_[index]->setScrollWheelEnabled(false);
      value_sliders_[index]->setSliderStyle(Slider::IncDecButtons);
      value_sliders_[index]->addListener(this);

      value_override_toggle_buttons_.push_back(std::make_unique<ToggleButton>(kValueNames[value_index] + " Override"));
      container_->addAndMakeVisible(value_override_toggle_buttons_[index].get());
      value_override_toggle_buttons_[index]->addListener(this);
      value_override_toggle_buttons_[index]->setColour(ToggleButton::tickColourId, Colours::black);
      value_override_toggle_buttons_[index]->setColour(ToggleButton::tickDisabledColourId, Colours::black);
    }

    void paint(Graphics& g) override {
      g.fillCheckerBoard(getLocalBounds().toFloat(), 20.0f, 20.0f, Colours::grey, Colours::white);

      g.setColour(Colour(0xff444444));
      int x = getWidth() / 3 + kButtonHeight;
      int text_x = 2 * getWidth() / 3;
      int y = -viewport_.getViewPositionY();
      g.fillRect(x, y, 2 * getWidth() / 3, Skin::kNumSkinValueIds * kButtonHeight);

      g.setColour(Colours::white);
      int width = getWidth() / 2;
      for (int i = 0; i < Skin::kNumSkinValueIds; ++i) {
        g.drawText(kValueNames[i], text_x, y, width, kButtonHeight, Justification::centredLeft);
        y += kButtonHeight;
      }
    }

    void resized() override {
      load_button_.setBounds(0, 0, getWidth() / 6, kLoadSaveHeight);
      save_button_.setBounds(getWidth() / 6, 0, getWidth() / 6, kLoadSaveHeight);

      float overrides_y = kLoadSaveHeight * 2;
      float overrides_height = getHeight() - overrides_y;
      float overrides_width = getWidth() / 3;
      for (int i = 0; i < Skin::kNumSectionOverrides; ++i) {
        int override_y = i * overrides_height / Skin::kNumSectionOverrides;
        int override_height = (i + 1) * overrides_height / Skin::kNumSectionOverrides - override_y;
        override_buttons_[i]->setBounds(0, override_y + overrides_y, overrides_width, override_height);
      }

      int y = 0;
      int width = 2 * getWidth() / 3 - 2 * kButtonHeight;
      int slider_height = kButtonHeight * 0.7f;
      int slider_pad = 0.5f * (kButtonHeight - slider_height);

      for (int i = 0; i < Skin::kNumSkinValueIds; ++i) {
        value_sliders_[i]->setBounds(kButtonHeight, y + slider_pad, width / 2, slider_height);
        value_sliders_[i]->setTextBoxStyle(Slider::TextBoxLeft, false, width / 2, slider_height);
        value_override_toggle_buttons_[i]->setBounds(0, y, kButtonHeight, kButtonHeight);
        y += kButtonHeight;
      }

      for (int i = 0; i < color_buttons_.size(); ++i) {
        color_buttons_[i]->setBounds(kButtonHeight, y, width, kButtonHeight);
        override_toggle_buttons_[i]->setBounds(0, y, kButtonHeight, kButtonHeight);
        y += kButtonHeight;
      }

      container_->setBounds(getWidth() / 3, 0, 2 * getWidth() / 3 - 10, y);
      viewport_.setBounds(getWidth() / 3, 0, 2 * getWidth() / 3, getHeight());
    }

    void setOverride(int override_index) {
      override_index_ = override_index;
      for (auto& override_button : override_buttons_)
        override_button->setButtonText(override_button->getName());

      bool show_override = override_index != Skin::kNone;
      for (int i = 0; i < value_override_toggle_buttons_.size(); ++i) {
        value_override_toggle_buttons_[i]->setVisible(show_override);
        Skin::ValueId value_id = static_cast<Skin::ValueId>(i);
        bool overrides = skin_->overridesValue(override_index_, value_id);
        value_override_toggle_buttons_[i]->setToggleState(overrides, dontSendNotification);
      }

      for (int i = 0; i < value_sliders_.size(); ++i) {
        Skin::ValueId value_id = static_cast<Skin::ValueId>(i);
        value_sliders_[i]->setValue(skin_->getValue(override_index_, value_id), dontSendNotification);
      }

      for (int i = 0; i < override_toggle_buttons_.size(); ++i) {
        override_toggle_buttons_[i]->setVisible(show_override);
        Skin::ColorId color_id = static_cast<Skin::ColorId>(Skin::kInitialColor + i);
        bool overrides = skin_->overridesColor(override_index_, color_id);
        override_toggle_buttons_[i]->setToggleState(overrides, dontSendNotification);
      }

      for (int i = 0; i < color_buttons_.size(); ++i) {
        Skin::ColorId color_id = static_cast<Skin::ColorId>(Skin::kInitialColor + i);
        setButtonColor(i, skin_->getColor(override_index_, color_id));
      }

      String new_text = "------ " + override_buttons_[override_index_]->getName() + " ------";
      override_buttons_[override_index_]->setButtonText(new_text);
    }

    void toggleOverride(int color_index) {
      bool visible = override_toggle_buttons_[color_index]->isVisible();
      bool on = override_toggle_buttons_[color_index]->getToggleState();
      Skin::ColorId color_id = static_cast<Skin::ColorId>(Skin::kInitialColor + color_index);
      Colour color = color_buttons_[color_index]->findColour(TextButton::buttonColourId);
      if (on || !visible)
        skin_->addOverrideColor(override_index_, color_id, color);
      else
        skin_->removeOverrideColor(override_index_, color_id);

      repaintWithSettings();
    }

    void toggleValueOverride(int value_index) {
      bool visible = value_override_toggle_buttons_[value_index]->isVisible();
      bool on = value_override_toggle_buttons_[value_index]->getToggleState();
      Skin::ValueId value_id = static_cast<Skin::ValueId>(value_index);
      float value = value_sliders_[value_index]->getValue();
      if (on || !visible)
        skin_->addOverrideValue(override_index_, value_id, value);
      else
        skin_->removeOverrideValue(override_index_, value_id);

      repaintWithSettings();
    }

    void buttonClicked(Button* clicked_button) override {
      if (clicked_button == &load_button_) {
        FileChooser open_box("Open Skin", File(), String("*.") + vital::kSkinExtension);
        if (open_box.browseForFileToOpen()) {
          if (!skin_->loadFromFile(open_box.getResult())) {
            AlertWindow::showNativeDialogBox("Error opening skin", "Skin file is corrupted and won't load.", false);
            return;
          }
          setSliderValues();
          repaintWithSettings();
        }
        return;
      }
      if (clicked_button == &save_button_) {
        FileChooser save_box("Save Skin", File(), String("*.") + vital::kSkinExtension);
        if (save_box.browseForFileToSave(true))
          skin_->saveToFile(save_box.getResult().withFileExtension(vital::kSkinExtension));

        return;
      }

      for (int i = 0; i < override_buttons_.size(); ++i) {
        if (clicked_button == override_buttons_[i].get()) {
          setOverride(i);
          return;
        }
      }

      for (int i = 0; i < value_override_toggle_buttons_.size(); ++i) {
        if (clicked_button == value_override_toggle_buttons_[i].get()) {
          toggleValueOverride(i);
          return;
        }
      }

      for (int i = 0; i < color_buttons_.size(); ++i) {
        if (clicked_button == override_toggle_buttons_[i].get()) {
          toggleOverride(i);
          return;
        }

        if (clicked_button == color_buttons_[i].get())
          editing_index_ = i;
      }

      ColourSelector* color_selector = new ColourSelector();
      color_selector->setCurrentColour(clicked_button->findColour(TextButton::buttonColourId));
      color_selector->addChangeListener(this);
      color_selector->setColour(ColourSelector::backgroundColourId, Colours::transparentBlack);
      color_selector->setSize(300, 400);

      CallOutBox::launchAsynchronously(std::unique_ptr<Component>(color_selector), clicked_button->getScreenBounds(), nullptr);
    }

    void sliderValueChanged(Slider* changed_slider) override {
      for (int i = 0; i < Skin::kNumSkinValueIds; ++i) {
        if (value_sliders_[i].get() == changed_slider) {
          if (value_override_toggle_buttons_[i]->isVisible())
            value_override_toggle_buttons_[i]->setToggleState(true, dontSendNotification);
          toggleValueOverride(i);
        }
      }
    }

    void repaintWithSettings() {
      full_interface_->reloadSkin(*skin_);
    }

    void setButtonColor(int index, Colour color) {
      Colour text_color = color.contrasting(0.9f);
      TextButton* button = color_buttons_[index].get();
      button->setColour(TextButton::buttonColourId, color);
      button->setColour(TextButton::textColourOnId, text_color);
      button->setColour(TextButton::textColourOffId, text_color);
    }

    void changeListenerCallback(ChangeBroadcaster* source) override {
      ColourSelector* selector = dynamic_cast<ColourSelector*>(source);
      if (selector == nullptr)
        return;

      Colour color = selector->getCurrentColour();
      setButtonColor(editing_index_, color);

      if (override_toggle_buttons_[editing_index_]->isVisible())
        override_toggle_buttons_[editing_index_]->setToggleState(true, dontSendNotification);
      toggleOverride(editing_index_);
    }

  protected:
    TextButton load_button_;
    TextButton save_button_;
    std::vector<std::unique_ptr<TextButton>> override_buttons_;
    std::vector<std::unique_ptr<ToggleButton>> override_toggle_buttons_;
    std::vector<std::unique_ptr<ToggleButton>> value_override_toggle_buttons_;
    std::vector<std::unique_ptr<TextButton>> color_buttons_;
    std::vector<std::unique_ptr<Slider>> value_sliders_;
    std::vector<std::unique_ptr<Label>> value_labels_;
    int override_index_;
    int editing_index_;

    Skin* skin_;
    FullInterface* full_interface_;
    Component* container_;
    Viewport viewport_;
};

SkinDesigner::SkinDesigner(Skin* skin, FullInterface* full_interface) :
    DocumentWindow("Skin Designer", Colours::grey, DocumentWindow::closeButton){
  container_ = std::make_unique<SkinColorPicker>("Container", skin, full_interface);
  setContentNonOwned(container_.get(), false);
}

SkinDesigner::~SkinDesigner() = default;
