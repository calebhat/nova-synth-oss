/* Copyright 2026 NOVA Synth (GPLv3)
 * VAO-backed heterogeneous-color OpenGL 3.2 quad batch renderer (18 floats/vertex)
 * plus single-pass SDF cutout Spotlight Scrim specialization.
 */

#pragma once

#include "JuceHeader.h"
#include "open_gl_component.h"

#include <array>
#include <memory>

class OpenGlColorMultiQuad : public OpenGlComponent {
  public:
    static constexpr int kNumVertices = 4;
    static constexpr int kNumFloatsPerVertex = 18;
    static constexpr int kNumFloatsPerQuad = kNumVertices * kNumFloatsPerVertex;
    static constexpr int kNumIndicesPerQuad = 6;

    OpenGlColorMultiQuad(int max_quads, Shaders::FragmentShader shader);
    ~OpenGlColorMultiQuad() override;

    void init(OpenGlWrapper& open_gl) override;
    void render(OpenGlWrapper& open_gl, bool animate) override;
    void destroy(OpenGlWrapper& open_gl) override;
    void paintBackground(Graphics& g) override { }
    void resized() override {
      OpenGlComponent::resized();
      dirty_ = true;
    }

    void setFragmentShader(Shaders::FragmentShader shader) { fragment_shader_ = shader; }
    void setTargetComponent(Component* target) { target_component_ = target; }
    void setScissorComponent(Component* scissor) { scissor_component_ = scissor; }
    void setActive(bool active) { active_ = active; }
    void setAdditive(bool additive) { additive_blending_ = additive; }
    void setThickness(float thickness) { thickness_ = thickness; }
    void setMaxArc(float max_arc) { max_arc_ = max_arc; }
    void setAlpha(float alpha) { alpha_mult_ = alpha; }
    void markDirty() { dirty_ = true; }

    int maxQuads() const { return max_quads_; }
    int numQuads() const { return num_quads_; }

    void setNumQuads(int num_quads) {
      num_quads_ = std::clamp(num_quads, 0, max_quads_);
      dirty_ = true;
    }

    void setQuad(int i, float x, float y, float w, float h);
    void setQuadPixelBounds(int i, Rectangle<float> bounds_px, float full_width, float full_height);
    void collapseQuad(int i);

    void setCoordinates(int i, float x, float y, float w, float h);
    void setRotatedCoordinates(int i, float x, float y, float w, float h);
    void setShaderValues(int i, float v0, float v1, float v2, float v3);
    void setAuxValues(int i, float a0, float a1, float a2, float a3);
    void setQuadColor(int i, Colour color);

  protected:
    virtual void bindExtraUniforms(OpenGlWrapper& open_gl) { (void)open_gl; }
    virtual void initExtraUniforms(OpenGlWrapper& open_gl) { (void)open_gl; }
    virtual void clearExtraUniforms() { }

    void updateQuadDimensions(int i, float full_width, float full_height);

    Component* target_component_;
    Component* scissor_component_;
    Shaders::FragmentShader fragment_shader_;
    int max_quads_;
    int num_quads_;
    bool active_;
    bool dirty_;
    bool additive_blending_;
    float thickness_;
    float max_arc_;
    float alpha_mult_;

    std::unique_ptr<float[]> data_;
    std::unique_ptr<int[]> indices_;
    std::unique_ptr<uint8_t[]> rotated_;

    OpenGLShaderProgram* shader_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> thickness_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> alpha_mult_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Uniform> max_arc_uniform_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> position_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> dimensions_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> coordinates_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> shader_values_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> aux_values_;
    std::unique_ptr<OpenGLShaderProgram::Attribute> quad_color_;

    GLuint vertex_array_object_;
    GLuint vertex_buffer_;
    GLuint indices_buffer_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenGlColorMultiQuad)
};

class OpenGlSpotlightScrim : public OpenGlColorMultiQuad {
  public:
    static constexpr int kMaxCutouts = 16;

    OpenGlSpotlightScrim();
    ~OpenGlSpotlightScrim() override = default;

    void setScrimAlpha(float alpha) { scrim_alpha_ = alpha; }
    float getScrimAlpha() const { return scrim_alpha_; }
    void setScrimColor(Colour color) { scrim_color_ = color; }

    void clearCutouts() { num_cutouts_ = 0; }
    void addCutout(Rectangle<float> rect_top_left_px, float viewport_height_px, float corner_radius_px);

    void render(OpenGlWrapper& open_gl, bool animate) override;

  protected:
    void initExtraUniforms(OpenGlWrapper& open_gl) override;
    void bindExtraUniforms(OpenGlWrapper& open_gl) override;
    void clearExtraUniforms() override;

  private:
    float scrim_alpha_;
    Colour scrim_color_;
    int num_cutouts_;
    std::array<float, kMaxCutouts * 4> cutouts_;
    std::array<float, kMaxCutouts> cutout_radii_;

    GLint scrim_alpha_loc_;
    GLint scrim_color_loc_;
    GLint num_cutouts_loc_;
    GLint cutouts_loc_;
    GLint cutout_radii_loc_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenGlSpotlightScrim)
};
