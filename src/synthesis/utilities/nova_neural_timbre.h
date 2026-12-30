/* Copyright 2026 NOVA Synth (GPLv3)
 *
 * Lock-free CPU SIMD causal Neural Timbre Transfer slot for NOVASynthFX.
 * Supports RTNeural-compatible JSON models (dense, conv1d causal, gru, lstm, activations)
 * loaded completely off-RT and hot-swapped atomically with zero allocations and zero locks
 * in the audio callback. Cleanly bypassed at 0 CPU when no model is loaded or mix == 0.
 */

#pragma once

#include "processor.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vital {

  class NovaNeuralTimbreProcessor : public Processor {
    public:
      enum {
        kAudio,
        kMix,
        kFormantShift,
        kPreserve,
        kNumInputs
      };

      struct ModelInfo {
        bool loaded = false;
        std::string path;
        std::string name;
        int num_layers = 0;
        int input_dim = 0;
        int output_dim = 0;
        int sample_rate = 0;
        bool has_stateful_layers = false;
      };

      NovaNeuralTimbreProcessor();
      NovaNeuralTimbreProcessor(const NovaNeuralTimbreProcessor& other);
      virtual ~NovaNeuralTimbreProcessor() override;

      virtual Processor* clone() const override { return new NovaNeuralTimbreProcessor(*this); }
      void process(int num_samples) override;
      void processWithInput(const poly_float* audio_in, int num_samples);
      bool isActive() const noexcept;
      void hardReset() override;
      void notifyWakeFromIdle() noexcept;

      // Off-RT model management (NEVER call from audio thread!)
      bool loadModelFile(const std::string& path, std::string* err = nullptr);
      bool loadModelJsonString(const std::string& json_str, const std::string& source_label = "inline",
                               std::string* err = nullptr);
      void clearModel();
      ModelInfo getModelInfo() const;
      bool hasModelLoaded() const noexcept { return active_slot_.load(std::memory_order_acquire) != nullptr; }

    private:
      static constexpr int kMaxDim = 128;
      static constexpr int kMaxLayers = 64;
      static constexpr int kMaxKernel = 128;
      static constexpr int kMaxDilation = 64;
      static constexpr int kNumEnvBands = 4;

      enum class Activation : uint8_t {
        kLinear = 0,
        kTanh,
        kRelu,
        kSigmoid,
        kElu,
        kSoftsign
      };

      enum class LayerType : uint8_t {
        kDense = 0,
        kConv1d,
        kGru,
        kLstm,
        kActivation
      };

      struct LayerDef {
        LayerType type = LayerType::kDense;
        Activation activation = Activation::kLinear;
        int in_dim = 0;
        int out_dim = 0;
        int kernel_size = 1;
        int dilation = 1;
        bool residual = false;
        // Flat row-major aligned buffers:
        // Dense: weights [out_dim * in_dim], bias [out_dim]
        // Conv1d: weights [out_dim * kernel_size * in_dim], bias [out_dim]
        // GRU: w_ih [3*H * in], w_hh [3*H * H], b_ih [3*H], b_hh [3*H]
        // LSTM: w_ih [4*H * in], w_hh [4*H * H], b_ih [4*H], b_hh [4*H]
        std::vector<float> w_ih;
        std::vector<float> w_hh;
        std::vector<float> b_ih;
        std::vector<float> b_hh;
        int hist_len = 0; // kernel_size * dilation for Conv1d (power-of-two ring not required; small offset)
        int state_offset = 0;
        int hist_offset = 0;
      };

      struct RuntimeLane {
        std::vector<float> recurrent_state; // concatenated GRU h or LSTM h+c
        std::vector<float> conv_history;    // concatenated Conv1d causal rings
        std::vector<int> conv_head;         // per-layer ring write index
        std::array<float, kMaxDim> buf_a{};
        std::array<float, kMaxDim> buf_b{};
        std::array<float, kMaxDim> gate_buf{}; // up to 4*H (<= 4*kMaxDim? allocate dynamically below!)
        std::vector<float> gates;

        void reset() noexcept {
          std::fill(recurrent_state.begin(), recurrent_state.end(), 0.0f);
          std::fill(conv_history.begin(), conv_history.end(), 0.0f);
          std::fill(conv_head.begin(), conv_head.end(), 0);
          buf_a.fill(0.0f);
          buf_b.fill(0.0f);
          std::fill(gates.begin(), gates.end(), 0.0f);
        }
      };

      struct ModelSlot {
        uint64_t id = 0;
        ModelInfo info;
        float input_gain = 1.0f;
        float output_gain = 1.0f;
        float skip_gain = 0.0f;
        bool stereo_joint = false;
        std::vector<LayerDef> layers;
        RuntimeLane lanes[2];

        void resetState() noexcept {
          lanes[0].reset();
          lanes[1].reset();
        }
      };

      struct BandFilterState {
        float lp_ic1 = 0.0f, lp_ic2 = 0.0f;
      };

      struct FormantEnvLane {
        std::array<BandFilterState, 3> dry_lp{};
        std::array<BandFilterState, 3> wet_lp{};
        std::array<float, kNumEnvBands> dry_env{};
        std::array<float, kNumEnvBands> wet_env{};
        std::array<float, kNumEnvBands> gain_smooth{ 1.0f, 1.0f, 1.0f, 1.0f };

        void reset() noexcept {
          for (auto& s : dry_lp) { s.lp_ic1 = 0.0f; s.lp_ic2 = 0.0f; }
          for (auto& s : wet_lp) { s.lp_ic1 = 0.0f; s.lp_ic2 = 0.0f; }
          dry_env.fill(0.0f);
          wet_env.fill(0.0f);
          gain_smooth.fill(1.0f);
        }
      };

      static float runLane(const ModelSlot& slot, RuntimeLane& lane,
                           const float* input_vec, int in_count,
                           float* output_vec, int out_count) noexcept;
      void reapRetiredLocked() noexcept;
      void ensureFilterCoeffs(double sr, double formant_st) noexcept;
      void resetEnvLanes() noexcept;

      // Atomic hot-swap state (RT thread only touches active_slot_, rt_in_flight_, reset_pending_)
      std::atomic<ModelSlot*> active_slot_{nullptr};
      std::atomic<int> rt_in_flight_{0};
      std::atomic<bool> reset_pending_{false};
      std::atomic<uint64_t> next_slot_id_{1};

      // Off-RT loader bookkeeping (NEVER locked in processBlock!)
      mutable std::mutex loader_mutex_;
      std::vector<std::unique_ptr<ModelSlot>> retired_slots_;
      ModelInfo cached_info_;

      // Pre-allocated RT-thread state for dry/wet smoothing and formant envelope preserve
      float mix_smooth_ = 0.0f;
      bool was_active_ = false;
      double coeff_sr_ = 0.0;
      double coeff_formant_st_ = -999.0;
      std::array<float, 3> a1_{}, a2_{}, a3_{};
      std::array<float, 3> shift_a1_{}, shift_a2_{}, shift_a3_{};
      float env_atk_ = 0.005f;
      float env_rel_ = 0.0008f;
      float mix_smooth_a_ = 0.005f;
      FormantEnvLane env_lanes_[2];

      JUCE_LEAK_DETECTOR(NovaNeuralTimbreProcessor)
  };

} // namespace vital
