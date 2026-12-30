/* Copyright 2026 NOVA Synth (GPLv3) */

#include "modulation_chip_atlas.h"

#include "fonts.h"
#include "nova_type.h"
#include "shaders.h"

#include <algorithm>
#include <cstring>

namespace chip_atlas_detail {

  static constexpr int kQuadTriangles[6] = { 0, 1, 2, 2, 3, 0 };

  void drawVectorCloseX(Graphics& g, Rectangle<float> area, Colour col) {
    float cx = area.getCentreX();
    float cy = area.getCentreY();
    float r = std::min(area.getWidth(), area.getHeight()) * 0.28f;
    Path p;
    p.startNewSubPath(cx - r, cy - r);
    p.lineTo(cx + r, cy + r);
    p.startNewSubPath(cx + r, cy - r);
    p.lineTo(cx - r, cy + r);
    g.setColour(col);
    g.strokePath(p, PathStrokeType(1.35f, PathStrokeType::mitered, PathStrokeType::rounded));
  }

  void drawVectorBipolarArrows(Graphics& g, Rectangle<float> area, Colour col) {
    float y = area.getCentreY();
    float x0 = area.getX() + 1.0f;
    float x1 = area.getRight() - 1.0f;
    float ah = std::max(1.2f, area.getHeight() * 0.22f);
    Path p;
    p.startNewSubPath(x0, y);
    p.lineTo(x1, y);
    p.startNewSubPath(x0 + ah, y - ah);
    p.lineTo(x0, y);
    p.lineTo(x0 + ah, y + ah);
    p.startNewSubPath(x1 - ah, y - ah);
    p.lineTo(x1, y);
    p.lineTo(x1 - ah, y + ah);
    g.setColour(col);
    g.strokePath(p, PathStrokeType(1.1f, PathStrokeType::mitered, PathStrokeType::rounded));
  }

} // namespace chip_atlas_detail

ModulationChipAtlas::ModulationChipAtlas()
    : target_component_(nullptr),
      alpha_mult_(1.0f),
      num_draws_(0),
      draws_dirty_(false),
      shader_(nullptr),
      texture_id_(0),
      vertex_array_object_(0),
      vertex_buffer_(0),
      indices_buffer_(0) {
  const size_t max_floats = static_cast<size_t>(kMaxDraws) * kVerticesPerQuad * kFloatsPerVertex;
  const size_t max_indices = static_cast<size_t>(kMaxDraws) * kIndicesPerQuad;
  vertex_data_ = std::make_unique<float[]>(max_floats);
  std::memset(vertex_data_.get(), 0, max_floats * sizeof(float));

  index_data_ = std::make_unique<int[]>(max_indices);
  for (int q = 0; q < kMaxDraws; ++q) {
    for (int j = 0; j < kIndicesPerQuad; ++j)
      index_data_[q * kIndicesPerQuad + j] = chip_atlas_detail::kQuadTriangles[j] + q * kVerticesPerQuad;
  }

  setInterceptsMouseClicks(false, false);
}

ModulationChipAtlas::~ModulationChipAtlas() = default;

Rectangle<int> ModulationChipAtlas::getSlotRect(int slot_id) const {
  if (slot_id < kBadgeSlotStart) {
    int i = slot_id;
    int col = i % 8;
    int row = i / 8;
    return Rectangle<int>(col * kChipSlotW, row * kChipSlotH, kChipSlotW, kChipSlotH);
  }
  if (slot_id < kPillSlotStart) {
    int i = slot_id - kBadgeSlotStart;
    int col = i % 16;
    int row = i / 16;
    int base_y = 8 * kChipSlotH; // 352
    return Rectangle<int>(col * kBadgeSlotW, base_y + row * kBadgeSlotH, kBadgeSlotW, kBadgeSlotH);
  }
  if (slot_id < kOverflowSlotStart) {
    int i = std::clamp(slot_id - kPillSlotStart, 0, kNumPillSlots - 1);
    int col = i % 4;
    int row = i / 4;
    int base_y = 8 * kChipSlotH + 4 * kBadgeSlotH; // 496
    return Rectangle<int>(col * kPillSlotW, base_y + row * kPillSlotH, kPillSlotW, kPillSlotH);
  }
  int i = std::clamp(slot_id - kOverflowSlotStart, 0, kNumOverflowSlots - 1);
  int col = i % 10;
  int row = i / 10;
  int base_y = 8 * kChipSlotH + 4 * kBadgeSlotH + 4 * kPillSlotH; // 720 (4 rows x 40 = 160 -> 880 <= 1024)
  return Rectangle<int>(col * kOverflowSlotW, base_y + row * kOverflowSlotH, kOverflowSlotW, kOverflowSlotH);
}

void ModulationChipAtlas::queueImageUpload(int slot_id, const Image& img) {
  Rectangle<int> rect = getSlotRect(slot_id);
  const int w = img.getWidth();
  const int h = img.getHeight();
  PendingSlotUpload upload;
  upload.x = rect.getX();
  upload.y = rect.getY();
  upload.w = w;
  upload.h = h;
  upload.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);

  Image::BitmapData bmp(img, Image::BitmapData::readOnly);
  for (int y = 0; y < h; ++y) {
    uint8_t* dst = upload.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
    for (int x = 0; x < w; ++x) {
      Colour c = bmp.getPixelColour(x, y);
      dst[x * 4]     = c.getRed();
      dst[x * 4 + 1] = c.getGreen();
      dst[x * 4 + 2] = c.getBlue();
      dst[x * 4 + 3] = c.getAlpha();
    }
  }

  std::lock_guard<std::mutex> lock(upload_mutex_);
  pending_uploads_.push_back(std::move(upload));
}

void ModulationChipAtlas::invalidateAllSlots() {
  for (auto& k : slot_keys_)
    k.clear();
  slot_used_w_.fill(0);
  slot_used_h_.fill(0);
}

void ModulationChipAtlas::updateChipSlot(int connection_idx,
                                         const std::string& param_tag,
                                         const std::string& depth_str,
                                         ModFamily family,
                                         bool bipolar,
                                         bool bypass,
                                         bool show_close_x,
                                         bool narrow_mode,
                                         float target_w,
                                         float target_h,
                                         const std::string& offpage_tag) {
  if (connection_idx < 0 || connection_idx >= kNumChipSlots)
    return;
  int slot_id = kChipSlotStart + connection_idx;
  float lw = std::max(14.0f, std::round(target_w > 1.0f ? target_w : 128.0f));
  float lh = std::max(10.0f, std::round(target_h > 1.0f ? target_h : 22.0f));
  int rw = std::clamp(static_cast<int>(std::round(lw * 2.0f)), 16, kChipSlotW);
  int rh = std::clamp(static_cast<int>(std::round(lh * 2.0f)), 12, kChipSlotH);

  std::string key = param_tag + "|" + depth_str + "|" + offpage_tag + "|" +
                    std::to_string(static_cast<int>(family)) +
                    (bipolar ? "B" : "U") + (bypass ? "Y" : "A") +
                    (show_close_x ? "X" : "_") + (narrow_mode ? "N" : "W") +
                    "|" + std::to_string(rw) + "x" + std::to_string(rh);
  if (slot_keys_[slot_id] == key)
    return;
  slot_keys_[slot_id] = key;
  slot_used_w_[slot_id] = rw;
  slot_used_h_[slot_id] = rh;

  Image img(Image::ARGB, rw, rh, true);
  Graphics g(img);
  g.addTransform(AffineTransform::scale(static_cast<float>(rw) / lw, static_cast<float>(rh) / lh));

  const ModFamilyPalette& pal = bypass ? ModulationPalette::getBypassedPalette()
                                       : ModulationPalette::getPaletteForFamily(family);
  Colour label_col = bypass ? Colour(0xff9aa3b5) : Colour(0xfff2f5f9);
  Colour val_col = bypass ? Colour(0xff7f8899) : pal.highlight;

  float s = lh / 20.0f;
  float left_x = (narrow_mode ? 3.0f : 4.0f) * s;
  if (bipolar && !narrow_mode) {
    chip_atlas_detail::drawVectorBipolarArrows(
        g, Rectangle<float>(left_x, 4.5f * s, 10.0f * s, lh - 9.0f * s), pal.primary);
    left_x += 12.0f * s;
  }

  float right_limit = lw - (narrow_mode ? 3.0f : 4.0f) * s;
  if (show_close_x) {
    float x_sz = 12.0f * s;
    Rectangle<float> x_rect(right_limit - x_sz, 3.0f * s, x_sz, lh - 6.0f * s);
    chip_atlas_detail::drawVectorCloseX(g, x_rect, Colour(0xfff2f5f9));
    right_limit -= (x_sz + 2.0f * s);
  }

  String clean_tag = NovaType::ascii(String(param_tag));
  String clean_depth = NovaType::ascii(String(depth_str));
  String clean_page = NovaType::ascii(String(offpage_tag));

  Font val_font = Fonts::instance()->monospace().withPointHeight(
      std::max(6.5f, lh * (narrow_mode ? 0.44f : 0.50f)));
  float raw_val_w = clean_depth.isNotEmpty() ? (val_font.getStringWidthFloat(clean_depth) + 3.0f * s) : 0.0f;
  bool can_draw_depth = clean_depth.isNotEmpty() && (!narrow_mode || !show_close_x) &&
                        ((right_limit - left_x) >= (raw_val_w + (narrow_mode ? 24.0f : 32.0f) * s));

  if (can_draw_depth) {
    Rectangle<float> val_rect(right_limit - raw_val_w, 0.0f, raw_val_w, lh);
    g.saveState();
    g.reduceClipRegion(val_rect.toNearestInt());
    g.setFont(val_font);
    g.setColour(val_col);
    g.drawText(clean_depth, val_rect, Justification::centredRight, false);
    g.restoreState();
    right_limit -= (raw_val_w + 3.0f * s);
  }

  // Subtle off-page pill badge (e.g. [FX], [SYN], [VOX], [SET]) so cross-page targets are unmistakable!
  if (clean_page.isNotEmpty() && !narrow_mode && (right_limit - left_x) > 58.0f * s) {
    Font pg_font = Fonts::instance()->proportional_regular().withPointHeight(std::max(6.0f, lh * 0.42f));
    float pg_w = std::clamp(pg_font.getStringWidthFloat(clean_page) + 7.0f * s, 16.0f * s, 28.0f * s);
    float pg_h = std::max(9.0f, lh - 6.0f * s);
    Rectangle<float> pg_rect(right_limit - pg_w, (lh - pg_h) * 0.5f, pg_w, pg_h);
    g.setColour(pal.primary.withAlpha(bypass ? 0.14f : 0.28f));
    g.fillRoundedRectangle(pg_rect, 2.5f * s);
    g.setColour(pal.primary.withAlpha(bypass ? 0.35f : 0.72f));
    g.drawRoundedRectangle(pg_rect.reduced(0.4f), 2.5f * s, 0.8f);
    g.setFont(pg_font);
    g.setColour(bypass ? Colour(0xff9aa3b5) : Colour(0xfff2f5f9));
    g.drawText(clean_page, pg_rect, Justification::centred, false);
    right_limit -= (pg_w + 3.0f * s);
  }

  Font label_font = Fonts::instance()->proportional_regular().withPointHeight(
      std::max(6.8f, lh * (narrow_mode ? 0.46f : 0.52f)));
  Rectangle<float> tag_rect(left_x, 0.0f, std::max(8.0f, right_limit - left_x), lh);
  g.saveState();
  g.reduceClipRegion(tag_rect.toNearestInt());
  g.setFont(label_font);
  g.setColour(label_col);
  g.drawText(clean_tag, tag_rect, Justification::centredLeft, true);
  g.restoreState();

  queueImageUpload(slot_id, img);
}

void ModulationChipAtlas::updateBadgeSlot(int connection_idx,
                                          const std::string& short_code,
                                          ModFamily family,
                                          bool bypass,
                                          bool hovered,
                                          float target_w,
                                          float target_h) {
  if (connection_idx < 0 || connection_idx >= kNumBadgeSlots)
    return;
  int slot_id = kBadgeSlotStart + connection_idx;
  float lw = std::max(14.0f, std::round(target_w > 1.0f ? target_w : 24.0f));
  float lh = std::max(10.0f, std::round(target_h > 1.0f ? target_h : 15.0f));
  int rw = std::clamp(static_cast<int>(std::round(lw * 2.0f)), 16, kBadgeSlotW);
  int rh = std::clamp(static_cast<int>(std::round(lh * 2.0f)), 12, kBadgeSlotH);

  std::string key = short_code + "|" + std::to_string(static_cast<int>(family)) +
                    (bypass ? "Y" : "A") + (hovered ? "H" : "_") +
                    "|" + std::to_string(rw) + "x" + std::to_string(rh);
  if (slot_keys_[slot_id] == key)
    return;
  slot_keys_[slot_id] = key;
  slot_used_w_[slot_id] = rw;
  slot_used_h_[slot_id] = rh;

  Image img(Image::ARGB, rw, rh, true);
  Graphics g(img);
  g.addTransform(AffineTransform::scale(static_cast<float>(rw) / lw, static_cast<float>(rh) / lh));

  const ModFamilyPalette& pal = bypass ? ModulationPalette::getBypassedPalette()
                                       : ModulationPalette::getPaletteForFamily(family);

  String clean_code = NovaType::ascii(String(short_code));
  g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::clamp(lh * 0.64f, 10.5f, 24.0f)));
  g.setColour(hovered ? Colour(0xffffffff) : (bypass ? Colour(0xff9aa3b5) : pal.highlight));
  g.drawText(clean_code, Rectangle<float>(0.0f, 0.0f, lw, lh), Justification::centred, false);

  queueImageUpload(slot_id, img);
}

void ModulationChipAtlas::updateOverflowSlot(int overflow_idx,
                                             const std::string& label,
                                             ModFamily family,
                                             bool hovered,
                                             float target_w,
                                             float target_h) {
  if (overflow_idx < 0 || overflow_idx >= kNumOverflowSlots)
    return;
  int slot_id = kOverflowSlotStart + overflow_idx;
  float lw = std::max(18.0f, std::round(target_w > 1.0f ? target_w : 64.0f));
  float lh = std::max(12.0f, std::round(target_h > 1.0f ? target_h : 20.0f));
  int rw = std::clamp(static_cast<int>(std::round(lw * 2.0f)), 24, kOverflowSlotW);
  int rh = std::clamp(static_cast<int>(std::round(lh * 2.0f)), 16, kOverflowSlotH);

  std::string key = label + "|" + std::to_string(static_cast<int>(family)) +
                    (hovered ? "H" : "_") + "|" + std::to_string(rw) + "x" + std::to_string(rh);
  if (slot_keys_[slot_id] == key)
    return;
  slot_keys_[slot_id] = key;
  slot_used_w_[slot_id] = rw;
  slot_used_h_[slot_id] = rh;

  Image img(Image::ARGB, rw, rh, true);
  Graphics g(img);
  g.addTransform(AffineTransform::scale(static_cast<float>(rw) / lw, static_cast<float>(rh) / lh));

  const ModFamilyPalette& pal = ModulationPalette::getPaletteForFamily(family);
  String clean = NovaType::ascii(String(label));
  float font_sz = std::clamp(lh * 0.50f, 8.8f, 18.0f);
  g.setFont(Fonts::instance()->proportional_regular().withPointHeight(font_sz));
  g.setColour(hovered ? Colour(0xffffffff) : pal.highlight);
  g.drawText(clean, Rectangle<float>(3.0f, 0.0f, std::max(10.0f, lw - 6.0f), lh), Justification::centred, true);

  queueImageUpload(slot_id, img);
}

void ModulationChipAtlas::updatePillSlot(int pill_idx,
                                         const std::string& text,
                                         Colour accent_color,
                                         Colour text_color,
                                         bool show_border_dot,
                                         float target_w,
                                         float target_h) {
  if (pill_idx < 0 || pill_idx >= kNumPillSlots)
    return;
  int slot_id = kPillSlotStart + pill_idx;
  float lw = std::max(14.0f, std::round(target_w > 1.0f ? target_w : 180.0f));
  float lh = std::max(10.0f, std::round(target_h > 1.0f ? target_h : 24.0f));
  int rw = std::clamp(static_cast<int>(std::round(lw * 2.0f)), 16, kPillSlotW);
  int rh = std::clamp(static_cast<int>(std::round(lh * 2.0f)), 12, kPillSlotH);

  std::string key = text + "|" + std::to_string(accent_color.getARGB()) + "|" +
                    std::to_string(text_color.getARGB()) + (show_border_dot ? "D" : "_") +
                    "|" + std::to_string(rw) + "x" + std::to_string(rh);
  if (slot_keys_[slot_id] == key)
    return;
  slot_keys_[slot_id] = key;
  slot_used_w_[slot_id] = rw;
  slot_used_h_[slot_id] = rh;

  Image img(Image::ARGB, rw, rh, true);
  Graphics g(img);
  g.addTransform(AffineTransform::scale(static_cast<float>(rw) / lw, static_cast<float>(rh) / lh));

  String clean = NovaType::ascii(String(text));
  float text_x = lh * 0.36f;
  if (show_border_dot) {
    float dot_d = lh * 0.27f;
    g.setColour(accent_color);
    g.fillEllipse(lh * 0.36f, (lh - dot_d) * 0.5f, dot_d, dot_d);
    text_x = lh * 0.80f;
  }

  g.setFont(Fonts::instance()->proportional_regular().withPointHeight(std::clamp(lh * 0.56f, 11.5f, 26.0f)));
  g.setColour(text_color);
  g.drawText(clean,
             Rectangle<float>(text_x, 0.0f, std::max(8.0f, lw - text_x - lh * 0.32f), lh),
             Justification::centredLeft, true);

  queueImageUpload(slot_id, img);
}

void ModulationChipAtlas::addSlotDraw(int slot_id, Rectangle<float> dest_px,
                                      float full_width, float full_height,
                                      Colour tint) {
  if (num_draws_ >= kMaxDraws || slot_id < 0 || slot_id >= kTotalSlots)
    return;
  if (full_width <= 1.0f || full_height <= 1.0f || dest_px.getWidth() <= 0.5f || dest_px.getHeight() <= 0.5f)
    return;

  Rectangle<int> src = getSlotRect(slot_id);
  int used_w = slot_used_w_[slot_id] > 0 ? slot_used_w_[slot_id] : src.getWidth();
  int used_h = slot_used_h_[slot_id] > 0 ? slot_used_h_[slot_id] : src.getHeight();
  float u0 = static_cast<float>(src.getX()) / static_cast<float>(kAtlasWidth);
  float u1 = static_cast<float>(src.getX() + used_w) / static_cast<float>(kAtlasWidth);
  float v0 = static_cast<float>(src.getY()) / static_cast<float>(kAtlasHeight);
  float v1 = static_cast<float>(src.getY() + used_h) / static_cast<float>(kAtlasHeight);

  float x0 = 2.0f * dest_px.getX() / full_width - 1.0f;
  float x1 = 2.0f * dest_px.getRight() / full_width - 1.0f;
  float y_top = 1.0f - 2.0f * dest_px.getY() / full_height;
  float y_bot = 1.0f - 2.0f * dest_px.getBottom() / full_height;

  float r = tint.getFloatRed();
  float g = tint.getFloatGreen();
  float b = tint.getFloatBlue();
  float a = tint.getFloatAlpha();

  int base = num_draws_ * kVerticesPerQuad * kFloatsPerVertex;
  // v0: bottom-left
  vertex_data_[base + 0] = x0; vertex_data_[base + 1] = y_bot;
  vertex_data_[base + 2] = u0; vertex_data_[base + 3] = v1;
  vertex_data_[base + 4] = r;  vertex_data_[base + 5] = g; vertex_data_[base + 6] = b; vertex_data_[base + 7] = a;
  // v1: top-left
  base += kFloatsPerVertex;
  vertex_data_[base + 0] = x0; vertex_data_[base + 1] = y_top;
  vertex_data_[base + 2] = u0; vertex_data_[base + 3] = v0;
  vertex_data_[base + 4] = r;  vertex_data_[base + 5] = g; vertex_data_[base + 6] = b; vertex_data_[base + 7] = a;
  // v2: top-right
  base += kFloatsPerVertex;
  vertex_data_[base + 0] = x1; vertex_data_[base + 1] = y_top;
  vertex_data_[base + 2] = u1; vertex_data_[base + 3] = v0;
  vertex_data_[base + 4] = r;  vertex_data_[base + 5] = g; vertex_data_[base + 6] = b; vertex_data_[base + 7] = a;
  // v3: bottom-right
  base += kFloatsPerVertex;
  vertex_data_[base + 0] = x1; vertex_data_[base + 1] = y_bot;
  vertex_data_[base + 2] = u1; vertex_data_[base + 3] = v1;
  vertex_data_[base + 4] = r;  vertex_data_[base + 5] = g; vertex_data_[base + 6] = b; vertex_data_[base + 7] = a;

  num_draws_++;
  draws_dirty_ = true;
}

void ModulationChipAtlas::init(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  ext.glGenVertexArrays(1, &vertex_array_object_);
  ext.glBindVertexArray(vertex_array_object_);

  ext.glGenBuffers(1, &vertex_buffer_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  GLsizeiptr v_size = static_cast<GLsizeiptr>(kMaxDraws * kVerticesPerQuad * kFloatsPerVertex * sizeof(float));
  ext.glBufferData(GL_ARRAY_BUFFER, v_size, vertex_data_.get(), GL_DYNAMIC_DRAW);

  ext.glGenBuffers(1, &indices_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);
  GLsizeiptr i_size = static_cast<GLsizeiptr>(kMaxDraws * kIndicesPerQuad * sizeof(int));
  ext.glBufferData(GL_ELEMENT_ARRAY_BUFFER, i_size, index_data_.get(), GL_STATIC_DRAW);

  glGenTextures(1, &texture_id_);
  glBindTexture(GL_TEXTURE_2D, texture_id_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  std::vector<uint8_t> zeros(static_cast<size_t>(kAtlasWidth) * static_cast<size_t>(kAtlasHeight) * 4, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasWidth, kAtlasHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, zeros.data());
  glBindTexture(GL_TEXTURE_2D, 0);

  shader_ = open_gl.shaders->getShaderProgram(Shaders::kAtlasTextVertex, Shaders::kAtlasTextFragment);
  shader_->use();
  alpha_mult_uniform_ = getUniform(open_gl, *shader_, "alpha_mult");
  image_uniform_ = getUniform(open_gl, *shader_, "image");
  position_ = getAttribute(open_gl, *shader_, "position");
  tex_coord_ = getAttribute(open_gl, *shader_, "tex_coord_in");
  color_ = getAttribute(open_gl, *shader_, "color_in");

  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void ModulationChipAtlas::render(OpenGlWrapper& open_gl, bool animate) {
  (void)animate;
  Component* component = target_component_ ? target_component_ : this;
  if (num_draws_ <= 0 || alpha_mult_ <= 0.004f || !setViewPort(component, open_gl))
    return;

  if (shader_ == nullptr || texture_id_ == 0)
    init(open_gl);

  auto& ext = open_gl.context.extensions;
  glBindTexture(GL_TEXTURE_2D, texture_id_);
  {
    std::vector<PendingSlotUpload> uploads;
    {
      std::lock_guard<std::mutex> lock(upload_mutex_);
      if (!pending_uploads_.empty())
        uploads.swap(pending_uploads_);
    }
    if (!uploads.empty()) {
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      for (const auto& up : uploads)
        glTexSubImage2D(GL_TEXTURE_2D, 0, up.x, up.y, up.w, up.h, GL_RGBA, GL_UNSIGNED_BYTE, up.rgba.data());
    }
  }

  glEnable(GL_BLEND);
  glEnable(GL_SCISSOR_TEST);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  GLint prev_vao = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  ext.glBindVertexArray(vertex_array_object_);
  ext.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_buffer_);

  if (draws_dirty_) {
    draws_dirty_ = false;
    GLsizeiptr upload_size = static_cast<GLsizeiptr>(num_draws_ * kVerticesPerQuad * kFloatsPerVertex * sizeof(float));
    ext.glBufferSubData(GL_ARRAY_BUFFER, 0, upload_size, vertex_data_.get());
  }

  ext.glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture_id_);

  shader_->use();
  if (image_uniform_)
    image_uniform_->set(0);
  if (alpha_mult_uniform_)
    alpha_mult_uniform_->set(alpha_mult_);

  const GLsizei stride = static_cast<GLsizei>(kFloatsPerVertex * sizeof(float));
  if (position_) {
    ext.glVertexAttribPointer(position_->attributeID, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
    ext.glEnableVertexAttribArray(position_->attributeID);
  }
  if (tex_coord_) {
    ext.glVertexAttribPointer(tex_coord_->attributeID, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(2 * sizeof(float)));
    ext.glEnableVertexAttribArray(tex_coord_->attributeID);
  }
  if (color_) {
    ext.glVertexAttribPointer(color_->attributeID, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const GLvoid*>(4 * sizeof(float)));
    ext.glEnableVertexAttribArray(color_->attributeID);
  }

  glDrawElements(GL_TRIANGLES, num_draws_ * kIndicesPerQuad, GL_UNSIGNED_INT, nullptr);

  if (position_)  ext.glDisableVertexAttribArray(position_->attributeID);
  if (tex_coord_) ext.glDisableVertexAttribArray(tex_coord_->attributeID);
  if (color_)     ext.glDisableVertexAttribArray(color_->attributeID);

  glBindTexture(GL_TEXTURE_2D, 0);
  if (prev_vao != 0)
    ext.glBindVertexArray(static_cast<GLuint>(prev_vao));
  ext.glBindBuffer(GL_ARRAY_BUFFER, 0);
  ext.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
}

void ModulationChipAtlas::destroy(OpenGlWrapper& open_gl) {
  auto& ext = open_gl.context.extensions;
  shader_ = nullptr;
  alpha_mult_uniform_ = nullptr;
  image_uniform_ = nullptr;
  position_ = nullptr;
  tex_coord_ = nullptr;
  color_ = nullptr;

  if (texture_id_)
    glDeleteTextures(1, &texture_id_);
  if (vertex_buffer_)
    ext.glDeleteBuffers(1, &vertex_buffer_);
  if (indices_buffer_)
    ext.glDeleteBuffers(1, &indices_buffer_);
  if (vertex_array_object_)
    ext.glDeleteVertexArrays(1, &vertex_array_object_);

  texture_id_ = 0;
  vertex_array_object_ = 0;
  vertex_buffer_ = 0;
  indices_buffer_ = 0;
  invalidateAllSlots();
}
