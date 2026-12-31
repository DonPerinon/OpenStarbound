#include "StarCanvasLayer.hpp"
#include "StarJsonExtra.hpp"
#include "StarEncode.hpp"
#include "StarLexicalCast.hpp"
#include "StarTime.hpp"

#include <cmath>
#include <cstring>
#include <algorithm>

namespace Star {

// sb2: F14 retained canvas layers, pure part. See StarCanvasLayer.hpp.

namespace {

[[noreturn]] void layerFail(String const& layer, String const& message) {
  throw CanvasLayerException(strf("canvas layer '{}': {}", layer, message));
}

void checkLimit(String const& layer, char const* what, size_t count, size_t limit) {
  if (count > limit)
    layerFail(layer, strf("{} count {} exceeds limit {}", what, count, limit));
}

// Lua turns an empty table into an empty Json object, accept it as an empty
// list.
JsonArray listOf(Json const& json, String const& layer, String const& what) {
  if (json.isNull())
    return {};
  if (json.isType(Json::Type::Object) && json.size() == 0)
    return {};
  if (!json.isType(Json::Type::Array))
    layerFail(layer, strf("'{}' must be an array", what));
  return json.toArray();
}

double number(Json const& json, String const& layer, String const& what) {
  if (!json.isType(Json::Type::Int) && !json.isType(Json::Type::Float))
    layerFail(layer, strf("'{}' must be a number", what));
  double d = json.toDouble();
  if (!std::isfinite(d))
    layerFail(layer, strf("'{}' must be finite", what));
  return d;
}

int integer(Json const& json, String const& layer, String const& what, int minValue, int maxValue) {
  double d = number(json, layer, what);
  if (d != std::floor(d) || d < minValue || d > maxValue)
    layerFail(layer, strf("'{}' must be an integer in {}..{} (got {})", what, minValue, maxValue, d));
  return (int)d;
}

Vec2F vec2(Json const& json, String const& layer, String const& what) {
  auto list = listOf(json, layer, what);
  if (list.size() != 2)
    layerFail(layer, strf("'{}' must be [x, y]", what));
  return Vec2F((float)number(list[0], layer, what), (float)number(list[1], layer, what));
}

Vec2F optVec2(Json const& json, String const& layer, String const& what, Vec2F def = {}) {
  if (json.isNull())
    return def;
  return vec2(json, layer, what);
}

// sb2: F14 hardening. Layer unit positions are kept in double so galaxy scale
// coordinates (around 1e9) keep whole unit precision (float32 has a 64 unit
// step there).
Vec2D vec2d(Json const& json, String const& layer, String const& what) {
  auto list = listOf(json, layer, what);
  if (list.size() != 2)
    layerFail(layer, strf("'{}' must be [x, y]", what));
  return Vec2D(number(list[0], layer, what), number(list[1], layer, what));
}

Vec2D optVec2d(Json const& json, String const& layer, String const& what, Vec2D def = {}) {
  if (json.isNull())
    return def;
  return vec2d(json, layer, what);
}

uint8_t paletteIndex(Json const& json, size_t paletteSize, String const& layer, String const& what) {
  if (paletteSize == 0)
    layerFail(layer, strf("'{}' needs a palette", what));
  return (uint8_t)integer(json, layer, what, 0, (int)paletteSize - 1);
}

Vec2I dashOf(Json const& json, String const& layer, String const& what) {
  if (json.isNull())
    return {0, 0};
  auto list = listOf(json, layer, what);
  if (list.size() != 2)
    layerFail(layer, strf("'{}' must be [on, off]", what));
  Vec2I dash(integer(list[0], layer, what, 0, 256), integer(list[1], layer, what, 0, 256));
  if (dash[0] == 0 && dash[1] != 0)
    layerFail(layer, strf("'{}' needs on > 0", what));
  return dash;
}

// sb2: F14 hardening. Every float -> int px conversion goes through here.
// Out of range (or non finite) values raise instead of overflowing int32
// (undefined behaviour that used to collapse every cell to zero width).
int roundPx(double v, String const* layer, char const* what) {
  double r = std::floor(v + 0.5);
  if (!(r > -(double)CanvasLayerLimits::MaxPx && r < (double)CanvasLayerLimits::MaxPx)) {
    String message = strf("{} maps to px {:.0f}, outside the supported range +-{} (2^30); "
        "send positions relative to an anchor near the view or lower the scale", what, v, CanvasLayerLimits::MaxPx);
    if (layer)
      layerFail(*layer, message);
    throw CanvasLayerException(strf("canvas layer: {}", message));
  }
  return (int)r;
}

int roundPx(double v, String const& layer, char const* what) {
  return roundPx(v, &layer, what);
}

Vec2I roundPx(Vec2D const& v, Vec2D const& anchor, double scale, String const* layer, char const* what) {
  return Vec2I(roundPx((v[0] - anchor[0]) * scale, layer, what), roundPx((v[1] - anchor[1]) * scale, layer, what));
}

Vec2I shiftPx(CanvasLayerTransform const& t, Vec2D const& anchor, String const* layer) {
  double s = t.scale;
  return Vec2I(roundPx((double)t.offset[0] - (t.origin[0] - anchor[0]) * s, layer, "transform.origin"),
      roundPx((double)t.offset[1] - (t.origin[1] - anchor[1]) * s, layer, "transform.origin"));
}

int sgn(int v) {
  return (v > 0) - (v < 0);
}

// Writes into the raster with absolute px coordinates, clipping silently at
// the raster edge (the raster bounds already contain every item, so this only
// guards against rounding at the boundary).
struct Plotter {
  Image& image;
  Vec2I origin;
  unsigned w;
  unsigned h;

  void plot(int x, int y, Vec4B const& c) const {
    int lx = x - origin[0];
    int ly = y - origin[1];
    if (lx < 0 || ly < 0 || (unsigned)lx >= w || (unsigned)ly >= h)
      return;
    image.set32((unsigned)lx, (unsigned)ly, c);
  }

  void fill(int x0, int y0, int x1, int y1, Vec4B const& c) const {
    int lx0 = max(x0 - origin[0], 0), ly0 = max(y0 - origin[1], 0);
    int lx1 = min(x1 - origin[0], (int)w), ly1 = min(y1 - origin[1], (int)h);
    if (lx0 >= lx1)
      return;
    uint32_t packed;
    std::memcpy(&packed, c.ptr(), 4);
    uint32_t* base = (uint32_t*)image.data();
    for (int y = ly0; y < ly1; ++y) {
      uint32_t* row = base + (size_t)y * w;
      std::fill(row + lx0, row + lx1, packed);
    }
  }

  // 1 px checkerboard on absolute px parity, so it is stable under panning.
  void checker(int x0, int y0, int x1, int y1, Vec4B const& a, Vec4B const& b) const {
    int lx0 = max(x0 - origin[0], 0), ly0 = max(y0 - origin[1], 0);
    int lx1 = min(x1 - origin[0], (int)w), ly1 = min(y1 - origin[1], (int)h);
    uint32_t pa, pb;
    std::memcpy(&pa, a.ptr(), 4);
    std::memcpy(&pb, b.ptr(), 4);
    uint32_t* base = (uint32_t*)image.data();
    for (int y = ly0; y < ly1; ++y) {
      uint32_t* row = base + (size_t)y * w;
      for (int x = lx0; x < lx1; ++x)
        row[x] = (((x + origin[0]) + (y + origin[1])) & 1) ? pb : pa;
    }
  }
};

}

CanvasLayerTransform CanvasLayerTransform::fromJson(Json const& json, String const& layerName) {
  return fromJson(json, layerName, CanvasLayerTransform());
}

CanvasLayerTransform CanvasLayerTransform::fromJson(Json const& json, String const& layerName, CanvasLayerTransform const& base) {
  if (!json.isType(Json::Type::Object))
    layerFail(layerName, "transform must be a table { origin = {x, y}, scale = n, offset = {x, y} }");
  CanvasLayerTransform t = base;
  t.origin = optVec2d(json.get("origin", {}), layerName, "transform.origin", base.origin);
  t.offset = optVec2(json.get("offset", {}), layerName, "transform.offset", base.offset);
  if (json.contains("scale")) {
    double scale = number(json.get("scale"), layerName, "transform.scale");
    if (scale <= 0.0 || scale > 4096.0)
      layerFail(layerName, strf("transform.scale {} must be in (0, 4096]", scale));
    t.scale = (float)scale;
  }
  return t;
}

Vec2I CanvasLayerTransform::shift(Vec2D const& anchor) const {
  return shiftPx(*this, anchor, nullptr);
}

Vec2I CanvasLayerTransform::absolutePx(Vec2D const& units, Vec2D const& anchor) const {
  return roundPx(units, anchor, scale, nullptr, "position");
}

Vec2I CanvasLayerTransform::toCanvasPx(Vec2D const& units, Vec2D const& anchor) const {
  return absolutePx(units, anchor) + shift(anchor);
}

CanvasLayerSpec CanvasLayerSpec::fromJson(Json const& json, String const& name) {
  if (!json.isType(Json::Type::Object))
    layerFail(name, "spec must be a table");

  auto version = json.get("v", {});
  if (version.isNull() || number(version, name, "v") != 1)
    layerFail(name, "spec needs schema version v = 1");

  CanvasLayerSpec spec;

  String z = json.getString("z", "under");
  if (z == "under")
    spec.z = Z::Under;
  else if (z == "over")
    spec.z = Z::Over;
  else
    layerFail(name, strf("z must be \"under\" or \"over\" (got \"{}\")", z));

  auto palette = listOf(json.get("palette", {}), name, "palette");
  checkLimit(name, "palette", palette.size(), CanvasLayerLimits::MaxPalette);
  for (size_t i = 0; i < palette.size(); ++i) {
    try {
      spec.palette.append(jsonToColor(palette[i]).toRgba());
    } catch (StarException const& e) {
      layerFail(name, strf("palette[{}] is not a color: {}", i, e.what()));
    }
  }
  size_t const paletteSize = spec.palette.size();

  if (json.contains("fontSize"))
    spec.fontSize = (unsigned)integer(json.get("fontSize"), name, "fontSize", 1, 64);
  spec.font = json.getString("font", "");

  if (auto cellsJson = json.get("cells", {})) {
    if (!cellsJson.isType(Json::Type::Object))
      layerFail(name, "cells must be a table");
    Cells cells;
    cells.origin = optVec2d(cellsJson.get("origin", {}), name, "cells.origin");
    double size = number(cellsJson.get("size", 1), name, "cells.size");
    if (size <= 0.0)
      layerFail(name, strf("cells.size {} must be > 0", size));
    cells.size = size;
    cells.w = (unsigned)integer(cellsJson.get("w", {}), name, "cells.w", 1, (int)CanvasLayerLimits::MaxCells);
    cells.h = (unsigned)integer(cellsJson.get("h", {}), name, "cells.h", 1, (int)CanvasLayerLimits::MaxCells);
    checkLimit(name, "cells (w*h)", (size_t)cells.w * cells.h, CanvasLayerLimits::MaxCells);

    auto data = cellsJson.get("data", {});
    if (data.isType(Json::Type::String)) {
      cells.data = base64Decode(data.toString());
    } else {
      auto bytes = listOf(data, name, "cells.data");
      cells.data.resize(bytes.size());
      for (size_t i = 0; i < bytes.size(); ++i)
        cells.data[i] = (char)integer(bytes[i], name, "cells.data[]", 0, 255);
    }
    if (cells.data.size() != (size_t)cells.w * cells.h)
      layerFail(name, strf("cells.data has {} bytes, expected w*h = {}", cells.data.size(), (size_t)cells.w * cells.h));

    // Patterns: object keyed by value ("255"), or a Lua array where position
    // k (1-based) is value k.
    auto addPattern = [&](int value, Json const& pattern) {
      if (pattern.isNull())
        return;
      if (value < (int)paletteSize || value > 255)
        layerFail(name, strf("pattern value {} must be in {}..255 (above the palette)", value, paletteSize));
      if (!pattern.isType(Json::Type::Object) || !pattern.contains("checker"))
        layerFail(name, strf("pattern {} must be { checker = {a, b} }", value));
      auto checker = listOf(pattern.get("checker"), name, "checker");
      if (checker.size() != 2)
        layerFail(name, strf("pattern {} checker must be [a, b]", value));
      cells.checkers[(uint8_t)value] = {paletteIndex(checker[0], paletteSize, name, "checker"), paletteIndex(checker[1], paletteSize, name, "checker")};
    };
    auto patterns = cellsJson.get("patterns", {});
    if (patterns.isType(Json::Type::Object)) {
      for (auto const& p : patterns.iterateObject()) {
        int value;
        try {
          value = lexicalCast<int>(p.first);
        } catch (BadLexicalCast const&) {
          layerFail(name, strf("pattern key '{}' is not a number", p.first));
        }
        addPattern(value, p.second);
      }
    } else if (!patterns.isNull()) {
      auto list = listOf(patterns, name, "cells.patterns");
      for (size_t i = 0; i < list.size(); ++i)
        addPattern((int)i + 1, list[i]);
    }

    for (size_t i = 0; i < cells.data.size(); ++i) {
      uint8_t v = (uint8_t)cells.data[i];
      if (v != 0 && v >= paletteSize && !cells.checkers.contains(v))
        layerFail(name, strf("cell ({}, {}) value {} has no palette color or pattern", i % cells.w, i / cells.w, v));
    }

    auto borders = listOf(cellsJson.get("borders", {}), name, "cells.borders");
    checkLimit(name, "borders", borders.size(), CanvasLayerLimits::MaxBorders);
    for (auto const& b : borders) {
      if (!b.isType(Json::Type::Object))
        layerFail(name, "border must be { a, b, color, width }");
      Border border;
      border.a = integer(b.get("a", {}), name, "border.a", 1, 255);
      auto bj = b.get("b", {});
      if (bj.isNull())
        border.b = 0;
      else if (bj.isType(Json::Type::String) && bj.toString() == "*")
        border.b = -1;
      else
        border.b = integer(bj, name, "border.b", 0, 255);
      if (border.b == border.a)
        layerFail(name, strf("border a and b are both {}", border.a));
      border.color = paletteIndex(b.get("color", {}), paletteSize, name, "border.color");
      border.width = integer(b.get("width", 1), name, "border.width", 1, CanvasLayerLimits::MaxBorderWidth);
      cells.borders.append(border);
    }
    spec.cells = std::move(cells);
  }

  auto rings = listOf(json.get("rings", {}), name, "rings");
  checkLimit(name, "rings", rings.size(), CanvasLayerLimits::MaxRings);
  for (auto const& r : rings) {
    Ring ring;
    ring.at = vec2d(r.get("at", {}), name, "ring.at");
    ring.r = integer(r.get("r", {}), name, "ring.r", 0, CanvasLayerLimits::MaxRingRadius);
    ring.color = paletteIndex(r.get("color", {}), paletteSize, name, "ring.color");
    if (auto o = r.get("outline", {}))
      ring.outline = paletteIndex(o, paletteSize, name, "ring.outline");
    ring.dash = dashOf(r.get("dash", {}), name, "ring.dash");
    spec.rings.append(ring);
  }

  auto lines = listOf(json.get("lines", {}), name, "lines");
  checkLimit(name, "lines", lines.size(), CanvasLayerLimits::MaxLines);
  for (auto const& l : lines) {
    Line line;
    line.from = vec2d(l.get("from", {}), name, "line.from");
    line.to = vec2d(l.get("to", {}), name, "line.to");
    line.color = paletteIndex(l.get("color", {}), paletteSize, name, "line.color");
    line.width = integer(l.get("width", 1), name, "line.width", 1, CanvasLayerLimits::MaxLineWidth);
    line.dash = dashOf(l.get("dash", {}), name, "line.dash");
    line.trim = (float)number(l.get("trim", 0), name, "line.trim");
    if (line.trim < 0)
      layerFail(name, "line.trim must be >= 0");
    spec.lines.append(line);
  }

  auto dots = listOf(json.get("dots", {}), name, "dots");
  checkLimit(name, "dots", dots.size(), CanvasLayerLimits::MaxDots);
  for (auto const& d : dots) {
    Dot dot;
    if (spec.lines.empty())
      layerFail(name, "dots need lines");
    // Lua style 0-based index as in the design doc ("line": 0 = first line).
    dot.line = (size_t)integer(d.get("line", {}), name, "dot.line", 0, (int)spec.lines.size() - 1);
    dot.t = (float)number(d.get("t", 0), name, "dot.t");
    dot.speed = (float)number(d.get("speed", 0), name, "dot.speed");
    dot.sprite = d.getString("sprite", "");
    dot.size = integer(d.get("size", 3), name, "dot.size", 1, 16);
    if (dot.sprite.empty()) {
      dot.color = paletteIndex(d.get("color", {}), paletteSize, name, "dot.color");
    } else {
      dot.color = 0;
    }
    spec.dots.append(dot);
  }

  auto sprites = listOf(json.get("sprites", {}), name, "sprites");
  checkLimit(name, "sprites", sprites.size(), CanvasLayerLimits::MaxSprites);
  for (auto const& s : sprites) {
    Sprite sprite;
    if (!s.get("image", {}).isType(Json::Type::String))
      layerFail(name, "sprite.image must be an asset path");
    sprite.image = s.getString("image");
    sprite.at = vec2d(s.get("at", {}), name, "sprite.at");
    sprite.offset = optVec2(s.get("offset", {}), name, "sprite.offset");
    spec.sprites.append(std::move(sprite));
  }

  auto labels = listOf(json.get("labels", {}), name, "labels");
  checkLimit(name, "labels", labels.size(), CanvasLayerLimits::MaxLabels);
  for (auto const& l : labels) {
    Label label;
    label.at = vec2d(l.get("at", {}), name, "label.at");
    label.offset = optVec2(l.get("offset", {}), name, "label.offset");
    auto labelLines = listOf(l.get("lines", {}), name, "label.lines");
    if (labelLines.empty())
      layerFail(name, "label needs at least one line");
    checkLimit(name, "label lines", labelLines.size(), CanvasLayerLimits::MaxLabelLines);
    for (auto const& ll : labelLines) {
      auto pair = listOf(ll, name, "label line");
      if (pair.size() != 2 || !pair[0].isType(Json::Type::String))
        layerFail(name, "label line must be [text, colorIndex]");
      label.lines.append({pair[0].toString(), paletteIndex(pair[1], paletteSize, name, "label line color")});
    }
    if (auto box = l.get("box", {})) {
      auto list = listOf(box, name, "label.box");
      if (list.empty() || list.size() > 2)
        layerFail(name, "label.box must be [fill, border]");
      label.boxFill = paletteIndex(list[0], paletteSize, name, "label.box");
      if (list.size() == 2)
        label.boxBorder = paletteIndex(list[1], paletteSize, name, "label.box");
    }
    spec.labels.append(std::move(label));
  }

  // sb2: F14 hardening. Anchor = first position of the spec, so a layer drawn
  // in galaxy coordinates rasterises relative to its own content instead of
  // relative to (0, 0). Small coordinates keep (0, 0) so existing layers
  // render bit identically.
  Maybe<Vec2D> first;
  if (spec.cells)
    first = spec.cells->origin;
  else if (!spec.rings.empty())
    first = spec.rings[0].at;
  else if (!spec.lines.empty())
    first = spec.lines[0].from;
  else if (!spec.sprites.empty())
    first = spec.sprites[0].at;
  else if (!spec.labels.empty())
    first = spec.labels[0].at;
  if (first) {
    double const freeRange = CanvasLayerLimits::AnchorFreeRange;
    if (std::abs((*first)[0]) > freeRange || std::abs((*first)[1]) > freeRange)
      spec.anchor = Vec2D(std::floor((*first)[0]), std::floor((*first)[1]));
  }

  return spec;
}

bool CanvasLayerSpec::hasRaster() const {
  return cells || !rings.empty() || !lines.empty();
}

List<Vec2I> canvasLayerLinePixels(Vec2I a, Vec2I b) {
  List<Vec2I> pixels;
  int dx = std::abs(b[0] - a[0]), sx = a[0] < b[0] ? 1 : -1;
  int dy = -std::abs(b[1] - a[1]), sy = a[1] < b[1] ? 1 : -1;
  int err = dx + dy;
  pixels.reserve(max(dx, -dy) + 1);
  while (true) {
    pixels.append(a);
    if (a == b)
      break;
    int e2 = 2 * err;
    if (e2 >= dy) {
      err += dy;
      a[0] += sx;
    }
    if (e2 <= dx) {
      err += dx;
      a[1] += sy;
    }
  }
  return pixels;
}

List<Vec2I> canvasLayerCirclePixels(int r) {
  if (r <= 0)
    return {Vec2I(0, 0)};

  // First octant from (r, 0) towards the diagonal (midpoint algorithm).
  List<Vec2I> octant;
  int x = r, y = 0, err = 1 - r;
  while (x >= y) {
    octant.append(Vec2I(x, y));
    ++y;
    if (err < 0) {
      err += 2 * y + 1;
    } else {
      --x;
      err += 2 * (y - x) + 1;
    }
  }

  List<Vec2I> pixels;
  auto push = [&](Vec2I p) {
    if (pixels.empty() || pixels.last() != p)
      pixels.append(p);
  };
  size_t n = octant.size();
  for (int o = 0; o < 8; ++o) {
    for (size_t k = 0; k < n; ++k) {
      // Odd octants run backwards so the sweep is monotonic in angle.
      Vec2I p = octant[(o % 2 == 0) ? k : n - 1 - k];
      int px = p[0], py = p[1];
      switch (o) {
        case 0: push({px, py}); break;
        case 1: push({py, px}); break;
        case 2: push({-py, px}); break;
        case 3: push({-px, py}); break;
        case 4: push({-px, -py}); break;
        case 5: push({-py, -px}); break;
        case 6: push({py, -px}); break;
        case 7: push({px, -py}); break;
      }
    }
  }
  if (pixels.size() > 1 && pixels.last() == pixels.first())
    pixels.removeLast();
  return pixels;
}

bool canvasLayerDashOn(size_t i, Vec2I const& dash) {
  if (dash[0] <= 0 || dash[1] <= 0)
    return true;
  return (i % (size_t)(dash[0] + dash[1])) < (size_t)dash[0];
}

void canvasLayerCheckRange(CanvasLayerSpec const& spec, CanvasLayerTransform const& transform, String const& name, bool checkItems) {
  Vec2D const anchor = spec.anchor;
  shiftPx(transform, anchor, &name);
  if (!checkItems)
    return;
  double const s = transform.scale;
  for (auto const& sprite : spec.sprites)
    roundPx(sprite.at, anchor, s, &name, "sprite.at");
  for (auto const& label : spec.labels)
    roundPx(label.at, anchor, s, &name, "label.at");
  // Dots run along lines; the line end points bound them.
  for (auto const& line : spec.lines) {
    roundPx(line.from, anchor, s, &name, "line.from");
    roundPx(line.to, anchor, s, &name, "line.to");
  }
}

CanvasLayerRaster rasterizeCanvasLayer(CanvasLayerSpec const& spec, float scale, String const& name) {
  if (!(scale > 0.0f) || !std::isfinite(scale))
    layerFail(name, strf("raster scale {} must be > 0", scale));

  int64_t start = Time::monotonicMicroseconds();
  CanvasLayerRaster raster;
  raster.scale = scale;
  double s = scale;
  Vec2D const anchor = spec.anchor;

  // Column / row px edges of the cell grid (anchor relative, the anchor is
  // subtracted in double before scaling).
  List<int> xs, ys;
  if (spec.cells) {
    auto const& c = *spec.cells;
    xs.resize(c.w + 1);
    ys.resize(c.h + 1);
    double const ox = c.origin[0] - anchor[0], oy = c.origin[1] - anchor[1];
    for (unsigned i = 0; i <= c.w; ++i)
      xs[i] = roundPx((ox + (double)i * c.size) * s, name, "cells");
    for (unsigned j = 0; j <= c.h; ++j)
      ys[j] = roundPx((oy + (double)j * c.size) * s, name, "cells");
  }

  struct LinePx {
    Vec2I a, b;
    bool visible;
  };
  List<LinePx> linePx;
  for (auto const& line : spec.lines) {
    double ax = (line.from[0] - anchor[0]) * s, ay = (line.from[1] - anchor[1]) * s;
    double bx = (line.to[0] - anchor[0]) * s, by = (line.to[1] - anchor[1]) * s;
    double dx = bx - ax, dy = by - ay;
    double len = std::sqrt(dx * dx + dy * dy);
    bool visible = true;
    if (line.trim > 0) {
      if (len <= 2.0 * line.trim) {
        visible = false;
      } else {
        double ux = dx / len, uy = dy / len;
        ax += ux * line.trim;
        ay += uy * line.trim;
        bx -= ux * line.trim;
        by -= uy * line.trim;
      }
    }
    linePx.append({Vec2I(roundPx(ax, name, "line"), roundPx(ay, name, "line")), Vec2I(roundPx(bx, name, "line"), roundPx(by, name, "line")), visible});
  }

  // Bounds in absolute px, max exclusive.
  Maybe<RectI> bounds;
  auto addBounds = [&](RectI const& r) {
    bounds = bounds ? bounds->combined(r) : r;
  };
  if (spec.cells)
    addBounds(RectI(xs.first(), ys.first(), xs.last(), ys.last()));
  for (auto const& ring : spec.rings) {
    Vec2I c = roundPx(ring.at, anchor, s, &name, "ring.at");
    int rr = ring.r + 1;
    addBounds(RectI(c[0] - rr, c[1] - rr, c[0] + rr + 1, c[1] + rr + 1));
  }
  for (size_t i = 0; i < spec.lines.size(); ++i) {
    if (!linePx[i].visible)
      continue;
    auto const& lp = linePx[i];
    int w = spec.lines[i].width;
    addBounds(RectI(min(lp.a[0], lp.b[0]), min(lp.a[1], lp.b[1]), max(lp.a[0], lp.b[0]) + w, max(lp.a[1], lp.b[1]) + w));
  }

  if (!bounds || bounds->width() <= 0 || bounds->height() <= 0) {
    raster.micros = Time::monotonicMicroseconds() - start;
    return raster;
  }

  size_t pixelCount = (size_t)bounds->width() * (size_t)bounds->height();
  if (pixelCount > CanvasLayerLimits::MaxRasterPixels)
    layerFail(name, strf("raster {}x{} px at scale {} exceeds limit {} px; lower the scale or split the layer",
        bounds->width(), bounds->height(), scale, CanvasLayerLimits::MaxRasterPixels));

  raster.origin = bounds->min();
  raster.image.reset((unsigned)bounds->width(), (unsigned)bounds->height(), PixelFormat::RGBA32);
  std::memset(raster.image.data(), 0, pixelCount * 4);
  Plotter plot{raster.image, raster.origin, raster.image.width(), raster.image.height()};
  auto const& pal = spec.palette;

  if (spec.cells) {
    auto const& c = *spec.cells;
    auto cellAt = [&](int i, int j) -> uint8_t {
      if (i < 0 || j < 0 || i >= (int)c.w || j >= (int)c.h)
        return 0;
      return (uint8_t)c.data[(size_t)j * c.w + (size_t)i];
    };

    // Fill.
    for (unsigned j = 0; j < c.h; ++j) {
      for (unsigned i = 0; i < c.w; ++i) {
        uint8_t v = cellAt(i, j);
        if (v == 0)
          continue;
        if (v < pal.size())
          plot.fill(xs[i], ys[j], xs[i + 1], ys[j + 1], pal[v]);
        else if (auto checker = c.checkers.ptr(v))
          plot.checker(xs[i], ys[j], xs[i + 1], ys[j + 1], pal[checker->first], pal[checker->second]);
      }
    }

    // Border table [cell value][neighbour value] -> (color, thickness inside
    // this cell). Priority: exact (a, b) > reversed (b, a) > wildcard (a, *);
    // within a class the earlier rule wins. A border of width w towards an
    // empty neighbour lies fully inside the cell; between two cells the cell
    // matching "a" takes ceil(w/2) px and the other floor(w/2), so the line
    // is centred on the shared edge.
    if (!c.borders.empty()) {
      struct Edge {
        uint8_t color = 0;
        uint8_t thick = 0;
      };
      List<Edge> table;
      table.resize(256 * 256);
      auto set = [&](int v, int n, uint8_t color, int thick) {
        table[(size_t)v * 256 + (size_t)n] = Edge{color, (uint8_t)thick};
      };
      for (size_t k = c.borders.size(); k-- > 0;) {
        auto const& b = c.borders[k];
        if (b.b != -1)
          continue;
        for (int n = 0; n < 256; ++n) {
          if (n != b.a)
            set(b.a, n, b.color, n == 0 ? b.width : (b.width + 1) / 2);
        }
      }
      for (size_t k = c.borders.size(); k-- > 0;) {
        auto const& b = c.borders[k];
        if (b.b > 0)
          set(b.b, b.a, b.color, b.width / 2);
      }
      for (size_t k = c.borders.size(); k-- > 0;) {
        auto const& b = c.borders[k];
        if (b.b >= 0)
          set(b.a, b.b, b.color, b.b == 0 ? b.width : (b.width + 1) / 2);
      }

      for (unsigned j = 0; j < c.h; ++j) {
        for (unsigned i = 0; i < c.w; ++i) {
          uint8_t v = cellAt(i, j);
          if (v == 0)
            continue;
          int x0 = xs[i], x1 = xs[i + 1], y0 = ys[j], y1 = ys[j + 1];
          // left, right, bottom, top
          Edge const* edges[4] = {
            &table[(size_t)v * 256 + cellAt((int)i - 1, j)],
            &table[(size_t)v * 256 + cellAt((int)i + 1, j)],
            &table[(size_t)v * 256 + cellAt(i, (int)j - 1)],
            &table[(size_t)v * 256 + cellAt(i, (int)j + 1)]
          };
          uint8_t neighbours[4] = {cellAt((int)i - 1, j), cellAt((int)i + 1, j), cellAt(i, (int)j - 1), cellAt(i, (int)j + 1)};
          for (int e = 0; e < 4; ++e) {
            if (neighbours[e] == v || edges[e]->thick == 0)
              continue;
            int t = edges[e]->thick;
            Vec4B col = pal[edges[e]->color];
            switch (e) {
              case 0: plot.fill(x0, y0, min(x0 + t, x1), y1, col); break;
              case 1: plot.fill(max(x1 - t, x0), y0, x1, y1, col); break;
              case 2: plot.fill(x0, y0, x1, min(y0 + t, y1), col); break;
              case 3: plot.fill(x0, max(y1 - t, y0), x1, y1, col); break;
            }
          }
        }
      }
    }
  }

  for (auto const& ring : spec.rings) {
    Vec2I c = roundPx(ring.at, anchor, s, &name, "ring.at");
    auto pixels = canvasLayerCirclePixels(ring.r);
    if (ring.outline && ring.r > 0) {
      Vec4B oc = pal[*ring.outline];
      for (size_t i = 0; i < pixels.size(); ++i) {
        if (!canvasLayerDashOn(i, ring.dash))
          continue;
        Vec2I p = pixels[i];
        Vec2I out = std::abs(p[0]) >= std::abs(p[1]) ? Vec2I(p[0] + sgn(p[0]), p[1]) : Vec2I(p[0], p[1] + sgn(p[1]));
        plot.plot(c[0] + out[0], c[1] + out[1], oc);
      }
    }
    Vec4B rc = pal[ring.color];
    for (size_t i = 0; i < pixels.size(); ++i) {
      if (canvasLayerDashOn(i, ring.dash))
        plot.plot(c[0] + pixels[i][0], c[1] + pixels[i][1], rc);
    }
  }

  for (size_t li = 0; li < spec.lines.size(); ++li) {
    auto const& lp = linePx[li];
    if (!lp.visible)
      continue;
    auto const& line = spec.lines[li];
    Vec4B lc = pal[line.color];
    bool xMajor = std::abs(lp.b[0] - lp.a[0]) >= std::abs(lp.b[1] - lp.a[1]);
    auto pixels = canvasLayerLinePixels(lp.a, lp.b);
    for (size_t i = 0; i < pixels.size(); ++i) {
      if (!canvasLayerDashOn(i, line.dash))
        continue;
      for (int k = 0; k < line.width; ++k)
        plot.plot(pixels[i][0] + (xMajor ? 0 : k), pixels[i][1] + (xMajor ? k : 0), lc);
    }
  }

  raster.micros = Time::monotonicMicroseconds() - start;
  return raster;
}

void CanvasLayerStore::setLayer(String const& name, Json const& specJson) {
  if (name.empty())
    layerFail(name, "layer name must not be empty");
  if (!m_layers.contains(name) && m_layers.size() >= CanvasLayerLimits::MaxLayers)
    layerFail(name, strf("layer count limit {} reached (existing: {})", CanvasLayerLimits::MaxLayers, names().join(", ")));

  size_t specBytes = specJson.repr().size();
  if (specBytes > CanvasLayerLimits::MaxSpecBytes)
    layerFail(name, strf("spec size {} bytes exceeds limit {}", specBytes, CanvasLayerLimits::MaxSpecBytes));

  Layer layer;
  if (auto existing = m_layers.ptr(name)) {
    layer.transform = existing->transform;
    layer.visible = existing->visible;
  }
  layer.spec = CanvasLayerSpec::fromJson(specJson, name);
  if (imageCheck) {
    auto check = [&](String const& image) {
      try {
        imageCheck(image);
      } catch (std::exception const& e) {
        layerFail(name, strf("image '{}' cannot be loaded: {}", image, e.what()));
      }
    };
    for (auto const& dot : layer.spec.dots) {
      if (!dot.sprite.empty())
        check(dot.sprite);
    }
    for (auto const& sprite : layer.spec.sprites)
      check(sprite.image);
  }
  // sb2: optional initial transform inside the spec, so the first raster is
  // made at the right scale (saves one raster compared to setLayer followed
  // by setLayerTransform).
  if (auto t = specJson.get("transform", {}))
    layer.transform = CanvasLayerTransform::fromJson(t, name, layer.transform);
  if (layer.spec.hasRaster())
    layer.raster = rasterizeCanvasLayer(layer.spec, layer.transform.scale, name);
  canvasLayerCheckRange(layer.spec, layer.transform, name);
  layer.revision = m_nextRevision++;
  // Commit only after everything succeeded.
  m_layers[name] = std::move(layer);
}

void CanvasLayerStore::setTransform(String const& name, Json const& transformJson) {
  Layer& layer = get(name);
  auto transform = CanvasLayerTransform::fromJson(transformJson, name, layer.transform);
  bool const scaleChanged = transform.scale != layer.transform.scale;
  // Check before anything is committed: a failing transform leaves the layer
  // as it was.
  canvasLayerCheckRange(layer.spec, transform, name, scaleChanged);
  if (scaleChanged && layer.spec.hasRaster()) {
    auto raster = rasterizeCanvasLayer(layer.spec, transform.scale, name);
    layer.raster = std::move(raster);
    layer.revision = m_nextRevision++;
  }
  layer.transform = transform;
}

void CanvasLayerStore::setVisible(String const& name, bool visible) {
  get(name).visible = visible;
}

bool CanvasLayerStore::removeLayer(String const& name) {
  return m_layers.remove(name);
}

StringList CanvasLayerStore::names() const {
  StringList result;
  for (auto const& p : m_layers)
    result.append(p.first);
  return result;
}

CanvasLayerStore::Layer const* CanvasLayerStore::layer(String const& name) const {
  return m_layers.ptr(name);
}

OrderedHashMap<String, CanvasLayerStore::Layer> const& CanvasLayerStore::layers() const {
  return m_layers;
}

void CanvasLayerStore::requireLayer(String const& name) const {
  if (!m_layers.contains(name))
    layerFail(name, "no such layer");
}

void CanvasLayerStore::beginFrame() {
  ++m_frame;
}

bool CanvasLayerStore::markInline(String const& name) {
  if (auto layer = m_layers.ptr(name)) {
    layer->inlineFrame = m_frame;
    return true;
  }
  return false;
}

bool CanvasLayerStore::drawnAtZ(Layer const& layer, CanvasLayerSpec::Z z) const {
  return layer.visible && layer.spec.z == z && layer.inlineFrame != m_frame;
}

CanvasLayerStore::Layer& CanvasLayerStore::get(String const& name) {
  if (auto layer = m_layers.ptr(name))
    return *layer;
  layerFail(name, "no such layer");
}

}
