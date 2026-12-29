/* Copyright 2026 NOVA Synth (GPLv3)
 * Single-draw-call VAO-backed cubic Bezier signal ray renderer for interactive
 * Modulation Spotlight, [MAP] previews, and Drag-and-Drop routing.
 */

#pragma once

#include "JuceHeader.h"
#include "open_gl_component.h"

#include <memory>
#include <vector>

struct BezierRaySpec {
  Point<float> p0;        // Source anchor in target-component top-left px
  Point<float> p3;        // Target perimeter anchor in target-component top-left px
  Point<float> t0;        // Unit launch tangent at source
  Point<float> t3;        // Unit arrival tangent pointing OUT from target toward source
  Colour color;           // Source family vibrant RGBA
  float pulse_phase = 0.0f;
  float activity = 0.65f; // 0.15..1.0 live signal amplitude scaling pulse brightness
  float fan_offset = 0.0f;// Perpendicular control-point spread for sibling rays (px)
  bool dashed = false;    // Marching-ants preview ray ([MAP] / drag hover)
  bool focused = false;   // Brighter & thicker focused ray
};

class BezierRayRenderer : public OpenGlComponent {
  public:
    static constexpr int kMaxVisibleRays = 16;
    static constexpr int kSegmentsPerRay = 32;
    static constexpr int kPointsPerRay = kSegmentsPerRay + 1;
    static constexpr int kVerticesPerRay = kPointsPerRay * 2;
    static constexpr int kIndicesPerRay = kSegmentsPerRay * 6;
    static constexpr int kFloatsPerVertex = 10; // ndc(2) + uv(2) + rgba(4) + signal(2)

    BezierRayRenderer();
    ~BezierRayRenderer() override;

    void init(OpenGlWrapper& open_gl) override;
    void render(OpenGlWrapper& open_gl, bool animate) override;
    void destroy(OpenGlWrapper& open_gl) override;
    void paintBackground(Graphics& g) override { }

    void setTargetComponent(Component* target) { target_component_ = target; }
    void setAlpha(float alpha) { alpha_mult_ = alpha; }
    float getAlpha() const { return alpha_mult_; }

    void clearRays() {
      num_rays_ = 0;
      dirty_ = true;
    }

    bool addRay(const BezierRaySpec& spec);
    int numRays() const { return num_rays_; }

  private:
    void tessellateRays(float full_width, float full_height, float scale);

    Component* target_component_;
    float alpha_mult_;
    int num_rays_;
    bool dirty_;
    float last_width_;
    float last_height_;

    BezierRaySpec rays_[kMaxVisibleRays];
    std::unique_ptr<float[]> vertex_data_;
    std::unique_ptr<int[]> index_data_;

    OpenGLShaderProgram* shader_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> alpha_mult_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> display_scale_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> position_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> uv_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> color_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> signal_params_;

    GLuint vertex_array_object_;
    GLuint vertex_buffer_;
    GLuint indices_buffer_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BezierRayRenderer)
};
