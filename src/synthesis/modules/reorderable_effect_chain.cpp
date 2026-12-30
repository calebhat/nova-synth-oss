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

#include "reorderable_effect_chain.h"

#include "chorus_module.h"
#include "nova_fx_telemetry.h"
#include "compressor_module.h"
#include "delay_module.h"
#include "distortion_module.h"
#include "equalizer_module.h"
#include "flanger_module.h"
#include "filter_module.h"
#include "phaser_module.h"
#include "reverb_module.h"
#include "synth_strings.h"

#include <algorithm>
#include <cmath>

namespace vital {

  namespace {
    constexpr double kFxChainPi = 3.14159265358979323846;
    constexpr double kFxChainTwoPi = 6.28318530717958647692;
    constexpr double kFxChainEps = 1e-24;
    constexpr double kFxChainDbToLn = 0.11512925464970229;
  } // namespace

  void ReorderableEffectChain::DynSvfCoeffs::set(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double g = std::tan(kFxChainPi * fc / s);
    k = 1.0 / std::max(0.1, q);
    a1 = 1.0 / (1.0 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
  }

  void ReorderableEffectChain::DynBiquadCoeffs::setBandPass(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double w0 = kFxChainTwoPi * fc / s;
    double c = std::cos(w0);
    double sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha);
    b0 = alpha * inv_a0;
    b1 = 0.0;
    b2 = -alpha * inv_a0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void ReorderableEffectChain::DynBiquadCoeffs::setHighPass(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 20.0, s * 0.45);
    double w0 = kFxChainTwoPi * fc / s;
    double c = std::cos(w0);
    double sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha);
    b0 = ((1.0 + c) * 0.5) * inv_a0;
    b1 = -(1.0 + c) * inv_a0;
    b2 = b0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void ReorderableEffectChain::DynBiquadCoeffs::setLowPass(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double w0 = kFxChainTwoPi * fc / s;
    double c = std::cos(w0);
    double sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha);
    b0 = ((1.0 - c) * 0.5) * inv_a0;
    b1 = (1.0 - c) * inv_a0;
    b2 = b0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void ReorderableEffectChain::DynBiquadCoeffs::setPeakingEq(double freq_hz, double sr, double q, double gain_db) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double A = std::pow(10.0, gain_db / 40.0);
    double w0 = kFxChainTwoPi * fc / s;
    double c = std::cos(w0);
    double sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha / A);
    b0 = (1.0 + alpha * A) * inv_a0;
    b1 = (-2.0 * c) * inv_a0;
    b2 = (1.0 - alpha * A) * inv_a0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha / A) * inv_a0;
  }

  class FilterFxModule : public SynthModule {
    public:
      enum {
        kAudio,
        kKeytrack,
        kNumInputs
      };

      FilterFxModule(const Output* keytrack) : SynthModule(kNumInputs, 1) {
        filter_ = new FilterModule("filter_fx");
        filter_->setCreateOnValue(false);
        filter_->setMono(true);
        addSubmodule(filter_);
        addProcessor(filter_);
        filter_->useOutput(output());
        filter_->plug(&input_, FilterModule::kAudio);
        filter_->plug(keytrack, FilterModule::kKeytrack);
      }

      void processWithInput(const poly_float* audio_in, int num_samples) override {
        utils::copyBuffer(input_.buffer, audio_in, num_samples);
        filter_->process(num_samples);
      }

      void setOversampleAmount(int oversampling) override {
        input_.ensureBufferSize(kMaxBufferSize * oversampling);
        SynthModule::setOversampleAmount(oversampling);
      }

      void hardReset() override {
        if (filter_)
          filter_->hardReset();
      }

      void enable(bool enable) override {
        SynthModule::enable(enable);
        if (!enable && filter_)
          filter_->hardReset();
      }

    private:
      FilterModule* filter_;
      Output input_;
  };

  ReorderableEffectChain::ReorderableEffectChain(const Output* beats_per_second, const Output* keytrack) :
      vital::SynthModule(kNumInputs, 1), equalizer_memory_(nullptr),
      beats_per_second_(beats_per_second), keytrack_(keytrack),
      dyn_mud_db_(nullptr), dyn_deess_db_(nullptr), dyn_expander_thresh_db_(nullptr), fx_duck_(nullptr), last_order_(0.0f),
      dyn_last_sr_(0.0), exp_rms_sq_(0.0), exp_gr_db_(0.0), last_exp_gr_db_(0.0),
      mud_env_(0.0), broadband_env_(0.0), sib_env_(0.0), vowel_env_(0.0),
      mud_gain_env_(0.0), deess_gain_env_(0.0), last_mud_cut_db_(0.0), last_deess_cut_db_(0.0),
      dry_vocal_env_(0.0), fx_duck_gain_smooth_(1.0) {
    for (int i = 0; i < constants::kNumEffects; ++i) {
      SynthModule* effect_module = createEffectModule(i);
      VITAL_ASSERT(effect_module);

      addSubmodule(effect_module);
      addProcessor(effect_module);
      effects_on_[i] = createBaseControl(strings::kEffectOrder[i] + "_on");
      effects_[i] = effect_module;
      effect_order_[i] = i;
    }

    dyn_mud_db_ = createBaseControl("nova_dyn_mud_db");
    dyn_deess_db_ = createBaseControl("nova_dyn_deess_db");
    dyn_expander_thresh_db_ = createBaseControl("nova_expander_thresh_db");
    fx_duck_ = createBaseControl("nova_fx_duck");

    last_order_ = utils::encodeOrderToFloat(effect_order_, constants::kNumEffects);
    dyn_scratch_.resize(kMaxBufferSize * kMaxOversample);
  }

  SynthModule* ReorderableEffectChain::createEffectModule(int index) {
    switch(index) {
      case constants::kChorus:
        return new ChorusModule(beats_per_second_);
      case constants::kCompressor:
        return new CompressorModule();
      case constants::kDelay:
        return new DelayModule(beats_per_second_);
      case constants::kDistortion:
        return new DistortionModule();
      case constants::kEq: {
        EqualizerModule* eq = new EqualizerModule();
        equalizer_memory_ = eq->getAudioMemory();
        return eq;
      }
      case constants::kFlanger:
        return new FlangerModule(beats_per_second_);
      case constants::kFilterFx:
        return new FilterFxModule(keytrack_);
      case constants::kPhaser:
        return new PhaserModule(beats_per_second_);
      case constants::kReverb:
        return new ReverbModule();
      default:
        return nullptr;
    }
  }

  void ReorderableEffectChain::process(int num_samples) {
    const poly_float* audio_in = input(kAudio)->source->buffer;
    processWithInput(audio_in, num_samples);
  }

  bool ReorderableEffectChain::hasAnyEffectOn() const {
    if ((dyn_mud_db_ && dyn_mud_db_->value() > 1e-3f) ||
        (dyn_deess_db_ && dyn_deess_db_->value() > 1e-3f) ||
        (dyn_expander_thresh_db_ && dyn_expander_thresh_db_->value() > -79.5f))
      return true;
    for (int i = 0; i < constants::kNumEffects; ++i) {
      if (effects_on_[i] && effects_on_[i]->value() != 0.0f)
        return true;
    }
    return false;
  }

  bool ReorderableEffectChain::hasTailEffectOn() const {
    static constexpr constants::Effect kTailEffects[] = {
      constants::kReverb, constants::kDelay, constants::kChorus,
      constants::kFlanger, constants::kPhaser
    };
    for (constants::Effect e : kTailEffects) {
      if (effects_on_[e] && effects_on_[e]->value() != 0.0f)
        return true;
    }
    return false;
  }

  bool ReorderableEffectChain::isDistortionOn() const {
    return effects_on_[constants::kDistortion] && effects_on_[constants::kDistortion]->value() != 0.0f;
  }

  float ReorderableEffectChain::getLastGrDb() const noexcept {
    if (!effects_on_[constants::kCompressor] || effects_on_[constants::kCompressor]->value() == 0.0f)
      return 0.0f;
    const auto* comp = static_cast<const CompressorModule*>(effects_[constants::kCompressor]);
    return comp ? comp->getLastGrDb() : 0.0f;
  }

  void ReorderableEffectChain::processPreFxVocalDynamics(const poly_float* audio_in, poly_float* audio_out,
                                                         int num_samples, double mud_db, double deess_db,
                                                         double expander_thresh_db) {
    double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    if (std::abs(sr - dyn_last_sr_) > 0.5) {
      exp_hp_coeffs_.setHighPass(150.0, sr, 0.7071067811865476);
      exp_lp_coeffs_.setLowPass(4000.0, sr, 0.7071067811865476);
      mud_det_coeffs_.setBandPass(240.0, sr, 1.0);
      sib_det_coeffs_.setBandPass(6500.0, sr, 1.2);
      vowel_lp_coeffs_.setLowPass(2500.0, sr, 0.7071067811865476);
      mud_svf_coeffs_.set(240.0, sr, 1.0);
      deess_svf_coeffs_.set(6500.0, sr, 1.2);
      dyn_last_sr_ = sr;
    }

    bool do_exp = (expander_thresh_db > -79.5);
    bool do_mud = (mud_db > 1e-3);
    bool do_deess = (deess_db > 1e-3);

    // Stage 0: Zero-Latency Voice-Band-Sidechained Soft Downward Expander (150-4000 Hz, 2.5:1 soft-knee,
    // 3ms fast open so plosives/breaths are never clipped, 110ms musical release, -18 dB max attenuation).
    const poly_float* dyn_src = audio_in;
    if (do_exp) {
      constexpr double kExpKneeDb = 6.0;
      constexpr double kExpHalfKnee = 3.0;
      constexpr double kExpSlope = 1.5;      // 2.5:1 downward expansion -> 1.5 dB cut per dB below threshold
      constexpr double kExpMaxAttDb = 18.0;  // transparent max attenuation (never hard-gate chop)
      double det_att = 1.0 - std::exp(-1.0 / (0.0015 * sr));
      double det_rel = 1.0 - std::exp(-1.0 / (0.030 * sr));
      double gr_att = 1.0 - std::exp(-1.0 / (0.003 * sr));
      double gr_rel = 1.0 - std::exp(-1.0 / (0.110 * sr));

      for (int i = 0; i < num_samples; ++i) {
        double l = static_cast<double>(audio_in[i][0]);
        double r = static_cast<double>(audio_in[i][1]);
        double m = 0.5 * (l + r);
        if (!std::isfinite(m)) m = 0.0;

        double sc = exp_lp_coeffs_.process(exp_hp_coeffs_.process(m, exp_hp_state_), exp_lp_state_);
        double sc_sq = sc * sc;
        exp_rms_sq_ += (sc_sq > exp_rms_sq_ ? det_att : det_rel) * (sc_sq - exp_rms_sq_);
        if (exp_rms_sq_ < 1e-18) exp_rms_sq_ = 0.0;

        double env_db = (exp_rms_sq_ > 1e-12) ? (10.0 * std::log10(exp_rms_sq_)) : -120.0;
        double diff = expander_thresh_db - env_db;
        double target_gr = 0.0;
        if (diff > -kExpHalfKnee) {
          if (diff < kExpHalfKnee) {
            double x = diff + kExpHalfKnee;
            target_gr = kExpSlope * (x * x) / (2.0 * kExpKneeDb);
          }
          else {
            target_gr = kExpSlope * diff;
          }
          if (target_gr > kExpMaxAttDb)
            target_gr = kExpMaxAttDb;
        }

        double c = (target_gr < exp_gr_db_) ? gr_att : gr_rel;
        exp_gr_db_ += c * (target_gr - exp_gr_db_);
        if (exp_gr_db_ < 1e-4) exp_gr_db_ = 0.0;

        double gain = (exp_gr_db_ > 1e-4) ? std::exp(-kFxChainDbToLn * exp_gr_db_) : 1.0;
        audio_out[i] = poly_float(static_cast<float>(l * gain), static_cast<float>(r * gain), 0.0f, 0.0f);
      }
      last_exp_gr_db_ = exp_gr_db_;
      dyn_src = audio_out;
    }
    else {
      exp_rms_sq_ = 0.0;
      exp_gr_db_ = 0.0;
      last_exp_gr_db_ = 0.0;
      exp_hp_state_.reset();
      exp_lp_state_.reset();
    }

    auto flush = [](DynBiquadState& st) {
      if (std::abs(st.z1) < kFxChainEps) st.z1 = 0.0;
      if (std::abs(st.z2) < kFxChainEps) st.z2 = 0.0;
    };
    auto flushSvf = [](DynSvfState& st) {
      if (std::abs(st.ic1) < kFxChainEps) st.ic1 = 0.0;
      if (std::abs(st.ic2) < kFxChainEps) st.ic2 = 0.0;
    };

    if (!do_mud) {
      mud_env_ = 0.0;
      mud_gain_env_ = 0.0;
      last_mud_cut_db_ = 0.0;
      mud_det_state_.reset();
      mud_svf_l_.reset();
      mud_svf_r_.reset();
    }
    if (!do_deess) {
      sib_env_ = 0.0;
      vowel_env_ = 0.0;
      deess_gain_env_ = 0.0;
      last_deess_cut_db_ = 0.0;
      sib_det_state_.reset();
      vowel_lp_state_.reset();
      deess_svf_l_.reset();
      deess_svf_r_.reset();
    }

    if (!do_mud && !do_deess) {
      broadband_env_ = 0.0;
      if (!do_exp)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      flush(exp_hp_state_);
      flush(exp_lp_state_);
      return;
    }

    // Stage 1+2: Single-pass, sample-accurate Static-SVF Dynamic EQ for 240 Hz Mud & 6.5 kHz De-Esser.
    // y[n] = x[n] + (G[n] - 1) * BP_svf(x[n]) -> exact peaking cut, unconditionally stable, zero zipper/reset clicks!
    double mud_att = 1.0 - std::exp(-1.0 / (0.008 * sr));
    double mud_rel = 1.0 - std::exp(-1.0 / (0.090 * sr));
    double sib_att = 1.0 - std::exp(-1.0 / (0.002 * sr));
    double sib_rel = 1.0 - std::exp(-1.0 / (0.065 * sr));
    double peak_mud_cut = 0.0;
    double peak_deess_cut = 0.0;

    for (int i = 0; i < num_samples; ++i) {
      double l = static_cast<double>(dyn_src[i][0]);
      double r = static_cast<double>(dyn_src[i][1]);
      if (!std::isfinite(l)) l = 0.0;
      if (!std::isfinite(r)) r = 0.0;
      double m = 0.5 * (l + r);
      double am = std::abs(m);
      broadband_env_ += (am > broadband_env_ ? mud_att : mud_rel) * (am - broadband_env_);

      if (do_mud) {
        double md = std::abs(mud_det_coeffs_.process(m, mud_det_state_));
        mud_env_ += (md > mud_env_ ? mud_att : mud_rel) * (md - mud_env_);
        double excess = (mud_env_ > 0.015)
            ? std::clamp((mud_env_ - 0.18 * broadband_env_) / (0.18 * broadband_env_ + 0.02), 0.0, 1.0)
            : 0.0;
        mud_gain_env_ += (excess > mud_gain_env_ ? mud_att : mud_rel) * (excess - mud_gain_env_);
        double bp_l = mud_svf_coeffs_.tickBandPass(l, mud_svf_l_);
        double bp_r = mud_svf_coeffs_.tickBandPass(r, mud_svf_r_);
        double cut_db = -mud_db * mud_gain_env_;
        if (mud_gain_env_ > 1e-4) {
          double g = std::exp(kFxChainDbToLn * cut_db);
          double delta_g = g - 1.0;
          l += delta_g * bp_l;
          r += delta_g * bp_r;
          peak_mud_cut = std::max(peak_mud_cut, std::abs(cut_db));
        }
      }

      if (do_deess) {
        double sb = std::abs(sib_det_coeffs_.process(m, sib_det_state_));
        double vw = std::abs(vowel_lp_coeffs_.process(m, vowel_lp_state_));
        sib_env_ += (sb > sib_env_ ? sib_att : sib_rel) * (sb - sib_env_);
        vowel_env_ += (vw > vowel_env_ ? mud_att : mud_rel) * (vw - vowel_env_);
        double ratio = sib_env_ / (vowel_env_ * 0.35 + 0.022);
        double drive = (sib_env_ > 0.014) ? std::clamp((ratio - 0.45) / 0.85, 0.0, 1.0) : 0.0;
        deess_gain_env_ += (drive > deess_gain_env_ ? sib_att : sib_rel) * (drive - deess_gain_env_);
        double bp_l = deess_svf_coeffs_.tickBandPass(l, deess_svf_l_);
        double bp_r = deess_svf_coeffs_.tickBandPass(r, deess_svf_r_);
        double cut_db = -deess_db * deess_gain_env_;
        if (deess_gain_env_ > 1e-4) {
          double g = std::exp(kFxChainDbToLn * cut_db);
          double delta_g = g - 1.0;
          l += delta_g * bp_l;
          r += delta_g * bp_r;
          peak_deess_cut = std::max(peak_deess_cut, std::abs(cut_db));
        }
      }

      audio_out[i] = poly_float(static_cast<float>(l), static_cast<float>(r), 0.0f, 0.0f);
    }

    last_mud_cut_db_ = -peak_mud_cut;
    last_deess_cut_db_ = -peak_deess_cut;

    flush(exp_hp_state_);
    flush(exp_lp_state_);
    flush(mud_det_state_);
    flush(sib_det_state_);
    flush(vowel_lp_state_);
    flushSvf(mud_svf_l_);
    flushSvf(mud_svf_r_);
    flushSvf(deess_svf_l_);
    flushSvf(deess_svf_r_);
  }

  void ReorderableEffectChain::processWithInput(const poly_float* audio_in, int num_samples) {
    double mud_db = dyn_mud_db_ ? std::clamp(static_cast<double>(dyn_mud_db_->value()), 0.0, 6.0) : 0.0;
    double deess_db = dyn_deess_db_ ? std::clamp(static_cast<double>(dyn_deess_db_->value()), 0.0, 8.0) : 0.0;
    double exp_thresh_db = dyn_expander_thresh_db_
        ? std::clamp(static_cast<double>(dyn_expander_thresh_db_->value()), -80.0, -24.0)
        : -80.0;
    double fx_duck = fx_duck_ ? std::clamp(static_cast<double>(fx_duck_->value()), 0.0, 1.0) : 0.0;

    if (!hasAnyEffectOn()) {
      for (int i = 0; i < constants::kNumEffects; ++i) {
        if (effects_[i]->enabled())
          effects_[i]->enable(false);
      }
      last_mud_cut_db_ = 0.0;
      last_deess_cut_db_ = 0.0;
      last_exp_gr_db_ = 0.0;
      exp_gr_db_ = 0.0;
      exp_rms_sq_ = 0.0;
      dry_vocal_env_ = 0.0;
      fx_duck_gain_smooth_ = 1.0;
      if (output()->buffer != audio_in)
        utils::copyBuffer(output()->buffer, audio_in, num_samples);
      if (telemetry_) {
        telemetry_->mud_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->deess_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->expander_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->fx_duck_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->comp_gr_db.store(0.0f, std::memory_order_relaxed);
      }
      return;
    }

    if (static_cast<int>(dyn_scratch_.size()) < num_samples)
      dyn_scratch_.resize(static_cast<size_t>(num_samples));

    // Track dry pre-FX vocal envelope for wet-only self-ducking Delay/Reverb tails (12ms atk / 220ms bloom rel)
    double wet_duck_gain = 1.0;
    if (fx_duck > 1e-4) {
      double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
      double att = 1.0 - std::exp(-1.0 / (0.012 * sr));
      double rel = 1.0 - std::exp(-1.0 / (0.220 * sr));
      for (int i = 0; i < num_samples; ++i) {
        double a = 0.5 * (std::abs(static_cast<double>(audio_in[i][0])) +
                          std::abs(static_cast<double>(audio_in[i][1])));
        dry_vocal_env_ += (a > dry_vocal_env_ ? att : rel) * (a - dry_vocal_env_);
        double norm_env = std::clamp(dry_vocal_env_ / 0.055, 0.0, 1.0);
        double duck_db = -7.0 * fx_duck * norm_env;
        double target_gain = std::exp(kFxChainDbToLn * duck_db);
        double sc = (target_gain < fx_duck_gain_smooth_) ? att : rel;
        fx_duck_gain_smooth_ += sc * (target_gain - fx_duck_gain_smooth_);
      }
      if (dry_vocal_env_ < 1e-6) dry_vocal_env_ = 0.0;
      wet_duck_gain = fx_duck_gain_smooth_;
    }
    else {
      dry_vocal_env_ = 0.0;
      fx_duck_gain_smooth_ = 1.0;
    }

    // Pre-FX Dynamic Vocal Cleanup (Soft Noise Expander + 240 Hz Mud + 6500 Hz De-Esser before Compression/Reverb/Delay!)
    const poly_float* cur = audio_in;
    if (mud_db > 1e-3 || deess_db > 1e-3 || exp_thresh_db > -79.5) {
      processPreFxVocalDynamics(cur, dyn_scratch_.data(), num_samples, mud_db, deess_db, exp_thresh_db);
      cur = dyn_scratch_.data();
    }
    else {
      last_mud_cut_db_ = 0.0;
      last_deess_cut_db_ = 0.0;
      last_exp_gr_db_ = 0.0;
      exp_gr_db_ = 0.0;
      exp_rms_sq_ = 0.0;
      mud_gain_env_ = 0.0;
      deess_gain_env_ = 0.0;
      mud_svf_l_.reset();
      mud_svf_r_.reset();
      deess_svf_l_.reset();
      deess_svf_r_.reset();
    }

    mono_float float_order = std::round(input(kOrder)->at(0)[0]);
    if (float_order != last_order_)
      utils::decodeFloatToOrder(effect_order_, float_order, constants::kNumEffects);
    last_order_ = float_order;

    for (int i = 0; i < constants::kNumEffects; ++i) {
      VITAL_ASSERT(utils::isFinite(cur, num_samples));

      int index = effect_order_[i];
      bool on = effects_on_[index]->value();
      bool enabled = effects_[index]->enabled();
      if (on != enabled)
        effects_[index]->enable(on);

      if (on) {
        if (index == constants::kReverb)
          static_cast<ReverbModule*>(effects_[index])->setWetDuckGain(static_cast<float>(wet_duck_gain));
        else if (index == constants::kDelay)
          static_cast<DelayModule*>(effects_[index])->setWetDuckGain(static_cast<float>(wet_duck_gain));

        effects_[index]->processWithInput(cur, num_samples);
        cur = effects_[index]->output(0)->buffer;
      }
    }

    VITAL_ASSERT(utils::isFinite(cur, num_samples));
    utils::copyBuffer(output()->buffer, cur, num_samples);

    if (telemetry_) {
      float mud_gr = (mud_db > 1e-3) ? static_cast<float>(std::abs(last_mud_cut_db_)) : 0.0f;
      float deess_gr = (deess_db > 1e-3) ? static_cast<float>(std::abs(last_deess_cut_db_)) : 0.0f;
      float exp_gr = (exp_thresh_db > -79.5) ? static_cast<float>(std::clamp(last_exp_gr_db_, 0.0, 18.0)) : 0.0f;
      float duck_gr = (fx_duck > 1e-4 && wet_duck_gain < 0.9999)
          ? static_cast<float>(std::clamp(-20.0 * std::log10(std::max(1e-4, wet_duck_gain)), 0.0, 12.0))
          : 0.0f;
      float comp_gr = getLastGrDb();
      telemetry_->mud_gr_db.store(mud_gr, std::memory_order_relaxed);
      telemetry_->deess_gr_db.store(deess_gr, std::memory_order_relaxed);
      telemetry_->expander_gr_db.store(exp_gr, std::memory_order_relaxed);
      telemetry_->fx_duck_gr_db.store(duck_gr, std::memory_order_relaxed);
      telemetry_->comp_gr_db.store(comp_gr, std::memory_order_relaxed);
    }
  }

  void ReorderableEffectChain::hardReset() {
    for (int i = 0; i < constants::kNumEffects; ++i)
      effects_[i]->hardReset();
    exp_hp_state_.reset();
    exp_lp_state_.reset();
    exp_rms_sq_ = exp_gr_db_ = last_exp_gr_db_ = 0.0;
    mud_det_state_.reset();
    sib_det_state_.reset();
    vowel_lp_state_.reset();
    mud_svf_l_.reset();
    mud_svf_r_.reset();
    deess_svf_l_.reset();
    deess_svf_r_.reset();
    mud_env_ = broadband_env_ = sib_env_ = vowel_env_ = 0.0;
    mud_gain_env_ = deess_gain_env_ = 0.0;
    last_mud_cut_db_ = last_deess_cut_db_ = 0.0;
    dry_vocal_env_ = 0.0;
    fx_duck_gain_smooth_ = 1.0;
  }

  void ReorderableEffectChain::correctToTime(double seconds) {
    for (int i = 0; i < constants::kNumEffects; ++i)
      effects_[i]->correctToTime(seconds);
  }
} // namespace vital
