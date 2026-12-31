-- Golden ginkgo leaves + dark-mode autumn moon with drifting mist
local fan = canvas.path()
  :moveTo(0, 3)
  :cubicTo(-2, 0, -6, 1, -8, -2)
  :cubicTo(-7, -5, -5, -5, -4, -6)
  :cubicTo(-3, -7, -2, -6, -1, -7)
  :lineTo(0, -3)
  :lineTo(1, -7)
  :cubicTo(2, -6, 3, -7, 4, -6)
  :cubicTo(5, -5, 7, -5, 8, -2)
  :cubicTo(6, 1, 2, 0, 0, 3)
  :close()

local veins = canvas.path()
  :moveTo(0, 2):lineTo(-5, -3)
  :moveTo(0, 2):lineTo(-2, -6)
  :moveTo(0, 2):lineTo(2, -6)
  :moveTo(0, 2):lineTo(5, -3)

local function drawAutumnMoon(ctx, ox, oy, w, h, t, isWindow)
  local r = math.min(isWindow and 26.0 or 12.0, w * 0.09, h * 0.19)
  if r < 1.0 then return end
  local cx = ox + w - (isWindow and 180.0 or 2.0 * r)
  local cy = oy + 1.35 * r
  local function oval(x, y, a, b, col, op)
    ctx:fillEllipse(cx + x * r, cy + y * r, a * r, b * r, col, op)
  end
  local glow = 0.035 + 0.009 * math.sin(t * 0.8)
  for i = 9, 1, -1 do
    local rad = 1.0 + 0.095 * i
    oval(0, 0, rad, rad, 0xFFBB48, glow)
  end
  oval(0, 0, 1, 1, 0xEF9B2C, 0.89)
  oval(0, -0.045, 0.95, 0.95, 0xFFEDAF, 0.98)
  oval(-0.1, -0.16, 0.78, 0.78, 0xFFF6D7, 0.48)
  oval(0.43, -0.23, 0.17, 0.14, 0xC88739, 0.16)
  oval(0.24, -0.45, 0.09, 0.09, 0xC88739, 0.13)
  for i = 0, 1 do
    local mx = -0.88 + 0.68 * math.sin(t * 0.52 + i * 3.0)
    local my = 0.26 + i * 0.46
    oval(mx, my, 1.42, 0.085, 0xB1BDDC, 0.58)
    oval(mx + 0.32, my - 0.09, 0.65, 0.12, 0xB1BDDC, 0.55)
    oval(mx - 0.27, my + 0.045, 1.17, 0.042, 0xFFF7E3, 0.85)
  end
end

function on_draw(ctx)
  local isWindow = ctx.layer == "window"
  local ox = isWindow and 0 or ctx.cardX
  local oy = isWindow and 0 or ctx.cardY
  local w = isWindow and ctx.width or ctx.cardWidth
  local h = isWindow and ctx.height or ctx.cardHeight
  local t = ctx.time
  if w < 16 or h < 16 then return end
  local isClippedPanel = not isWindow and (oy + h >= ctx.height - 2)

  if ctx.dark and not isClippedPanel then
    drawAutumnMoon(ctx, ox, oy, w, h, t, isWindow)
  end

  local function drawLeaf(x, y, size, angle, fold, op, amber)
    if op <= 0.01 then return end
    ctx:setMatrix(ox + x, oy + y, angle, size * fold, size)
    local col = ctx.dark and (amber and 0xFFAD36 or 0xFFDB58) or (amber and 0xD5790C or 0xEBA914)
    ctx:fillPath(fan, col, op)
    ctx:drawLine(0, 2, 1, 7, col, 0.8, op)
    ctx:strokePath(veins, 0xFFF3AD, 0.5, 0.65 * op)
  end

  local count = math.floor(canvas.clamp(w * h / 3400, 5, 16))
  for i = 0, count - 1 do
    local z = (i % 3) * 0.5
    local phase = t * (0.072 + 0.036 * z) + (i + 0.5) / count
    local p = phase - math.floor(phase)
    local wind = t * 1.35 + i * 2.4
    local x = w * (0.12 + 0.76 * ((0.37 + i * 0.618034) % 1.0)) + math.min(18.0, w * 0.1) * math.sin(wind)
    local y = (h + 22.0) * p - 11.0 + 2.0 * math.sin(2.0 * wind)
    local light = isWindow and 0.55 or (1.0 - 0.76 * canvas.smoothstep(0.18 * h, 0.48 * h, y))
    local baseSize = isWindow and 0.82 or 0.48
    drawLeaf(x, y, baseSize + 0.36 * z, 0.85 * math.sin(wind) + i * 2.0,
             0.66 + 0.34 * math.cos(1.6 * wind), (0.65 + 0.3 * z) * light, (i % 2) == 1)
  end

  if not isClippedPanel then
    local restScale = isWindow and 2.0 or 1.0
    local restStart = isWindow and 110.0 or 0.0
    drawLeaf(restStart + 10 * restScale, h - 3 * restScale, 0.90 * restScale, -0.7, 1.0, 0.96, true)
    drawLeaf(restStart + 21 * restScale, h - 2 * restScale, 0.75 * restScale, 0.9, 1.0, 0.94, false)
  end
  ctx:resetTransform()
end
