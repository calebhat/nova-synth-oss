/* Copyright 2026 NOVA Synth (GPLv3) */

#include "nova_neural_timbre.h"

#include "json/json.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace vital {

  namespace {
    using json = nlohmann::json;

    constexpr double kNeuralPi = 3.14159265358979323846;

    inline float neuralFastTanh(float x) noexcept {
      float c = std::clamp(x, -3.0f, 3.0f);
      float c2 = c * c;
      return c * (27.0f + c2) / (27.0f + 9.0f * c2);
    }

    inline float neuralSigmoid(float x) noexcept {
      float c = std::clamp(x, -12.0f, 12.0f);
      return 1.0f / (1.0f + std::exp(-c));
    }

    inline float applyActivation(float x, int act) noexcept {
      switch (act) {
        case 1: return neuralFastTanh(x);
        case 2: return x > 0.0f ? x : 0.0f;
        case 3: return neuralSigmoid(x);
        case 4: return x >= 0.0f ? x : (std::exp(std::clamp(x, -12.0f, 0.0f)) - 1.0f);
        case 5: return x / (1.0f + std::fabs(x));
        default: return x;
      }
    }

    inline float simdDot(const float* __restrict a, const float* __restrict b, int n) noexcept {
      float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
      int i = 0;
      for (; i + 3 < n; i += 4) {
        s0 += a[i] * b[i];
        s1 += a[i + 1] * b[i + 1];
        s2 += a[i + 2] * b[i + 2];
        s3 += a[i + 3] * b[i + 3];
      }
      float sum = (s0 + s1) + (s2 + s3);
      for (; i < n; ++i)
        sum += a[i] * b[i];
      return sum;
    }

    inline void computeTptLp(double fc, double sr, float& a1, float& a2, float& a3) noexcept {
      double safe_sr = std::max(8000.0, sr);
      double clamped_fc = std::clamp(fc, 40.0, safe_sr * 0.43);
      double g = std::tan(kNeuralPi * clamped_fc / safe_sr);
      constexpr double k = 1.4142135623730951;
      double a1_d = 1.0 / (1.0 + g * (g + k));
      double a2_d = g * a1_d;
      double a3_d = g * a2_d;
      a1 = static_cast<float>(a1_d);
      a2 = static_cast<float>(a2_d);
      a3 = static_cast<float>(a3_d);
    }

    inline float tptLp(float v0, float& ic1, float& ic2, float a1, float a2, float a3) noexcept {
      float v3 = v0 - ic2;
      float v1 = a1 * ic1 + a2 * v3;
      float v2 = ic2 + a2 * ic1 + a3 * v3;
      ic1 = 2.0f * v1 - ic1;
      ic2 = 2.0f * v2 - ic2;
      return v2;
    }

    std::string toLowerCopy(const std::string& s) {
      std::string out = s;
      for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z')
          ch = static_cast<char>(ch - 'A' + 'a');
      }
      return out;
    }

    int parseActivationCode(const json& j) {
      if (!j.is_string())
        return 0;
      std::string s = toLowerCopy(j.get<std::string>());
      if (s == "tanh") return 1;
      if (s == "relu") return 2;
      if (s == "sigmoid") return 3;
      if (s == "elu") return 4;
      if (s == "softsign") return 5;
      return 0;
    }

    bool parseMatrix2D(const json& j, std::vector<std::vector<float>>& rows, std::string* err, const char* label) {
      if (!j.is_array() || j.empty()) {
        if (err) *err = std::string("missing or empty 2D matrix: ") + label;
        return false;
      }
      size_t cols = 0;
      rows.clear();
      rows.reserve(j.size());
      for (size_t r = 0; r < j.size(); ++r) {
        if (!j[r].is_array() || j[r].empty()) {
          if (err) *err = std::string("invalid row in matrix: ") + label;
          return false;
        }
        if (r == 0) cols = j[r].size();
        else if (j[r].size() != cols) {
          if (err) *err = std::string("ragged matrix: ") + label;
          return false;
        }
        std::vector<float> row;
        row.reserve(cols);
        for (size_t c = 0; c < cols; ++c) {
          if (!j[r][c].is_number()) {
            if (err) *err = std::string("non-numeric weight in matrix: ") + label;
            return false;
          }
          float v = j[r][c].get<float>();
          if (!std::isfinite(v)) {
            if (err) *err = std::string("non-finite weight in matrix: ") + label;
            return false;
          }
          row.push_back(v);
        }
        rows.push_back(std::move(row));
      }
      return true;
    }

    bool parseVector1D(const json& j, std::vector<float>& out, std::string* err, const char* label) {
      out.clear();
      if (!j.is_array()) {
        if (err) *err = std::string("invalid 1D vector: ") + label;
        return false;
      }
      out.reserve(j.size());
      for (const auto& item : j) {
        if (!item.is_number()) {
          if (err) *err = std::string("non-numeric value in vector: ") + label;
          return false;
        }
        float v = item.get<float>();
        if (!std::isfinite(v)) {
          if (err) *err = std::string("non-finite value in vector: ") + label;
          return false;
        }
        out.push_back(v);
      }
      return true;
    }

    void packMatrixOutMajor(const std::vector<std::vector<float>>& mat, int out_dim, int in_dim,
                            bool is_in_out_layout, std::vector<float>& flat) {
      flat.assign(static_cast<size_t>(out_dim) * static_cast<size_t>(in_dim), 0.0f);
      for (int o = 0; o < out_dim; ++o) {
        for (int i = 0; i < in_dim; ++i) {
          flat[static_cast<size_t>(o) * static_cast<size_t>(in_dim) + static_cast<size_t>(i)] =
              is_in_out_layout ? mat[static_cast<size_t>(i)][static_cast<size_t>(o)]
                               : mat[static_cast<size_t>(o)][static_cast<size_t>(i)];
        }
      }
    }

    bool extractWeightsList(const json& layer_j, const json*& w_node, const json*& b_node) {
      w_node = nullptr;
      b_node = nullptr;
      if (layer_j.count("weights") && layer_j["weights"].is_array() && !layer_j["weights"].empty()) {
        // RTNeural Keras export: "weights": [kernel_array, bias_array]
        if (layer_j["weights"][0].is_array() && !layer_j["weights"][0].empty() &&
            layer_j["weights"][0][0].is_array() && layer_j["weights"].size() <= 2 &&
            (layer_j["weights"].size() == 1 ||
             (layer_j["weights"][1].is_array() &&
              (layer_j["weights"][1].empty() || layer_j["weights"][1][0].is_number())))) {
          w_node = &layer_j["weights"][0];
          if (layer_j["weights"].size() >= 2)
            b_node = &layer_j["weights"][1];
          return true;
        }
        w_node = &layer_j["weights"];
      }
      if (!b_node && layer_j.count("bias") && layer_j["bias"].is_array())
        b_node = &layer_j["bias"];
      return w_node != nullptr;
    }
  } // namespace

  NovaNeuralTimbreProcessor::NovaNeuralTimbreProcessor() : Processor(kNumInputs, 1) {
    resetEnvLanes();
  }

  NovaNeuralTimbreProcessor::NovaNeuralTimbreProcessor(const NovaNeuralTimbreProcessor& other)
      : Processor(other) {
    // Do not share raw model pointers across cloned instances (FX engine uses 1 instance).
    resetEnvLanes();
  }

  NovaNeuralTimbreProcessor::~NovaNeuralTimbreProcessor() {
    clearModel();
    // Safe at destruction because host has stopped audio processing before deleting plugin.
    ModelSlot* cur = active_slot_.exchange(nullptr, std::memory_order_acq_rel);
    delete cur;
    std::lock_guard<std::mutex> lock(loader_mutex_);
    retired_slots_.clear();
  }

  void NovaNeuralTimbreProcessor::reapRetiredLocked() noexcept {
    if (!retired_slots_.empty() && rt_in_flight_.load(std::memory_order_seq_cst) == 0)
      retired_slots_.clear();
  }

  void NovaNeuralTimbreProcessor::clearModel() {
    std::lock_guard<std::mutex> lock(loader_mutex_);
    ModelSlot* old = active_slot_.exchange(nullptr, std::memory_order_seq_cst);
    if (old)
      retired_slots_.emplace_back(old);
    reapRetiredLocked();
    cached_info_ = ModelInfo{};
  }

  NovaNeuralTimbreProcessor::ModelInfo NovaNeuralTimbreProcessor::getModelInfo() const {
    std::lock_guard<std::mutex> lock(loader_mutex_);
    return cached_info_;
  }

  bool NovaNeuralTimbreProcessor::loadModelFile(const std::string& path, std::string* err) {
    if (path.empty()) {
      clearModel();
      return true;
    }
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
      if (err) *err = "failed to open neural model file: " + path;
      return false;
    }
    std::stringstream ss;
    ss << ifs.rdbuf();
    return loadModelJsonString(ss.str(), path, err);
  }

  bool NovaNeuralTimbreProcessor::loadModelJsonString(const std::string& json_str,
                                                      const std::string& source_label,
                                                      std::string* err) {
    json root;
    try {
      root = json::parse(json_str);
    }
    catch (const std::exception& e) {
      if (err) *err = std::string("invalid neural model JSON: ") + e.what();
      return false;
    }

    if (!root.is_object() || !root.count("layers") || !root["layers"].is_array() || root["layers"].empty()) {
      if (err) *err = "neural model JSON must contain a non-empty 'layers' array";
      return false;
    }

    const auto& layers_j = root["layers"];
    if (layers_j.size() > static_cast<size_t>(kMaxLayers)) {
      if (err) *err = "neural model exceeds max layer limit (64)";
      return false;
    }

    auto slot = std::make_unique<ModelSlot>();
    slot->id = next_slot_id_.fetch_add(1, std::memory_order_relaxed);
    slot->info.loaded = true;
    slot->info.path = source_label;
    slot->info.name = root.value("name", root.value("model_name", std::string("rtneural-timbre")));
    slot->info.sample_rate = root.value("sample_rate", 0);
    slot->input_gain = std::clamp(root.value("input_gain", 1.0f), 0.0f, 16.0f);
    slot->output_gain = std::clamp(root.value("output_gain", 1.0f), 0.0f, 16.0f);
    slot->skip_gain = std::clamp(root.value("skip_gain", 0.0f), -4.0f, 4.0f);
    if (!std::isfinite(slot->input_gain)) slot->input_gain = 1.0f;
    if (!std::isfinite(slot->output_gain)) slot->output_gain = 1.0f;
    if (!std::isfinite(slot->skip_gain)) slot->skip_gain = 0.0f;

    int cur_dim = root.value("input_size", root.value("in_shape", root.value("channels", 0)));
    int total_recurrent = 0;
    int total_conv_hist = 0;
    int max_gate_buf = 1;
    int num_conv_layers = 0;

    for (size_t li = 0; li < layers_j.size(); ++li) {
      const json& lj = layers_j[li];
      if (!lj.is_object()) {
        if (err) *err = "layer entry must be an object";
        return false;
      }
      std::string ltype = toLowerCopy(lj.value("type", std::string("dense")));
      LayerDef def;
      def.activation = static_cast<Activation>(parseActivationCode(lj.value("activation", json(""))));
      def.residual = lj.value("residual", false);

      if (ltype == "tanh" || ltype == "relu" || ltype == "sigmoid" || ltype == "elu" || ltype == "softsign") {
        if (cur_dim <= 0 || cur_dim > kMaxDim) {
          if (err) *err = "activation layer before known input dim";
          return false;
        }
        def.type = LayerType::kActivation;
        def.activation = static_cast<Activation>(parseActivationCode(json(ltype)));
        def.in_dim = cur_dim;
        def.out_dim = cur_dim;
      }
      else if (ltype == "dense" || ltype == "linear") {
        const json* w_node = nullptr;
        const json* b_node = nullptr;
        if (!extractWeightsList(lj, w_node, b_node)) {
          if (err) *err = "dense layer missing weights";
          return false;
        }
        std::vector<std::vector<float>> mat;
        if (!parseMatrix2D(*w_node, mat, err, "dense.weights"))
          return false;
        int r = static_cast<int>(mat.size());
        int c = static_cast<int>(mat[0].size());
        bool in_out = false;
        std::string layout = toLowerCopy(lj.value("layout", std::string("")));
        if (layout == "in_out" || layout == "keras")
          in_out = true;
        else if (layout == "out_in" || layout == "pytorch")
          in_out = false;
        else if (cur_dim > 0 && r == cur_dim && c != cur_dim)
          in_out = true;
        else if (cur_dim > 0 && c == cur_dim && r != cur_dim)
          in_out = false;
        else if (b_node && b_node->is_array()) {
          int blen = static_cast<int>(b_node->size());
          if (blen == c && blen != r) in_out = true;
          else in_out = false;
        }

        def.type = LayerType::kDense;
        def.in_dim = in_out ? r : c;
        def.out_dim = in_out ? c : r;
        if (def.in_dim <= 0 || def.out_dim <= 0 || def.in_dim > kMaxDim || def.out_dim > kMaxDim) {
          if (err) *err = "dense layer dimensions out of range [1..128]";
          return false;
        }
        if (cur_dim > 0 && def.in_dim != cur_dim) {
          if (err) *err = "dense layer input dim mismatch at layer " + std::to_string(li);
          return false;
        }
        packMatrixOutMajor(mat, def.out_dim, def.in_dim, in_out, def.w_ih);
        if (b_node) {
          if (!parseVector1D(*b_node, def.b_ih, err, "dense.bias"))
            return false;
          if (static_cast<int>(def.b_ih.size()) != def.out_dim) {
            if (err) *err = "dense bias length mismatch";
            return false;
          }
        }
        else {
          def.b_ih.assign(static_cast<size_t>(def.out_dim), 0.0f);
        }
        cur_dim = def.out_dim;
      }
      else if (ltype == "conv1d" || ltype == "conv1d_stateless") {
        if (!lj.count("weights") || !lj["weights"].is_array()) {
          if (err) *err = "conv1d layer missing weights";
          return false;
        }
        const json* w3 = &lj["weights"];
        const json* b_node = (lj.count("bias") && lj["bias"].is_array()) ? &lj["bias"] : nullptr;
        if (w3->size() == 2 && (*w3)[0].is_array() && (*w3)[1].is_array() &&
            ((*w3)[1].empty() || (*w3)[1][0].is_number())) {
          b_node = &(*w3)[1];
          w3 = &(*w3)[0];
        }
        if (!w3->is_array() || w3->empty() || !(*w3)[0].is_array() || (*w3)[0].empty() || !(*w3)[0][0].is_array()) {
          if (err) *err = "conv1d weights must be a 3D array";
          return false;
        }
        int d0 = static_cast<int>(w3->size());
        int d1 = static_cast<int>((*w3)[0].size());
        int d2 = static_cast<int>((*w3)[0][0].size());
        int k_hint = lj.value("kernel_size", 0);
        int dilation = std::clamp(lj.value("dilation", 1), 1, kMaxDilation);
        std::string layout = toLowerCopy(lj.value("layout", std::string("")));

        // Support both PyTorch [out, in, k] (default) and Keras [k, in, out]
        bool k_in_out = (layout == "k_in_out" || layout == "keras") ||
                        (layout.empty() && k_hint > 0 && d0 == k_hint && d2 != k_hint);
        int out_c = k_in_out ? d2 : d0;
        int in_c = d1;
        int k_sz = k_in_out ? d0 : d2;
        if (in_c <= 0 || out_c <= 0 || k_sz <= 0 ||
            in_c > kMaxDim || out_c > kMaxDim || k_sz > kMaxKernel) {
          if (err) *err = "conv1d dimensions out of range";
          return false;
        }
        if (cur_dim > 0 && in_c != cur_dim) {
          if (err) *err = "conv1d input dim mismatch at layer " + std::to_string(li);
          return false;
        }

        def.type = LayerType::kConv1d;
        def.in_dim = in_c;
        def.out_dim = out_c;
        def.kernel_size = k_sz;
        def.dilation = dilation;
        def.w_ih.assign(static_cast<size_t>(out_c) * static_cast<size_t>(k_sz) * static_cast<size_t>(in_c), 0.0f);
        for (int o = 0; o < out_c; ++o) {
          for (int k = 0; k < k_sz; ++k) {
            for (int ic = 0; ic < in_c; ++ic) {
              const json& val_j = k_in_out ? (*w3)[static_cast<size_t>(k)][static_cast<size_t>(ic)][static_cast<size_t>(o)]
                                           : (*w3)[static_cast<size_t>(o)][static_cast<size_t>(ic)][static_cast<size_t>(k)];
              if (!val_j.is_number()) {
                if (err) *err = "non-numeric conv1d weight";
                return false;
              }
              float v = val_j.get<float>();
              if (!std::isfinite(v)) {
                if (err) *err = "non-finite conv1d weight";
                return false;
              }
              // Reverse kernel index for causal lookup: tap k=0 is newest sample, k=k_sz-1 is oldest
              int rev_k = (k_sz - 1) - k;
              size_t idx = (static_cast<size_t>(o) * static_cast<size_t>(k_sz) + static_cast<size_t>(rev_k)) *
                               static_cast<size_t>(in_c) +
                           static_cast<size_t>(ic);
              def.w_ih[idx] = v;
            }
          }
        }
        if (b_node) {
          if (!parseVector1D(*b_node, def.b_ih, err, "conv1d.bias"))
            return false;
          if (static_cast<int>(def.b_ih.size()) != out_c) {
            if (err) *err = "conv1d bias length mismatch";
            return false;
          }
        }
        else {
          def.b_ih.assign(static_cast<size_t>(out_c), 0.0f);
        }
        def.hist_len = std::max(1, (k_sz - 1) * dilation + 1);
        def.hist_offset = total_conv_hist;
        total_conv_hist += def.hist_len * in_c;
        ++num_conv_layers;
        slot->info.has_stateful_layers = true;
        cur_dim = out_c;
      }
      else if (ltype == "gru" || ltype == "lstm") {
        const bool is_lstm = (ltype == "lstm");
        const int mult = is_lstm ? 4 : 3;
        if (!lj.count("weights_ih") || !lj.count("weights_hh")) {
          if (err) *err = ltype + " layer missing weights_ih/weights_hh";
          return false;
        }
        std::vector<std::vector<float>> wih, whh;
        if (!parseMatrix2D(lj["weights_ih"], wih, err, "rnn.weights_ih") ||
            !parseMatrix2D(lj["weights_hh"], whh, err, "rnn.weights_hh"))
          return false;

        int r_ih = static_cast<int>(wih.size());
        int c_ih = static_cast<int>(wih[0].size());
        int r_hh = static_cast<int>(whh.size());
        int c_hh = static_cast<int>(whh[0].size());

        bool ih_in_out = false;
        bool hh_in_out = false;
        if (r_hh == mult * c_hh) hh_in_out = false;
        else if (c_hh == mult * r_hh) hh_in_out = true;
        else {
          if (err) *err = ltype + " weights_hh shape invalid";
          return false;
        }
        int hidden = hh_in_out ? r_hh : c_hh;
        if (r_ih == mult * hidden) ih_in_out = false;
        else if (c_ih == mult * hidden) ih_in_out = true;
        else {
          if (err) *err = ltype + " weights_ih shape does not match hidden size";
          return false;
        }
        int in_d = ih_in_out ? r_ih : c_ih;
        if (in_d <= 0 || hidden <= 0 || in_d > kMaxDim || hidden > kMaxDim) {
          if (err) *err = ltype + " dimensions out of range [1..128]";
          return false;
        }
        if (cur_dim > 0 && in_d != cur_dim) {
          if (err) *err = ltype + " input dim mismatch at layer " + std::to_string(li);
          return false;
        }

        def.type = is_lstm ? LayerType::kLstm : LayerType::kGru;
        def.in_dim = in_d;
        def.out_dim = hidden;
        packMatrixOutMajor(wih, mult * hidden, in_d, ih_in_out, def.w_ih);
        packMatrixOutMajor(whh, mult * hidden, hidden, hh_in_out, def.w_hh);

        if (lj.count("bias_ih") && lj["bias_ih"].is_array()) {
          if (!parseVector1D(lj["bias_ih"], def.b_ih, err, "rnn.bias_ih") ||
              static_cast<int>(def.b_ih.size()) != mult * hidden) {
            if (err) *err = ltype + " bias_ih length mismatch";
            return false;
          }
        }
        else {
          def.b_ih.assign(static_cast<size_t>(mult * hidden), 0.0f);
        }
        if (lj.count("bias_hh") && lj["bias_hh"].is_array()) {
          if (!parseVector1D(lj["bias_hh"], def.b_hh, err, "rnn.bias_hh") ||
              static_cast<int>(def.b_hh.size()) != mult * hidden) {
            if (err) *err = ltype + " bias_hh length mismatch";
            return false;
          }
        }
        else {
          def.b_hh.assign(static_cast<size_t>(mult * hidden), 0.0f);
        }

        def.state_offset = total_recurrent;
        total_recurrent += is_lstm ? (2 * hidden) : hidden;
        max_gate_buf = std::max(max_gate_buf, mult * hidden);
        slot->info.has_stateful_layers = true;
        cur_dim = hidden;
      }
      else {
        if (err) *err = "unsupported neural layer type: " + ltype;
        return false;
      }

      if (slot->layers.empty())
        slot->info.input_dim = def.in_dim;
      slot->info.output_dim = def.out_dim;
      slot->layers.push_back(std::move(def));
    }

    slot->info.num_layers = static_cast<int>(slot->layers.size());
    slot->stereo_joint = (slot->info.input_dim == 2 && slot->info.output_dim == 2);
    for (int ch = 0; ch < 2; ++ch) {
      slot->lanes[ch].recurrent_state.assign(static_cast<size_t>(std::max(0, total_recurrent)), 0.0f);
      slot->lanes[ch].conv_history.assign(static_cast<size_t>(std::max(0, total_conv_hist)), 0.0f);
      slot->lanes[ch].conv_head.assign(static_cast<size_t>(slot->layers.size()), 0);
      slot->lanes[ch].gates.assign(static_cast<size_t>(max_gate_buf), 0.0f);
      slot->lanes[ch].reset();
    }
    (void)num_conv_layers;

    std::lock_guard<std::mutex> lock(loader_mutex_);
    ModelInfo next_info = slot->info;
    ModelSlot* old = active_slot_.exchange(slot.release(), std::memory_order_seq_cst);
    if (old)
      retired_slots_.emplace_back(old);
    reapRetiredLocked();
    cached_info_ = next_info;
    reset_pending_.store(true, std::memory_order_release);
    return true;
  }

  float NovaNeuralTimbreProcessor::runLane(const ModelSlot& slot, RuntimeLane& lane,
                                           const float* input_vec, int in_count,
                                           float* output_vec, int out_count) noexcept {
    lane.buf_a.fill(0.0f);
    for (int i = 0; i < std::min(in_count, kMaxDim); ++i)
      lane.buf_a[static_cast<size_t>(i)] = input_vec[i] * slot.input_gain;

    float* src = lane.buf_a.data();
    float* dst = lane.buf_b.data();
    const size_t n_layers = slot.layers.size();
    for (size_t li = 0; li < n_layers; ++li) {
      const LayerDef& L = slot.layers[li];
      const int act = static_cast<int>(L.activation);

      if (L.type == LayerType::kActivation) {
        for (int i = 0; i < L.out_dim; ++i)
          dst[i] = applyActivation(src[i], act);
      }
      else if (L.type == LayerType::kDense) {
        const float* __restrict w = L.w_ih.data();
        const float* __restrict b = L.b_ih.data();
        for (int o = 0; o < L.out_dim; ++o) {
          float acc = b[o] + simdDot(w + static_cast<size_t>(o) * static_cast<size_t>(L.in_dim), src, L.in_dim);
          dst[o] = applyActivation(acc, act);
        }
      }
      else if (L.type == LayerType::kConv1d) {
        float* __restrict hist = lane.conv_history.data() + L.hist_offset;
        int head = lane.conv_head[li];
        // Write newest sample vector at head
        float* cur_slot = hist + static_cast<size_t>(head) * static_cast<size_t>(L.in_dim);
        for (int ic = 0; ic < L.in_dim; ++ic)
          cur_slot[ic] = src[ic];

        const float* __restrict b = L.b_ih.data();
        for (int o = 0; o < L.out_dim; ++o) {
          float acc = b[o];
          const float* wo = L.w_ih.data() + static_cast<size_t>(o) * static_cast<size_t>(L.kernel_size) *
                                                static_cast<size_t>(L.in_dim);
          for (int k = 0; k < L.kernel_size; ++k) {
            int pos = head - k * L.dilation;
            while (pos < 0) pos += L.hist_len;
            const float* tap_in = hist + static_cast<size_t>(pos) * static_cast<size_t>(L.in_dim);
            acc += simdDot(wo + static_cast<size_t>(k) * static_cast<size_t>(L.in_dim), tap_in, L.in_dim);
          }
          dst[o] = applyActivation(acc, act);
        }
        ++head;
        if (head >= L.hist_len) head = 0;
        lane.conv_head[li] = head;
      }
      else if (L.type == LayerType::kGru) {
        const int H = L.out_dim;
        float* __restrict h = lane.recurrent_state.data() + L.state_offset;
        float* __restrict gi = lane.gates.data();
        for (int o = 0; o < 3 * H; ++o) {
          gi[o] = L.b_ih[static_cast<size_t>(o)] +
                  simdDot(L.w_ih.data() + static_cast<size_t>(o) * static_cast<size_t>(L.in_dim), src, L.in_dim);
        }
        // PyTorch/RTNeural gate order: reset (0..H), update (H..2H), new (2H..3H)
        for (int o = 0; o < H; ++o) {
          float r_hh = L.b_hh[static_cast<size_t>(o)] +
                       simdDot(L.w_hh.data() + static_cast<size_t>(o) * static_cast<size_t>(H), h, H);
          float z_hh = L.b_hh[static_cast<size_t>(H + o)] +
                       simdDot(L.w_hh.data() + static_cast<size_t>(H + o) * static_cast<size_t>(H), h, H);
          float n_hh = L.b_hh[static_cast<size_t>(2 * H + o)] +
                       simdDot(L.w_hh.data() + static_cast<size_t>(2 * H + o) * static_cast<size_t>(H), h, H);
          float r = neuralSigmoid(gi[o] + r_hh);
          float z = neuralSigmoid(gi[H + o] + z_hh);
          float n = neuralFastTanh(gi[2 * H + o] + r * n_hh);
          dst[o] = (1.0f - z) * n + z * h[o];
        }
        for (int o = 0; o < H; ++o)
          h[o] = std::isfinite(dst[o]) ? dst[o] : 0.0f;
      }
      else if (L.type == LayerType::kLstm) {
        const int H = L.out_dim;
        float* __restrict h = lane.recurrent_state.data() + L.state_offset;
        float* __restrict c = h + H;
        for (int o = 0; o < 4 * H; ++o) {
          lane.gates[static_cast<size_t>(o)] =
              L.b_ih[static_cast<size_t>(o)] + L.b_hh[static_cast<size_t>(o)] +
              simdDot(L.w_ih.data() + static_cast<size_t>(o) * static_cast<size_t>(L.in_dim), src, L.in_dim) +
              simdDot(L.w_hh.data() + static_cast<size_t>(o) * static_cast<size_t>(H), h, H);
        }
        for (int o = 0; o < H; ++o) {
          float ig = neuralSigmoid(lane.gates[static_cast<size_t>(o)]);
          float fg = neuralSigmoid(lane.gates[static_cast<size_t>(H + o)]);
          float gg = neuralFastTanh(lane.gates[static_cast<size_t>(2 * H + o)]);
          float og = neuralSigmoid(lane.gates[static_cast<size_t>(3 * H + o)]);
          float next_c = fg * c[o] + ig * gg;
          if (!std::isfinite(next_c)) next_c = 0.0f;
          c[o] = next_c;
          dst[o] = og * neuralFastTanh(next_c);
        }
        for (int o = 0; o < H; ++o)
          h[o] = std::isfinite(dst[o]) ? dst[o] : 0.0f;
      }

      if (L.residual && L.in_dim == L.out_dim) {
        for (int i = 0; i < L.out_dim; ++i)
          dst[i] += src[i];
      }
      std::swap(src, dst);
    }

    for (int i = 0; i < out_count; ++i) {
      float y = (i < slot.info.output_dim) ? src[i] : src[0];
      y = y * slot.output_gain + slot.skip_gain * ((i < in_count) ? input_vec[i] : input_vec[0]);
      if (!std::isfinite(y))
        y = 0.0f;
      output_vec[i] = neuralFastTanh(y * 0.85f) * 1.17647f;
    }
    return output_vec[0];
  }

  void NovaNeuralTimbreProcessor::resetEnvLanes() noexcept {
    env_lanes_[0].reset();
    env_lanes_[1].reset();
  }

  void NovaNeuralTimbreProcessor::hardReset() {
    resetEnvLanes();
    mix_smooth_ = 0.0f;
    was_active_ = false;
    reset_pending_.store(true, std::memory_order_release);
  }

  void NovaNeuralTimbreProcessor::notifyWakeFromIdle() noexcept {
    reset_pending_.store(true, std::memory_order_release);
  }

  bool NovaNeuralTimbreProcessor::isActive() const noexcept {
    if (active_slot_.load(std::memory_order_acquire) == nullptr)
      return false;
    float mix = input(kMix)->source ? input(kMix)->at(0)[0] : 0.0f;
    return (mix >= 1e-4f) || (mix_smooth_ >= 1e-4f);
  }

  void NovaNeuralTimbreProcessor::ensureFilterCoeffs(double sr, double formant_st) noexcept {
    if (std::abs(sr - coeff_sr_) <= 1e-3 && std::abs(formant_st - coeff_formant_st_) <= 1e-3)
      return;
    coeff_sr_ = sr;
    coeff_formant_st_ = formant_st;
    constexpr double kSplits[3] = { 260.0, 920.0, 3100.0 };
    double ratio = std::exp2(std::clamp(formant_st, -12.0, 12.0) * (1.0 / 12.0));
    for (int i = 0; i < 3; ++i) {
      computeTptLp(kSplits[i], sr, a1_[static_cast<size_t>(i)], a2_[static_cast<size_t>(i)], a3_[static_cast<size_t>(i)]);
      // Sample dry envelope at 1/ratio so positive formant_st maps lower dry energy upward cleanly
      computeTptLp(kSplits[i] / ratio, sr, shift_a1_[static_cast<size_t>(i)], shift_a2_[static_cast<size_t>(i)], shift_a3_[static_cast<size_t>(i)]);
    }
    env_atk_ = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, sr * 0.005)), 0.001, 0.25));
    env_rel_ = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, sr * 0.028)), 0.0002, 0.12));
    mix_smooth_a_ = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, sr * 0.004)), 0.001, 0.25));
  }

  void NovaNeuralTimbreProcessor::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaNeuralTimbreProcessor::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* audio_out = output()->buffer;

    // Zero-cost lock-free bypass guard when no model loaded or mix == 0 and settled
    float target_mix = input(kMix)->source ? std::clamp(input(kMix)->at(0)[0], 0.0f, 1.0f) : 0.0f;
    ModelSlot* probe = active_slot_.load(std::memory_order_acquire);
    if (!probe || (target_mix < 1e-4f && mix_smooth_ < 1e-4f)) {
      was_active_ = false;
      mix_smooth_ = 0.0f;
      if (audio_out != audio_in)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      return;
    }

    rt_in_flight_.fetch_add(1, std::memory_order_seq_cst);
    ModelSlot* slot = active_slot_.load(std::memory_order_seq_cst);
    if (!slot) {
      rt_in_flight_.fetch_sub(1, std::memory_order_seq_cst);
      if (audio_out != audio_in)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      return;
    }

    if (reset_pending_.exchange(false, std::memory_order_acq_rel) || !was_active_) {
      slot->resetState();
      resetEnvLanes();
      was_active_ = true;
    }

    double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    double formant_st = input(kFormantShift)->source ? std::clamp(static_cast<double>(input(kFormantShift)->at(0)[0]), -12.0, 12.0) : 0.0;
    float preserve = input(kPreserve)->source ? std::clamp(input(kPreserve)->at(0)[0], 0.0f, 1.0f) : 1.0f;
    ensureFilterCoeffs(sr, formant_st);

    const bool do_preserve = (preserve >= 1e-3f || std::abs(formant_st) >= 1e-2);
    const float atk = env_atk_;
    const float rel = env_rel_;
    const float ms_a = mix_smooth_a_;

    for (int i = 0; i < num_samples; ++i) {
      mix_smooth_ += ms_a * (target_mix - mix_smooth_);
      if (target_mix < 1e-4f && mix_smooth_ < 1e-4f)
        mix_smooth_ = 0.0f;

      const float in_l = audio_in[i][0];
      const float in_r = audio_in[i][1];
      float wet_l = in_l;
      float wet_r = in_r;

      if (slot->stereo_joint) {
        const float in_pair[2] = { in_l, in_r };
        float out_pair[2] = { 0.0f, 0.0f };
        runLane(*slot, slot->lanes[0], in_pair, 2, out_pair, 2);
        wet_l = out_pair[0];
        wet_r = out_pair[1];
      }
      else {
        float out_l = 0.0f, out_r = 0.0f;
        runLane(*slot, slot->lanes[0], &in_l, 1, &out_l, 1);
        runLane(*slot, slot->lanes[1], &in_r, 1, &out_r, 1);
        wet_l = out_l;
        wet_r = out_r;
      }

      if (do_preserve) {
        auto applyFormantPreserve = [&](int ch, float dry_s, float wet_s) -> float {
          FormantEnvLane& fl = env_lanes_[ch];
          // Split dry envelope with formant-shifted cutoffs so formant_st warps preserved formant profile cleanly
          float d0 = tptLp(dry_s, fl.dry_lp[0].lp_ic1, fl.dry_lp[0].lp_ic2, shift_a1_[0], shift_a2_[0], shift_a3_[0]);
          float d1 = tptLp(dry_s, fl.dry_lp[1].lp_ic1, fl.dry_lp[1].lp_ic2, shift_a1_[1], shift_a2_[1], shift_a3_[1]);
          float d2 = tptLp(dry_s, fl.dry_lp[2].lp_ic1, fl.dry_lp[2].lp_ic2, shift_a1_[2], shift_a2_[2], shift_a3_[2]);
          float db[kNumEnvBands] = { d0, d1 - d0, d2 - d1, dry_s - d2 };

          float w0 = tptLp(wet_s, fl.wet_lp[0].lp_ic1, fl.wet_lp[0].lp_ic2, a1_[0], a2_[0], a3_[0]);
          float w1 = tptLp(wet_s, fl.wet_lp[1].lp_ic1, fl.wet_lp[1].lp_ic2, a1_[1], a2_[1], a3_[1]);
          float w2 = tptLp(wet_s, fl.wet_lp[2].lp_ic1, fl.wet_lp[2].lp_ic2, a1_[2], a2_[2], a3_[2]);
          float wb[kNumEnvBands] = { w0, w1 - w0, w2 - w1, wet_s - w2 };

          float sum = 0.0f;
          for (int b = 0; b < kNumEnvBands; ++b) {
            float da = std::fabs(db[b]);
            float wa = std::fabs(wb[b]);
            fl.dry_env[static_cast<size_t>(b)] += ((da > fl.dry_env[static_cast<size_t>(b)]) ? atk : rel) * (da - fl.dry_env[static_cast<size_t>(b)]);
            fl.wet_env[static_cast<size_t>(b)] += ((wa > fl.wet_env[static_cast<size_t>(b)]) ? atk : rel) * (wa - fl.wet_env[static_cast<size_t>(b)]);
            float tgt_g = 1.0f;
            if (fl.wet_env[static_cast<size_t>(b)] > 1e-4f)
              tgt_g = std::clamp(fl.dry_env[static_cast<size_t>(b)] / fl.wet_env[static_cast<size_t>(b)], 0.25f, 3.2f);
            float blended_g = 1.0f + preserve * (tgt_g - 1.0f);
            fl.gain_smooth[static_cast<size_t>(b)] += atk * (blended_g - fl.gain_smooth[static_cast<size_t>(b)]);
            sum += wb[b] * fl.gain_smooth[static_cast<size_t>(b)];
          }
          return neuralFastTanh(sum * 0.85f) * 1.17647f;
        };

        wet_l = applyFormantPreserve(0, in_l, wet_l);
        wet_r = applyFormantPreserve(1, in_r, wet_r);
      }

      const float m = mix_smooth_;
      audio_out[i] = poly_float((1.0f - m) * in_l + m * wet_l,
                                (1.0f - m) * in_r + m * wet_r,
                                0.0f, 0.0f);
    }

    rt_in_flight_.fetch_sub(1, std::memory_order_seq_cst);
  }

} // namespace vital
