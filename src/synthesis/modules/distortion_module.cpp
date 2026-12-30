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

#include "distortion_module.h"

#include "distortion.h"
#include "digital_svf.h"

namespace vital {

  DistortionModule::DistortionModule() :
      SynthModule(0, 1), distortion_(nullptr), distortion_type_(nullptr), filter_order_(nullptr),
      filter_(nullptr), distortion_mix_(nullptr), mix_(0.0f), prev_dry_(0.0f),
      prev_dry_primed_(false), last_filter_order_(-1) { }

  DistortionModule::~DistortionModule() {
  }

  void DistortionModule::init() {
    distortion_ = new Distortion();
    distortion_->useOutput(output());
    addIdleProcessor(distortion_);

    distortion_type_ = createBaseControl("distortion_type");
    Output* distortion_drive = createMonoModControl("distortion_drive", true, true);
    distortion_mix_ = createMonoModControl("distortion_mix");

    distortion_->plug(distortion_type_, Distortion::kType);
    distortion_->plug(distortion_drive, Distortion::kDrive);

    filter_order_ = createBaseControl("distortion_filter_order");
    Output* midi_cutoff = createMonoModControl("distortion_filter_cutoff", true, true);
    Output* resonance = createMonoModControl("distortion_filter_resonance");
    Output* blend = createMonoModControl("distortion_filter_blend");

    filter_ = new DigitalSvf();
    filter_->useOutput(output());
    filter_->plug(midi_cutoff, DigitalSvf::kMidiCutoff);
    filter_->plug(resonance, DigitalSvf::kResonance);
    filter_->plug(blend, DigitalSvf::kPassBlend);
    filter_->setDriveCompensation(false);
    filter_->setBasic(true);
    addIdleProcessor(filter_);

    SynthModule::init();
  }

  void DistortionModule::hardReset() {
    if (distortion_)
      distortion_->hardReset();
    if (filter_)
      filter_->hardReset();
    mix_ = 0.0f;
    prev_dry_ = 0.0f;
    prev_dry_primed_ = false;
    last_filter_order_ = -1;
  }

  void DistortionModule::enable(bool enable) {
    SynthModule::enable(enable);
    if (!enable)
      hardReset();
  }

  void DistortionModule::setSampleRate(int sample_rate) {
    SynthModule::setSampleRate(sample_rate);
    distortion_->setSampleRate(sample_rate);
    filter_->setSampleRate(sample_rate);
  }

  void DistortionModule::processWithInput(const poly_float* audio_in, int num_samples) {
    SynthModule::process(num_samples);

    int cur_order = static_cast<int>(roundf(filter_order_->output()->buffer[0][0]));
    if (cur_order != last_filter_order_) {
      if (filter_)
        filter_->hardReset();
      last_filter_order_ = cur_order;
    }

    if (cur_order < 1)
      distortion_->processWithInput(audio_in, num_samples);
    else if (cur_order > 1) {
      distortion_->processWithInput(audio_in, num_samples);
      filter_->processWithInput(output()->buffer, num_samples);
    }
    else {
      filter_->processWithInput(audio_in, num_samples);
      distortion_->processWithInput(output()->buffer, num_samples);
    }
    
    poly_float current_mix = mix_;
    mix_ = utils::clamp(distortion_mix_->buffer[0], 0.0f, 1.0f);
    poly_float delta_mix = (mix_ - current_mix) * (1.0f / num_samples);
    poly_float* audio_out = output()->buffer;

    int cur_type = distortion_type_ ? static_cast<int>(distortion_type_->value()) : 0;
    bool align_dry = (getOversampleAmount() == 1) && (cur_order < 1) && Distortion::isAdaaType(cur_type);
    poly_float prev_dry = prev_dry_primed_ ? prev_dry_ : (num_samples > 0 ? audio_in[0] : poly_float(0.0f));
    
    for (int i = 0; i < num_samples; ++i) {
      current_mix += delta_mix;
      poly_float dry_s = audio_in[i];
      if (align_dry) {
        poly_float half_d = (dry_s + prev_dry) * 0.5f;
        poly_float blend = utils::min(current_mix * 4.0f, 1.0f);
        dry_s = utils::interpolate(dry_s, half_d, blend);
        prev_dry = audio_in[i];
      }
      audio_out[i] = utils::interpolate(dry_s, audio_out[i], current_mix);
    }

    if (align_dry && num_samples > 0) {
      prev_dry_ = prev_dry;
      prev_dry_primed_ = true;
    }
    else {
      prev_dry_primed_ = false;
    }
  }
} // namespace vital
