#pragma once

// sb2: F14 retained canvas overlay layers (docs/galaxy-map.md section 5 in the
// SB2 mod repo). This module is pure CPU code: spec parsing and validation,
// limits, transform math and rasterisation into an Image. It has no renderer
// or GuiContext dependency so it can be unit tested in core_tests; the GPU
// side (textures, per frame quads) lives in CanvasWidget.

#include "StarJson.hpp"
#include "StarImage.hpp"
#include "StarOrderedMap.hpp"
#include "StarRect.hpp"
#include "StarMaybe.hpp"

#include <functional>

namespace Star {

STAR_EXCEPTION(CanvasLayerException, StarException);

// sb2: hard limits (docs/galaxy-map.md 5.4). Violations raise a
// CanvasLayerException naming the layer and the limit; nothing is clipped
// silently.
struct CanvasLayerLimits {
  static size_t const MaxLayers = 8;
  static size_t const MaxPalette = 64;
  static size_t const MaxCells = 512 * 512;
  static size_t const MaxBorders = 1024;
  static size_t const MaxRings = 256;
  static size_t const MaxLines = 512;
  static size_t const MaxDots = 256;
  static size_t const MaxSprites = 512;
  static size_t const MaxLabels = 64;
  static size_t const MaxLabelLines = 4;
  static size_t const MaxSpecBytes = 256 * 1024;
  static int const MaxRingRadius = 512;
  static int const MaxLineWidth = 4;
  static int const MaxBorderWidth = 4;
  // Texture tile side; rasters larger than this are drawn as several tiles.
  static unsigned const MaxTextureSide = 2048;
  // Total raster area cap (64 MiB RGBA). Beyond this the layer scale is too
  // large for the content and setLayer / setLayerTransform raise an error.
  static size_t const MaxRasterPixels = 4096 * 4096;
  // sb2: F14 hardening. Every layer unit -> px conversion is range checked:
  // a px value (relative to the layer anchor, see CanvasLayerSpec::anchor)
  // must lie strictly inside +-MaxPx, otherwise the call raises a
  // CanvasLayerException naming the layer, the item and the value instead of
  // overflowing int32. MaxPx leaves headroom so absolute + shift still fits.
  static int const MaxPx = 1 << 30;
  // Specs whose first position lies within +-AnchorFreeRange units keep the
  // anchor at (0, 0) (bit identical to the pre hardening behaviour); beyond it
  // the anchor is the first position rounded to whole units.
  static int const AnchorFreeRange = 1 << 16;
};

// sb2: Per layer transform. Layer units -> canvas px:
//   px = round((u - anchor) * scale) + round(offset - (origin - anchor) * scale)
// i.e. "origin" is the layer point that lands on canvas px "offset". The
// translation is rounded once per layer, so all items of a layer move together
// in whole interface px and the raster never has to be rebuilt on pan.
// "anchor" is fixed per spec (CanvasLayerSpec::anchor); positions and origin
// are doubles and the anchor is subtracted in double before any rounding, so
// galaxy scale coordinates (around 1e9) keep whole unit precision. Every
// conversion is range checked (CanvasLayerLimits::MaxPx) and throws
// CanvasLayerException instead of overflowing.
struct CanvasLayerTransform {
  Vec2D origin = Vec2D(0, 0);
  float scale = 1.0f;
  Vec2F offset = Vec2F(0, 0);

  // Missing keys keep the current values. Throws CanvasLayerException.
  static CanvasLayerTransform fromJson(Json const& json, String const& layerName);
  static CanvasLayerTransform fromJson(Json const& json, String const& layerName, CanvasLayerTransform const& base);

  // Whole px translation applied to the anchor relative raster grid.
  Vec2I shift(Vec2D const& anchor = Vec2D()) const;
  // Anchor relative (untranslated) px of a layer point at this scale.
  Vec2I absolutePx(Vec2D const& units, Vec2D const& anchor = Vec2D()) const;
  // Final canvas px of a layer point.
  Vec2I toCanvasPx(Vec2D const& units, Vec2D const& anchor = Vec2D()) const;
};

struct CanvasLayerSpec {
  enum class Z { Under, Over };

  struct Border {
    int a;          // cell value
    int b;          // neighbour value, 0 = empty / outside the grid, -1 = any other value
    uint8_t color;  // palette index
    int width;      // 1..MaxBorderWidth px
  };

  struct Cells {
    Vec2D origin;
    double size = 1.0;
    unsigned w = 0;
    unsigned h = 0;
    // Row major, row 0 is the lowest y (y up, like canvas coordinates).
    ByteArray data;
    // value -> checker colors (palette indices); value must be >= palette size
    Map<uint8_t, pair<uint8_t, uint8_t>> checkers;
    List<Border> borders;
  };

  struct Ring {
    Vec2D at;
    int r;              // interface px
    uint8_t color;
    Maybe<uint8_t> outline;
    Vec2I dash;         // {on, off} in pixels along the ring, {0,0} = solid
  };

  struct Line {
    Vec2D from;
    Vec2D to;
    uint8_t color;
    int width;
    Vec2I dash;
    float trim;         // interface px removed at both ends
  };

  struct Dot {
    size_t line;
    float t;
    float speed;        // fraction of the line per second
    String sprite;      // empty = flat square of `color`
    uint8_t color;
    int size;
  };

  struct Sprite {
    String image;
    Vec2D at;
    Vec2F offset;       // interface px, sprite is centred on at + offset
  };

  struct Label {
    Vec2D at;
    Vec2F offset;       // interface px, top-left of the box relative to at
    List<pair<String, uint8_t>> lines;
    Maybe<uint8_t> boxFill;
    Maybe<uint8_t> boxBorder;
  };

  Z z = Z::Under;
  List<Vec4B> palette;
  Maybe<Cells> cells;
  List<Ring> rings;
  List<Line> lines;
  List<Dot> dots;
  List<Sprite> sprites;
  List<Label> labels;
  unsigned fontSize = 8;
  String font;
  // sb2: F14 hardening. Reference point (layer units) subtracted from every
  // position before scaling; see CanvasLayerTransform and
  // CanvasLayerLimits::AnchorFreeRange. Derived from the spec, not set by
  // scripts.
  Vec2D anchor;

  // Throws CanvasLayerException with the layer name on any schema or limit
  // violation.
  static CanvasLayerSpec fromJson(Json const& json, String const& layerName);

  bool hasRaster() const;
};

struct CanvasLayerRaster {
  Image image;
  // Anchor relative px (see CanvasLayerTransform::absolutePx) of the image's
  // lower left pixel.
  Vec2I origin;
  float scale = 0.0f;
  int64_t micros = 0;
};

// Rasterises cells, borders, rings and lines at the given scale. Dots, sprites
// and labels are drawn per frame by the widget and are not part of the raster.
// Returns an empty image when the layer has nothing to rasterise. Throws
// CanvasLayerException when a position does not fit the px range at this scale.
CanvasLayerRaster rasterizeCanvasLayer(CanvasLayerSpec const& spec, float scale, String const& layerName);

// Primitive helpers (exposed for tests).
// Bresenham line, inclusive of both end points, in step order from a to b.
List<Vec2I> canvasLayerLinePixels(Vec2I a, Vec2I b);
// Midpoint circle of radius r around (0,0), each pixel once, ordered by angle
// starting at (r, 0) counter clockwise.
List<Vec2I> canvasLayerCirclePixels(int r);
// True if step i of a {on, off} dash pattern is drawn.
bool canvasLayerDashOn(size_t i, Vec2I const& dash);
// sb2: F14 hardening. Checks that the transform shift and every non raster
// item (sprites, labels) fit the px range; throws CanvasLayerException with
// the layer name, the item and the value. Raster items are checked by
// rasterizeCanvasLayer. checkItems = false checks the shift only (pan).
void canvasLayerCheckRange(CanvasLayerSpec const& spec, CanvasLayerTransform const& transform, String const& layerName, bool checkItems = true);

// sb2: Retained layer storage of one canvas (pure, no GPU state). The widget
// keeps textures keyed by layer name and revision.
class CanvasLayerStore {
public:
  struct Layer {
    CanvasLayerSpec spec;
    CanvasLayerTransform transform;
    bool visible = true;
    CanvasLayerRaster raster;
    uint64_t revision = 0;
    // Frame number in which the layer was placed into the immediate draw
    // list by drawLayer (see beginFrame / markInline).
    uint64_t inlineFrame = 0;
  };

  // Optional check run on every sprite / dot image path before a layer is
  // committed (the widget verifies the asset exists). Should throw on error.
  function<void(String const& image)> imageCheck;

  // Creates or replaces a layer. Keeps the transform and visibility of a
  // replaced layer. Throws CanvasLayerException.
  void setLayer(String const& name, Json const& spec);
  // Throws if the layer does not exist. Re-rasterises only if scale changed.
  void setTransform(String const& name, Json const& transform);
  void setVisible(String const& name, bool visible);
  bool removeLayer(String const& name);
  StringList names() const;

  Layer const* layer(String const& name) const;
  OrderedHashMap<String, Layer> const& layers() const;

  // sb2: drawLayer support (F14 follow-up). Throws CanvasLayerException
  // ("no such layer") for an unknown name; used when the script calls
  // canvas:drawLayer so the error points at the call.
  void requireLayer(String const& name) const;
  // Per render pass: beginFrame() starts a new frame, markInline() records a
  // layer that the immediate draw list draws itself (returns false for an
  // unknown name, e.g. removed after the drawLayer call). A layer marked in
  // the current frame is skipped at its z position (drawnAtZ), so it is drawn
  // exactly where drawLayer put it. No allocation.
  void beginFrame();
  bool markInline(String const& name);
  bool drawnAtZ(Layer const& layer, CanvasLayerSpec::Z z) const;

private:
  Layer& get(String const& name);

  OrderedHashMap<String, Layer> m_layers;
  uint64_t m_nextRevision = 1;
  uint64_t m_frame = 1;
};

}
