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

#include "nova_riff_shm.h"
#include "synth_base.h"
#include "value_bridge.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

class NovaIpcServer;
class ValueBridge;

struct alignas(64) NovaRealtimeInfoSnapshot {
  std::array<std::atomic<float>, vital::kNumTotalMacros> macros{};
  std::atomic<int> attack_ms{1};
  std::atomic<int> decay_ms{35};
  std::atomic<int> space_ms{0};
  std::atomic<float> bpm{120.0f};
  std::atomic<int> sample_rate{48000};
  std::atomic<int> active_voices{0};
  std::atomic<int> detected_mode{0};
  std::atomic<int> key_root{0};
  std::atomic<int> key_scale{0};
  std::atomic<float> nova_pitch_snap{0.0f};
  std::atomic<float> nova_pitch_speed{0.5f};
  std::atomic<float> nova_pitch_smooth{0.0f};
  std::atomic<float> nova_pitch_humanize{0.0f};
  std::atomic<int> nova_pitch_note_mask{0};
  std::atomic<float> nova_pitch_mix{1.0f};
  std::atomic<float> nova_formant_shift{0.0f};
  std::atomic<float> nova_vocal_double{0.0f};
  std::atomic<float> nova_harmony_mix{0.0f};
  std::atomic<int> nova_harmony_mode{0};
  std::atomic<float> nova_vocoder_mix{0.0f};
  std::atomic<int> nova_vocoder_mode{0};
  std::atomic<float> nova_midi_vocal_mix{0.0f};
  std::atomic<float> nova_midi_vocal_formant{0.0f};
  std::atomic<float> nova_neural_timbre_mix{0.0f};
  std::atomic<float> nova_neural_timbre_formant{0.0f};
  std::atomic<float> nova_neural_timbre_preserve{1.0f};
  std::atomic<float> nova_sub_mono_hz{0.0f};
  std::atomic<float> nova_pocket_hpf_hz{0.0f};
  std::atomic<float> nova_pump_depth{0.0f};
  std::atomic<float> nova_pump_rate{0.0f};
  std::atomic<float> nova_pump_shape{0.0f};
  std::atomic<float> nova_output_trim_db{0.0f};
  std::atomic<int> nova_stutter_clean{0};
  std::atomic<int> nova_comp_stereo_link{0};
  std::atomic<float> nova_comp_sc_hpf_hz{0.0f};
};

static_assert(vital::kNumTotalMacros == 8, "NovaRealtimeInfoSnapshot expects 8 macros");
static_assert(std::atomic<float>::is_always_lock_free && std::atomic<int>::is_always_lock_free,
              "NovaRealtimeInfoSnapshot atomics must be lock-free");

class SynthPlugin : public SynthBase, public AudioProcessor, public ValueBridge::Listener {
  public:
    static constexpr int kSetProgramWaitMilliseconds = 500;

    SynthPlugin();
    virtual ~SynthPlugin();

    SynthGuiInterface* getGuiInterface() override;
    void beginChangeGesture(const std::string& name) override;
    void endChangeGesture(const std::string& name) override;
    void setValueNotifyHost(const std::string& name, vital::mono_float value) override;
    void notifyHostParametersChanged(const std::vector<std::string>& names) override;
    bool isTrackNameClaimedByOther(const std::string& track_name) const override;
    const CriticalSection& getCriticalSection() override;
    void pauseProcessing(bool pause) override;

    void prepareToPlay(double sample_rate, int buffer_size) override;
    void releaseResources() override;
    void processBlock(AudioSampleBuffer&, MidiBuffer&) override;

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const String getName() const override;
    bool supportsMPE() const override { return true; }
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    const String getInputChannelName(int channel_index) const override;
    const String getOutputChannelName(int channel_index) const override;
    bool isInputChannelStereoPair(int index) const override;
    bool isOutputChannelStereoPair(int index) const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool silenceInProducesSilenceOut() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int index) override { }
    const String getProgramName(int index) override;
    void changeProgramName(int index, const String& new_name) override { }

    void getStateInformation(MemoryBlock& destData) override;
    void setStateInformation(const void* data, int size_in_bytes) override;
    void updateTrackProperties(const TrackProperties& properties) override;
    AudioProcessorParameter* getBypassParameter() const override { return bypass_parameter_; }

    void parameterChanged(std::string name, vital::mono_float value) override;

    struct IpcMidiEvent {
      uint8_t note = 0;
      uint8_t velocity = 0;
      uint8_t channel = 1;
      uint8_t type = 0; // 0 = note_off, 1 = note_on, 2 = all_notes_off
    };

    bool enqueueIpcMidi(uint8_t type, uint8_t note, uint8_t velocity, uint8_t channel = 1) noexcept;
    void enqueueIpcAllNotesOff(uint8_t channel = 0) noexcept;

    bool loadPatchJson(const json& state);
    void publishRealtimeInfoSnapshot() noexcept;
    const NovaRealtimeInfoSnapshot& getRealtimeInfoSnapshot() const noexcept { return realtime_info_; }

    // Off-RT guided-chart persistence (VST3 .bwproject state + NovaRiffShm hydration).
    // riff_chart_mutex_ is NEVER locked inside processBlock().
    bool setRiffChartJson(const std::string& raw_json, std::string* err = nullptr);
    std::string getRiffChartJson() const;
    bool hasRiffChartLockFree() const noexcept { return has_riff_chart_.load(std::memory_order_relaxed); }
    uint32_t getRiffChartBytesLockFree() const noexcept { return riff_chart_bytes_.load(std::memory_order_relaxed); }
    uint64_t getRiffChartSeq() const noexcept { return riff_chart_seq_.load(std::memory_order_relaxed); }
    void publishRiffMetadata();
    void markHostChartStateDirtyNow();

  private:
    static constexpr size_t kIpcMidiCapacity = 256;

    struct RealtimeControlPtrs {
      std::array<vital::Value*, vital::kNumTotalMacros> macros{};
      vital::Value* env_1_attack = nullptr;
      vital::Value* env_1_decay = nullptr;
      vital::Value* beats_per_minute = nullptr;
      vital::Value* nova_key_root = nullptr;
      vital::Value* nova_key_scale = nullptr;
      vital::Value* nova_pitch_snap = nullptr;
      vital::Value* nova_pitch_speed = nullptr;
      vital::Value* nova_pitch_smooth = nullptr;
      vital::Value* nova_pitch_humanize = nullptr;
      vital::Value* nova_pitch_note_mask = nullptr;
      vital::Value* nova_pitch_mix = nullptr;
      vital::Value* nova_formant_shift = nullptr;
      vital::Value* nova_vocal_double = nullptr;
      vital::Value* nova_harmony_mix = nullptr;
      vital::Value* nova_harmony_mode = nullptr;
      vital::Value* nova_vocoder_mix = nullptr;
      vital::Value* nova_vocoder_mode = nullptr;
      vital::Value* nova_midi_vocal_mix = nullptr;
      vital::Value* nova_midi_vocal_formant = nullptr;
      vital::Value* nova_neural_timbre_mix = nullptr;
      vital::Value* nova_neural_timbre_formant = nullptr;
      vital::Value* nova_neural_timbre_preserve = nullptr;
      vital::Value* nova_sub_mono_hz = nullptr;
      vital::Value* nova_pocket_hpf_hz = nullptr;
      vital::Value* nova_pump_depth = nullptr;
      vital::Value* nova_pump_rate = nullptr;
      vital::Value* nova_pump_shape = nullptr;
      vital::Value* nova_output_trim_db = nullptr;
      vital::Value* nova_stutter_clean = nullptr;
      vital::Value* nova_comp_stereo_link = nullptr;
      vital::Value* nova_comp_sc_hpf_hz = nullptr;
    };

    void applyHostParameterNotifications(const std::vector<std::string>& names);

    ValueBridge* bypass_parameter_;
    RealtimeControlPtrs rt_ptrs_{};
    NovaRealtimeInfoSnapshot realtime_info_{};
    double last_seconds_time_;
    int audio_hold_samples_;
    int synth_hold_samples_;
    int tail_hold_samples_;
    int param_wake_samples_{0};
    int sc_kick_bus_hold_samples_;
    int sc_vox_bus_hold_samples_;
    int last_reported_latency_;
    bool was_idle_;
    bool tail_from_audio_;
    bool was_host_playing_{false};
    std::atomic<bool> wake_requested_{false};
    std::atomic<bool> in_set_state_{false};
    std::shared_ptr<std::atomic<bool>> alive_flag_;

    std::array<IpcMidiEvent, kIpcMidiCapacity> ipc_midi_ring_{};
    std::atomic<uint32_t> ipc_midi_head_{0};
    std::atomic<uint32_t> ipc_midi_tail_{0};
    std::atomic<uint64_t> held_notes_lo_{0};
    std::atomic<uint64_t> held_notes_hi_{0};
    uint64_t ipc_held_lo_{0};
    uint64_t ipc_held_hi_{0};
    uint8_t ipc_held_channel_{1};
    int ipc_watchdog_samples_{0};

    AudioPlayHead::CurrentPositionInfo position_info_;

    nova_riff::NovaRiffShm* riff_shm_{nullptr};
    uint32_t writer_pid_{0};
    mutable std::mutex riff_chart_mutex_;
    std::string riff_chart_json_;
    std::atomic<bool> has_riff_chart_{false};
    std::atomic<uint32_t> riff_chart_bytes_{0};
    std::atomic<uint64_t> riff_chart_seq_{0};

    std::map<std::string, ValueBridge*> bridge_lookup_;
    std::unique_ptr<NovaIpcServer> ipc_server_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthPlugin)
};

