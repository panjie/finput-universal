-- Winter snowfall + crystalline corner frost + undulating overhang snowdrift cap
local cachedShadow, cachedBody, cachedEdge = nil, nil, nil
local cachedW, cachedH, cachedR = 0, 0, -1

local frostMistDark = canvas.radialGradient(0, 0, 1, 1, {
  {0.0,  0xE0F2FF, 0.23},
  {0.52, 0xC2E3FF, 0.085},
  {1.0,  0xC2E3FF, 0.0}
})
local frostMistLight = canvas.radialGradient(0, 0, 1, 1, {
  {0.0,  0x75B5EB, 0.25},
  {0.52, 0x9ED1F5, 0.095},
  {1.0,  0x9ED1F5, 0.0}
})

local capDarkGrad = canvas.linearGradient(0, 1.5, 0, 9.8, {
  {0.0,  0xFFFFFF, 0.96},
  {0.58, 0xE8F5FF, 0.92},
  {1.0,  0xC2DEF7, 0.86}
})
local capLightGrad = canvas.linearGradient(0, 1.5, 0, 9.8, {
  {0.0,  0xFFFFFF, 0.99},
  {0.58, 0xEDF7FF, 0.96},
  {1.0,  0xCCE6FA, 0.94}
})

local function snowWave(x)
  local v = 0.54
    + 0.21 * math.sin(x * 0.062 + 0.55)
    + 0.15 * math.sin(x * 0.135 + 2.15)
    + 0.10 * math.cos(x * 0.245 + 0.90)
  return canvas.clamp(v, 0.22, 1.0)
end

local function buildSnowCap(w, h, cornerRadius)
  local inset = math.min(cornerRadius * 0.62, w * 0.16)
  local x0, x1 = inset, w - inset
  local span = x1 - x0
  if span < 10 then return false end
  local steps = math.floor(canvas.clamp(span / 3.2, 16, 120))
  local baseY = h - 1.5

  local function makeProfile(yOff, withEdge)
    local p = canvas.path()
    local e = withEdge and canvas.path() or nil
    p:moveTo(x0, baseY + yOff)
    if e then e:moveTo(x0, baseY + yOff) end
    for i = 1, steps do
      local u = i / steps
      local x = x0 + u * span
      local taper = canvas.smoothstep(0, 0.09, u) * canvas.smoothstep(1, 0.91, u)
      local crest = (2.1 + 4.7 * snowWave(x - x0)) * taper
      local y = baseY - crest + yOff
      p:lineTo(x, y)
      if e then e:lineTo(x, y) end
    end
    for i = steps, 0, -1 do
      local u = i / steps
      local x = x0 + u * span
      local taper = canvas.smoothstep(0, 0.08, u) * canvas.smoothstep(1, 0.92, u)
      local drip = (0.4 + 0.55 * snowWave(x - x0 + 19.0)) * taper
      p:lineTo(x, baseY + drip + yOff)
    end
    p:close()
    return p, e
  end

  cachedShadow = makeProfile(1.35, false)
  cachedBody, cachedEdge = makeProfile(0, true)
  cachedW, cachedH, cachedR = math.floor(w + 0.5), math.floor(h + 0.5), math.floor(cornerRadius + 0.5)
  return true
end

local function drawSnowCap(ctx, w, h)
  if w < 16 then return end
  local r = ctx.cornerRadius > 0 and ctx.cornerRadius or 14
  local qw, qh, qr = math.floor(w + 0.5), math.floor(h + 0.5), math.floor(r + 0.5)
  if not cachedBody or cachedW ~= qw or cachedH ~= qh or cachedR ~= qr then
    if not buildSnowCap(w, h, r) then return end
  end
  ctx:fillPath(cachedShadow, ctx.dark and 0x73B2F2 or 0x5C94D1, ctx.dark and 0.24 or 0.26)
  ctx:fillPath(cachedBody, ctx.dark and capDarkGrad or capLightGrad, 1.0)
  if cachedEdge then
    ctx:strokePath(cachedEdge, ctx.dark and 0xE0F5FF or 0x7DB8E8, 0.85, ctx.dark and 0.50 or 0.60)
  end
end

local function drawCornerFrost(ctx, w, h, t)
  if w < 8 or h < 8 then return end
  local baseRx = math.min(w * 0.34, 92.0)
  local baseRy = math.min(h * 0.82, 64.0)
  local corners = {
    {w, 0, 1.22, 0.98, 1.00, -1, 1},
    {w, h, 1.18, 0.95, 0.95, -1, -1},
    {0, h, 0.95, 0.85, 0.82, 1, -1},
    {0, 0, 0.78, 0.72, 0.52, 1, 1}
  }
  local mist = ctx.dark and frostMistDark or frostMistLight
  for c = 1, 4 do
    local cn = corners[c]
    local rx = math.max(6.0, baseRx * cn[3])
    local ry = math.max(6.0, baseRy * cn[4])
    ctx:setMatrix(cn[1], cn[2], 0, rx, ry)
    ctx:fillEllipse(0, 0, 1, 1, mist, cn[5])
  end
  ctx:resetTransform()

  local maxReach = math.min(w * 0.16, h * 0.56, 28.0)
  if maxReach >= 5.0 then
    local needleCounts = {16, 14, 11, 6}
    local lineCol = ctx.dark and 0xE8F5FF or 0x5C9ED9
    local branchCol = ctx.dark and 0xEDF7FF or 0x6BADE6
    for c = 1, 4 do
      local cn = corners[c]
      local count = needleCounts[c]
      for i = 0, count - 1 do
        local seed = (c - 1) * 97 + i * 17 + 13
        local h0 = canvas.hash(seed)
        local h1 = canvas.hash(seed + 1)
        local h2 = canvas.hash(seed + 2)
        local h3 = canvas.hash(seed + 3)
        local h4 = canvas.hash(seed + 4)
        local ox, oy = cn[1], cn[2]
        if h0 < 0.52 then
          ox = ox + cn[6] * (h1 * math.min(w * 0.14, 34.0))
          oy = oy + cn[7] * (h2 * 3.0)
        else
          ox = ox + cn[6] * (h2 * 3.0)
          oy = oy + cn[7] * (h1 * math.min(h * 0.44, 30.0))
        end
        local angle = 0.14 + 1.28 * h3
        local dx = cn[6] * math.cos(angle)
        local dy = cn[7] * math.sin(angle)
        local len = maxReach * (0.28 + 0.72 * h4) * cn[5]
        local ex, ey = ox + dx * len, oy + dy * len
        local lineAlpha = (ctx.dark and (0.12 + 0.22 * h2) or (0.16 + 0.23 * h2)) * cn[5]
        local sw = 0.45 + 0.40 * h1
        ctx:drawLine(ox, oy, ex, ey, lineCol, sw, lineAlpha)
        if len > 9.5 then
          local mx, my = ox + dx * (len * 0.54), oy + dy * (len * 0.54)
          local bLen = len * 0.34
          local baseAng = math.atan(dy, dx)
          local bAlpha = lineAlpha * (ctx.dark and 0.70 or 0.72)
          local a1, a2 = baseAng - 0.56, baseAng + 0.56
          ctx:drawLine(mx, my, mx + math.cos(a1) * bLen, my + math.sin(a1) * bLen, branchCol, sw * 0.76, bAlpha)
          ctx:drawLine(mx, my, mx + math.cos(a2) * bLen, my + math.sin(a2) * bLen, branchCol, sw * 0.76, bAlpha)
        end
      end
    end
  end

  local speckles = 72
  for i = 0, speckles - 1 do
    local seed = i * 31 + 701
    local pick = canvas.hash(seed)
    local c = pick < 0.36 and 1 or (pick < 0.66 and 2 or (pick < 0.88 and 3 or 4))
    local cn = corners[c]
    local u = canvas.hash(seed + 1)
    local v = canvas.hash(seed + 2)
    local sz = canvas.hash(seed + 3)
    local ph = canvas.hash(seed + 4)
    local px = cn[1] + cn[6] * (u * u * math.min(w * 0.24, 68.0) * cn[3])
    local py = cn[2] + cn[7] * ((v ^ 1.8) * math.min(h * 0.68, 46.0) * cn[4])
    local edgeFade = canvas.clamp(1.0 - (u * 0.58 + v * 0.42), 0.14, 1.0)
    local twinkle = 0.74 + 0.26 * math.sin(t * (1.1 + 1.9 * sz) + ph * 6.2831853)
    local rad = 0.42 + 0.72 * sz
    local dotAlpha = (ctx.dark and (0.24 + 0.42 * edgeFade) or (0.28 + 0.38 * edgeFade)) * cn[5] * twinkle
    local col = ctx.dark and 0xF2FAFF or ((i % 4 == 0) and 0xFFFFFF or 0x61A6E0)
    if not ctx.dark and (i % 4 == 0) then dotAlpha = math.min(0.82, dotAlpha * 1.25) end
    ctx:fillEllipse(px, py, rad, rad, col, dotAlpha)
  end
end

local function drawSnowfall(ctx, w, h, t, count, alphaScale)
  local margin = 6.0
  local spanW = w + margin * 2.0
  local spanH = h + margin * 2.0
  local haloCol = ctx.dark and 0xD6F0FF or 0x73B8ED
  local bodyCol = ctx.dark and 0xF5FCFF or 0x6BB0E8
  for i = 0, count - 1 do
    local seed = i * 53 + 1237
    local x0 = canvas.hash(seed)
    local y0 = canvas.hash(seed + 1)
    local z = canvas.hash(seed + 2)
    local swayPhase = canvas.hash(seed + 3) * 6.2831853
    local driftSeed = canvas.hash(seed + 4)
    local swayFreq = 0.85 + 1.15 * canvas.hash(seed + 5)

    local vy = 12.0 + 22.0 * z
    local vx = -3.5 + 8.5 * driftSeed
    local swayAmp = 3.5 + 6.5 * z

    local py = (y0 * spanH + t * vy) % spanH - margin
    local px = (x0 * spanW + t * vx + math.sin(t * swayFreq + swayPhase) * swayAmp) % spanW - margin
    if px >= -4 and px <= w + 4 and py >= -4 and py <= h + 4 then
      local r = 0.72 + 1.38 * z
      local baseA = (ctx.dark and (0.28 + 0.50 * z) or (0.34 + 0.44 * z)) * alphaScale
      if z > 0.52 then
        ctx:fillEllipse(px, py, r * 1.9, r * 1.9, haloCol, baseA * (ctx.dark and 0.28 or 0.34))
      end
      ctx:fillEllipse(px, py, r, r, bodyCol, baseA)
      if not ctx.dark and z > 0.42 then
        ctx:fillEllipse(px, py, r * 0.58, r * 0.58, 0xFFFFFF, math.min(0.90, baseA * 0.95))
      end
    end
  end
end

function on_draw(ctx)
  local w, h, t = ctx.width, ctx.height, ctx.time
  if w < 8 or h < 4 then return end
  if ctx.layer == "overhang" then
    drawSnowCap(ctx, w, h)
  elseif ctx.layer == "foreground" then
    drawCornerFrost(ctx, w, h, t)
  elseif ctx.layer == "window" then
    drawSnowfall(ctx, w, h, t, 34, 0.74)
  elseif ctx.layer == "ambient" then
    local count = math.floor(canvas.clamp(w * h / 2400, 18, 38))
    drawSnowfall(ctx, w, h, t, count, 0.85)
  end
end
