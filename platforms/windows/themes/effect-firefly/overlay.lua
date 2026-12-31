-- Summer night fireflies with glowing radial halos, fading trails, and swaying grass tufts
local darkGlow = {
  canvas.radialGradient(0, 0, 1, 1, {
    {0.0,  0xF5FFCC, 1.0},
    {0.12, 0xB8FA59, 0.90},
    {0.38, 0xB8FA59, 0.36},
    {1.0,  0xB8FA59, 0.0}
  }),
  canvas.radialGradient(0, 0, 1, 1, {
    {0.0,  0xFFFCDB, 1.0},
    {0.12, 0xFFED6B, 0.90},
    {0.38, 0xFFED6B, 0.36},
    {1.0,  0xFFED6B, 0.0}
  })
}
local lightGlow = {
  canvas.radialGradient(0, 0, 1, 1, {
    {0.0,  0x85C71A, 1.0},
    {0.16, 0x66A80D, 0.78},
    {0.45, 0x66A80D, 0.30},
    {1.0,  0x66A80D, 0.0}
  }),
  canvas.radialGradient(0, 0, 1, 1, {
    {0.0,  0xEDBD1F, 1.0},
    {0.16, 0xD19908, 0.78},
    {0.45, 0xD19908, 0.30},
    {1.0,  0xD19908, 0.0}
  })
}
local darkCore = { 0xF5FFCC, 0xFFFCDB }
local lightCore = { 0x85C71A, 0xEDBD1F }

local grassDarkGrad = canvas.linearGradient(0, 0, 0, -11, {
  {0.0, 0x336B38, 0.80},
  {1.0, 0x73BD5C, 0.85}
})
local grassLightGrad = canvas.linearGradient(0, 0, 0, -11, {
  {0.0, 0x3D753D, 0.72},
  {1.0, 0x6BA85C, 0.78}
})

local function drawGrass(ctx, ox, oy, w, h, t)
  local tufts = math.floor(canvas.clamp(w / 70.0, 3, 7))
  local p = canvas.path()
  for tuft = 0, tufts - 1 do
    local tx = w * (0.07 + 0.86 * (tuft + 0.5) / tufts) + (canvas.hash(tuft * 37 + 5) - 0.5) * w * 0.06
    for b = 0, 2 do
      local seed = tuft * 211 + b * 37 + 911
      local bx = tx + (b - 1) * 2.2 + (canvas.hash(seed) - 0.5) * 1.2
      local bh = 5.0 + 5.5 * canvas.hash(seed + 1)
      local lean = (b - 1) * 2.4 + (canvas.hash(seed + 2) - 0.5) * 2.5
        + 1.1 * math.sin(t * (0.7 + 0.6 * canvas.hash(seed + 3)) + canvas.hash(seed + 4) * 6.2831853)
      local half = 1.0 + 0.5 * canvas.hash(seed + 5)
      p:moveTo(bx - half, 0)
       :quadTo(bx - half * 0.4 + lean * 0.35, -bh * 0.55, bx + lean, -bh)
       :quadTo(bx + half * 0.4 + lean * 0.35, -bh * 0.55, bx + half, 0)
       :close()
    end
  end
  ctx:setMatrix(ox, oy + h + 0.5, 0, 1, 1)
  ctx:fillPath(p, ctx.dark and grassDarkGrad or grassLightGrad, 1.0)
  ctx:resetTransform()
end

function on_draw(ctx)
  local isWindow = ctx.layer == "window"
  local ox = isWindow and 0 or ctx.cardX
  local oy = isWindow and 0 or ctx.cardY
  local w = isWindow and ctx.width or ctx.cardWidth
  local h = isWindow and ctx.height or ctx.cardHeight
  local t = ctx.time
  if w < 12 or h < 12 then return end

  local zoom = isWindow and 1.5 or 1.0
  local glows = ctx.dark and darkGlow or lightGlow
  local cores = ctx.dark and darkCore or lightCore

  local function lightAt(y)
    if isWindow then return 0.62 end
    return 1.0 - 0.45 * canvas.smoothstep(0.22 * h, 0.43 * h, y) * canvas.smoothstep(h, h - 8.0, y)
  end

  local function shine(x, y, radius, core, opacity, tint)
    if opacity <= 0.01 or radius <= 0 then return end
    local a = math.min(1.0, opacity)
    ctx:setMatrix(ox + x, oy + y, 0, radius, radius)
    ctx:fillEllipse(0, 0, 1, 1, glows[tint], a)
    if core > 0 then
      local cr = core / radius
      ctx:fillEllipse(0, 0, cr, cr, cores[tint], a)
    end
  end

  if not isWindow then
    drawGrass(ctx, ox, oy, w, h, t)
  end

  local count = isWindow
    and math.floor(canvas.clamp(w * h / 7000, 14, 34))
    or math.floor(canvas.clamp(w * h / 2200, 7, 16))

  for i = 0, count - 1 do
    local base = i * 7919 + 31
    local period = 6.0 + 4.0 * canvas.hash(base)
    local phase = t / period + canvas.hash(base + 1)
    local cycle = math.floor(phase)
    local u = phase - cycle
    local seed = base + cycle * 131
    local z = canvas.hash(seed + 2)
    local reach = (6.0 + 10.0 * z) * zoom
    local drift = (8.0 + 14.0 * z) * zoom
    local driftAngle = canvas.hash(base + 3) * 6.2831853
    local fx = 0.35 + 0.45 * canvas.hash(base + 4)
    local fy = 0.21 + 0.30 * canvas.hash(base + 5)
    local px = canvas.hash(base + 6) * 6.2831853
    local py = canvas.hash(base + 7) * 6.2831853
    local homeX = w * (0.14 + 0.72 * canvas.hash(seed + 8))
    local homeY = h * (0.22 + 0.66 * canvas.hash(seed + 9))
    local cosD = math.cos(driftAngle) * drift * (u - 0.5)
    local sinD = math.sin(driftAngle) * drift * 0.6 * (u - 0.5) - 6.0 * zoom * (u - 0.5)

    local function posAt(when)
      local x = homeX + reach * math.sin(when * fx + px) + reach * 0.45 * math.sin(when * fy * 1.7 + py) + cosD
      local y = homeY + reach * 0.62 * math.cos(when * fy + py) + reach * 0.3 * math.sin(when * fx * 1.3 + px) + sinD
      return x, y
    end

    local fade = math.min(1.0, u / 0.16, (1.0 - u) / 0.16)
    local beat = t * (2.2 + 1.4 * canvas.hash(base + 10)) + canvas.hash(base + 11) * 6.2831853
    local swell = 0.5 + 0.5 * math.sin(beat)
    local glowLevel = 0.3 + 0.7 * swell * swell
    local tint = (canvas.hash(base + 12) < 0.35) and 2 or 1

    local x, y = posAt(t)
    local opacity = (0.7 + 0.3 * z) * fade * glowLevel * lightAt(y)
    if opacity > 0.01 then
      local trailSteps = isWindow and 3 or 5
      for j = trailSteps, 1, -1 do
        local tx, ty = posAt(t - j * 0.16)
        shine(tx, ty, (2.0 + 1.4 * z) * (1.0 - 0.12 * j) * zoom, 0,
              opacity * 0.5 * (1.0 - j / 6.0), tint)
      end
      shine(x, y, (6.5 + 5.0 * z) * zoom, (1.2 + 0.7 * z) * zoom, opacity, tint)
    end
  end

  if not isWindow then
    local rest = { {w * 0.13, h - 1.5, 1}, {w * 0.84, h - 1.0, 2} }
    for j = 1, 2 do
      local rx, ry, tint = rest[j][1], rest[j][2], rest[j][3]
      local swell = 0.5 + 0.5 * math.sin(t * (1.3 + 0.5 * (j - 1)) + (j - 1) * 2.1)
      shine(rx, ry, 5.0 + j, 1.1, (0.35 + 0.6 * swell * swell) * lightAt(ry), tint)
    end
  end
  ctx:resetTransform()
end
