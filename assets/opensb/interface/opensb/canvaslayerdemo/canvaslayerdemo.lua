-- sb2: F14 retained canvas layer demo (doc/lua/openstarbound/canvaslayers.md).
-- Open with /scriptpane (admin). The "map" layer is set once; every frame the
-- script only clears the canvas, draws a few stars and moves the camera with
-- setLayerTransform. The layer survives canvas:clear() and is drawn under the
-- stars; the "hud" layer is drawn over them.

local canvas
local time = 0
local scale = 3
local mapVisible = true
local overVisible = true
local stars = {}
local lastError = nil

local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

-- Lua 5.1 base64 of a byte array (no bit library needed).
local function base64(bytes)
  local out = {}
  local n = #bytes
  for i = 1, n, 3 do
    local a, b, c = bytes[i], bytes[i + 1] or 0, bytes[i + 2] or 0
    local v = a * 65536 + b * 256 + c
    local c1 = math.floor(v / 262144) % 64
    local c2 = math.floor(v / 4096) % 64
    local c3 = math.floor(v / 64) % 64
    local c4 = v % 64
    out[#out + 1] = B64:sub(c1 + 1, c1 + 1) .. B64:sub(c2 + 1, c2 + 1)
      .. (i + 1 <= n and B64:sub(c3 + 1, c3 + 1) or "=")
      .. (i + 2 <= n and B64:sub(c4 + 1, c4 + 1) or "=")
  end
  return table.concat(out)
end

-- Palette from docs/galaxy-map.md section 2 (index 0 is always empty).
local PALETTE = {
  {0, 0, 0, 0},        -- 0 empty
  {59, 36, 66, 255},   -- 1 faction A fill
  {122, 74, 137, 255}, -- 2 faction A edge
  {19, 59, 8, 255},    -- 3 faction B fill
  {35, 110, 14, 255},  -- 4 faction B edge
  {196, 44, 30, 255},  -- 5 conflict red
  {96, 20, 14, 255},   -- 6 dark red rim
  {255, 255, 255, 255},-- 7 white
  {0, 0, 0, 255},      -- 8 black
  {150, 150, 150, 255},-- 9 constellation grey
  {23, 178, 0, 255}    -- 10 G_HI
}

local function mapSpec()
  local w, h = 64, 48
  local bytes = {}
  for j = 0, h - 1 do
    for i = 0, w - 1 do
      local x, y = i - 32, j - 24
      local v = 0
      if (x + 14) ^ 2 + y ^ 2 < 200 then v = 1 end
      if (x - 12) ^ 2 + (y - 4) ^ 2 < 160 then v = (v == 1) and 255 or 3 end
      bytes[#bytes + 1] = v
    end
  end
  return {
    v = 1,
    z = "under",
    palette = PALETTE,
    cells = {
      origin = {-64, -48}, size = 2, w = w, h = h,
      data = base64(bytes),
      patterns = { ["255"] = { checker = {1, 3} } },
      borders = {
        { a = 1, b = 3, color = 5, width = 2 },
        { a = 1, b = "*", color = 2, width = 1 },
        { a = 3, b = "*", color = 4, width = 1 }
      }
    },
    rings = {
      { at = {24, 12}, r = 13, color = 5, outline = 6, dash = {3, 2} }
    },
    lines = {
      { from = {-40, -20}, to = {24, 12}, color = 7, width = 1, dash = {4, 2}, trim = 8 },
      { from = {-40, -20}, to = {10, -30}, color = 9, width = 1 }
    },
    dots = {
      { line = 0, t = 0, speed = 0.1, color = 10, size = 3 }
    },
    transform = { scale = scale }
  }
end

local function hudSpec()
  return {
    v = 1,
    z = "over",
    palette = PALETTE,
    labels = {
      { at = {24, 12}, offset = {14, 8}, lines = {{"Blockade Apex", 5}, {"9 days left", 7}}, box = {8, 9} }
    },
    sprites = {
      { image = "/interface/cockpit/positionmarker.png", at = {-40, -20}, offset = {0, 0} }
    },
    transform = { scale = scale }
  }
end

local function stressSpec()
  local n = 300
  local bytes = {}
  for j = 0, n - 1 do
    for i = 0, n - 1 do
      local k = (math.floor(i / 20) + math.floor(j / 20)) % 4
      bytes[#bytes + 1] = (k == 3) and 255 or (k == 1 and 3 or 1)
    end
  end
  return {
    v = 1, z = "under", palette = PALETTE,
    cells = {
      origin = {-300, -300}, size = 2, w = n, h = n, data = base64(bytes),
      patterns = { ["255"] = { checker = {1, 3} } },
      borders = { { a = 1, b = 3, color = 5, width = 2 }, { a = 1, b = "*", color = 2 }, { a = 3, b = "*", color = 4 } }
    },
    transform = { scale = scale }
  }
end

function init()
  canvas = widget.bindCanvas("canvas")
  if not canvas.setLayer then
    sb.logError("[F14 demo] this engine has no canvas:setLayer")
    return
  end
  canvas:setLayer("map", mapSpec())
  canvas:setLayer("hud", hudSpec())
  for i = 1, 120 do
    stars[i] = {math.random(-90, 90), math.random(-60, 60)}
  end
end

function update(dt)
  if not canvas or not canvas.setLayer then return end
  time = time + dt
  local size = canvas:size()
  local camera = {20 * math.sin(time * 0.3), 10 * math.cos(time * 0.2)}
  local t = { origin = camera, scale = scale, offset = {size[1] / 2, size[2] / 2} }
  -- Cheap: a pan does not re-rasterise, only a scale change does.
  -- A scale change re-rasterises and may hit the raster size limit (try the
  -- 300x300 layer at a high zoom): the error is a normal Lua error.
  local ok, err = pcall(function()
    for _, name in ipairs(canvas:layerNames()) do
      canvas:setLayerTransform(name, t)
    end
  end)
  if not ok and tostring(err) ~= lastError then
    lastError = tostring(err)
    sb.logWarn("[F14 demo] %s", lastError)
    scale = math.max(scale - 1, 1)
  end

  -- Immediate drawing, cleared every frame; layers survive it.
  canvas:clear()
  for _, s in ipairs(stars) do
    local x = math.floor((s[1] - camera[1]) * scale + size[1] / 2)
    local y = math.floor((s[2] - camera[2]) * scale + size[2] / 2)
    canvas:drawRect({x, y, x + 1, y + 1}, {255, 255, 255, 255})
  end

  local stats = canvas:layerStats("map") or {}
  local raster = stats.rasterSize or {0, 0}
  canvas:drawText(string.format("scale %d  raster %dx%d px  %.2f ms  draw %.3f ms",
      scale, raster[1], raster[2], (stats.rasterMicros or 0) / 1000, (stats.drawMicros or 0) / 1000),
    {position = {4, size[2] - 4}, horizontalAnchor = "left", verticalAnchor = "top"}, 8, {23, 178, 0})
end

function zoomIn()
  scale = math.min(scale + 1, 12)
end

function zoomOut()
  scale = math.max(scale - 1, 1)
end

function toggleLayer()
  mapVisible = not mapVisible
  canvas:setLayerVisible("map", mapVisible)
end

function toggleOver()
  overVisible = not overVisible
  canvas:setLayerVisible("hud", overVisible)
end

function stress()
  local start = os.clock and os.clock() or 0
  canvas:setLayer("map", stressSpec())
  local stats = canvas:layerStats("map")
  sb.logInfo("[F14 demo] 300x300 layer: raster %sx%s px in %s us (Lua build + setLayer %s s)",
    stats.rasterSize[1], stats.rasterSize[2], stats.rasterMicros, os.clock and (os.clock() - start) or "?")
end
