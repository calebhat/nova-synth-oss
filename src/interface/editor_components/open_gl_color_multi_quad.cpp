/* Copyright 2026 NOVA Synth (GPLv3) */

#include "open_gl_color_multi_quad.h"

#include "shaders.h"

#include <algorithm>
#include <cstring>

namespace color_quad_detail {
  static constexpr int kQuadTriangles[6] = { 0, 1, 2, 2, 3, 0 };
} // namespace color_quad_detail

OpenGlColorMultiQuad::OpenGlColorMultiQuad(int max_quads, Shaders::FragmentShader shader)
    : target_component_(nullptr),
      scissor_component_(nullptr),
      fragment_shader_(shader),
      max_quads_(std::max(1, max_quads)),
      num_quads_(0),
      active_(true),
      dirty_(true),
      additive_blending_(false),
      thickness_(2.6f),
      max_arc_(0.8f * vital::kPi),
      alpha_mult_(1.0f),
      shader_(nullptr),
      vertex_array_object_(0),
      vertex_buffer_(0),
      indices_buffer_(0) {
  data_ = std::make_unique<float[]>(static_cast<size_t>(max_quads_) * kNumFloatsPerQuad);
  std::memset(data_.get(), 0, static_cast<size_t>(max_quads_) * kNumFloatsPerQuad * sizeof(float));

  indices_ = std::make_unique<int[]>(static_cast<size_t>(max_quads_) * kNumIndicesPerQuad);
  rotated_ = std::make_unique<uint8_t[]>(static_cast<size_t>(max_quads_));
  std::memset(rotated_.get(), 0, static_cast<size_t>(max_quads_));

  for (int i = 0; i < max_quads_; ++i) {
    setCoordinates(i, -1.0f, -1.0f, 2.0f, 2.0f);
    setQuadColor(i, Colours::white);
    for (int j = 0; j < kNumIndicesPerQuad; ++j)
      indices_[i * kNumIndicesPerQuad + j] = color_quad_detail::kQuadTriangles[j] + i * kNumVertices;
  }

  setInterceptsMouseClicks(false, false);
}

OpenGlColorMultiQuad::~OpenGlColorMultiQuad() = default;

void OpenGlColorMultiQuad::setQuad(int i, float x, float y, float w, float h) {
  if (i < 0 || i >= max_quads_)
    return;
  int idx = i * kNumFloatsPerQuad;
  data_[idx] = x;
  data_[idx + 1] = y;
  data_[kNumFloatsPerVertex + idx] = x;
  data_[kNumFloatsPerVertex + idx + 1] = y + h;
  data_[2 * kNumFloatsPerVertex + idx] = x + w;
  data_[2 * kNumFloatsPerVertex + idx + 1] = y + h;
  data_[3 * kNumFloatsPerVertex + idx] = x + w;
  data_[3 * kNumFloatsPerVertex + idx + 1] = y;
  dirty_ = true;
}

void OpenGlColorMultiQuad::setQuadPixelBounds(int i, Rectangle<float> bounds_px,
                                              float full_width, float full_height) {
  if (full_width <= 0.0f || full_height <= 0.0f) {
    collapseQuad(i);
    return;
  }
  float x = 2.0f * bounds_px.getX() / full_width - 1.0f;
  float y = 1.0f - 2.0f * bounds_px.getBottom() / full_height;
  float w = 2.0f * bounds_px.getWidth() / full_width;
  float h = 2.0f * bounds_px.getHeight() / full_height;
  setQuad(i, x, y, w, h);
}

void OpenGlColorMultiQuad::collapseQuad(int i) {
  setQuad(i, -2.0f, -2.0f, 0.0f, 0.0f);
}

void OpenGlColorMultiQuad::setCoordinates(int i, float x, float y, float w, float h) {
  if (i < 0 || i >= max_quads_)
    return;
  rotated_[i] = 0;
  int idx = i * kNumFloatsPerQuad;
  data_[idx + 4] = x;
  data_[idx + 5] = y;
  data_[kNumFloatsPerVertex + idx + 4] = x;
  data_[kNumFloatsPerVertex + idx + 5] = y + h;
  data_[2 * kNumFloatsPerVertex + idx + 4] = x + w;
  data_[2 * kNumFloatsPerVertex + idx + 5] = y + h;
  data_[3 * kNumFloatsPerVertex + idx + 4] = x + w;
  data_[3 * kNumFloatsPerVertex + idx + 5] = y;
  dirty_ = true;
}

void OpenGlColorMultiQuad::setRotatedCoordinates(int i, float x, float y, float w, float h) {
  if (i < 0 || i >= max_quads_)
    return;
  rotated_[i] = 1;
  int idx = i * kNumFloatsPerQuad;
  data_[idx + 4] = x;
  data_[idx + 5] = y + h;
  data_[kNumFloatsPerVertex + idx + 4] = x + w;
  data_[kNumFloatsPerVertex + idx + 5] = y + h;
  data_[2 * kNumFloatsPerVertex + idx + 4] = x + w;
  data_[2 * kNumFloatsPerVertex + idx + 5] = y;
  data_[3 * kNumFloatsPerVertex + idx + 4] = x;
  data_[3 * kNumFloatsPerVertex + idx + 5] = y;
  dirty_ = true;
}

void OpenGlColorMultiQuad::setShaderValues(int i, float v0, float v1, float v2, float v3) {
  if (i < 0 || i >= max_quads_)
    return;
  int base = i * kNumFloatsPerQuad + 6;
  for (int v = 0; v < kNumVertices; ++v) {
    int off = base + v * kNumFloatsPerVertex;
    data_[off] = v0;
    data_[off + 1] = v1;
    data_[off + 2] = v2;
    data_[off + 3] = v3;
  }
  dirty_ = true;
}

void OpenGlColorMultiQuad::setAuxValues(int i, float a0, float a1, float a2, float a3) {
  if (i < 0 || i >= max_quads_)
    return;
  int base = i * kNumFloatsPerQuad + 10;
  for (int v = 0; v < kNumVertices; ++v) {
    int off = base + v * kNumFloatsPerVertex;
    data_[off] = a0;
    data_[off + 1] = a1;
    data_[off + 2] = a2;
    data_[off + 3] = a3;
  }
  dirty_ = true;
}

void OpenGlColorMultiQuad::setQuadColor(int i, Colour color) {
  if (i < 0 || i >= max_quads_)
    return;
  float r = color.getFloatRed();
  float g = color.getFloatGreen();
  float b = color.getFloatBlue();
  float a = color.getFloatAlpha();
  int base = i * kNumFloatsPerQuad + 14;
  for (int v = 0; v < kNumVertices; ++v) {
    int off = base + v * kNumFloatsPerVertex;
    data_[off] = r;
    data_[off + 1] = g;
    data_[off + 2] = b;
    data_[off + 3] = a;
  }
  dirty_ = true;
}

void OpenGlColorMultiQuad::updateQuadDimensions(int i, float full_width, float full_height) {
  int idx = i * kNumFloatsPerQuad;
  float ndc_w = data_[2 * kNumFloatsPerVertex + idx] - data_[idx];
  float ndc_h = data_[kNumFloatsPerVertex + idx + 1] - data_[idx + 1];
  float px_w = ndc_w * full_width * 0.5f;
  float px_h = ndc_h * full_height * 0.5f;
  if (rotated_[i])
    std::swap(px_w, px_h);

  for (int v = 0; v < kNumVertices; ++v) {
    int off = idx + v * kNumFloatsPerVertex;
    data_[off + 2] = px_w;
    data_[off + 3] = px_h;
  }
}

void OpenGlColorMultiQuad::init(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  ext.glGenVertexArrays(1, &vertex_array_object_);
  ext.glBindVertexArray(vertex_array_object_);

  ext.glGenBuffers(1, &vertex_buffer_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  GLsizeiptr vert_size = static_cast<GLsizeiptr>(max_quads_ * kNumFloatsPerQuad * sizeof(float));
  ext.glBufferData(GL_ARRAY_BUFFER, vert_size, data_.get(), GL_DYNAMIC_DRAW);

  ext.glGenBuffers(1, &indices_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);
  GLsizeiptr idx_size = static_cast<GLsizeiptr>(max_quads_ * kNumIndicesPerQuad * sizeof(int));
  ext.glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx_size, indices_.get(), GL_STATIC_DRAW);

  shader_ = open_gl.shaders->getShaderProgram(Shaders::kColorQuadVertex, fragment_shader_);
  shader_->use();

  thickness_uniform_ = getUniform(open_gl, *shader_, "thickness");
  alpha_mult_uniform_ = getUniform(open_gl, *shader_, "alpha_mult");
  max_arc_uniform_ = getUniform(open_gl, *shader_, "max_arc");

  position_ = getAttribute(open_gl, *shader_, "position");
  dimensions_ = getAttribute(open_gl, *shader_, "dimensions");
  coordinates_ = getAttribute(open_gl, *shader_, "coordinates");
  shader_values_ = getAttribute(open_gl, *shader_, "shader_values");
  aux_values_ = getAttribute(open_gl, *shader_, "aux_values");
  quad_color_ = getAttribute(open_gl, *shader_, "quad_color");

  initExtraUniforms(open_gl);

  // Never unbind to VAO 0 in GL 3.2 Core Profile: Vital legacy OpenGlMultiQuad / OpenGlImage rely on a non-zero VAO.
  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void OpenGlColorMultiQuad::render(OpenGlWrapper& open_gl, bool animate) {
  (void)animate;
  Component* component = target_component_ ? target_component_ : this;
  if (!active_ || num_quads_ <= 0 || alpha_mult_ <= 0.001f || !setViewPort(component, open_gl))
    return;

  if (scissor_component_)
    setScissor(scissor_component_, open_gl);

  if (shader_ == nullptr)
    init(open_gl);

  auto& ext = open_gl.context.extensions;
  glEnable(GL_BLEND);
  glEnable(GL_SCISSOR_TEST);
  if (additive_blending_)
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
  else
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  ext.glBindVertexArray(vertex_array_object_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);

  if (dirty_) {
    dirty_ = false;
    float full_w = static_cast<float>(component->getWidth());
    float full_h = static_cast<float>(component->getHeight());
    for (int i = 0; i < num_quads_; ++i)
      updateQuadDimensions(i, full_w, full_h);

    GLsizeiptr upload_size = static_cast<GLsizeiptr>(num_quads_ * kNumFloatsPerQuad * sizeof(float));
    ext.glBufferSubData(GL_ARRAY_BUFFER, 0, upload_size, data_.get());
  }

  shader_->use();
  if (thickness_uniform_)
    thickness_uniform_->set(thickness_);
  if (alpha_mult_uniform_)
    alpha_mult_uniform_->set(alpha_mult_);
  if (max_arc_uniform_)
    max_arc_uniform_->set(max_arc_);

  bindExtraUniforms(open_gl);

  const GLsizei stride = static_cast<GLsizei>(kNumFloatsPerVertex * sizeof(float));
  if (position_) {
    ext.glVertexAttribPointer(position_->attributeID, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
    ext.glEnableVertexAttribArray(position_->attributeID);
  }
  if (dimensions_) {
    ext.glVertexAttribPointer(dimensions_->attributeID, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(2 * sizeof(float)));
    ext.glEnableVertexAttribArray(dimensions_->attributeID);
  }
  if (coordinates_) {
    ext.glVertexAttribPointer(coordinates_->attributeID, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(4 * sizeof(float)));
    ext.glEnableVertexAttribArray(coordinates_->attributeID);
  }
  if (shader_values_) {
    ext.glVertexAttribPointer(shader_values_->attributeID, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(6 * sizeof(float)));
    ext.glEnableVertexAttribArray(shader_values_->attributeID);
  }
  if (aux_values_) {
    ext.glVertexAttribPointer(aux_values_->attributeID, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(10 * sizeof(float)));
    ext.glEnableVertexAttribArray(aux_values_->attributeID);
  }
  if (quad_color_) {
    ext.glVertexAttribPointer(quad_color_->attributeID, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(14 * sizeof(float)));
    ext.glEnableVertexAttribArray(quad_color_->attributeID);
  }

  glDrawElements(GL_TRIANGLES, num_quads_ * kNumIndicesPerQuad, GL_UNSIGNED_INT, nullptr);

  if (position_)      ext.glDisableVertexAttribArray(position_->attributeID);
  if (dimensions_)    ext.glDisableVertexAttribArray(dimensions_->attributeID);
  if (coordinates_)   ext.glDisableVertexAttribArray(coordinates_->attributeID);
  if (shader_values_) ext.glDisableVertexAttribArray(shader_values_->attributeID);
  if (aux_values_)    ext.glDisableVertexAttribArray(aux_values_->attributeID);
  if (quad_color_)    ext.glDisableVertexAttribArray(quad_color_->attributeID);

  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
}

void OpenGlColorMultiQuad::destroy(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  clearExtraUniforms();

  shader_ = nullptr;
  thickness_uniform_ = nullptr;
  alpha_mult_uniform_ = nullptr;
  max_arc_uniform_ = nullptr;
  position_ = nullptr;
  dimensions_ = nullptr;
  coordinates_ = nullptr;
  shader_values_ = nullptr;
  aux_values_ = nullptr;
  quad_color_ = nullptr;

  if (vertex_buffer_)
    ext.glDeleteBuffers(1, &vertex_buffer_);
  if (indices_buffer_)
    ext.glDeleteBuffers(1, &indices_buffer_);
  if (vertex_array_object_)
    ext.glDeleteVertexArrays(1, &vertex_array_object_);

  vertex_array_object_ = 0;
  vertex_buffer_ = 0;
  indices_buffer_ = 0;
}

// --- OpenGlSpotlightScrim ---

OpenGlSpotlightScrim::OpenGlSpotlightScrim()
    : OpenGlColorMultiQuad(1, Shaders::kSpotlightScrimFragment),
      scrim_alpha_(0.0f),
      scrim_color_(Colour(0xff080a0f)),
      num_cutouts_(0),
      cutouts_{},
      cutout_radii_{},
      scrim_alpha_loc_(-1),
      scrim_color_loc_(-1),
      num_cutouts_loc_(-1),
      cutouts_loc_(-1),
      cutout_radii_loc_(-1) {
  setNumQuads(1);
  setQuad(0, -1.0f, -1.0f, 2.0f, 2.0f);
  setCoordinates(0, -1.0f, -1.0f, 2.0f, 2.0f);
}

void OpenGlSpotlightScrim::addCutout(Rectangle<float> rect_top_left_px,
                                     float viewport_height_px,
                                     float corner_radius_px) {
  if (num_cutouts_ >= kMaxCutouts)
    return;
  float cx = rect_top_left_px.getCentreX();
  // Flip Y to bottom-left origin matching OpenGL frag coordinates
  float cy = viewport_height_px - rect_top_left_px.getCentreY();
  float hw = std::max(2.0f, rect_top_left_px.getWidth() * 0.5f);
  float hh = std::max(2.0f, rect_top_left_px.getHeight() * 0.5f);
  int base = num_cutouts_ * 4;
  cutouts_[base] = cx;
  cutouts_[base + 1] = cy;
  cutouts_[base + 2] = hw;
  cutouts_[base + 3] = hh;
  cutout_radii_[num_cutouts_] = std::min(corner_radius_px, std::min(hw, hh));
  num_cutouts_++;
}

void OpenGlSpotlightScrim::render(OpenGlWrapper& open_gl, bool animate) {
  if (scrim_alpha_ < 0.004f)
    return;
  setAlpha(1.0f);
  OpenGlColorMultiQuad::render(open_gl, animate);
}

void OpenGlSpotlightScrim::initExtraUniforms(OpenGlWrapper& open_gl) {
  if (shader_ == nullptr)
    return;
  auto& ext = open_gl.context.extensions;
  GLuint prog = shader_->getProgramID();
  scrim_alpha_loc_ = ext.glGetUniformLocation(prog, "scrim_alpha");
  scrim_color_loc_ = ext.glGetUniformLocation(prog, "scrim_color");
  num_cutouts_loc_ = ext.glGetUniformLocation(prog, "num_cutouts");
  cutouts_loc_ = ext.glGetUniformLocation(prog, "cutouts");
  cutout_radii_loc_ = ext.glGetUniformLocation(prog, "cutout_radii");
}

void OpenGlSpotlightScrim::bindExtraUniforms(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  if (scrim_alpha_loc_ >= 0)
    ext.glUniform1f(scrim_alpha_loc_, scrim_alpha_);
  if (scrim_color_loc_ >= 0)
    ext.glUniform4f(scrim_color_loc_, scrim_color_.getFloatRed(), scrim_color_.getFloatGreen(),
                    scrim_color_.getFloatBlue(), scrim_color_.getFloatAlpha());
  if (num_cutouts_loc_ >= 0)
    ext.glUniform1i(num_cutouts_loc_, num_cutouts_);
  if (cutouts_loc_ >= 0 && num_cutouts_ > 0)
    ext.glUniform1fv(cutouts_loc_, num_cutouts_ * 4, cutouts_.data());
  if (cutout_radii_loc_ >= 0 && num_cutouts_ > 0)
    ext.glUniform1fv(cutout_radii_loc_, num_cutouts_, cutout_radii_.data());
}

void OpenGlSpotlightScrim::clearExtraUniforms() {
  scrim_alpha_loc_ = -1;
  scrim_color_loc_ = -1;
  num_cutouts_loc_ = -1;
  cutouts_loc_ = -1;
  cutout_radii_loc_ = -1;
}
