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

#include "sample_source.h"
#include "futils.h"
#include "synth_constants.h"

#include <thread>

namespace vital {

  namespace {
    const std::string kDefaultName = "White Noise";
    const mono_float kUpsampleCoefficients[SampleSource::kNumUpsampleTaps] = {
      -0.000159813115702086552469274316479186382f,
      0.000225405365781280835058009159865832771f,
      -0.000378616814007205900686342525673921955f,
      0.000594907533596884547516525643118256994f,
      -0.000890530515941817101682742574553230952f,
      0.001284040046393844676508866342601322685f,
      -0.001796543223638378920792302295694753411f,
      0.002451862103068884121692683208948437823f,
      -0.003276873018553504678107568537370752892f,
      0.004302012661141991003987961050825106213f,
      -0.005561976429934398571952591794342879439f,
      0.007097105459677621741576558633823879063f,
      -0.008955232561651555595050311353588767815f,
      0.011195057708851860467369476737076183781f,
      -0.013890548104646217864033275191104621626f,
      0.017139719620821350365424962092220084742f,
      -0.021077036318492142763503238711564335972f,
      0.025897497908177177783350941808748757467f,
      -0.03189749744607761616776997470878995955f,
      0.039555400754278852160084056777122896165f,
      -0.049699764879031965714162311087420675904f,
      0.063901297378209126476278356676630210131f,
      -0.08553732517833501081128133591846562922f,
      0.123410206086688845061871688812971115112f,
      -0.209837893291539345774765479291090741754f,
      0.63582677174146173815216798175242729485f,
      0.63582677174146173815216798175242729485f,
      -0.209837893291539345774765479291090741754f,
      0.123410206086688845061871688812971115112f,
      -0.08553732517833501081128133591846562922f,
      0.063901297378209126476278356676630210131f,
      -0.049699764879031965714162311087420675904f,
      0.039555400754278852160084056777122896165f,
      -0.03189749744607761616776997470878995955f,
      0.025897497908177177783350941808748757467f,
      -0.021077036318492142763503238711564335972f,
      0.017139719620821350365424962092220084742f,
      -0.013890548104646217864033275191104621626f,
      0.011195057708851860467369476737076183781f,
      -0.008955232561651555595050311353588767815f,
      0.007097105459677621741576558633823879063f,
      -0.005561976429934398571952591794342879439f,
      0.004302012661141991003987961050825106213f,
      -0.003276873018553504678107568537370752892f,
      0.002451862103068884121692683208948437823f,
      -0.001796543223638378920792302295694753411f,
      0.001284040046393844676508866342601322685f,
      -0.000890530515941817101682742574553230952f,
      0.000594907533596884547516525643118256994f,
      -0.000378616814007205900686342525673921955f,
      0.000225405365781280835058009159865832771f,
      -0.000159813115702086552469274316479186382f
    };

    const mono_float kDownsampleCoefficients[SampleSource::kNumDownsampleTaps] = {
      -0.0013796309221920304f,
      -0.0008322130675804714f,
      0.0030100376204235577f,
      0.00666031332700994f,
      0.0040620073330527315f,
      -0.003019073425031439f,
      -0.004450269579432283f,
      0.0030526281279541555f,
      0.007614361286489334f,
      -0.000546514301955849f,
      -0.010099270019478761f,
      -0.003465846383906444f,
      0.011760981765402261f,
      0.009402148654924303f,
      -0.011429260748035207f,
      -0.016935843679984037f,
      0.008026778073943279f,
      0.025557280950428782f,
      -0.0002093220301655805f,
      -0.03448379812688787f,
      -0.013983156365753766f,
      0.04279770831566429f,
      0.03889228625534586f,
      -0.049566024787935245f,
      -0.09025827224454164f,
      0.05398926693924448f,
      0.31285587793730246f,
      0.4444714418837066f,
      0.31285587793730246f,
      0.05398926693924448f,
      -0.09025827224454164f,
      -0.049566024787935245f,
      0.03889228625534586f,
      0.04279770831566429f,
      -0.013983156365753766f,
      -0.03448379812688787f,
      -0.0002093220301655805f,
      0.025557280950428782f,
      0.008026778073943279f,
      -0.016935843679984037f,
      -0.011429260748035207f,
      0.009402148654924303f,
      0.011760981765402261f,
      -0.003465846383906444f,
      -0.010099270019478761f,
      -0.000546514301955849f,
      0.007614361286489334f,
      0.0030526281279541555f,
      -0.004450269579432283f,
      -0.003019073425031439f,
      0.0040620073330527315f,
      0.00666031332700994f,
      0.0030100376204235577f,
      -0.0008322130675804714f,
      -0.0013796309221920304f
    };

    force_inline mono_float getFilteredSample(const mono_float* buffer, int index, int size) {
      int radius = SampleSource::kNumDownsampleTaps / 2;
      int start = std::max(0, index - radius);
      int end = std::min(size - 1, index + radius);
      mono_float total = 0.0f;
      for (int i = start; i <= end; ++i) {
        mono_float coefficient = kDownsampleCoefficients[i - index + radius];
        total += coefficient *  buffer[i];
      }
      return total;
    }

    force_inline mono_float getFilteredLoopSample(const mono_float* buffer, int index, int size) {
      int radius = SampleSource::kNumDownsampleTaps / 2;
      int start = index - radius;
      int end = index + radius;
      mono_float total = 0.0f;
      for (int i = start; i <= end; ++i) {
        int buffer_index = (i + size * radius) % size;
        mono_float coefficient = kDownsampleCoefficients[i - index + radius];
        total += coefficient * buffer[buffer_index];
      }
      return total;
    }


    force_inline mono_float getInterpolatedSample(const mono_float* buffer, int index, int size) {
      int radius = SampleSource::kNumUpsampleTaps / 2;
      int start = std::max(0, index - radius + 1);
      int end = std::min(size - 1, index + radius);
      mono_float total = 0.0f;
      for (int i = start; i <= end; ++i) {
        int coefficient_index = i - index + radius - 1;
        VITAL_ASSERT(coefficient_index >= 0 && coefficient_index < SampleSource::kNumUpsampleTaps);
        mono_float coefficient = kUpsampleCoefficients[coefficient_index];
        total += coefficient * buffer[i];
      }
      return total;
    }

    void upsample(const mono_float* original, mono_float* dest, int original_size, int dest_size) {
      for (int i = 0; i < original_size; ++i) {
        float value1 = original[i];
        float value2 = getInterpolatedSample(original, i, original_size);
        dest[2 * i] = value1;
        dest[2 * i + 1] = value2;
      }
    }

    void downsample(const mono_float* original, mono_float* dest, int original_size, int dest_size) {
      for (int i = 0; i < dest_size; ++i)
        dest[i] = getFilteredSample(original, 2 * i, original_size);
    }

    void downsampleLoop(const mono_float* original, mono_float* dest, int original_size, int dest_size) {
      for (int i = 0; i < dest_size; ++i)
        dest[i] = getFilteredLoopSample(original, 2 * i, original_size);
    }

    void createBandLimitedBuffers(std::vector<std::unique_ptr<mono_float[]>>& destination,
                                  std::vector<std::unique_ptr<mono_float[]>>& loop_destination,
                                  const mono_float* buffer, int size) {
      destination.push_back(std::make_unique<mono_float[]>(size + 2 * Sample::kBufferSamples));
      loop_destination.push_back(std::make_unique<mono_float[]>(size + 2 * Sample::kBufferSamples));

      mono_float* play_buffer = destination.back().get();
      mono_float* loop_buffer = loop_destination.back().get();
      memcpy(play_buffer + Sample::kBufferSamples, buffer, size * sizeof(mono_float));
      memcpy(loop_buffer + Sample::kBufferSamples, buffer, size * sizeof(mono_float));

      for (int i = 0; i < Sample::kBufferSamples; ++i) {
        play_buffer[i] = 0.0f;
        play_buffer[size + Sample::kBufferSamples + i] = 0.0f;

        loop_buffer[i] = loop_buffer[size + i];
        loop_buffer[size + Sample::kBufferSamples + i] = loop_buffer[Sample::kBufferSamples + i];
      }

      int current_size = size;
      for (int i = 0; i < Sample::kUpsampleTimes; ++i) {
        int upsampled_size = current_size * 2;
        int num_samples = upsampled_size + 2 * Sample::kBufferSamples;
        destination.insert(destination.begin(), std::make_unique<mono_float[]>(num_samples));
        loop_destination.insert(loop_destination.begin(), std::make_unique<mono_float[]>(num_samples));

        mono_float* next_buffer = destination.front().get();
        mono_float* next_loop_buffer = loop_destination.front().get();

        upsample(play_buffer + Sample::kBufferSamples, next_buffer + Sample::kBufferSamples,
                 current_size, upsampled_size);
        memcpy(next_loop_buffer, next_buffer, num_samples * sizeof(mono_float));
        current_size = upsampled_size;
      }

      play_buffer = destination.back().get();
      loop_buffer = loop_destination.back().get();
      current_size = size;

      while (current_size >= Sample::kMinSize) {
        int next_size = (current_size + 1) / 2;
        destination.push_back(std::make_unique<mono_float[]>(next_size + 2 * Sample::kBufferSamples));
        loop_destination.push_back(std::make_unique<mono_float[]>(next_size + 2 * Sample::kBufferSamples));

        mono_float* next_buffer = destination.back().get();
        mono_float* next_loop_buffer = loop_destination.back().get();

        downsample(play_buffer + Sample::kBufferSamples, next_buffer + Sample::kBufferSamples,
                   current_size, next_size);
        downsampleLoop(loop_buffer + Sample::kBufferSamples, next_loop_buffer + Sample::kBufferSamples,
                       current_size, next_size);

        for (int i = 0; i < Sample::kBufferSamples; ++i) {
          next_buffer[i] = 0.0f;
          next_buffer[next_size + Sample::kBufferSamples + i] = 0.0f;

          next_loop_buffer[i] = loop_buffer[next_size + i];
          next_loop_buffer[next_size + Sample::kBufferSamples + i] = next_loop_buffer[Sample::kBufferSamples + i];
        }

        play_buffer = next_buffer;
        loop_buffer = next_loop_buffer;
        current_size = next_size;
      }
    }
  }

  Sample::Sample() : name_(kDefaultName), current_data_(nullptr), active_audio_data_(nullptr) {
    init();
  }

  void Sample::loadSample(const mono_float* buffer, int size, int sample_rate) {
    static constexpr int kMaxSize = 1764000;

    VITAL_ASSERT(active_audio_data_.is_lock_free());

    size = std::min(size, kMaxSize);
    std::unique_ptr<SampleData> old_data = std::move(data_);
    data_ = std::make_unique<SampleData>(size, sample_rate, false);
    createBandLimitedBuffers(data_->left_buffers, data_->left_loop_buffers, buffer, size);

    current_data_ = data_.get();
    while (active_audio_data_.load())
      std::this_thread::yield(); // Wait for audio thread to finish using old_data.
    detectTransients(transient_sensitivity_);
    state_version_.fetch_add(1, std::memory_order_release);
  }

  void Sample::loadSample(const mono_float* left_buffer, const mono_float* right_buffer, int size, int sample_rate) {
    std::unique_ptr<SampleData> old_data = std::move(data_);
    data_ = std::make_unique<SampleData>(size, sample_rate, true);
    createBandLimitedBuffers(data_->left_buffers, data_->left_loop_buffers, left_buffer, size);
    createBandLimitedBuffers(data_->right_buffers, data_->right_loop_buffers, right_buffer, size);

    current_data_ = data_.get();
    while (active_audio_data_.load())
      std::this_thread::yield(); // Wait for audio thread to finish using old_data.
    detectTransients(transient_sensitivity_);
    state_version_.fetch_add(1, std::memory_order_release);
  }

  void Sample::init() {
    name_ = kDefaultName;
    mono_float buffer[kDefaultSampleLength];
    utils::RandomGenerator random_generator(-0.9f, 0.9f);

    for (int i = 0; i < kDefaultSampleLength; ++i)
      buffer[i] = random_generator.next();

    loadSample(buffer, kDefaultSampleLength, kDefaultSampleRate);
  }

  void Sample::setSlices(const std::vector<Slice>& slices, int root_midi) {
    std::lock_guard<std::mutex> lock(slice_write_mutex_);
    int cur = active_slice_table_.load(std::memory_order_relaxed);
    int next = 1 - cur;
    SliceTable& dst = slice_tables_[next];
    dst.has_note.fill(false);
    dst.count = 0;
    dst.root_midi = std::clamp(root_midi, 0, 127);

    int max_len = current_data_ ? current_data_->length : kDefaultSampleLength;
    for (const Slice& raw : slices) {
      if (dst.count >= kMaxSlices)
        break;
      Slice s = raw;
      s.midi_note = std::clamp(s.midi_note, 0, 127);
      s.start_sample = std::clamp(s.start_sample, 0, std::max(0, max_len - 1));
      s.end_sample = std::clamp(s.end_sample, s.start_sample + 1, std::max(1, max_len));
      s.pitch_st = std::clamp(s.pitch_st, -48.0f, 48.0f);
      s.gain_db = std::clamp(s.gain_db, -36.0f, 18.0f);
      dst.by_note[static_cast<size_t>(s.midi_note)] = s;
      dst.has_note[static_cast<size_t>(s.midi_note)] = true;
      dst.ordered[static_cast<size_t>(dst.count++)] = s;
    }
    active_slice_table_.store(next, std::memory_order_release);
    state_version_.fetch_add(1, std::memory_order_release);
  }

  void Sample::clearSlices() {
    setSlices({}, 36);
  }

  void Sample::autoSliceEqual(int count, int root_midi) {
    int n = std::clamp(count, 1, kMaxSlices);
    int total = current_data_ ? current_data_->length : kDefaultSampleLength;
    std::vector<Slice> slices;
    slices.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
      Slice s;
      s.midi_note = std::clamp(root_midi + i, 0, 127);
      s.start_sample = static_cast<int>((static_cast<int64_t>(i) * total) / n);
      s.end_sample = static_cast<int>((static_cast<int64_t>(i + 1) * total) / n);
      if (s.end_sample <= s.start_sample)
        s.end_sample = std::min(total, s.start_sample + 1);
      slices.push_back(s);
    }
    setSlices(slices, root_midi);
  }

  int Sample::findNearestZeroCrossing(int sample_pos, int max_radius) const {
    if (!current_data_ || current_data_->length < 4 || current_data_->left_buffers.size() <= kUpsampleTimes)
      return std::max(0, sample_pos);
    int len = current_data_->length;
    const mono_float* buf = current_data_->left_buffers[kUpsampleTimes].get() + kBufferSamples;
    int center = std::clamp(sample_pos, 1, len - 2);
    int best = center;
    float best_abs = std::abs(buf[center]);
    int rad = std::clamp(max_radius, 8, 512);
    for (int d = 0; d <= rad; ++d) {
      int p1 = center - d;
      if (p1 >= 1 && p1 < len - 1) {
        float a = buf[p1 - 1];
        float b = buf[p1];
        if ((a <= 0.0f && b >= 0.0f) || (a >= 0.0f && b <= 0.0f))
          return p1;
        if (std::abs(b) < best_abs) {
          best_abs = std::abs(b);
          best = p1;
        }
      }
      int p2 = center + d;
      if (d > 0 && p2 >= 1 && p2 < len - 1) {
        float a = buf[p2 - 1];
        float b = buf[p2];
        if ((a <= 0.0f && b >= 0.0f) || (a >= 0.0f && b <= 0.0f))
          return p2;
        if (std::abs(b) < best_abs) {
          best_abs = std::abs(b);
          best = p2;
        }
      }
    }
    return best;
  }

  void Sample::detectTransients(float sensitivity) {
    transient_sensitivity_ = std::clamp(sensitivity, 0.05f, 1.0f);
    float med_mult = 2.2f;
    float flux_floor = 0.045f;
    int gap_div = 20; // 50ms at 0.5f
    if (transient_sensitivity_ <= 0.5f) {
      float t = (transient_sensitivity_ - 0.05f) / 0.45f;
      med_mult = 3.6f + (2.2f - 3.6f) * t;
      flux_floor = 0.095f + (0.045f - 0.095f) * t;
      gap_div = static_cast<int>(std::lround(12.0f + (20.0f - 12.0f) * t));
    }
    else {
      float t = (transient_sensitivity_ - 0.5f) / 0.5f;
      med_mult = 2.2f + (1.10f - 2.2f) * t;
      flux_floor = 0.045f + (0.015f - 0.045f) * t;
      gap_div = static_cast<int>(std::lround(20.0f + (35.0f - 20.0f) * t));
    }

    std::vector<int> found;
    if (current_data_ && current_data_->length >= 512 && current_data_->left_buffers.size() > kUpsampleTimes) {
      int len = current_data_->length;
      int sr = std::max(8000, current_data_->sample_rate);
      const mono_float* buf_l = current_data_->left_buffers[kUpsampleTimes].get() + kBufferSamples;
      const mono_float* buf_r = (current_data_->stereo && current_data_->right_buffers.size() > kUpsampleTimes)
                                    ? (current_data_->right_buffers[kUpsampleTimes].get() + kBufferSamples)
                                    : buf_l;

      // ~5ms hop HF pre-emphasis (y[n] = x[n] - 0.85*x[n-1]) RMS energy & positive flux
      int hop = std::max(64, sr / 200);
      int num_hops = len / hop;
      if (num_hops >= 4) {
        std::vector<float> energy(static_cast<size_t>(num_hops), 0.0f);
        float prev_x = 0.0f;
        for (int h = 0; h < num_hops; ++h) {
          int start = h * hop;
          int end = std::min(len, start + hop);
          double acc = 0.0;
          for (int i = start; i < end; ++i) {
            float x = 0.5f * (buf_l[i] + buf_r[i]);
            float hp = x - 0.85f * prev_x;
            prev_x = x;
            acc += static_cast<double>(hp) * hp;
          }
          energy[static_cast<size_t>(h)] = static_cast<float>(std::sqrt(acc / std::max(1, end - start)));
        }

        std::vector<float> flux(static_cast<size_t>(num_hops), 0.0f);
        float max_flux = 0.0f;
        for (int h = 1; h < num_hops; ++h) {
          float df = std::max(0.0f, energy[static_cast<size_t>(h)] - energy[static_cast<size_t>(h - 1)]);
          flux[static_cast<size_t>(h)] = df;
          max_flux = std::max(max_flux, df);
        }

        if (max_flux > 1e-5f) {
          int win_rad = std::max(6, (sr / 7) / hop); // ~140ms local median window
          int min_gap_hops = std::max(4, (sr / std::max(8, gap_div)) / hop);
          int last_picked = -min_gap_hops;
          std::vector<float> scratch;
          scratch.reserve(static_cast<size_t>(2 * win_rad + 1));

          for (int h = 1; h < num_hops - 1; ++h) {
            if (h - last_picked < min_gap_hops)
              continue;
            float f = flux[static_cast<size_t>(h)];
            if (f < flux[static_cast<size_t>(h - 1)] || f < flux[static_cast<size_t>(h + 1)])
              continue;
            scratch.clear();
            int lo = std::max(0, h - win_rad);
            int hi = std::min(num_hops - 1, h + win_rad);
            for (int k = lo; k <= hi; ++k)
              scratch.push_back(flux[static_cast<size_t>(k)]);
            size_t mid = scratch.size() / 2;
            std::nth_element(scratch.begin(), scratch.begin() + mid, scratch.end());
            float med = scratch[mid];
            float thresh = med * med_mult + max_flux * flux_floor;
            if (f > thresh) {
              // Back up ~2ms before attack peak and snap to nearest zero-crossing
              int raw_sample = std::max(0, h * hop - sr / 500);
              int zc = findNearestZeroCrossing(raw_sample, std::max(32, sr / 400));
              found.push_back(zc);
              last_picked = h;
              if (found.size() >= 128)
                break;
            }
          }
        }
      }
    }

    std::lock_guard<std::mutex> lock(slice_write_mutex_);
    transients_ = std::move(found);
  }

  std::vector<int> Sample::getTransients() const {
    std::lock_guard<std::mutex> lock(slice_write_mutex_);
    return transients_;
  }

  void Sample::autoSliceTransients(int max_slices, int root_midi) {
    int limit = std::clamp(max_slices, 1, kMaxSlices);
    int total = current_data_ ? current_data_->length : kDefaultSampleLength;
    std::vector<int> tr = getTransients();
    if (tr.size() < 2) {
      autoSliceEqual(limit, root_midi);
      return;
    }

    // Ensure sample start or first strong transient is included; downsample evenly if > limit
    std::vector<int> starts;
    if (static_cast<int>(tr.size()) <= limit) {
      starts = tr;
    }
    else {
      starts.reserve(static_cast<size_t>(limit));
      for (int i = 0; i < limit; ++i) {
        size_t idx = static_cast<size_t>(std::llround(static_cast<double>(i) * (tr.size() - 1) / std::max(1, limit - 1)));
        int s = tr[std::min(idx, tr.size() - 1)];
        if (starts.empty() || s > starts.back() + 64)
          starts.push_back(s);
      }
    }

    std::vector<Slice> slices;
    slices.reserve(starts.size());
    for (size_t i = 0; i < starts.size(); ++i) {
      Slice s;
      s.midi_note = std::clamp(root_midi + static_cast<int>(i), 0, 127);
      s.start_sample = starts[i];
      s.end_sample = (i + 1 < starts.size()) ? starts[i + 1] : total;
      if (s.end_sample <= s.start_sample)
        s.end_sample = std::min(total, s.start_sample + 256);
      slices.push_back(s);
    }
    setSlices(slices, root_midi);
  }

  void Sample::rmsMatchSlices(float max_boost_db, float max_cut_db) {
    if (!current_data_ || current_data_->length < 16 || current_data_->left_buffers.size() <= kUpsampleTimes)
      return;
    std::vector<Slice> slices = getSlices();
    if (slices.size() < 2)
      return;

    int len = current_data_->length;
    const mono_float* buf_l = current_data_->left_buffers[kUpsampleTimes].get() + kBufferSamples;
    const mono_float* buf_r = (current_data_->stereo && current_data_->right_buffers.size() > kUpsampleTimes)
                                  ? (current_data_->right_buffers[kUpsampleTimes].get() + kBufferSamples)
                                  : buf_l;

    std::vector<float> slice_rms(slices.size(), 0.0f);
    std::vector<float> active_rms;
    active_rms.reserve(slices.size());

    for (size_t i = 0; i < slices.size(); ++i) {
      int s0 = std::clamp(slices[i].start_sample, 0, len - 1);
      int s1 = std::clamp(slices[i].end_sample, s0 + 1, len);
      double acc = 0.0;
      for (int s = s0; s < s1; ++s) {
        double l = static_cast<double>(buf_l[s]);
        double r = static_cast<double>(buf_r[s]);
        acc += 0.5 * (l * l + r * r);
      }
      float rms = static_cast<float>(std::sqrt(acc / std::max(1, s1 - s0)));
      slice_rms[i] = rms;
      if (rms > 1.5e-3f)
        active_rms.push_back(rms);
    }

    if (active_rms.size() < 2)
      return;

    std::sort(active_rms.begin(), active_rms.end());
    float target_rms = active_rms[active_rms.size() / 2];

    for (size_t i = 0; i < slices.size(); ++i) {
      if (slice_rms[i] > 1.5e-3f) {
        float db = 20.0f * std::log10(target_rms / slice_rms[i]);
        slices[i].gain_db = std::clamp(db, max_cut_db, max_boost_db);
      }
      else {
        slices[i].gain_db = 0.0f;
      }
    }

    int root_midi = getActiveSliceTable().root_midi;
    setSlices(slices, root_midi);
  }

  std::vector<Sample::Slice> Sample::getSlices() const {
    const SliceTable& st = getActiveSliceTable();
    std::vector<Slice> out;
    out.reserve(static_cast<size_t>(st.count));
    for (int i = 0; i < st.count; ++i)
      out.push_back(st.ordered[static_cast<size_t>(i)]);
    return out;
  }

  json Sample::stateToJson() {
    json data;
    data["name"] = name_;
    data["length"] = data_->length;
    data["sample_rate"] = data_->sample_rate;
    std::unique_ptr<int16_t[]> pcm_data = std::make_unique<int16_t[]>(data_->length);
    utils::floatToPcmData(pcm_data.get(), data_->left_buffers[kUpsampleTimes].get(), data_->length);
    String encoded = Base64::toBase64(pcm_data.get(), sizeof(int16_t) * data_->length);
    data["samples"] = encoded.toStdString();
    if (data_->stereo) {
      utils::floatToPcmData(pcm_data.get(), data_->right_buffers[kUpsampleTimes].get(), data_->length);
      String encoded_stereo = Base64::toBase64(pcm_data.get(), sizeof(int16_t) * data_->length);
      data["samples_stereo"] = encoded_stereo.toStdString();
    }
    const SliceTable& st = getActiveSliceTable();
    if (st.count > 0) {
      json arr = json::array();
      for (int i = 0; i < st.count; ++i) {
        const Slice& s = st.ordered[static_cast<size_t>(i)];
        arr.push_back({
          {"midi", s.midi_note},
          {"start", s.start_sample},
          {"end", s.end_sample},
          {"pitch_st", s.pitch_st},
          {"gain_db", s.gain_db},
          {"reverse", s.reverse}
        });
      }
      data["slices"] = arr;
      data["slice_root"] = st.root_midi;
    }
    return data;
  }

  void Sample::jsonToState(json data) {
    name_ = "";
    if (data.count("name"))
      name_ = data["name"].get<std::string>();

    int length = data["length"];
    int sample_rate = data["sample_rate"];

    MemoryOutputStream decoded(length * sizeof(int16_t));
    std::string wave_data = data["samples"];
    Base64::convertFromBase64(decoded, wave_data);
    std::unique_ptr<int16_t[]> pcm_data = std::make_unique<int16_t[]>(length);
    memcpy(pcm_data.get(), decoded.getData(), length * sizeof(int16_t));
    std::unique_ptr<mono_float[]> buffer = std::make_unique<mono_float[]>(length);
    utils::pcmToFloatData(buffer.get(), pcm_data.get(), length);

    if (data.count("samples_stereo")) {
      MemoryOutputStream decoded_stereo(length * sizeof(int16_t));
      std::string wave_data_stereo = data["samples_stereo"];
      Base64::convertFromBase64(decoded_stereo, wave_data_stereo);
      std::unique_ptr<int16_t[]> pcm_data_stereo = std::make_unique<int16_t[]>(length);
      memcpy(pcm_data_stereo.get(), decoded_stereo.getData(), length * sizeof(int16_t));

      std::unique_ptr<mono_float[]> buffer_stereo = std::make_unique<mono_float[]>(length);
      utils::pcmToFloatData(buffer_stereo.get(), pcm_data_stereo.get(), length);
      loadSample(buffer.get(), buffer_stereo.get(), length, sample_rate);
    }
    else
      loadSample(buffer.get(), length, sample_rate);

    if (data.count("slices") && data["slices"].is_array()) {
      std::vector<Slice> parsed;
      int root = data.value("slice_root", 36);
      for (const json& item : data["slices"]) {
        if (!item.is_object())
          continue;
        Slice s;
        s.midi_note = item.value("midi", item.value("midi_note", 36));
        s.start_sample = item.value("start", item.value("start_sample", 0));
        s.end_sample = item.value("end", item.value("end_sample", length));
        s.pitch_st = item.value("pitch_st", 0.0f);
        s.gain_db = item.value("gain_db", 0.0f);
        s.reverse = item.value("reverse", false);
        parsed.push_back(s);
      }
      setSlices(parsed, root);
    }
    else {
      clearSlices();
    }
  }

  SampleSource::SampleSource() : Processor(kNumInputs, kNumOutputs), pan_amplitude_(0.0f), phase_inc_(0.0f),
                                 random_generator_(0.0f, 1.0f) {
    transpose_quantize_ = 0;
    last_quantized_transpose_ = 0.0f;
    sample_index_ = 0;
    sample_fraction_ = 0.0f;

    sample_ = std::make_shared<Sample>();
    phase_output_ = std::make_shared<cr::Output>();

    for (size_t i = 0; i < poly_float::kSize; ++i) {
      slice_pos_[i] = 0.0;
      slice_start_[i] = 0.0;
      slice_end_[i] = 1.0;
      slice_inc_[i] = 1.0;
      slice_pitch_st_[i] = 0.0f;
      slice_gain_[i] = 1.0f;
      slice_delay_[i] = 0;
      slice_last_note_[i] = -1;
      slice_rev_[i] = false;
      slice_bounce_dir_[i] = false;
      slice_active_[i] = false;
    }
  }

  void SampleSource::process(int num_samples) {
    sample_->markUsed();

    poly_float current_pan_amplitude = pan_amplitude_;
    poly_float input_pan = utils::clamp(input(kPan)->at(0), -1.0f, 1.0f);
    pan_amplitude_ = futils::panAmplitude(input_pan);

    int chop_mode = input(kChopMode)->source ? std::clamp(static_cast<int>(std::lround(input(kChopMode)->at(0)[0])), 0, 3) : 0;
    if (chop_mode >= 1) {
      int audio_length = sample_->activeLength();
      int orig_length = std::max(1, audio_length >> Sample::kUpsampleTimes);
      double up_scale = static_cast<double>(1 << Sample::kUpsampleTimes);
      double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
      double sr_ratio = static_cast<double>(sample_->activeSampleRate()) / sr;
      bool loop = input(kLoop)->at(0)[0] != 0.0f;
      bool bounce = input(kBounce)->at(0)[0] != 0.0f;
      poly_mask reset_mask = getResetMask(kReset);
      poly_int reset_offset_int = input(kReset)->source->trigger_offset;
      current_pan_amplitude = utils::maskLoad(current_pan_amplitude, pan_amplitude_, reset_mask);

      const Sample::SliceTable& st = sample_->getActiveSliceTable();
      poly_float global_tr = input(kTranspose)->at(0) + input(kTune)->at(0);
      int last_sample_idx = std::max(0, num_samples - 1);
      bool midi_is_cr = input(kMidi)->source->isControlRate();

      auto lookupSlice = [&](int note) -> Sample::Slice {
        Sample::Slice sl;
        if (chop_mode == 2) {
          int auto_n = 16;
          int idx = ((note - 36) % auto_n + auto_n) % auto_n;
          sl.midi_note = note;
          sl.start_sample = static_cast<int>((static_cast<int64_t>(idx) * orig_length) / auto_n);
          sl.end_sample = static_cast<int>((static_cast<int64_t>(idx + 1) * orig_length) / auto_n);
          sl.pitch_st = 0.0f;
          sl.gain_db = 0.0f;
          sl.reverse = false;
        }
        else if (st.count > 0 && st.has_note[static_cast<size_t>(note)]) {
          sl = st.by_note[static_cast<size_t>(note)];
        }
        else if (st.count > 0) {
          int idx = ((note - st.root_midi) % st.count + st.count) % st.count;
          sl = st.ordered[static_cast<size_t>(idx)];
        }
        else {
          int auto_n = 16;
          int idx = ((note - 36) % auto_n + auto_n) % auto_n;
          sl.midi_note = note;
          sl.start_sample = static_cast<int>((static_cast<int64_t>(idx) * orig_length) / auto_n);
          sl.end_sample = static_cast<int>((static_cast<int64_t>(idx + 1) * orig_length) / auto_n);
          sl.pitch_st = 0.0f;
          sl.gain_db = 0.0f;
          sl.reverse = false;
        }
        return sl;
      };

      for (size_t v = 0; v < poly_float::kSize; ++v) {
        int trig_off = std::clamp(static_cast<int>(reset_offset_int[v]), 0, last_sample_idx);
        int midi_read_idx = midi_is_cr ? 0 : (reset_mask[v] != 0 ? trig_off : last_sample_idx);
        int note = std::clamp(static_cast<int>(std::lround(input(kMidi)->at(midi_read_idx)[v])), 0, 127);

        if (reset_mask[v] != 0) {
          Sample::Slice sl = lookupSlice(note);
          double s_up = std::clamp(static_cast<double>(sl.start_sample) * up_scale, 0.0, static_cast<double>(std::max(0, audio_length - 2)));
          double e_up = std::clamp(static_cast<double>(sl.end_sample) * up_scale, s_up + 2.0, static_cast<double>(std::max(2, audio_length)));
          double total_st = static_cast<double>(sl.pitch_st) + static_cast<double>(global_tr[v]);
          double inc = std::pow(2.0, std::clamp(total_st, -48.0, 48.0) / 12.0) * sr_ratio * up_scale;

          slice_start_[v] = s_up;
          slice_end_[v] = e_up;
          slice_pitch_st_[v] = sl.pitch_st;
          slice_rev_[v] = sl.reverse;
          slice_bounce_dir_[v] = sl.reverse;
          slice_inc_[v] = sl.reverse ? -inc : inc;
          slice_gain_[v] = std::pow(10.0f, sl.gain_db / 20.0f);
          slice_delay_[v] = trig_off;
          slice_last_note_[v] = note;
          slice_pos_[v] = sl.reverse ? (e_up - 1.0) : s_up;
          slice_active_[v] = true;
        }
        else if (slice_active_[v]) {
          // Keep slice playback rate synced with live transpose/tune modulation & per-slice pitch_st
          double total_st = static_cast<double>(slice_pitch_st_[v]) + static_cast<double>(global_tr[v]);
          double mag = std::pow(2.0, std::clamp(total_st, -48.0, 48.0) / 12.0) * sr_ratio * up_scale;
          slice_inc_[v] = slice_bounce_dir_[v] ? -mag : mag;
        }
      }

      const mono_float* buf_l = sample_->getActiveLeftBuffer(0) + Sample::kBufferSamples;
      const mono_float* buf_r = sample_->getActiveRightBuffer(0) + Sample::kBufferSamples;
      poly_float* raw_output = output(kRaw)->buffer;
      double fade_base = std::max(16.0, 0.002 * sr); // 2ms click-free fade-in/out

      for (int i = 0; i < num_samples; ++i) {
        float lane_vals[poly_float::kSize];
        for (size_t v = 0; v < poly_float::kSize; ++v) {
          if (!slice_active_[v]) {
            lane_vals[v] = 0.0f;
            continue;
          }
          if (slice_delay_[v] > 0) {
            --slice_delay_[v];
            lane_vals[v] = 0.0f;
            continue;
          }
          double p = slice_pos_[v];
          double s_up = slice_start_[v];
          double e_up = slice_end_[v];
          if (p < s_up || p >= e_up) {
            if (loop) {
              double span = std::max(2.0, e_up - s_up);
              if (bounce) {
                if (p >= e_up) {
                  p = std::max(s_up, e_up - 1.0 - (p - e_up));
                  slice_bounce_dir_[v] = true;
                  slice_inc_[v] = -std::abs(slice_inc_[v]);
                }
                else {
                  p = std::min(e_up - 1.0, s_up + (s_up - p));
                  slice_bounce_dir_[v] = false;
                  slice_inc_[v] = std::abs(slice_inc_[v]);
                }
              }
              else if (slice_rev_[v])
                p = e_up - 1.0 - std::fmod(s_up - p, span);
              else
                p = s_up + std::fmod(p - s_up, span);
              slice_pos_[v] = p;
            }
            else {
              slice_active_[v] = false;
              lane_vals[v] = 0.0f;
              continue;
            }
          }

          int idx0 = std::clamp(static_cast<int>(std::floor(p)), 0, std::max(0, audio_length - 1));
          int idx1 = std::min(idx0 + 1, std::max(0, audio_length - 1));
          float frac = static_cast<float>(p - static_cast<double>(idx0));
          const mono_float* buf = (v % 2) ? buf_r : buf_l;
          float sample_val = buf[idx0] + frac * (buf[idx1] - buf[idx0]);

          // 2ms de-click envelope at slice start and end
          double fade_up = std::min(0.45 * (e_up - s_up), fade_base * std::abs(slice_inc_[v]));
          double d_start = slice_rev_[v] ? (e_up - p) : (p - s_up);
          double d_end = slice_rev_[v] ? (p - s_up) : (e_up - p);
          double env = 1.0;
          if (fade_up > 1.0) {
            if (d_start < fade_up) env = std::min(env, std::clamp(d_start / fade_up, 0.0, 1.0));
            if (d_end < fade_up) env = std::min(env, std::clamp(d_end / fade_up, 0.0, 1.0));
          }
          lane_vals[v] = sample_val * slice_gain_[v] * static_cast<float>(env);

          slice_pos_[v] = p + slice_inc_[v];
        }
        raw_output[i] = poly_float(lane_vals[0], lane_vals[1], lane_vals[2], lane_vals[3]);
      }

      if (reset_mask.anyMask())
        clearOutputBufferForReset(reset_mask, kReset, kRaw);

      mono_float sample_inc = 1.0f / std::max(1, num_samples);
      poly_float delta_pan_amplitude = (pan_amplitude_ - current_pan_amplitude) * sample_inc;
      const poly_float* level_input = input(kLevel)->source->buffer;
      poly_float* levelled_output = output(kLevelled)->buffer;
      poly_float zero = 0.0f;
      poly_float max_amp = kMaxAmplitude;
      for (int i = 0; i < num_samples; ++i) {
        current_pan_amplitude += delta_pan_amplitude;
        poly_float level = utils::clamp(level_input[i], zero, max_amp);
        levelled_output[i] = current_pan_amplitude * level * level * raw_output[i];
      }

      float inv_len = 1.0f / static_cast<float>(std::max(1, audio_length));
      poly_float phase(
          slice_active_[0] ? static_cast<float>(slice_pos_[0]) * inv_len : 0.0f,
          slice_active_[1] ? static_cast<float>(slice_pos_[1]) * inv_len : 0.0f,
          slice_active_[2] ? static_cast<float>(slice_pos_[2]) * inv_len : 0.0f,
          slice_active_[3] ? static_cast<float>(slice_pos_[3]) * inv_len : 0.0f);
      phase_output_->buffer[0] = utils::encodePhaseAndVoice(phase, input(kNoteCount)->at(0));
      sample_->markUnused();
      return;
    }

    poly_float input_midi = 0.0f;
    if (input(kKeytrack)->at(0)[0])
      input_midi = input(kMidi)->at(0) - kMidiTrackCenter;

    int transpose_quantize = static_cast<int>(input(kTransposeQuantize)->at(0)[0]);
    poly_float transpose = snapTranspose(input_midi, input(kTranspose)->at(0), transpose_quantize);
    transpose = utils::clamp(transpose + input(kTune)->at(0), kMinTranspose, kMaxTranspose);

    mono_float sample_rate_ratio = (1.0f * sample_->activeSampleRate()) / getSampleRate();
    poly_float current_phase_inc = phase_inc_;
    phase_inc_ = utils::centsToRatio(transpose * kCentsPerNote) * sample_rate_ratio * (1 << Sample::kUpsampleTimes);

    int audio_length = sample_->activeLength();
    poly_mask reset_mask = getResetMask(kReset);
    poly_float reset_offset = utils::toFloat(input(kReset)->source->trigger_offset);
    current_pan_amplitude = utils::maskLoad(current_pan_amplitude, pan_amplitude_, reset_mask);
    current_phase_inc = utils::maskLoad(current_phase_inc, phase_inc_, reset_mask);
    bounce_mask_ = bounce_mask_ & ~reset_mask;
    reset_offset *= current_phase_inc;
    
    poly_float reset_value = -reset_offset;
    if (input(kRandomPhase)->at(0)[0]) {
      reset_value = random_generator_.next() * audio_length;
      reset_value = utils::maskLoad(reset_value, random_generator_.next() * audio_length, constants::kFirstMask);
      reset_value -= reset_offset;
    }
    
    sample_index_ = utils::maskLoad(sample_index_, utils::floor(reset_value), reset_mask);
    sample_fraction_ = utils::maskLoad(sample_fraction_, reset_value - sample_index_, reset_mask);

    bool loop = input(kLoop)->at(0)[0] != 0.0f;
    poly_mask loop_enabled_mask = 0;
    if (loop)
      loop_enabled_mask = constants::kFullMask;

    bool bounce = input(kBounce)->at(0)[0] != 0.0f;
    poly_mask bounce_enabled_mask = 0;
    if (bounce)
      bounce_enabled_mask = constants::kFullMask;
    else
      bounce_mask_ = 0;

    const mono_float* audio_buffers[poly_float::kSize];
    poly_float phase_mult = 1.0f;
    for (int i = 0; i < poly_float::kSize; ++i) {
      int index = sample_->getActiveIndex(phase_inc_[i]);
      if (loop && !bounce) {
        if (i % 2)
          audio_buffers[i] = sample_->getActiveRightLoopBuffer(index);
        else
          audio_buffers[i] = sample_->getActiveLeftLoopBuffer(index);
      }
      else {
        if (i % 2)
          audio_buffers[i] = sample_->getActiveRightBuffer(index);
        else
          audio_buffers[i] = sample_->getActiveLeftBuffer(index);
      }

      phase_mult.set(i, 1.0f / (1 << index));
    }

    mono_float sample_inc = 1.0f / num_samples;
    poly_float delta_pan_amplitude = (pan_amplitude_ - current_pan_amplitude) * sample_inc;
    poly_float delta_phase_inc = (phase_inc_ - current_phase_inc) * sample_inc;

    poly_float* raw_output = output(kRaw)->buffer;
    poly_float current_fraction = sample_fraction_;
    poly_float current_index = utils::min(sample_index_, audio_length);

    poly_mask current_bounce = bounce_mask_;
    poly_int length = audio_length;
    for (int i = 0; i < num_samples; ++i) {
      current_phase_inc += delta_phase_inc;

      poly_float adjusted = utils::maskLoad(current_index, poly_float(audio_length) - current_index, current_bounce);
      poly_float index_phase = utils::max(adjusted, 0.0f) * phase_mult;
      poly_float fraction_phase = current_fraction * phase_mult;
      
      poly_int start_indices = utils::floorToInt(index_phase);
      poly_float rounded_down_phase = utils::toFloat(start_indices);
      poly_float t = index_phase - rounded_down_phase + fraction_phase;

      t = utils::maskLoad(t, poly_float(1.0f) - t, current_bounce);

      VITAL_ASSERT(poly_float::lessThan(utils::toFloat(start_indices), 0.0f).anyMask() == 0);
      VITAL_ASSERT(poly_float::greaterThan(utils::toFloat(start_indices), audio_length).anyMask() == 0);

      matrix interpolation_matrix = utils::getCatmullInterpolationMatrix(t);
      matrix value_matrix = utils::getValueMatrix(audio_buffers, start_indices);
      value_matrix.transpose();
      raw_output[i] = interpolation_matrix.multiplyAndSumRows(value_matrix);
      VITAL_ASSERT(utils::isContained(raw_output[i]));

      current_fraction += current_phase_inc;
      poly_float increment = utils::floor(current_fraction);
      current_fraction -= increment;

      current_index += increment;
      poly_mask done_mask = poly_float::greaterThanOrEqual(current_index, audio_length);
      poly_mask bounced_mask = done_mask & ~current_bounce & bounce_enabled_mask;
      poly_mask loop_over_mask = done_mask & (current_bounce | ~bounce_enabled_mask) & loop_enabled_mask;
      current_bounce = (bounced_mask | current_bounce) & ~loop_over_mask;

      current_index = utils::maskLoad(current_index, current_index - audio_length, bounced_mask | loop_over_mask);
      current_index = utils::min(audio_length, current_index);
      current_fraction = current_fraction & ~done_mask;
    }

    bounce_mask_ = current_bounce;
    if (reset_mask.anyMask())
      clearOutputBufferForReset(reset_mask, kReset, kRaw);

    const poly_float* level_input = input(kLevel)->source->buffer;
    poly_float* levelled_output = output(kLevelled)->buffer;
    poly_float zero = 0.0f;
    poly_float max = kMaxAmplitude;
    for (int i = 0; i < num_samples; ++i) {
      current_pan_amplitude += delta_pan_amplitude;
      poly_float level = utils::clamp(level_input[i], zero, max);
      levelled_output[i] = current_pan_amplitude * level * level * raw_output[i];
    }

    sample_index_ = current_index;
    sample_fraction_ = current_fraction;
    poly_float phase = utils::maskLoad(sample_index_, poly_float(audio_length) - sample_index_, bounce_mask_);
    phase = phase * (1.0f / audio_length);
    phase_output_->buffer[0] = utils::encodePhaseAndVoice(phase, input(kNoteCount)->at(0));

    sample_->markUnused();
  }

  force_inline poly_float SampleSource::snapTranspose(poly_float input_midi, poly_float transpose, int quantize) {
    if (quantize == 0)
      return input_midi + transpose;

    bool global_transpose = utils::isTransposeQuantizeGlobal(quantize);
    poly_float pre_add = 0.0f;
    poly_float post_add = input_midi;
    if (global_transpose) {
      pre_add = input_midi;
      post_add = 0.0f;
    }

    poly_float snapped = utils::snapTranspose(pre_add + transpose, quantize);

    if (transpose_quantize_)
      phase_inc_ *= utils::noteOffsetToRatio(snapped - last_quantized_transpose_);

    last_quantized_transpose_ = snapped;
    transpose_quantize_ = quantize;
    return post_add + snapped;
  }
} // namespace vital
