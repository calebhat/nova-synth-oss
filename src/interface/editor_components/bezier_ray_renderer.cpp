/* Copyright 2026 NOVA Synth (GPLv3) */

#include "bezier_ray_renderer.h"

#include "shaders.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bezier_ray_detail {

  inline Point<float> safeNormalize(Point<float> v, Point<float> fallback) {
    float len = std::hypot(v.x, v.y);
    if (len < 1e-4f)
      return fallback;
    return Point<float>(v.x / len, v.y / len);
  }

  inline Point<float> evalCubic(Point<float> p0, Point<float> p1, Point<float> p2, Point<float> p3, float t) {
    float it = 1.0f - t;
    float b0 = it * it * it;
    float b1 = 3.0f * it * it * t;
    float b2 = 3.0f * it * t * t;
    float b3 = t * t * t;
    return Point<float>(b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
                        b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y);
  }

  inline Point<float> evalCubicDeriv(Point<float> p0, Point<float> p1, Point<float> p2, Point<float> p3, float t) {
    float it = 1.0f - t;
    float d0 = 3.0f * it * it;
    float d1 = 6.0f * it * t;
    float d2 = 3.0f * t * t;
    return Point<float>(d0 * (p1.x - p0.x) + d1 * (p2.x - p1.x) + d2 * (p3.x - p2.x),
                        d0 * (p1.y - p0.y) + d1 * (p2.y - p1.y) + d2 * (p3.y - p2.y));
  }

} // namespace bezier_ray_detail

BezierRayRenderer::BezierRayRenderer()
    : target_component_(nullptr),
      alpha_mult_(1.0f),
      num_rays_(0),
      dirty_(false),
      last_width_(0.0f),
      last_height_(0.0f),
      shader_(nullptr),
      vertex_array_object_(0),
      vertex_buffer_(0),
      indices_buffer_(0) {
  const size_t max_floats = static_cast<size_t>(kMaxVisibleRays) * kVerticesPerRay * kFloatsPerVertex;
  const size_t max_indices = static_cast<size_t>(kMaxVisibleRays) * kIndicesPerRay;
  vertex_data_ = std::make_unique<float[]>(max_floats);
  std::memset(vertex_data_.get(), 0, max_floats * sizeof(float));

  index_data_ = std::make_unique<int[]>(max_indices);
  for (int r = 0; r < kMaxVisibleRays; ++r) {
    int v_base = r * kVerticesPerRay;
    int i_base = r * kIndicesPerRay;
    for (int s = 0; s < kSegmentsPerRay; ++s) {
      int a = v_base + s * 2;
      int b = a + 1;
      int c = a + 2;
      int d = a + 3;
      int off = i_base + s * 6;
      index_data_[off] = a;
      index_data_[off + 1] = b;
      index_data_[off + 2] = c;
      index_data_[off + 3] = c;
      index_data_[off + 4] = b;
      index_data_[off + 5] = d;
    }
  }

  setInterceptsMouseClicks(false, false);
}

BezierRayRenderer::~BezierRayRenderer() = default;

bool BezierRayRenderer::addRay(const BezierRaySpec& spec) {
  if (num_rays_ >= kMaxVisibleRays)
    return false;
  rays_[num_rays_++] = spec;
  dirty_ = true;
  return true;
}

void BezierRayRenderer::tessellateRays(float full_width, float full_height, float scale) {
  if (full_width <= 1.0f || full_height <= 1.0f)
    return;

  const float inv_w = 2.0f / full_width;
  const float inv_h = 2.0f / full_height;
  const float half_ribbon_px = 9.5f * std::max(0.75f, scale);

  for (int r = 0; r < num_rays_; ++r) {
    const BezierRaySpec& ray = rays_[r];
    Point<float> chord = ray.p3 - ray.p0;
    float dist = std::hypot(chord.x, chord.y);
    float handle = std::clamp(0.36f * dist, 48.0f * scale, 225.0f * scale);

    Point<float> t0 = bezier_ray_detail::safeNormalize(ray.t0, bezier_ray_detail::safeNormalize(chord, Point<float>(0.0f, -1.0f)));
    Point<float> t3 = bezier_ray_detail::safeNormalize(ray.t3, bezier_ray_detail::safeNormalize(-chord, Point<float>(0.0f, 1.0f)));
    Point<float> perp_t0(-t0.y, t0.x);

    Point<float> p1 = ray.p0 + t0 * handle + perp_t0 * (ray.fan_offset * scale);
    Point<float> p2 = ray.p3 + t3 * (handle * 0.84f);

    float cr = ray.color.getFloatRed();
    float cg = ray.color.getFloatGreen();
    float cb = ray.color.getFloatBlue();
    float ca = ray.color.getFloatAlpha();

    int act_bucket = std::clamp(static_cast<int>(std::round(ray.activity * 100.0f)), 15, 100);
    float packed_flags = static_cast<float>((ray.dashed ? 1 : 0) + (ray.focused ? 2 : 0) + act_bucket * 4);

    Point<float> fallback_dir = bezier_ray_detail::safeNormalize(chord, Point<float>(1.0f, 0.0f));
    int v_base = r * kVerticesPerRay * kFloatsPerVertex;

    for (int s = 0; s < kPointsPerRay; ++s) {
      float u = static_cast<float>(s) / static_cast<float>(kSegmentsPerRay);
      Point<float> pt = bezier_ray_detail::evalCubic(ray.p0, p1, p2, ray.p3, u);
      Point<float> deriv = bezier_ray_detail::evalCubicDeriv(ray.p0, p1, p2, ray.p3, u);
      Point<float> tangent = bezier_ray_detail::safeNormalize(deriv, fallback_dir);
      Point<float> normal(-tangent.y, tangent.x);

      Point<float> pt_pos = pt + normal * half_ribbon_px;
      Point<float> pt_neg = pt - normal * half_ribbon_px;

      int off0 = v_base + (s * 2) * kFloatsPerVertex;
      vertex_data_[off0]     = pt_pos.x * inv_w - 1.0f;
      vertex_data_[off0 + 1] = 1.0f - pt_pos.y * inv_h;
      vertex_data_[off0 + 2] = u;
      vertex_data_[off0 + 3] = half_ribbon_px;
      vertex_data_[off0 + 4] = cr;
      vertex_data_[off0 + 5] = cg;
      vertex_data_[off0 + 6] = cb;
      vertex_data_[off0 + 7] = ca;
      vertex_data_[off0 + 8] = ray.pulse_phase;
      vertex_data_[off0 + 9] = packed_flags;

      int off1 = off0 + kFloatsPerVertex;
      vertex_data_[off1]     = pt_neg.x * inv_w - 1.0f;
      vertex_data_[off1 + 1] = 1.0f - pt_neg.y * inv_h;
      vertex_data_[off1 + 2] = u;
      vertex_data_[off1 + 3] = -half_ribbon_px;
      vertex_data_[off1 + 4] = cr;
      vertex_data_[off1 + 5] = cg;
      vertex_data_[off1 + 6] = cb;
      vertex_data_[off1 + 7] = ca;
      vertex_data_[off1 + 8] = ray.pulse_phase;
      vertex_data_[off1 + 9] = packed_flags;
    }
  }
}

void BezierRayRenderer::init(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  ext.glGenVertexArrays(1, &vertex_array_object_);
  ext.glBindVertexArray(vertex_array_object_);

  ext.glGenBuffers(1, &vertex_buffer_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  GLsizeiptr v_size = static_cast<GLsizeiptr>(kMaxVisibleRays * kVerticesPerRay * kFloatsPerVertex * sizeof(float));
  ext.glBufferData(GL_ARRAY_BUFFER, v_size, vertex_data_.get(), GL_DYNAMIC_DRAW);

  ext.glGenBuffers(1, &indices_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);
  GLsizeiptr i_size = static_cast<GLsizeiptr>(kMaxVisibleRays * kIndicesPerRay * sizeof(int));
  ext.glBufferData(GL_ELEMENT_ARRAY_BUFFER, i_size, index_data_.get(), GL_STATIC_DRAW);

  shader_ = open_gl.shaders->getShaderProgram(Shaders::kBezierRayVertex, Shaders::kBezierRayFragment);
  shader_->use();
  alpha_mult_uniform_ = getUniform(open_gl, *shader_, "alpha_mult");
  display_scale_uniform_ = getUniform(open_gl, *shader_, "display_scale");
  position_ = getAttribute(open_gl, *shader_, "position");
  uv_ = getAttribute(open_gl, *shader_, "uv");
  color_ = getAttribute(open_gl, *shader_, "color");
  signal_params_ = getAttribute(open_gl, *shader_, "signal_params");

  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void BezierRayRenderer::render(OpenGlWrapper& open_gl, bool animate) {
  (void)animate;
  Component* component = target_component_ ? target_component_ : this;
  if (num_rays_ <= 0 || alpha_mult_ <= 0.004f || !setViewPort(component, open_gl))
    return;

  if (shader_ == nullptr)
    init(open_gl);

  float full_w = static_cast<float>(component->getWidth());
  float full_h = static_cast<float>(component->getHeight());
  float scale = std::max(0.75f, full_w / 1440.0f);

  auto& ext = open_gl.context.extensions;
  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);

  if (dirty_ || full_w != last_width_ || full_h != last_height_) {
    dirty_ = false;
    last_width_ = full_w;
    last_height_ = full_h;
    tessellateRays(full_w, full_h, scale);

    ext.glBindVertexArray(vertex_array_object_);
    ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
    GLsizeiptr upload_size = static_cast<GLsizeiptr>(num_rays_ * kVerticesPerRay * kFloatsPerVertex * sizeof(float));
    ext.glBufferSubData(GL_ARRAY_BUFFER, 0, upload_size, vertex_data_.get());
  }

  glEnable(GL_BLEND);
  glEnable(GL_SCISSOR_TEST);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  ext.glBindVertexArray(vertex_array_object_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);

  shader_->use();
  if (alpha_mult_uniform_)
    alpha_mult_uniform_->set(alpha_mult_);
  if (display_scale_uniform_)
    display_scale_uniform_->set(scale);

  const GLsizei stride = static_cast<GLsizei>(kFloatsPerVertex * sizeof(float));
  if (position_) {
    ext.glVertexAttribPointer(position_->attributeID, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
    ext.glEnableVertexAttribArray(position_->attributeID);
  }
  if (uv_) {
    ext.glVertexAttribPointer(uv_->attributeID, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(2 * sizeof(float)));
    ext.glEnableVertexAttribArray(uv_->attributeID);
  }
  if (color_) {
    ext.glVertexAttribPointer(color_->attributeID, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(4 * sizeof(float)));
    ext.glEnableVertexAttribArray(color_->attributeID);
  }
  if (signal_params_) {
    ext.glVertexAttribPointer(signal_params_->attributeID, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(8 * sizeof(float)));
    ext.glEnableVertexAttribArray(signal_params_->attributeID);
  }

  glDrawElements(GL_TRIANGLES, num_rays_ * kIndicesPerRay, GL_UNSIGNED_INT, nullptr);

  if (position_)      ext.glDisableVertexAttribArray(position_->attributeID);
  if (uv_)            ext.glDisableVertexAttribArray(uv_->attributeID);
  if (color_)         ext.glDisableVertexAttribArray(color_->attributeID);
  if (signal_params_) ext.glDisableVertexAttribArray(signal_params_->attributeID);

  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
}

void BezierRayRenderer::destroy(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  shader_ = nullptr;
  alpha_mult_uniform_ = nullptr;
  display_scale_uniform_ = nullptr;
  position_ = nullptr;
  uv_ = nullptr;
  color_ = nullptr;
  signal_params_ = nullptr;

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
