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

#include "sample_module.h"

#include "synth_constants.h"

namespace vital {

  SampleModule::SampleModule() : SynthModule(kNumInputs, kNumOutputs), on_(nullptr) {
    sampler_ = new SampleSource();
    nova_pitch_ = new NovaPitchProcessor();
    was_on_ = std::make_shared<bool>(true);
  }

  void SampleModule::init() {
    on_ = createBaseControl("sample_on");
    Value* random_phase = createBaseControl("sample_random_phase");
    Value* loop = createBaseControl("sample_loop");
    Value* bounce = createBaseControl("sample_bounce");
    Value* keytrack = createBaseControl("sample_keytrack");
    Value* chop_mode = createBaseControl("nova_chop_mode");
    Value* transpose_quantize = createBaseControl("sample_transpose_quantize");
    Output* transpose = createPolyModControl("sample_transpose");
    Output* tune = createPolyModControl("sample_tune");
    Output* level = createPolyModControl("sample_level", true, true);
    Output* pan = createPolyModControl("sample_pan");

    Output* pitch_snap = createMonoModControl("nova_pitch_snap");
    Output* pitch_speed = createMonoModControl("nova_pitch_speed");
    Output* pitch_smooth = createMonoModControl("nova_pitch_smooth");
    Output* pitch_humanize = createMonoModControl("nova_pitch_humanize");
    Value* pitch_note_mask = createBaseControl("nova_pitch_note_mask");
    Output* formant_shift = createMonoModControl("nova_formant_shift");
    Output* vocal_double = createMonoModControl("nova_vocal_double");
    Value* key_root = createBaseControl("nova_key_root");
    Value* key_scale = createBaseControl("nova_key_scale");
    Output* harmony_mix = createMonoModControl("nova_harmony_mix");
    Value* harmony_mode = createBaseControl("nova_harmony_mode");
    Output* pitch_mix = createMonoModControl("nova_pitch_mix");
    Output* vocoder_mix = createMonoModControl("nova_vocoder_mix");
    Value* vocoder_mode = createBaseControl("nova_vocoder_mode");

    sampler_->useInput(input(kReset), SampleSource::kReset);
    sampler_->useInput(input(kMidi), SampleSource::kMidi);
    sampler_->useInput(input(kNoteCount), SampleSource::kNoteCount);
    sampler_->plug(random_phase, SampleSource::kRandomPhase);
    sampler_->plug(keytrack, SampleSource::kKeytrack);
    sampler_->plug(loop, SampleSource::kLoop);
    sampler_->plug(bounce, SampleSource::kBounce);
    sampler_->plug(transpose, SampleSource::kTranspose);
    sampler_->plug(transpose_quantize, SampleSource::kTransposeQuantize);
    sampler_->plug(tune, SampleSource::kTune);
    sampler_->plug(level, SampleSource::kLevel);
    sampler_->plug(pan, SampleSource::kPan);
    sampler_->plug(chop_mode, SampleSource::kChopMode);
    sampler_->useOutput(output(kRaw), SampleSource::kRaw);

    nova_pitch_->plug(sampler_->output(SampleSource::kLevelled), NovaPitchProcessor::kAudio);
    nova_pitch_->plug(pitch_snap, NovaPitchProcessor::kPitchSnap);
    nova_pitch_->plug(pitch_speed, NovaPitchProcessor::kPitchSpeed);
    nova_pitch_->plug(pitch_smooth, NovaPitchProcessor::kPitchSmooth);
    nova_pitch_->plug(pitch_humanize, NovaPitchProcessor::kPitchHumanize);
    nova_pitch_->plug(pitch_note_mask, NovaPitchProcessor::kPitchNoteMask);
    nova_pitch_->plug(formant_shift, NovaPitchProcessor::kFormantShift);
    nova_pitch_->plug(vocal_double, NovaPitchProcessor::kVocalDouble);
    nova_pitch_->plug(key_root, NovaPitchProcessor::kKeyRoot);
    nova_pitch_->plug(key_scale, NovaPitchProcessor::kKeyScale);
    nova_pitch_->plug(harmony_mix, NovaPitchProcessor::kHarmonyMix);
    nova_pitch_->plug(harmony_mode, NovaPitchProcessor::kHarmonyMode);
    nova_pitch_->plug(pitch_mix, NovaPitchProcessor::kPitchMix);
    nova_pitch_->plug(vocoder_mix, NovaPitchProcessor::kVocoderMix);
    nova_pitch_->plug(vocoder_mode, NovaPitchProcessor::kVocoderMode);
    nova_pitch_->useOutput(output(kLevelled), 0);

    addProcessor(sampler_);
    addProcessor(nova_pitch_);
    SynthModule::init();
  }

  void SampleModule::process(int num_samples) {
    bool on = on_->value();

    if (on)
      SynthModule::process(num_samples);
    else if (*was_on_) {
      nova_pitch_->hardReset();
      output(kRaw)->clearBuffer();
      output(kLevelled)->clearBuffer();
      getPhaseOutput()->buffer[0] = 0.0f;
    }

    *was_on_ = on;
  }
} // namespace vital
