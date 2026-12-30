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

#include "distortion.h"

#include "synth_constants.h"

#include <algorithm>
#include <climits>
#include <cmath>

namespace vital {

  namespace {
    constexpr double kDistPi = 3.14159265358979323846;
    constexpr double kDistHalfPi = 1.57079632679489661923;
    constexpr double kDistTwoOverPi = 0.63661977236758134308;
    constexpr double kDistLn2 = 0.69314718055994530942;

    inline double softClipScalar(double u) noexcept {
      return std::tanh(u);
    }

    inline double softClipAntideriv(double u) noexcept {
      double au = std::abs(u);
      return au + std::log1p(std::exp(-2.0 * au)) - kDistLn2;
    }

    inline double hardClipScalar(double u) noexcept {
      return std::clamp(u, -1.0, 1.0);
    }

    inline double hardClipAntideriv(double u) noexcept {
      double au = std::abs(u);
      return (au <= 1.0) ? (0.5 * u * u) : (au - 0.5);
    }

    inline double linearFoldScalar(double u) noexcept {
      double t = u * 0.25 + 0.75;
      double r = t - std::floor(t);
      return std::abs(r * -4.0 + 2.0) - 1.0;
    }

    inline double linearFoldAntideriv(double u) noexcept {
      double t = u * 0.25 + 0.75;
      double r = t - std::floor(t);
      if (r <= 0.5)
        return 4.0 * r - 8.0 * r * r;
      return 8.0 * r * r - 12.0 * r + 4.0;
    }

    inline double sinFoldScalar(double u) noexcept {
      return std::sin(kDistHalfPi * u);
    }

    inline double sinFoldAntideriv(double u) noexcept {
      return -kDistTwoOverPi * std::cos(kDistHalfPi * u);
    }
    force_inline poly_float linearFold(poly_float value, poly_float drive) {
      poly_float adjust = value * drive * 0.25f + 0.75f;
      poly_float range = utils::mod(adjust);
      return poly_float::abs(range * -4.0f + 2.0f) - 1.0f;
    }

    force_inline poly_float sinFold(poly_float value, poly_float drive) {
      poly_float adjust = value * drive * -0.25f + 0.5f;
      poly_float range = utils::mod(adjust);
      return futils::sin1(range);
    }

    force_inline poly_float softClip(poly_float value, poly_float drive) {
      return futils::tanh(value * drive);
    }

    force_inline poly_float hardClip(poly_float value, poly_float drive) {
      return utils::clamp(value * drive, -1.0f, 1.0f);
    }

    force_inline poly_float bitCrush(poly_float value, poly_float drive) {
      return utils::round(value / drive) * drive;
    }

    force_inline int compactAudio(poly_float* audio_out, const poly_float* audio_in, int num_samples) {
      int num_full = num_samples / 2;
      for (int i = 0; i < num_full; ++i) {
        int in_index = 2 * i;
        audio_out[i] = utils::compactFirstVoices(audio_in[in_index], audio_in[in_index + 1]);
      }

      int num_remaining = num_samples % 2;

      if (num_remaining)
        audio_out[num_full] = audio_in[num_samples - 1];

      return num_full + num_remaining;
    }

    force_inline void expandAudio(poly_float* audio_out, const poly_float* audio_in, int num_samples) {
      int num_full = num_samples / 2;
      if (num_samples % 2)
        audio_out[num_samples - 1] = audio_in[num_full];

      for (int i = num_full - 1; i >= 0; --i) {
        int out_index = 2 * i;
        audio_out[out_index] = audio_in[i];
        audio_out[out_index + 1] = utils::swapVoices(audio_in[i]);
      }
    }
  } // namespace

  poly_float Distortion::getDrivenValue(int type, poly_float value, poly_float drive) {
    switch(type) {
      case kSoftClip:
        return softClip(value, drive);
      case kHardClip:
        return hardClip(value, drive);
      case kLinearFold:
        return linearFold(value, drive);
      case kSinFold:
        return sinFold(value, drive);
      case kBitCrush:
        return bitCrush(value, drive);
      case kDownSample:
        return bitCrush(value, poly_float(1.001f) - poly_float(kPeriodScale) / drive);
      default:
        return value;
    }
  }

  Distortion::Distortion() : Processor(kNumInputs, kNumOutputs),
                             last_distorted_value_(0.0f), current_samples_(0.0f), type_(kNumTypes),
                             adaa_primed_(false), adaa_prev_u_{0.0, 0.0}, adaa_prev_F_{0.0, 0.0},
                             dc_prev_in_{0.0, 0.0}, dc_prev_out_{0.0, 0.0} { }

  void Distortion::hardReset() {
    last_distorted_value_ = 0.0f;
    current_samples_ = 0.0f;
    adaa_primed_ = false;
    adaa_prev_u_[0] = adaa_prev_u_[1] = 0.0;
    adaa_prev_F_[0] = adaa_prev_F_[1] = 0.0;
    dc_prev_in_[0] = dc_prev_in_[1] = 0.0;
    dc_prev_out_[0] = dc_prev_out_[1] = 0.0;
  }

  template<double(*fn)(double), double(*antideriv)(double)>
  void Distortion::processAdaa1(int num_samples, const poly_float* audio_in, const poly_float* drive,
                                bool drive_is_cr, poly_float* audio_out) {
    double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    double dc_r = std::exp(-2.0 * kDistPi * 10.0 / sr);
    bool primed = adaa_primed_;

    for (int i = 0; i < num_samples; ++i) {
      poly_float drive_lin = driveDbScale(drive[drive_is_cr ? 0 : i]);
      poly_float sample = audio_in[i];
      float out_lr[2];

      for (int ch = 0; ch < 2; ++ch) {
        double u = static_cast<double>(sample[ch]) * static_cast<double>(drive_lin[ch]);
        if (!std::isfinite(u))
          u = 0.0;
        double F = antideriv(u);
        double y;
        if (!primed) {
          y = fn(u);
        }
        else {
          double du = u - adaa_prev_u_[ch];
          if (std::abs(du) < 1e-5)
            y = fn(0.5 * (u + adaa_prev_u_[ch]));
          else
            y = (F - adaa_prev_F_[ch]) / du;
        }
        adaa_prev_u_[ch] = u;
        adaa_prev_F_[ch] = F;

        double dc_y = y - dc_prev_in_[ch] + dc_r * dc_prev_out_[ch];
        dc_prev_in_[ch] = y;
        dc_prev_out_[ch] = (std::abs(dc_y) < 1e-24) ? 0.0 : dc_y;
        out_lr[ch] = static_cast<float>(dc_y);
      }

      primed = true;
      audio_out[i] = poly_float(out_lr[0], out_lr[1], 0.0f, 0.0f);
      VITAL_ASSERT(utils::isContained(audio_out[i]));
    }
    adaa_primed_ = primed;
  }

  template<poly_float(*distort)(poly_float, poly_float), poly_float(*scale)(poly_float)>
  void Distortion::processTimeInvariant(int num_samples, const poly_float* audio_in, const poly_float* drive,
                                        poly_float* audio_out) {
    for (int i = 0; i < num_samples; ++i) {
      poly_float current_drive = scale(drive[i]);
      poly_float sample = audio_in[i];
      audio_out[i] = distort(sample, current_drive);
      VITAL_ASSERT(utils::isContained(audio_out[i]));
    }
  }

  void Distortion::processDownSample(int num_samples, const poly_float* audio_in, const poly_float* drive,
                                     poly_float* audio_out) {
    mono_float sample_rate = getSampleRate();
    poly_float current_samples = current_samples_;

    for (int i = 0; i < num_samples; ++i) {
      poly_float current_period = downSampleScale(drive[i]) * sample_rate; 
      current_samples += 1.0f;

      poly_float current_sample = audio_in[i];
      poly_float current_downsample = current_sample & constants::kFirstMask;
      current_downsample += utils::swapVoices(current_downsample);

      poly_mask update = poly_float::greaterThanOrEqual(current_samples, current_period);
      last_distorted_value_ = utils::maskLoad(last_distorted_value_, current_downsample, update);
      current_samples = utils::maskLoad(current_samples, current_samples - current_period, update);
      audio_out[i] = last_distorted_value_;
    }

    current_samples_ = current_samples;
  }

  void Distortion::processWithInput(const poly_float* audio_in, int num_samples) {
    VITAL_ASSERT(checkInputAndOutputSize(num_samples));

    int type = static_cast<int>(input(kType)->at(0)[0]);
    poly_float* audio_out = output(kAudioOut)->buffer;
    poly_float* drive_out = output(kDriveOut)->buffer;

    if (type != type_) {
      type_ = type;
      hardReset();
    }

    const poly_float* drive_in = input(kDrive)->source->buffer;
    bool drive_is_cr = input(kDrive)->source->isControlRate();

    switch(type) {
      case kSoftClip:
        processAdaa1<softClipScalar, softClipAntideriv>(num_samples, audio_in, drive_in, drive_is_cr, audio_out);
        return;
      case kHardClip:
        processAdaa1<hardClipScalar, hardClipAntideriv>(num_samples, audio_in, drive_in, drive_is_cr, audio_out);
        return;
      case kLinearFold:
        processAdaa1<linearFoldScalar, linearFoldAntideriv>(num_samples, audio_in, drive_in, drive_is_cr, audio_out);
        return;
      case kSinFold:
        processAdaa1<sinFoldScalar, sinFoldAntideriv>(num_samples, audio_in, drive_in, drive_is_cr, audio_out);
        return;
      case kBitCrush: {
        int compact_samples = compactAudio(audio_out, audio_in, num_samples);
        compactAudio(drive_out, drive_in, num_samples);
        processTimeInvariant<bitCrush, bitCrushScale>(compact_samples, audio_out, drive_out, audio_out);
        expandAudio(audio_out, audio_out, num_samples);
        return;
      }
      case kDownSample: {
        int compact_samples = compactAudio(audio_out, audio_in, num_samples);
        compactAudio(drive_out, drive_in, num_samples);
        processDownSample(compact_samples, audio_out, drive_out, audio_out);
        expandAudio(audio_out, audio_out, num_samples);
        return;
      }
      default:
        utils::copyBuffer(audio_out, audio_in, num_samples);
        return;
    }
  }

  void Distortion::process(int num_samples) {
    VITAL_ASSERT(inputMatchesBufferSize(kAudio));
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }
} // namespace vital
