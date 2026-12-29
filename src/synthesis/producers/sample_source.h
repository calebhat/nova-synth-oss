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

#include "processor.h"
#include "json/json.h"
#include "utils.h"

#include <array>
#include <atomic>
#include <mutex>
#include <vector>

using json = nlohmann::json;

namespace vital {

  class Sample {
    public:
      static constexpr int kDefaultSampleLength = 44100;
      static constexpr int kUpsampleTimes = 1;
      static constexpr int kBufferSamples = 4;
      static constexpr int kMinSize = 4;
      static constexpr int kMaxSlices = 64;

      struct Slice {
        int midi_note = 36;
        int start_sample = 0;
        int end_sample = 0;
        float pitch_st = 0.0f;
        float gain_db = 0.0f;
        bool reverse = false;
      };

      struct SliceTable {
        std::array<Slice, 128> by_note;
        std::array<bool, 128> has_note{};
        std::array<Slice, kMaxSlices> ordered;
        int count = 0;
        int root_midi = 36;
      };

      struct SampleData {
        SampleData(int l, int sr, bool s) : length(l), sample_rate(sr), stereo(s) { }
        
        int length;
        int sample_rate;
        bool stereo;
        std::vector<std::unique_ptr<mono_float[]>> left_buffers;
        std::vector<std::unique_ptr<mono_float[]>> left_loop_buffers;
        std::vector<std::unique_ptr<mono_float[]>> right_buffers;
        std::vector<std::unique_ptr<mono_float[]>> right_loop_buffers;

        JUCE_LEAK_DETECTOR(SampleData)
      };
    
      Sample();

      void loadSample(const mono_float* buffer, int size, int sample_rate);
      void loadSample(const mono_float* left_buffer, const mono_float* right_buffer, int size, int sample_rate);
      void setName(const std::string& name) { name_ = name; state_version_.fetch_add(1, std::memory_order_release); }
      std::string getName() const { return name_; }
      uint64_t getStateVersion() const { return state_version_.load(std::memory_order_acquire); }
      void setLastBrowsedFile(const std::string& path) { last_browsed_file_ = path; }
      std::string getLastBrowsedFile() const { return last_browsed_file_; }

      force_inline int originalLength() const { return current_data_->length; }
      force_inline int upsampleLength() { return originalLength() * (1 << kUpsampleTimes); }
      force_inline int sampleRate() const { return current_data_->sample_rate; }

      force_inline int activeLength() const { return active_audio_data_.load()->length * (1 << kUpsampleTimes); }
      force_inline int activeSampleRate() const { return active_audio_data_.load()->sample_rate; }

      force_inline const mono_float* buffer() const { return current_data_->left_buffers[kUpsampleTimes].get() + 1; }
      void init();

      int getActiveIndex(mono_float delta) {
        int octaves = utils::ilog2(std::max<int>(delta, 1));
        return std::min(octaves, (int)active_audio_data_.load()->left_buffers.size() - 1);
      }

      force_inline const mono_float* getActiveLeftBuffer(int index) {
        VITAL_ASSERT(index >= 0 && index < active_audio_data_.load()->left_buffers.size());

        return active_audio_data_.load()->left_buffers[index].get();
      }

      force_inline const mono_float* getActiveLeftLoopBuffer(int index) {
        VITAL_ASSERT(index >= 0 && index < active_audio_data_.load()->left_loop_buffers.size());

        return active_audio_data_.load()->left_loop_buffers[index].get();
      }

      force_inline const mono_float* getActiveRightBuffer(int index) {
        if (active_audio_data_.load()->stereo) {
          VITAL_ASSERT(index >= 0 && index < active_audio_data_.load()->right_buffers.size());
          return active_audio_data_.load()->right_buffers[index].get();
        }
        return getActiveLeftBuffer(index);
      }

      force_inline const mono_float* getActiveRightLoopBuffer(int index) {
        if (active_audio_data_.load()->stereo) {
          VITAL_ASSERT(index >= 0 && index < active_audio_data_.load()->right_loop_buffers.size());
          return active_audio_data_.load()->right_loop_buffers[index].get();
        }
        return getActiveLeftLoopBuffer(index);
      }

      force_inline void markUsed() { active_audio_data_ = current_data_; }
      force_inline void markUnused() { active_audio_data_ = nullptr; }

      struct GuideView {
        const mono_float* left = nullptr;
        const mono_float* right = nullptr;
        int length = 0;
        int sample_rate = 48000;
      };

      force_inline GuideView acquireGuideView() {
        markUsed();
        SampleData* d = active_audio_data_.load();
        if (!d || d->length < kMinSize || d->left_buffers.size() <= kUpsampleTimes) {
          markUnused();
          return {};
        }
        const mono_float* l = d->left_buffers[kUpsampleTimes].get() + kBufferSamples;
        const mono_float* r = (d->stereo && d->right_buffers.size() > kUpsampleTimes)
                                  ? (d->right_buffers[kUpsampleTimes].get() + kBufferSamples)
                                  : l;
        return { l, r, d->length, std::max(8000, d->sample_rate) };
      }
      force_inline void releaseGuideView() { markUnused(); }

      void setSlices(const std::vector<Slice>& slices, int root_midi = 36);
      void clearSlices();
      void autoSliceEqual(int count = 16, int root_midi = 36);
      void detectTransients(float sensitivity = 0.5f);
      float getTransientSensitivity() const { return transient_sensitivity_; }
      void autoSliceTransients(int max_slices = 16, int root_midi = 36);
      void rmsMatchSlices(float max_boost_db = 9.0f, float max_cut_db = -9.0f);
      int findNearestZeroCrossing(int sample_pos, int max_radius = 128) const;
      std::vector<int> getTransients() const;
      std::vector<Slice> getSlices() const;
      force_inline const SliceTable& getActiveSliceTable() const {
        return slice_tables_[active_slice_table_.load(std::memory_order_acquire)];
      }

      json stateToJson();
      void jsonToState(json data);

    protected:
      std::string name_;
      std::string last_browsed_file_;
      SampleData* current_data_;
      std::atomic<SampleData*> active_audio_data_;
      std::unique_ptr<SampleData> data_;

      SliceTable slice_tables_[2];
      std::atomic<int> active_slice_table_{0};
      mutable std::mutex slice_write_mutex_;
      std::vector<int> transients_;
      float transient_sensitivity_ = 0.5f;
      std::atomic<uint64_t> state_version_{1};

      JUCE_LEAK_DETECTOR(Sample)
  };

  class SampleSource : public Processor {
    public:
      static constexpr mono_float kMaxTranspose = 96.0f;
      static constexpr mono_float kMinTranspose = -96.0f;
      static constexpr mono_float kMaxAmplitude = 1.41421356237f;

      static constexpr int kNumDownsampleTaps = 55;
      static constexpr int kNumUpsampleTaps = 52;

      enum {
        kReset,
        kMidi,
        kKeytrack,
        kLevel,
        kRandomPhase,
        kTranspose,
        kTransposeQuantize,
        kTune,
        kLoop,
        kBounce,
        kPan,
        kNoteCount,
        kChopMode,
        kNumInputs
      };

      enum {
        kRaw,
        kLevelled,
        kNumOutputs
      };

      SampleSource();

      virtual void process(int num_samples) override;
      virtual Processor* clone() const override { return new SampleSource(*this); }
      Sample* getSample() { return sample_.get(); }
      force_inline Output* getPhaseOutput() const { return phase_output_.get(); }

    private:
      poly_float snapTranspose(poly_float input_midi, poly_float transpose, int quantize);

      poly_float pan_amplitude_;
      int transpose_quantize_;
      poly_float last_quantized_transpose_;
      poly_float sample_index_;
      poly_float sample_fraction_;
      poly_float phase_inc_;
      poly_mask bounce_mask_;
      std::shared_ptr<cr::Output> phase_output_;
      utils::RandomGenerator random_generator_;

      std::shared_ptr<Sample> sample_;

      double slice_pos_[poly_float::kSize];
      double slice_start_[poly_float::kSize];
      double slice_end_[poly_float::kSize];
      double slice_inc_[poly_float::kSize];
      float slice_pitch_st_[poly_float::kSize];
      float slice_gain_[poly_float::kSize];
      int slice_delay_[poly_float::kSize];
      int slice_last_note_[poly_float::kSize];
      bool slice_rev_[poly_float::kSize];
      bool slice_bounce_dir_[poly_float::kSize];
      bool slice_active_[poly_float::kSize];

      JUCE_LEAK_DETECTOR(SampleSource)
  };
} // namespace vital

