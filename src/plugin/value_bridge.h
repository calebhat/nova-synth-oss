/* Copyright 2013-2019 Matt Tytel
 *
 * pylon is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * pylon is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with pylon.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include "JuceHeader.h"
#include "value.h"
#include "synth_constants.h"
#include "synth_parameters.h"

#include <algorithm>
#include <atomic>
#include <cmath>

class ValueBridge : public AudioProcessorParameter {
  public:
    class Listener {
      public:
        virtual ~Listener() { }
        virtual void parameterChanged(std::string name, vital::mono_float value) = 0;
    };

    ValueBridge() = delete;

    ValueBridge(std::string name, vital::Value* value) :
        AudioProcessorParameter(), name_(name), value_(value), bpm_value_(nullptr),
        listener_(nullptr), source_changed_(false) {
      details_ = vital::Parameters::getDetails(name);
      span_ = details_.max - details_.min;
      if (details_.value_scale == vital::ValueDetails::kIndexed)
        span_ = std::round(span_);
    }

    void setBpmValue(vital::Value* bpm_value) noexcept {
      bpm_value_ = bpm_value;
    }

    float getValue() const override {
      return convertToPluginValue(value_->value());
    }

    void setValue(float value) override {
      bool expected = false;
      if (listener_ && source_changed_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        vital::mono_float synth_value = convertToEngineValue(value);
        listener_->parameterChanged(name_.toStdString(), synth_value);
        source_changed_.store(false, std::memory_order_release);
      }
    }

    void setListener(Listener* listener) {
      listener_ = listener;
    }

    float getDefaultValue() const override {
      return convertToPluginValue(details_.default_value);
    }

    String getName(int maximumStringLength) const override {
      return String(details_.display_name).substring(0, maximumStringLength);
    }

    String getLabel() const override {
      return "";
    }

    String getText(float value, int maximumStringLength) const override {
      float adjusted = convertToEngineValue(value);
      String result = "";
      const std::string sname = name_.toStdString();

      auto formatMsOrSec = [](double seconds) -> String {
        double ms = std::max(0.0, seconds * 1000.0);
        if (ms < 2500.0)
          return String(static_cast<int>(std::lround(ms))) + " ms";
        return String(seconds, 2) + " s";
      };

      auto currentBpm = [this]() -> double {
        if (bpm_value_ != nullptr) {
          double bpm = static_cast<double>(bpm_value_->value()) * 60.0;
          if (bpm >= 20.0 && bpm <= 300.0)
            return bpm;
        }
        return 120.0;
      };

      auto endsWith = [](const std::string& str, const char* suffix) -> bool {
        size_t slen = std::strlen(suffix);
        return str.size() >= slen && str.compare(str.size() - slen, slen, suffix) == 0;
      };

      if (sname == "macro_control_3") {
        double v = std::clamp(static_cast<double>(adjusted), 0.0, 1.0);
        int ms = static_cast<int>(std::lround(1.0 + std::pow(v, 2.2) * 1800.0));
        result = String(ms) + " ms";
      }
      else if (sname == "macro_control_4") {
        double v = std::clamp(static_cast<double>(adjusted), 0.0, 1.0);
        int ms = static_cast<int>(std::lround(35.0 + std::pow(v, 2.0) * 3200.0));
        result = String(ms) + " ms";
      }
      else if (sname.rfind("macro_control_", 0) == 0) {
        double v = std::clamp(static_cast<double>(adjusted), 0.0, 1.0);
        int pct = static_cast<int>(std::lround(v * 100.0));
        result = String(pct) + "%";
      }
      else if (sname == "nova_pitch_speed") {
        double v = std::clamp(static_cast<double>(adjusted), 0.0, 1.0);
        int ms = (v >= 0.995) ? 0 : static_cast<int>(std::lround(1.0 * std::pow(120.0, 1.0 - v)));
        result = String(ms) + " ms";
      }
      else if (sname == "nova_pump_rate") {
        static const char* kPumpLabels[5] = { "1/4", "1/2", "1/1", "1/8", "KICK" };
        static const double kPumpBeats[4] = { 1.0, 2.0, 4.0, 0.5 };
        int idx = std::clamp(static_cast<int>(std::lround(adjusted)), 0, 4);
        if (idx == 4)
          result = "KICK";
        else {
          double sec = kPumpBeats[idx] * (60.0 / currentBpm());
          result = String(kPumpLabels[idx]) + " (" + formatMsOrSec(sec) + ")";
        }
      }
      else if (sname == "delay_tempo" || sname == "delay_aux_tempo" ||
               sname == "chorus_tempo" || sname == "flanger_tempo" || sname == "phaser_tempo") {
        int idx = std::clamp(static_cast<int>(std::lround(adjusted)), 0,
                             vital::constants::kNumSyncedFrequencyRatios - 1);
        String label = details_.string_lookup ? String(details_.string_lookup[idx]) : String(idx);
        double ratio = static_cast<double>(vital::constants::kSyncedFrequencyRatios[idx]);
        if (ratio > 0.0) {
          double sec = (60.0 / currentBpm()) / ratio;
          result = label + " (" + formatMsOrSec(sec) + ")";
        }
        else {
          result = label;
        }
      }
      else if ((sname.rfind("env_", 0) == 0 &&
                (endsWith(sname, "_attack") || endsWith(sname, "_decay") ||
                 endsWith(sname, "_release") || endsWith(sname, "_hold") ||
                 endsWith(sname, "_delay"))) ||
               sname == "reverb_decay_time" || sname == "reverb_delay" ||
               sname == "delay_frequency" || sname == "delay_aux_frequency" ||
               sname == "delay_seconds" || sname == "delay_aux_seconds") {
        double secs = static_cast<double>(details_.display_multiply * skewValue(adjusted) + details_.post_offset);
        result = formatMsOrSec(secs);
      }
      else if (details_.string_lookup) {
        result = details_.string_lookup[std::max<int>(0, std::min<int>(static_cast<int>(std::lround(adjusted)), static_cast<int>(details_.max)))];
      }
      else {
        float display_value = details_.display_multiply * skewValue(adjusted) + details_.post_offset;
        result = String(display_value) + details_.display_units;
      }
      return result.substring(0, maximumStringLength).trim();
    }

    float getValueForText(const String &text) const override {
      return unskewValue(text.getFloatValue() / details_.display_multiply);
    }

    bool isAutomatable() const override {
      return true;
    }

    int getNumSteps() const override {
      if (isDiscrete())
        return 1 + (int)span_;
      return AudioProcessorParameter::getNumSteps();
    }

    bool isDiscrete() const override {
      static constexpr int kMaxIndexedSteps = 300;
      return details_.value_scale == vital::ValueDetails::kIndexed && span_ < kMaxIndexedSteps;
    }

    bool isBoolean() const override {
      return isDiscrete() && span_ == 1.0f;
    }

    // Converts internal value to value from 0.0 to 1.0.
    float convertToPluginValue(vital::mono_float synth_value) const {
      return (synth_value - details_.min) / span_;
    }

    // Converts from value from 0.0 to 1.0 to internal engine value.
    float convertToEngineValue(vital::mono_float plugin_value) const {
      float value = plugin_value * span_ + details_.min;

      if (details_.value_scale == vital::ValueDetails::kIndexed)
        return std::round(value);

      return value;
    }

    void setValueNotifyHost(float new_value) {
      bool expected = false;
      if (source_changed_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        setValueNotifyingHost(new_value);
        source_changed_.store(false, std::memory_order_release);
      }
    }

  private:
    float getSkewedValue() const {
      return skewValue(value_->value());
    }

    float skewValue(float value) const {
      switch (details_.value_scale) {
        case vital::ValueDetails::kQuadratic:
          return value * value;
        case vital::ValueDetails::kCubic:
          return value * value * value;
        case vital::ValueDetails::kQuartic:
          value *= value;
          return value * value;
        case vital::ValueDetails::kExponential:
          if (details_.display_invert)
            return 1.0f / powf(2.0f, value);
          return powf(2.0f, value);
        case vital::ValueDetails::kSquareRoot:
          return sqrtf(value);
        default:
          return value;
      }
    }

    float unskewValue(float value) const {
      switch (details_.value_scale) {
        case vital::ValueDetails::kQuadratic:
          return sqrtf(value);
        case vital::ValueDetails::kCubic:
          return powf(value, 1.0f / 3.0f);
        case vital::ValueDetails::kQuartic:
          return powf(value, 1.0f / 4.0f);
        case vital::ValueDetails::kExponential:
          if (details_.display_invert)
            return log2(1.0f / value);
          return log2(value);
        default:
          return value;
      }
    }

    String name_;
    vital::ValueDetails details_;
    vital::mono_float span_;
    vital::Value* value_;
    vital::Value* bpm_value_;
    Listener* listener_;
    std::atomic<bool> source_changed_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ValueBridge)
};

