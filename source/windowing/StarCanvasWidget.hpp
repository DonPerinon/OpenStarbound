#pragma once

#include "StarWidget.hpp"
#include "StarCanvasLayer.hpp"
#include "StarAssetPath.hpp"

namespace Star {

STAR_CLASS(CanvasWidget);

// Very simple Widget that allows easy drawing to its surface, to easily tie a
// simplified rendering / input context into the regular widget / GuiReader
// system.
class CanvasWidget : public Widget {
public:
  struct ClickEvent {
    Vec2I position;
    MouseButton button;
    // True when button down, false when key up
    bool buttonDown;
  };

  struct KeyEvent {
    Key key;
    // True when key down, false when key up
    bool keyDown;
  };

  unsigned MaximumEventBuffer = 16;

  CanvasWidget();

  void setCaptureMouseEvents(bool captureMouse);
  void setCaptureKeyboardEvents(bool captureKeyboard);
  void setIgnoreInterfaceScale(bool ignoreInterfaceScale);
  bool ignoreInterfaceScale() const;

  // Returns mouse position relative to the lower left of the drawing region.
  Vec2I mousePosition() const;

  // Pulls recent click events relative to the lower left of the drawing
  // region, if configured to capture mouse events
  List<ClickEvent> pullClickEvents();

  // Pulls recent key events captured by this Canvas, if configured to capture
  // key events.
  List<KeyEvent> pullKeyEvents();

  bool sendEvent(InputEvent const& event) override;
  KeyboardCaptureMode keyboardCaptureMode() const override;

  // Call before drawing to clear old draw data.
  void clear();

  void drawImage(String texName, Vec2F const& position, float scale = 1.0f, Vec4B const& color = Vec4B(255, 255, 255, 255));
  void drawImageRect(String texName, RectF const& texCoords, RectF const& screenCoords, Vec4B const& color);
  void drawImageCentered(String texName, Vec2F const& position, float scale = 1.0f, Vec4B const& color = Vec4B(255, 255, 255, 255));

  void drawDrawable(Drawable drawable, Vec2F const& screenPos);
  void drawDrawables(List<Drawable> drawables, Vec2F const& screenPos);

  // Draw an image whose texture is applied over the entire screen rect in a
  // tiled manner, so that it wraps in X and Y.
  void drawTiledImage(String texName, float textureScale, Vec2D const& offset, RectF const& screenCoords, Vec4B const& color = Vec4B::filled(255));

  void drawLine(Vec2F const& begin, Vec2F const end, Vec4B const& color = Vec4B(255, 255, 255, 255), float lineWidth = 1.0f);
  void drawRect(RectF const& coords, Vec4B const& color = Vec4B(255, 255, 255, 255));
  void drawPoly(PolyF const& poly, Vec4B const& color = Vec4B(255, 255, 255, 255), float lineWidth = 1.0f);
  void drawTriangles(List<tuple<Vec2F, Vec2F, Vec2F>> const& poly, Vec4B const& color = Vec4B(255, 255, 255, 255));

  void drawText(String s, TextPositioning position, unsigned fontSize, Vec4B const& color = Vec4B(255, 255, 255, 255), FontMode mode = FontMode::Normal, float lineSpacing = Star::DefaultLineSpacing, String font = "", String processingDirectives = "");
  void drawText(String s, TextPositioning position, TextStyle style);

  // sb2: F14 retained overlay layers. Layers survive clear() and are drawn
  // under ("z": "under") or over ("z": "over") the immediate draw calls of
  // the frame. Throws CanvasLayerException on schema or limit violations.
  void setLayer(String const& name, Json const& spec);
  // Draws the retained layer at this point of the immediate draw list
  // instead of at its z position (for as long as the call is in the list,
  // i.e. until clear()). Throws CanvasLayerException for an unknown layer.
  void drawLayer(String const& name);
  void setLayerTransform(String const& name, Json const& transform);
  void setLayerVisible(String const& name, bool visible);
  bool removeLayer(String const& name);
  StringList layerNames() const;
  // Raster size, tiles, raster and last frame draw time (diagnostics).
  Json layerStats(String const& name) const;

protected:
  void renderImpl() override;

  // sb2: F14
  void renderLayers(Vec2F const& renderingOffset, CanvasLayerSpec::Z z);
  void renderLayer(Vec2F const& renderingOffset, String const& name, CanvasLayerStore::Layer const& layer);

  void renderImage(Vec2F const& renderingOffset, String const& texName, Vec2F const& position, float scale, Vec4B const& color, bool centered);
  void renderImageRect(Vec2F const& renderingOffset, String const& texName, RectF const& texCoords, RectF const& screenCoords, Vec4B const& color);
  void renderDrawable(Vec2F const& renderingOffset, Drawable drawable, Vec2F const& screenPos);
  void renderTiledImage(Vec2F const& renderingOffset, String const& texName, float textureScale, Vec2D const& offset, RectF const& screenCoords, Vec4B const& color);
  void renderLine(Vec2F const& renderingOffset, Vec2F const& begin, Vec2F const end, Vec4B const& color, float lineWidth);
  void renderRect(Vec2F const& renderingOffset, RectF const& coords, Vec4B const& color);
  void renderPoly(Vec2F const& renderingOffset, PolyF poly, Vec4B const& color, float lineWidth);
  void renderTriangles(Vec2F const& renderingOffset, List<tuple<Vec2F, Vec2F, Vec2F>> const& triangles, Vec4B const& color);
  void renderText(Vec2F const& renderingOffset, String const& s, TextPositioning const& position, TextStyle const& style);

private:
  bool m_ignoreInterfaceScale;
  bool m_captureKeyboard;
  bool m_captureMouse;
  Vec2I m_mousePosition;
  List<ClickEvent> m_clickEvents;
  List<KeyEvent> m_keyEvents;

  typedef tuple<RectF, Vec4B> RectOp;
  typedef tuple<String, Vec2F, float, Vec4B, bool> ImageOp;
  typedef tuple<String, RectF, RectF, Vec4B> ImageRectOp;
  typedef tuple<Drawable, Vec2F> DrawableOp;
  typedef tuple<String, float, Vec2D, RectF, Vec4B> TiledImageOp;
  typedef tuple<Vec2F, Vec2F, Vec4B, float> LineOp;
  typedef tuple<PolyF, Vec4B, float> PolyOp;
  typedef tuple<List<tuple<Vec2F, Vec2F, Vec2F>>, Vec4B> TrianglesOp;
  typedef tuple<String, TextPositioning, TextStyle> TextOp;
  // sb2: canvas:drawLayer(name)
  struct LayerOp {
    String name;
  };

  typedef MVariant<RectOp, ImageOp, ImageRectOp, DrawableOp, TiledImageOp, LineOp, PolyOp, TrianglesOp, TextOp, LayerOp> RenderOp;
  List<RenderOp> m_renderOps;

  // sb2: F14 retained layers. GPU state is kept per layer name and rebuilt
  // only when the store revision of the layer changes.
  struct LayerGpu {
    uint64_t revision = 0;
    // Texture and its rect in raster local px.
    List<pair<TexturePtr, RectI>> tiles;
    List<AssetPath> dotSprites;
    List<AssetPath> sprites;
    // Per label: box size and line height in interface px.
    List<Vec2F> labelSizes;
    float labelLineHeight = 0;
    bool labelsMeasured = false;
  };
  CanvasLayerStore m_layers;
  HashMap<String, LayerGpu> m_layerGpu;
  TextStyle m_layerTextStyle;
  int64_t m_layerDrawMicros = 0;
};

}
