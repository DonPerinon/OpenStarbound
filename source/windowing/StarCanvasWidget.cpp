#include "StarCanvasWidget.hpp"
#include "StarTime.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarJsonExtra.hpp"

namespace Star {

CanvasWidget::CanvasWidget() {
  m_ignoreInterfaceScale = m_captureKeyboard = m_captureMouse = false;
  // sb2: F14, a missing sprite is a clear Lua error at setLayer time instead
  // of a silent placeholder texture.
  m_layers.imageCheck = [](String const& image) {
    Root::singleton().assets()->image(AssetPath::split(image));
  };
}

void CanvasWidget::setCaptureMouseEvents(bool captureMouse) {
  m_captureMouse = captureMouse;
}

void CanvasWidget::setCaptureKeyboardEvents(bool captureKeyboard) {
  m_captureKeyboard = captureKeyboard;
}

void CanvasWidget::setIgnoreInterfaceScale(bool ignoreInterfaceScale) {
  m_ignoreInterfaceScale = ignoreInterfaceScale;
}

bool CanvasWidget::ignoreInterfaceScale() const {
  return m_ignoreInterfaceScale;
}

void CanvasWidget::clear() {
  m_renderOps.clear();
}

void CanvasWidget::drawImage(String texName, Vec2F const& position, float scale, Vec4B const& color) {
  m_renderOps.append(make_tuple(std::move(texName), position, scale, color, false));
}

void CanvasWidget::drawImageCentered(String texName, Vec2F const& position, float scale, Vec4B const& color) {
  m_renderOps.append(make_tuple(std::move(texName), position, scale, color, true));
}

void CanvasWidget::drawImageRect(String texName, RectF const& texCoords, RectF const& screenCoords, Vec4B const& color) {
  m_renderOps.append(make_tuple(std::move(texName), texCoords, screenCoords, color));
}

void CanvasWidget::drawDrawable(Drawable drawable, Vec2F const& screenPos) {
  m_renderOps.append(make_tuple(std::move(drawable), screenPos));
}

void CanvasWidget::drawDrawables(List<Drawable> drawables, Vec2F const& screenPos) {
  for (auto& drawable : drawables)
    drawDrawable(std::move(drawable), screenPos);
}

void CanvasWidget::drawTiledImage(String texName, float textureScale, Vec2D const& offset, RectF const& screenCoords, Vec4B const& color) {
  m_renderOps.append(make_tuple(std::move(texName), textureScale, offset, screenCoords, color));
}

void CanvasWidget::drawLine(Vec2F const& begin, Vec2F const end, Vec4B const& color, float lineWidth) {
  m_renderOps.append(make_tuple(begin, end, color, lineWidth));
}

void CanvasWidget::drawRect(RectF const& coords, Vec4B const& color) {
  m_renderOps.append(make_tuple(coords, color));
}

void CanvasWidget::drawPoly(PolyF const& poly, Vec4B const& color, float lineWidth) {
  m_renderOps.append(make_tuple(poly, color, lineWidth));
}

void CanvasWidget::drawTriangles(List<tuple<Vec2F, Vec2F, Vec2F>> const& triangles, Vec4B const& color) {
  m_renderOps.append(make_tuple(triangles, color));
}

void CanvasWidget::drawText(String s, TextPositioning position, unsigned fontSize, Vec4B const& color, FontMode mode, float lineSpacing, String font, String processingDirectives) {
  TextStyle style;
  style.fontSize = fontSize;
  style.color = color;
  style.shadow = fontModeToColor(mode).toRgba();
  style.lineSpacing = lineSpacing;
  style.font = font;
  style.directives = processingDirectives;
  m_renderOps.append(make_tuple(std::move(s), std::move(position), std::move(style)));
}

void CanvasWidget::drawText(String s, TextPositioning position, TextStyle style) {
  m_renderOps.append(make_tuple(std::move(s), std::move(position), std::move(style)));
}

Vec2I CanvasWidget::mousePosition() const {
  return m_mousePosition;
}

List<CanvasWidget::ClickEvent> CanvasWidget::pullClickEvents() {
  return take(m_clickEvents);
}

List<CanvasWidget::KeyEvent> CanvasWidget::pullKeyEvents() {
  return take(m_keyEvents);
}

bool CanvasWidget::sendEvent(InputEvent const& event) {
  if (!m_visible)
    return false;

  auto& context = GuiContext::singleton();
  auto interfaceScale = m_ignoreInterfaceScale ? 1 : context.interfaceScale();
  if (auto mouseButtonDown = event.ptr<MouseButtonDownEvent>()) {
    if (inMember(*context.mousePosition(event, interfaceScale)) && m_captureMouse) {
      m_clickEvents.append({*context.mousePosition(event, interfaceScale) - screenPosition(), mouseButtonDown->mouseButton, true});
      m_clickEvents.limitSizeBack(MaximumEventBuffer);
      return true;
    }
  } else if (auto mouseButtonUp = event.ptr<MouseButtonUpEvent>()) {
    if (m_captureMouse) {
      m_clickEvents.append({*context.mousePosition(event, interfaceScale) - screenPosition(), mouseButtonUp->mouseButton, false});
      m_clickEvents.limitSizeBack(MaximumEventBuffer);
      return true;
    }
  } else if (event.is<MouseMoveEvent>()) {
    m_mousePosition = *context.mousePosition(event, interfaceScale) - screenPosition();
    return false;
  } else if (auto keyDown = event.ptr<KeyDownEvent>()) {
    if (m_captureKeyboard) {
      m_keyEvents.append({keyDown->key, true});
      return true;
    }
  } else if (auto keyUp = event.ptr<KeyUpEvent>()) {
    if (m_captureKeyboard) {
      m_keyEvents.append({keyUp->key, false});
      m_keyEvents.limitSizeBack(MaximumEventBuffer);
      return true;
    }
  }

  return Widget::sendEvent(event);
}

KeyboardCaptureMode CanvasWidget::keyboardCaptureMode() const {
  return m_captureKeyboard ? KeyboardCaptureMode::KeyEvents : KeyboardCaptureMode::None;
}

void CanvasWidget::setLayer(String const& name, Json const& spec) {
  m_layers.setLayer(name, spec);
}

void CanvasWidget::drawLayer(String const& name) {
  m_layers.requireLayer(name);
  m_renderOps.append(LayerOp{name});
}

void CanvasWidget::setLayerTransform(String const& name, Json const& transform) {
  m_layers.setTransform(name, transform);
}

void CanvasWidget::setLayerVisible(String const& name, bool visible) {
  m_layers.setVisible(name, visible);
}

bool CanvasWidget::removeLayer(String const& name) {
  m_layerGpu.remove(name);
  return m_layers.removeLayer(name);
}

StringList CanvasWidget::layerNames() const {
  return m_layers.names();
}

Json CanvasWidget::layerStats(String const& name) const {
  auto layer = m_layers.layer(name);
  if (!layer)
    return {};
  size_t tiles = 0;
  if (auto gpu = m_layerGpu.ptr(name))
    tiles = gpu->revision == layer->revision ? gpu->tiles.size() : 0;
  return JsonObject{
    {"rasterSize", jsonFromVec2U(layer->raster.image.size())},
    {"rasterOrigin", jsonFromVec2I(layer->raster.origin)},
    {"anchor", JsonArray{layer->spec.anchor[0], layer->spec.anchor[1]}},
    {"rasterScale", layer->raster.scale},
    {"rasterMicros", layer->raster.micros},
    {"tiles", tiles},
    {"visible", layer->visible},
    {"z", layer->spec.z == CanvasLayerSpec::Z::Over ? "over" : "under"},
    {"drawMicros", m_layerDrawMicros}
  };
}

void CanvasWidget::renderLayers(Vec2F const& renderingOffset, CanvasLayerSpec::Z z) {
  for (auto const& entry : m_layers.layers()) {
    if (m_layers.drawnAtZ(entry.second, z))
      renderLayer(renderingOffset, entry.first, entry.second);
  }
}

void CanvasWidget::renderLayer(Vec2F const& renderingOffset, String const& name, CanvasLayerStore::Layer const& layer) {
  auto& context = GuiContext::singleton();
  float const s = m_ignoreInterfaceScale ? 1.0f : context.interfaceScale();
  RectF const canvasRect = RectF::withSize(renderingOffset, Vec2F(size()));
  auto& primitives = context.renderer()->immediatePrimitives();
  float const now = (float)Time::monotonicTime();

  {
    auto const& spec = layer.spec;

    auto& gpu = m_layerGpu[name];
    if (gpu.revision != layer.revision) {
      // Rebuild textures once per raster change (not per frame). Large
      // rasters are split into tiles no larger than MaxTextureSide.
      gpu = LayerGpu();
      gpu.revision = layer.revision;
      Vec2U imageSize = layer.raster.image.size();
      unsigned const tileSide = CanvasLayerLimits::MaxTextureSide;
      for (unsigned ty = 0; ty < imageSize[1]; ty += tileSide) {
        for (unsigned tx = 0; tx < imageSize[0]; tx += tileSide) {
          Vec2U tileSize(min(tileSide, imageSize[0] - tx), min(tileSide, imageSize[1] - ty));
          TexturePtr texture;
          if (tileSize == imageSize)
            texture = context.renderer()->createTexture(layer.raster.image, TextureAddressing::Clamp, TextureFiltering::Nearest);
          else
            texture = context.renderer()->createTexture(layer.raster.image.subImage(Vec2U(tx, ty), tileSize), TextureAddressing::Clamp, TextureFiltering::Nearest);
          gpu.tiles.append({texture, RectI::withSize(Vec2I(tx, ty), Vec2I(tileSize))});
        }
      }
      for (auto const& dot : spec.dots)
        gpu.dotSprites.append(dot.sprite.empty() ? AssetPath() : AssetPath::split(dot.sprite));
      for (auto const& sprite : spec.sprites)
        gpu.sprites.append(AssetPath::split(sprite.image));
    }

    Vec2I const shift = layer.transform.shift(spec.anchor);

    // Raster tiles: pan is only this translation.
    Vec2F const rasterMin = Vec2F(layer.raster.origin + shift);
    for (auto const& tile : gpu.tiles) {
      RectF rect = RectF(tile.second).translated(rasterMin + renderingOffset);
      if (!rect.intersects(canvasRect))
        continue;
      primitives.emplace_back(std::in_place_type_t<RenderQuad>(), tile.first, rect.scaled(s), Vec4B::filled(255), 0.0f);
    }

    // Dots move along their line, positions are computed per frame.
    for (size_t i = 0; i < spec.dots.size(); ++i) {
      auto const& dot = spec.dots[i];
      auto const& line = spec.lines[dot.line];
      float t = dot.t + dot.speed * now;
      t -= std::floor(t);
      Vec2I p = layer.transform.toCanvasPx(line.from + (line.to - line.from) * (double)t, spec.anchor);
      Vec2F pos = Vec2F(p) + renderingOffset;
      if (gpu.dotSprites[i].basePath.empty()) {
        float half = (float)(dot.size / 2);
        RectF rect = RectF::withSize(pos - Vec2F(half, half), Vec2F::filled((float)dot.size));
        context.drawQuad(rect.scaled(s), spec.palette[dot.color]);
      } else {
        Vec2F texSize = Vec2F(context.textureSize(gpu.dotSprites[i]));
        Vec2F ll = Vec2F(Vec2I::floor(pos - texSize / 2.0f));
        context.drawQuad(gpu.dotSprites[i], RectF::withSize(ll, texSize).scaled(s), Vec4B::filled(255));
      }
    }

    for (size_t i = 0; i < spec.sprites.size(); ++i) {
      auto const& sprite = spec.sprites[i];
      Vec2F pos = Vec2F(layer.transform.toCanvasPx(sprite.at, spec.anchor)) + sprite.offset + renderingOffset;
      Vec2F texSize = Vec2F(context.textureSize(gpu.sprites[i]));
      Vec2F ll = Vec2F(Vec2I::floor(pos - texSize / 2.0f));
      RectF rect = RectF::withSize(ll, texSize);
      if (!rect.intersects(canvasRect))
        continue;
      context.drawQuad(gpu.sprites[i], rect.scaled(s), Vec4B::filled(255));
    }

    if (!spec.labels.empty()) {
      m_layerTextStyle.fontSize = spec.fontSize;
      m_layerTextStyle.font = spec.font;
      m_layerTextStyle.shadow = Vec4B::filled(0);
      if (!gpu.labelsMeasured) {
        context.setTextStyle(m_layerTextStyle, s);
        gpu.labelLineHeight = (float)spec.fontSize + 1.0f;
        for (auto const& label : spec.labels) {
          float width = 0;
          for (auto const& line : label.lines)
            width = max(width, context.determineInterfaceTextSize(line.first, TextPositioning()).width());
          gpu.labelSizes.append(Vec2F(std::ceil(width) + 4.0f, gpu.labelLineHeight * label.lines.size() + 3.0f));
        }
        context.clearTextStyle();
        gpu.labelsMeasured = true;
      }

      for (size_t i = 0; i < spec.labels.size(); ++i) {
        auto const& label = spec.labels[i];
        Vec2F size = gpu.labelSizes[i];
        Vec2F topLeft = Vec2F(layer.transform.toCanvasPx(label.at, spec.anchor)) + label.offset + renderingOffset;
        RectF box(topLeft[0], topLeft[1] - size[1], topLeft[0] + size[0], topLeft[1]);
        if (!box.intersects(canvasRect))
          continue;
        if (label.boxFill)
          context.drawQuad(box.scaled(s), spec.palette[*label.boxFill]);
        if (label.boxBorder) {
          Vec4B bc = spec.palette[*label.boxBorder];
          context.drawQuad(RectF(box.xMin(), box.yMin(), box.xMax(), box.yMin() + 1).scaled(s), bc);
          context.drawQuad(RectF(box.xMin(), box.yMax() - 1, box.xMax(), box.yMax()).scaled(s), bc);
          context.drawQuad(RectF(box.xMin(), box.yMin() + 1, box.xMin() + 1, box.yMax() - 1).scaled(s), bc);
          context.drawQuad(RectF(box.xMax() - 1, box.yMin() + 1, box.xMax(), box.yMax() - 1).scaled(s), bc);
        }
        for (size_t l = 0; l < label.lines.size(); ++l) {
          m_layerTextStyle.color = spec.palette[label.lines[l].second];
          context.setTextStyle(m_layerTextStyle, s);
          TextPositioning tp(Vec2F(box.xMin() + 2.0f, box.yMax() - 1.0f - gpu.labelLineHeight * l), HorizontalAnchor::LeftAnchor, VerticalAnchor::TopAnchor);
          if (m_ignoreInterfaceScale)
            context.renderText(label.lines[l].first, tp);
          else
            context.renderInterfaceText(label.lines[l].first, tp);
        }
        context.clearTextStyle();
      }
    }
  }
}

void CanvasWidget::renderImpl() {
  auto renderingOffset = Vec2F(screenPosition());
  bool const hasLayers = !m_layers.layers().empty();

  // sb2: layers placed into the draw list by drawLayer are drawn there and
  // skipped at their z position this frame.
  if (hasLayers) {
    m_layers.beginFrame();
    for (auto const& op : m_renderOps) {
      if (auto layerOp = op.ptr<LayerOp>())
        m_layers.markInline(layerOp->name);
    }
  }

  // sb2: F14 retained layers below the immediate draw calls.
  int64_t layerStart = hasLayers ? Time::monotonicMicroseconds() : 0;
  renderLayers(renderingOffset, CanvasLayerSpec::Z::Under);
  int64_t layerMicros = hasLayers ? Time::monotonicMicroseconds() - layerStart : 0;

  for (auto const& op : m_renderOps) {
    if (auto layerOp = op.ptr<LayerOp>()) {
      // Removed or hidden since the drawLayer call: nothing to draw.
      auto layer = m_layers.layer(layerOp->name);
      if (layer && layer->visible) {
        layerStart = Time::monotonicMicroseconds();
        renderLayer(renderingOffset, layerOp->name, *layer);
        layerMicros += Time::monotonicMicroseconds() - layerStart;
      }
      continue;
    }
    if (auto args = op.ptr<ImageOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderImage, this, renderingOffset, _1, _2, _3, _4, _5), *args);
    if (auto args = op.ptr<ImageRectOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderImageRect, this, renderingOffset, _1, _2, _3, _4), *args);
    if (auto args = op.ptr<DrawableOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderDrawable, this, renderingOffset, _1, _2), *args);
    if (auto args = op.ptr<TiledImageOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderTiledImage, this, renderingOffset, _1, _2, _3, _4, _5), *args);
    if (auto args = op.ptr<LineOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderLine, this, renderingOffset, _1, _2, _3, _4), *args);
    if (auto args = op.ptr<RectOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderRect, this, renderingOffset, _1, _2), *args);
    if (auto args = op.ptr<PolyOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderPoly, this, renderingOffset, _1, _2, _3), *args);
    if (auto args = op.ptr<TrianglesOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderTriangles, this, renderingOffset, _1, _2), *args);
    if (auto args = op.ptr<TextOp>())
      tupleUnpackFunction(bind(&CanvasWidget::renderText, this, renderingOffset, _1, _2, _3), *args);
  }

  // sb2: F14 retained layers above the immediate draw calls.
  if (hasLayers) {
    layerStart = Time::monotonicMicroseconds();
    renderLayers(renderingOffset, CanvasLayerSpec::Z::Over);
    m_layerDrawMicros = layerMicros + Time::monotonicMicroseconds() - layerStart;
  }
}

void CanvasWidget::renderImage(Vec2F const& renderingOffset, String const& texName, Vec2F const& position, float scale, Vec4B const& color, bool centered) {
  auto& context = GuiContext::singleton();
  auto texSize = Vec2F(context.textureSize(texName));
  Vec2F pos = centered ? (position - scale * texSize / 2.0f) : position;

  RectF screenCoords;
  if (m_ignoreInterfaceScale)
    screenCoords = RectF::withSize(renderingOffset + pos, texSize * scale);
  else
    screenCoords = RectF::withSize(renderingOffset * context.interfaceScale() + pos * context.interfaceScale(), texSize * scale * context.interfaceScale());

  context.drawQuad(texName, screenCoords, color);
}

void CanvasWidget::renderImageRect(Vec2F const& renderingOffset, String const& texName, RectF const& texCoords, RectF const& screenCoords, Vec4B const& color) {
  auto& context = GuiContext::singleton();
  if (m_ignoreInterfaceScale)
    context.drawQuad(texName, texCoords, screenCoords.translated(renderingOffset), color);
  else
    context.drawQuad(texName, texCoords, screenCoords.scaled(context.interfaceScale()).translated(renderingOffset * context.interfaceScale()), color);
}

void CanvasWidget::renderDrawable(Vec2F const& renderingOffset, Drawable drawable, Vec2F const& screenPos) {
  auto& context = GuiContext::singleton();
  if (m_ignoreInterfaceScale)
    context.drawDrawable(std::move(drawable), renderingOffset + screenPos, 1);
  else {
    drawable.scale(context.interfaceScale());
    context.drawDrawable(std::move(drawable), renderingOffset * context.interfaceScale() + screenPos * context.interfaceScale(), 1);
  }
}

void CanvasWidget::renderTiledImage(Vec2F const& renderingOffset, String const& texName, float textureScale, Vec2D const& offset, RectF const& screenCoords, Vec4B const& color) {
  auto& context = GuiContext::singleton();

  Vec2F texSize = Vec2F(context.textureSize(texName));
  Vec2F texScaledSize = texSize * textureScale;
  Vec2I textureCount = Vec2I::ceil(screenCoords.size().piecewiseDivide(texScaledSize)) + Vec2I(2, 2);
  Vec2F screenLowerLeft = screenCoords.min() - Vec2F(pfmod<double>(texScaledSize[0] - offset[0], texScaledSize[0]), pfmod<double>(texScaledSize[1] - offset[1], texScaledSize[1]));

  for (int x = 0; x < textureCount[0]; ++x) {
    for (int y = 0; y < textureCount[1]; ++y) {
      Vec2F screenPos = screenLowerLeft + texScaledSize.piecewiseMultiply({(float)x, (float)y});
      RectF screenRect = RectF::withSize(screenPos, texScaledSize);

      RectF limitedScreenRect;
      limitedScreenRect.setXMin(max(screenRect.xMin(), screenCoords.xMin()));
      limitedScreenRect.setYMin(max(screenRect.yMin(), screenCoords.yMin()));
      limitedScreenRect.setXMax(min(screenRect.xMax(), screenCoords.xMax()));
      limitedScreenRect.setYMax(min(screenRect.yMax(), screenCoords.yMax()));

      RectF limitedTexRect = limitedScreenRect.translated(-screenPos).scaled(1 / textureScale);

      if (limitedScreenRect.isEmpty())
        continue;

      if (m_ignoreInterfaceScale)
        context.drawQuad(texName, limitedTexRect, limitedScreenRect.translated(renderingOffset), color);
      else
        context.drawQuad(texName, limitedTexRect, limitedScreenRect.translated(renderingOffset).scaled(context.interfaceScale()), color);
    }
  }
}

void CanvasWidget::renderLine(Vec2F const& renderingOffset, Vec2F const& begin, Vec2F const end, Vec4B const& color, float lineWidth) {
  auto& context = GuiContext::singleton();
  if (m_ignoreInterfaceScale)
    context.drawLine(renderingOffset + begin, renderingOffset + end, color, lineWidth);
  else {
    context.drawLine(
      renderingOffset * context.interfaceScale() + begin * context.interfaceScale(),
      renderingOffset * context.interfaceScale() + end * context.interfaceScale(),
      color, lineWidth);
  }
}

void CanvasWidget::renderRect(Vec2F const& renderingOffset, RectF const& coords, Vec4B const& color) {
  auto& context = GuiContext::singleton();

  if (m_ignoreInterfaceScale)
    context.drawQuad(coords.translated(renderingOffset), color);
  else
    context.drawQuad(coords.scaled(context.interfaceScale()).translated(renderingOffset * context.interfaceScale()), color);
}

void CanvasWidget::renderPoly(Vec2F const& renderingOffset, PolyF poly, Vec4B const& color, float lineWidth) {
  auto& context = GuiContext::singleton();
  poly.translate(renderingOffset);
  if (m_ignoreInterfaceScale)
    context.drawPolyLines(poly, color, lineWidth);
  else
    context.drawInterfacePolyLines(poly, color, lineWidth);
}

void CanvasWidget::renderTriangles(Vec2F const& renderingOffset, List<tuple<Vec2F, Vec2F, Vec2F>> const& triangles, Vec4B const& color) {
  auto& context = GuiContext::singleton();
  auto translated = triangles.transformed([&renderingOffset](tuple<Vec2F, Vec2F, Vec2F> const& poly) {
      return tuple<Vec2F, Vec2F, Vec2F>(get<0>(poly) + renderingOffset,
        get<1>(poly) + renderingOffset,
        get<2>(poly) + renderingOffset);
    });
  if (m_ignoreInterfaceScale)
    context.drawTriangles(translated, color);
  else
    context.drawInterfaceTriangles(translated, color);
}

void CanvasWidget::renderText(Vec2F const& renderingOffset, String const& s, TextPositioning const& position, TextStyle const& style) {
  auto& context = GuiContext::singleton();
  context.setTextStyle(style, m_ignoreInterfaceScale ? 1 : context.interfaceScale());

  TextPositioning translatedPosition = position;
  translatedPosition.pos += renderingOffset;
  if (m_ignoreInterfaceScale)
    context.renderText(s, translatedPosition);
  else
    context.renderInterfaceText(s, translatedPosition);

  context.clearTextStyle();
}

}
