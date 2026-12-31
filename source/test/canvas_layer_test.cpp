// sb2: F14 retained canvas layers, pure part (StarCanvasLayer).
#include "StarCanvasLayer.hpp"
#include "StarEncode.hpp"
#include "StarTime.hpp"
#include "StarSet.hpp"
#include "StarJsonExtra.hpp"

#include <iostream>
#include <limits>

#include "gtest/gtest.h"

using namespace Star;

namespace {

Json basicSpec() {
  return JsonObject{
    {"v", 1},
    {"palette", JsonArray{JsonArray{0, 0, 0, 0}, JsonArray{10, 20, 30, 255}, JsonArray{200, 0, 0, 255}, JsonArray{0, 200, 0, 255}, JsonArray{1, 2, 3, 255}}}
  };
}

Json withKey(Json spec, String const& key, Json value) {
  return spec.set(key, std::move(value));
}

Vec4B px(CanvasLayerRaster const& r, int absX, int absY) {
  return r.image.get32((unsigned)(absX - r.origin[0]), (unsigned)(absY - r.origin[1]));
}

String errorOf(std::function<void()> f) {
  try {
    f();
  } catch (CanvasLayerException const& e) {
    return e.what();
  }
  return "";
}

Json cellsJson(unsigned w, unsigned h, ByteArray const& data, float size = 1.0f) {
  return JsonObject{{"origin", JsonArray{0, 0}}, {"size", size}, {"w", w}, {"h", h}, {"data", base64Encode(data)}};
}

}

TEST(CanvasLayerTest, LinePixels) {
  auto line = canvasLayerLinePixels({0, 0}, {5, 2});
  EXPECT_EQ(line.first(), Vec2I(0, 0));
  EXPECT_EQ(line.last(), Vec2I(5, 2));
  EXPECT_EQ(line.size(), 6u);
  // Each step moves at most one px in each axis.
  for (size_t i = 1; i < line.size(); ++i) {
    EXPECT_LE(std::abs(line[i][0] - line[i - 1][0]), 1);
    EXPECT_LE(std::abs(line[i][1] - line[i - 1][1]), 1);
  }
  auto back = canvasLayerLinePixels({3, 7}, {3, -1});
  EXPECT_EQ(back.size(), 9u);
  EXPECT_EQ(back.first(), Vec2I(3, 7));
  EXPECT_EQ(back.last(), Vec2I(3, -1));
  EXPECT_EQ(canvasLayerLinePixels({2, 2}, {2, 2}).size(), 1u);
}

TEST(CanvasLayerTest, Dash) {
  Vec2I dash(4, 2);
  String pattern;
  for (size_t i = 0; i < 12; ++i)
    pattern += canvasLayerDashOn(i, dash) ? "x" : ".";
  EXPECT_EQ(pattern, "xxxx..xxxx..");
  EXPECT_TRUE(canvasLayerDashOn(5, Vec2I(0, 0)));
}

TEST(CanvasLayerTest, CirclePixels) {
  for (int r : {1, 2, 5, 13, 40}) {
    auto circle = canvasLayerCirclePixels(r);
    EXPECT_EQ(circle.first(), Vec2I(r, 0));
    // Unique pixels, all close to radius r, consecutive pixels 8-connected.
    HashSet<Vec2I> unique;
    for (size_t i = 0; i < circle.size(); ++i) {
      auto p = circle[i];
      unique.add(p);
      double d = std::sqrt((double)(p[0] * p[0] + p[1] * p[1]));
      EXPECT_LT(std::abs(d - r), 1.0) << "r " << r;
      auto q = circle[(i + 1) % circle.size()];
      EXPECT_LE(std::abs(q[0] - p[0]), 1);
      EXPECT_LE(std::abs(q[1] - p[1]), 1);
    }
    EXPECT_EQ(unique.size(), circle.size());
    // Four-fold symmetric.
    EXPECT_TRUE(unique.contains(Vec2I(0, r)));
    EXPECT_TRUE(unique.contains(Vec2I(-r, 0)));
    EXPECT_TRUE(unique.contains(Vec2I(0, -r)));
  }
  EXPECT_EQ(canvasLayerCirclePixels(0).size(), 1u);
}

TEST(CanvasLayerTest, TransformRounding) {
  CanvasLayerTransform t;
  t.origin = Vec2D(10.0, 20.0);
  t.scale = 3.0f;
  t.offset = Vec2F(197.0f, 160.5f);
  EXPECT_EQ(t.shift(), Vec2I(167, 101));
  EXPECT_EQ(t.toCanvasPx(Vec2D(10.0, 20.0)), Vec2I(197, 161));
  EXPECT_EQ(t.toCanvasPx(Vec2D(10.2, 20.0)), Vec2I(198, 161));
  EXPECT_EQ(t.absolutePx(Vec2D(-0.5, 0.1)), Vec2I(-1, 0)); // -1.5 rounds to -1 (half up)

  auto parsed = CanvasLayerTransform::fromJson(JsonObject{{"scale", 2}}, "x", t);
  EXPECT_EQ(parsed.origin, t.origin);
  EXPECT_EQ(parsed.scale, 2.0f);
  EXPECT_NE(errorOf([] { CanvasLayerTransform::fromJson(JsonObject{{"scale", 0}}, "x"); }).find("transform.scale"), NPos);
  EXPECT_NE(errorOf([] { CanvasLayerTransform::fromJson(JsonObject{{"origin", JsonArray{1}}}, "x"); }).find("origin"), NPos);
}

// sb2: F14 hardening. Galaxy coordinates around -9e8 at scale 3 used to
// overflow int32 in roundPx (undefined behaviour, every cell collapsed to zero
// width without an error).
TEST(CanvasLayerTest, LargeCoordinatesRenderAtTheRightPixel) {
  double const gx = -892964345.0;
  CanvasLayerStore store;
  ByteArray data(4, 1);
  Json cells = JsonObject{{"origin", JsonArray{gx, 100}}, {"size", 1}, {"w", 4}, {"h", 1}, {"data", base64Encode(data)}};
  Json spec = basicSpec()
    .set("cells", cells)
    .set("sprites", JsonArray{JsonObject{{"image", "/x.png"}, {"at", JsonArray{gx + 3, 101}}}})
    .set("labels", JsonArray{JsonObject{{"at", JsonArray{gx - 1, 99}}, {"lines", JsonArray{JsonArray{"L", 1}}}}})
    .set("transform", JsonObject{{"origin", JsonArray{gx + 2, 100}}, {"scale", 3}, {"offset", JsonArray{200, 100}}});
  store.setLayer("galaxy", spec);
  auto layer = store.layer("galaxy");
  ASSERT_TRUE(layer);
  EXPECT_EQ(layer->spec.anchor, Vec2D(gx, 100));
  EXPECT_EQ(layer->spec.cells->origin[0], gx); // no float32 rounding (would be -892964352)

  // 4 cells of 3x3 px each, not collapsed.
  auto const& raster = layer->raster;
  EXPECT_EQ(raster.image.size(), Vec2U(12, 3));
  for (int i = 0; i < 12; ++i)
    EXPECT_EQ(px(raster, raster.origin[0] + i, raster.origin[1] + 1), Vec4B(10, 20, 30, 255)) << i;

  // canvas px = (u - origin) * scale + offset, exactly as for small numbers.
  auto const& t = layer->transform;
  Vec2D const anchor = layer->spec.anchor;
  EXPECT_EQ(raster.origin + t.shift(anchor), Vec2I(194, 100));
  EXPECT_EQ(t.toCanvasPx(layer->spec.sprites[0].at, anchor), Vec2I(203, 103));
  EXPECT_EQ(t.toCanvasPx(layer->spec.labels[0].at, anchor), Vec2I(191, 97));

  // Pan far away along the galaxy: still exact, no re-raster.
  auto rev = layer->revision;
  store.setTransform("galaxy", JsonObject{{"origin", JsonArray{gx - 1000.5, 100}}});
  EXPECT_EQ(store.layer("galaxy")->revision, rev);
  EXPECT_EQ(raster.origin + store.layer("galaxy")->transform.shift(anchor), Vec2I(200 + 3002, 100)); // 3001.5 rounds half up
}

TEST(CanvasLayerTest, OutOfRangePixelsRaiseInsteadOfOverflow) {
  // Two items 1e9 units apart at scale 3 cannot share one int32 px grid.
  Json spec = basicSpec().set("rings", JsonArray{
    JsonObject{{"at", JsonArray{0, 0}}, {"r", 2}, {"color", 1}},
    JsonObject{{"at", JsonArray{1e9, 0}}, {"r", 2}, {"color", 1}}
  }).set("transform", JsonObject{{"scale", 3}});
  CanvasLayerStore store;
  String err = errorOf([&] { store.setLayer("far", spec); });
  EXPECT_NE(err.find("'far'"), NPos) << err;
  EXPECT_NE(err.find("ring.at"), NPos) << err;
  EXPECT_NE(err.find("3000000000"), NPos) << err;
  EXPECT_FALSE(store.layer("far"));

  // Sprites and labels are checked at setLayer too (not first at draw time).
  Json sprites = basicSpec().set("rings", JsonArray{JsonObject{{"at", JsonArray{0, 0}}, {"r", 1}, {"color", 1}}})
    .set("sprites", JsonArray{JsonObject{{"image", "/x.png"}, {"at", JsonArray{-2e9, 0}}}});
  err = errorOf([&] { store.setLayer("s", sprites); });
  EXPECT_NE(err.find("sprite.at"), NPos) << err;

  // A transform origin far from the content raises and leaves the layer as it was.
  store.setLayer("near", basicSpec().set("rings", JsonArray{JsonObject{{"at", JsonArray{0, 0}}, {"r", 1}, {"color", 1}}}));
  err = errorOf([&] { store.setTransform("near", JsonObject{{"origin", JsonArray{-892964345, 0}}, {"scale", 3}}); });
  EXPECT_NE(err.find("transform.origin"), NPos) << err;
  EXPECT_EQ(store.layer("near")->transform.origin, Vec2D(0, 0));
  EXPECT_EQ(store.layer("near")->transform.scale, 1.0f);

  // Same in the spec's own transform.
  err = errorOf([&] { store.setLayer("near", basicSpec().set("rings", JsonArray{JsonObject{{"at", JsonArray{0, 0}}, {"r", 1}, {"color", 1}}})
    .set("transform", JsonObject{{"origin", JsonArray{1e12, 0}}})); });
  EXPECT_NE(err.find("transform.origin"), NPos) << err;

  // The bare transform helpers throw too (no layer name), never overflow.
  CanvasLayerTransform t;
  t.origin = Vec2D(-892964345.0, 0);
  t.scale = 3.0f;
  EXPECT_THROW(t.shift(), CanvasLayerException);
  EXPECT_THROW(t.absolutePx(Vec2D(1e10, 0)), CanvasLayerException);
  EXPECT_EQ(t.toCanvasPx(Vec2D(-892964345.0 + 10, 0), Vec2D(-892964345.0, 0)), Vec2I(30, 0));
}

TEST(CanvasLayerTest, CellsFillCheckerAndBorders) {
  // 3x2 grid, size 2 units, scale 2 -> each cell is 4x4 px.
  //   row 1: 1 1 3
  //   row 0: 1 255 3
  ByteArray data;
  data.resize(6);
  data[0] = 1; data[1] = (char)255; data[2] = 3;
  data[3] = 1; data[4] = 1; data[5] = 3;
  Json cells = cellsJson(3, 2, data, 2.0f)
      .set("patterns", JsonObject{{"255", JsonObject{{"checker", JsonArray{1, 2}}}}})
      .set("borders", JsonArray{
        JsonObject{{"a", 1}, {"color", 4}, {"width", 1}},                 // 1 -> empty
        JsonObject{{"a", 1}, {"b", 3}, {"color", 2}, {"width", 2}}        // 1 | 3 war, 2 px centred
      });
  auto spec = CanvasLayerSpec::fromJson(withKey(basicSpec(), "cells", cells), "t");
  auto raster = rasterizeCanvasLayer(spec, 2.0f, "t");
  EXPECT_EQ(raster.image.size(), Vec2U(12, 8));
  EXPECT_EQ(raster.origin, Vec2I(0, 0));

  Vec4B c1(10, 20, 30, 255), c2(200, 0, 0, 255), c3(0, 200, 0, 255), edge(1, 2, 3, 255);
  // Interior of cell (0,1): left edge towards outside -> border, inside fill.
  EXPECT_EQ(px(raster, 0, 5), edge);
  EXPECT_EQ(px(raster, 1, 5), c1);
  // Top edge of the grid (row 1 is the top row) -> border.
  EXPECT_EQ(px(raster, 2, 7), edge);
  // Checker cell (1,0): px 4..7 x 0..3, palette 1 on even parity, 2 on odd.
  EXPECT_EQ(px(raster, 5, 1), c1);
  EXPECT_EQ(px(raster, 5, 2), c2);
  // War border between cell (1,1)=1 and (2,1)=3 at x = 8: cell 1 has 1 px at
  // x = 7, cell 3 has 1 px at x = 8.
  EXPECT_EQ(px(raster, 7, 5), c2);
  EXPECT_EQ(px(raster, 8, 5), c2);
  EXPECT_EQ(px(raster, 6, 5), c1);
  EXPECT_EQ(px(raster, 9, 5), c3);
  // Cell 3 has no rule towards empty -> no outer border.
  EXPECT_EQ(px(raster, 11, 5), c3);

  // Deterministic.
  auto again = rasterizeCanvasLayer(spec, 2.0f, "t");
  EXPECT_EQ(ByteArray((char const*)again.image.data(), 12 * 8 * 4), ByteArray((char const*)raster.image.data(), 12 * 8 * 4));
}

TEST(CanvasLayerTest, WildcardBorder) {
  ByteArray data;
  data.resize(2);
  data[0] = 1; data[1] = 3;
  Json cells = cellsJson(2, 1, data, 3.0f).set("borders", JsonArray{JsonObject{{"a", 1}, {"b", "*"}, {"color", 4}}});
  auto spec = CanvasLayerSpec::fromJson(withKey(basicSpec(), "cells", cells), "t");
  auto raster = rasterizeCanvasLayer(spec, 1.0f, "t");
  Vec4B edge(1, 2, 3, 255);
  EXPECT_EQ(px(raster, 0, 1), edge);   // towards outside
  EXPECT_EQ(px(raster, 2, 1), edge);   // towards cell 3, ceil(1/2) = 1 px
  EXPECT_EQ(px(raster, 1, 1), Vec4B(10, 20, 30, 255));
  EXPECT_EQ(px(raster, 3, 1), Vec4B(0, 200, 0, 255));
}

TEST(CanvasLayerTest, RingsAndLines) {
  Json spec = basicSpec()
    .set("rings", JsonArray{JsonObject{{"at", JsonArray{10, 10}}, {"r", 5}, {"color", 2}, {"outline", 4}, {"dash", JsonArray{3, 2}}}})
    .set("lines", JsonArray{JsonObject{{"from", JsonArray{0, 0}}, {"to", JsonArray{10, 0}}, {"color", 3}, {"dash", JsonArray{4, 2}}, {"trim", 1}}});
  auto parsed = CanvasLayerSpec::fromJson(spec, "t");
  auto raster = rasterizeCanvasLayer(parsed, 2.0f, "t");
  // Ring centre at (20, 20) px, first pixel (r, 0) is drawn (dash on), outline outside.
  EXPECT_EQ(px(raster, 25, 20), Vec4B(200, 0, 0, 255));
  EXPECT_EQ(px(raster, 26, 20), Vec4B(1, 2, 3, 255));
  EXPECT_EQ(px(raster, 20, 20)[3], 0);
  // Line from px 1 to 19 (trim 1 at both ends), dashed 4/2.
  EXPECT_EQ(raster.origin[0], 1);
  EXPECT_EQ(px(raster, 1, 0), Vec4B(0, 200, 0, 255));
  EXPECT_EQ(px(raster, 4, 0), Vec4B(0, 200, 0, 255));
  EXPECT_EQ(px(raster, 5, 0)[3], 0);
  EXPECT_EQ(px(raster, 6, 0)[3], 0);
  EXPECT_EQ(px(raster, 7, 0), Vec4B(0, 200, 0, 255));
}

TEST(CanvasLayerTest, Limits) {
  auto fails = [](Json spec, String const& needle) {
    String err = errorOf([&] { CanvasLayerSpec::fromJson(spec, "mylayer"); });
    EXPECT_NE(err.find("mylayer"), NPos) << err;
    EXPECT_NE(err.find(needle), NPos) << err;
  };
  fails(JsonObject{{"palette", JsonArray{}}}, "v = 1");
  JsonArray palette;
  for (int i = 0; i < 65; ++i)
    palette.append(JsonArray{i, i, i, 255});
  fails(basicSpec().set("palette", palette), "palette count 65 exceeds limit 64");
  fails(basicSpec().set("cells", JsonObject{{"w", 600}, {"h", 600}, {"data", ""}}), "cells (w*h) count 360000 exceeds limit 262144");
  fails(basicSpec().set("cells", JsonObject{{"w", 2}, {"h", 2}, {"data", base64Encode(ByteArray(3, 1))}}), "expected w*h = 4");
  fails(basicSpec().set("cells", JsonObject{{"w", 1}, {"h", 1}, {"data", JsonArray{9}}}), "value 9 has no palette color");
  JsonArray rings;
  for (int i = 0; i < 257; ++i)
    rings.append(JsonObject{{"at", JsonArray{0, 0}}, {"r", 1}, {"color", 1}});
  fails(basicSpec().set("rings", rings), "rings count 257 exceeds limit 256");
  fails(basicSpec().set("lines", JsonArray{JsonObject{{"from", JsonArray{0, 0}}, {"to", JsonArray{1, 1}}, {"color", 99}}}), "line.color");
  fails(basicSpec().set("dots", JsonArray{JsonObject{{"line", 0}}}), "dots need lines");
  fails(basicSpec().set("z", "middle"), "z must be");
  JsonArray lines;
  for (int i = 0; i < 5; ++i)
    lines.append(JsonArray{"x", 1});
  fails(basicSpec().set("labels", JsonArray{JsonObject{{"at", JsonArray{0, 0}}, {"lines", lines}}}), "label lines count 5 exceeds limit 4");

  // Raster size limit (raised at raster time with the scale in the message).
  ByteArray data(4, 1);
  auto spec = CanvasLayerSpec::fromJson(basicSpec().set("cells", cellsJson(2, 2, data, 1.0f)), "big");
  String err = errorOf([&] { rasterizeCanvasLayer(spec, 3000.0f, "big"); });
  EXPECT_NE(err.find("exceeds limit"), NPos) << err;
}

TEST(CanvasLayerTest, StoreLifecycleAndLimits) {
  CanvasLayerStore store;
  ByteArray data(4, 1);
  Json spec = basicSpec().set("cells", cellsJson(2, 2, data, 1.0f));
  store.setLayer("a", spec);
  auto rev = store.layer("a")->revision;
  EXPECT_EQ(store.layer("a")->raster.image.size(), Vec2U(2, 2));

  // Pan does not re-rasterise, zoom does.
  store.setTransform("a", JsonObject{{"origin", JsonArray{5, 5}}, {"offset", JsonArray{100, 50}}});
  EXPECT_EQ(store.layer("a")->revision, rev);
  store.setTransform("a", JsonObject{{"scale", 3}});
  EXPECT_NE(store.layer("a")->revision, rev);
  EXPECT_EQ(store.layer("a")->raster.image.size(), Vec2U(6, 6));
  EXPECT_EQ(store.layer("a")->transform.origin, Vec2D(5, 5));

  // Replacing keeps transform and visibility, and the position in draw order.
  store.setVisible("a", false);
  store.setLayer("b", spec);
  store.setLayer("a", spec);
  EXPECT_FALSE(store.layer("a")->visible);
  EXPECT_EQ(store.layer("a")->transform.scale, 3.0f);
  EXPECT_EQ(store.names(), StringList({"a", "b"}));

  // Initial transform inside the spec.
  store.setLayer("c", spec.set("transform", JsonObject{{"scale", 4}}));
  EXPECT_EQ(store.layer("c")->raster.image.size(), Vec2U(8, 8));

  // Failed setLayer leaves the old layer untouched.
  EXPECT_NE(errorOf([&] { store.setLayer("a", basicSpec().set("z", "bad")); }), "");
  EXPECT_EQ(store.layer("a")->raster.image.size(), Vec2U(6, 6));

  // Unknown layers.
  EXPECT_NE(errorOf([&] { store.setTransform("nope", JsonObject{}); }).find("no such layer"), NPos);
  EXPECT_NE(errorOf([&] { store.setVisible("nope", true); }).find("no such layer"), NPos);
  EXPECT_FALSE(store.removeLayer("nope"));
  EXPECT_TRUE(store.removeLayer("b"));

  // Layer count limit.
  for (size_t i = store.layers().size(); i < CanvasLayerLimits::MaxLayers; ++i)
    store.setLayer(strf("l{}", i), basicSpec());
  EXPECT_NE(errorOf([&] { store.setLayer("overflow", basicSpec()); }).find("layer count limit 8"), NPos);
  // Replacing an existing one is still allowed at the limit.
  store.setLayer("a", spec);

  // Spec byte limit.
  EXPECT_NE(errorOf([&] { store.setLayer("a", basicSpec().set("pad", String(std::string(300 * 1024, 'x')))); }).find("spec size"), NPos);

  // Image check hook.
  store.imageCheck = [](String const& image) {
    if (image != "/ok.png")
      throw StarException("missing");
  };
  Json withSprite = basicSpec().set("sprites", JsonArray{JsonObject{{"image", "/missing.png"}, {"at", JsonArray{0, 0}}}});
  EXPECT_NE(errorOf([&] { store.setLayer("a", withSprite); }).find("/missing.png"), NPos);
}

// sb2: canvas:drawLayer(name). A layer placed into the immediate draw list
// is drawn there and skipped at its z position for that frame only.
TEST(CanvasLayerTest, InlineDrawSkipsZPosition) {
  CanvasLayerStore store;
  store.setLayer("under", basicSpec());
  store.setLayer("over", basicSpec().set("z", "over"));
  using Z = CanvasLayerSpec::Z;
  auto const& under = *store.layer("under");
  auto const& over = *store.layer("over");

  // No drawLayer: z position as before.
  store.beginFrame();
  EXPECT_TRUE(store.drawnAtZ(under, Z::Under));
  EXPECT_FALSE(store.drawnAtZ(under, Z::Over));
  EXPECT_TRUE(store.drawnAtZ(over, Z::Over));

  // drawLayer("under") this frame: not drawn at its z position, the other
  // layer is unaffected.
  store.beginFrame();
  EXPECT_TRUE(store.markInline("under"));
  EXPECT_FALSE(store.drawnAtZ(*store.layer("under"), Z::Under));
  EXPECT_TRUE(store.drawnAtZ(*store.layer("over"), Z::Over));

  // The mark lasts one frame: next frame without drawLayer the z position is
  // back.
  store.beginFrame();
  EXPECT_TRUE(store.drawnAtZ(*store.layer("under"), Z::Under));

  // Hidden layers are not drawn at their z position either.
  store.setVisible("over", false);
  store.beginFrame();
  EXPECT_FALSE(store.drawnAtZ(*store.layer("over"), Z::Over));

  // Unknown names: an error at the drawLayer call, false at render time
  // (removed after the call).
  EXPECT_NE(errorOf([&] { store.requireLayer("nope"); }).find("no such layer"), NPos);
  EXPECT_EQ(errorOf([&] { store.requireLayer("under"); }), "");
  EXPECT_FALSE(store.markInline("nope"));

  // Replacing a layer keeps working with the mark recomputed per frame.
  store.setLayer("under", basicSpec());
  store.beginFrame();
  EXPECT_TRUE(store.markInline("under"));
  EXPECT_FALSE(store.drawnAtZ(*store.layer("under"), Z::Under));
}

TEST(CanvasLayerTest, LuaShapedInput) {
  // Lua converts {} to an empty object and Lua arrays with integer keys to
  // arrays; patterns as a Lua array use position k (1-based) as value k.
  JsonArray patterns;
  for (int i = 1; i < 255; ++i)
    patterns.append(Json());
  patterns.append(JsonObject{{"checker", JsonArray{1, 2}}});
  Json cells = JsonObject{{"w", 1}, {"h", 1}, {"data", JsonArray{255}}, {"patterns", patterns}, {"borders", JsonObject{}}};
  auto spec = CanvasLayerSpec::fromJson(basicSpec().set("cells", cells).set("rings", JsonObject{}), "lua");
  EXPECT_TRUE(spec.cells->checkers.contains(255));
}

namespace {
Json measureSpec(unsigned w, unsigned h) {
  ByteArray data(w * h, 0);
  for (unsigned j = 0; j < h; ++j)
    for (unsigned i = 0; i < w; ++i)
      data[j * w + i] = (char)(((i / 20) + (j / 20)) % 4 == 3 ? 255 : 1 + ((i / 20) + (j / 20)) % 4);
  Json cells = cellsJson(w, h, data, 2.0f)
      .set("patterns", JsonObject{{"255", JsonObject{{"checker", JsonArray{1, 2}}}}})
      .set("borders", JsonArray{
        JsonObject{{"a", 1}, {"b", "*"}, {"color", 4}},
        JsonObject{{"a", 2}, {"b", "*"}, {"color", 4}},
        JsonObject{{"a", 3}, {"b", "*"}, {"color", 4}},
        JsonObject{{"a", 1}, {"b", 2}, {"color", 2}, {"width", 2}}
      });
  JsonArray rings, lines;
  for (int i = 0; i < 64; ++i) {
    rings.append(JsonObject{{"at", JsonArray{30 + (i * 8) % (w * 2 - 60), 30 + (i * 7) % (h * 2 - 60)}}, {"r", 13}, {"color", 2}, {"outline", 4}, {"dash", JsonArray{3, 2}}});
    lines.append(JsonObject{{"from", JsonArray{(i * 9) % (w * 2), 0}}, {"to", JsonArray{w * 2 - (i * 9) % (w * 2), h * 2}}, {"color", 3}, {"dash", JsonArray{4, 2}}, {"trim", 8}});
  }
  return basicSpec().set("cells", cells).set("rings", rings).set("lines", lines);
}

void measure(unsigned w, unsigned h) {
  Json spec = measureSpec(w, h);
  int64_t parseStart = Time::monotonicMicroseconds();
  auto parsed = CanvasLayerSpec::fromJson(spec, "measure");
  int64_t parseMicros = Time::monotonicMicroseconds() - parseStart;
  int64_t best = std::numeric_limits<int64_t>::max();
  CanvasLayerRaster raster;
  for (int i = 0; i < 5; ++i) {
    raster = rasterizeCanvasLayer(parsed, 3.0f, "measure");
    best = min(best, raster.micros);
  }
  EXPECT_EQ(raster.image.size(), Vec2U(w * 6, h * 6));
  std::cout << "[ sb2 F14 ] " << w << "x" << h << " cells + 64 rings + 64 lines at 3 px/unit: parse " << parseMicros
            << " us, raster " << best << " us (best of 5), " << raster.image.width() << "x" << raster.image.height()
            << " px, spec " << spec.repr().size() << " bytes" << std::endl;
}
}

TEST(CanvasLayerTest, MeasureMapSize) {
  // The navigation console window (~96x80 cells after margin).
  measure(96, 80);
}

TEST(CanvasLayerTest, Measure300x300) {
  // 300x300 cells, cell size 2 units at 3 px per unit = 1800x1800 px raster
  // (one 2048 px texture tile).
  measure(300, 300);
}
