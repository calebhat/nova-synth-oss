/* Copyright 2026 NOVA Synth (GPLv3)
 * Single dirty-cached RGBA texture atlas for all labeled Destination Pill Chips,
 * Target Knob Source Micro-Badges, and Floating Spotlight/Preview Pills.
 * Zero per-frame CPU text painting when steady-state; 1 draw call per frame.
 */

#pragma once

#include "JuceHeader.h"
#include "modulation_palette.h"
#include "open_gl_component.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class ModulationChipAtlas : public OpenGlComponent {
  public:
    static constexpr int kChipSlotStart = 0;
    static constexpr int kNumChipSlots = 64;
    static constexpr int kBadgeSlotStart = 64;
    static constexpr int kNumBadgeSlots = 64;
    static constexpr int kPillSlotStart = 128;
    static constexpr int kNumPillSlots = 16;
    static constexpr int kOverflowSlotStart = 144;
    static constexpr int kNumOverflowSlots = 32;
    static constexpr int kTotalSlots = kNumChipSlots + kNumBadgeSlots + kNumPillSlots + kNumOverflowSlots; // 176

    static constexpr int kAtlasWidth = 2048;
    static constexpr int kAtlasHeight = 1024;

    static constexpr int kChipSlotW = 256;
    static constexpr int kChipSlotH = 44;
    static constexpr int kBadgeSlotW = 96;
    static constexpr int kBadgeSlotH = 36;
    static constexpr int kPillSlotW = 512;
    static constexpr int kPillSlotH = 56;
    static constexpr int kOverflowSlotW = 192;
    static constexpr int kOverflowSlotH = 40;

    static constexpr int kMaxDraws = 160;
    static constexpr int kFloatsPerVertex = 8; // ndc(2) + uv(2) + rgba(4)
    static constexpr int kVerticesPerQuad = 4;
    static constexpr int kIndicesPerQuad = 6;

    ModulationChipAtlas();
    ~ModulationChipAtlas() override;

    void init(OpenGlWrapper& open_gl) override;
    void render(OpenGlWrapper& open_gl, bool animate) override;
    void destroy(OpenGlWrapper& open_gl) override;
    void paintBackground(Graphics& g) override { }

    void setTargetComponent(Component* target) { target_component_ = target; }
    void setAlpha(float alpha) { alpha_mult_ = alpha; }

    // Rasterize slot ONLY when cache key changes (strictly 7-bit printable ASCII!).
    void updateChipSlot(int connection_idx,
                        const std::string& param_tag,
                        const std::string& depth_str,
                        ModFamily family,
                        bool bipolar,
                        bool bypass,
                        bool show_close_x,
                        bool narrow_mode,
                        float target_w = 0.0f,
                        float target_h = 0.0f,
                        const std::string& offpage_tag = "");

    void updateBadgeSlot(int connection_idx,
                         const std::string& short_code,
                         ModFamily family,
                         bool bypass,
                         bool hovered,
                         float target_w = 0.0f,
                         float target_h = 0.0f);

    void updateOverflowSlot(int overflow_idx,
                            const std::string& label,
                            ModFamily family,
                            bool hovered,
                            float target_w = 0.0f,
                            float target_h = 0.0f);

    void updatePillSlot(int pill_idx,
                        const std::string& text,
                        Colour accent_color,
                        Colour text_color,
                        bool show_border_dot = true,
                        float target_w = 0.0f,
                        float target_h = 0.0f);

    void invalidateAllSlots();

    void clearDraws() {
      num_draws_ = 0;
      draws_dirty_ = true;
    }

    void addSlotDraw(int slot_id, Rectangle<float> dest_px,
                     float full_width, float full_height,
                     Colour tint = Colours::white);

  private:
    struct PendingSlotUpload {
      int x = 0;
      int y = 0;
      int w = 0;
      int h = 0;
      std::vector<uint8_t> rgba;
    };

    Rectangle<int> getSlotRect(int slot_id) const;
    void queueImageUpload(int slot_id, const Image& img);

    Component* target_component_;
    float alpha_mult_;
    int num_draws_;
    bool draws_dirty_;

    std::array<std::string, kTotalSlots> slot_keys_;
    std::array<int, kTotalSlots> slot_used_w_{};
    std::array<int, kTotalSlots> slot_used_h_{};
    std::mutex upload_mutex_;
    std::vector<PendingSlotUpload> pending_uploads_;

    std::unique_ptr<float[]> vertex_data_;
    std::unique_ptr<int[]> index_data_;

    OpenGLShaderProgram* shader_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> alpha_mult_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> image_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> position_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> tex_coord_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> color_;

    GLuint texture_id_;
    GLuint vertex_array_object_;
    GLuint vertex_buffer_;
    GLuint indices_buffer_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModulationChipAtlas)
};
