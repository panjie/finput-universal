-- Drifting Sakura petals with tapered silhouette, soft linear gradient, and resting petals
local petal = canvas.path()
  :moveTo(-5, 1.6)
  :cubicTo(-2, 1, -1, -4.6, 4.7, -2.4)
  :lineTo(3.6, -1.1)
  :lineTo(5, -0.9)
  :cubicTo(4.5, 2.7, 0.5, 3.6, -5, 1.6)
  :close()

local darkGrad = canvas.linearGradient(-5, 2, 5, -2, {
  {0.0,  0xD95086},
  {0.38, 0xFF95B6},
  {0.78, 0xFFEBEF},
  {1.0,  0xF88FB0}
})
local lightGrad = canvas.linearGradient(-5, 2, 5, -2, {
  {0.0,  0xD95086},
  {0.38, 0xFF95B6},
  {0.78, 0xFFD4E3},
  {1.0,  0xF88FB0}
})

function on_draw(ctx)
  local isWindow = ctx.layer == "window"
  local ox = isWindow and 0 or ctx.cardX
  local oy = isWindow and 0 or ctx.cardY
  local w = isWindow and ctx.width or ctx.cardWidth
  local h = isWindow and ctx.height or ctx.cardHeight
  local t = ctx.time
  if w < 16 or h < 16 then return end

  local grad = ctx.dark and darkGrad or lightGrad

  local function drawPetal(x, y, size, angle, fold, opacity)
    if opacity <= 0.01 then return end
    ctx:setMatrix(ox + x, oy + y, angle, size, size * fold)
    ctx:fillPath(petal, grad, opacity)
    if size > 0.65 then
      ctx:drawLine(-4, 1.5, 2, -0.4, 0xFFF6F9, 0.55, 0.7 * opacity)
    end
  end

  local count = math.floor(canvas.clamp(w * h / 1600, 10, 32))
  for i = 0, count - 1 do
    local z = (i % 3) * 0.5
    local phase = t * (0.10 + 0.05 * z) + (i + 0.5) / count
    local p = phase - math.floor(phase)
    local wind = t * 1.256637 + i * 2.4
    local u = (0.86 + i * 0.618034) % 1.0
    local x = w * (0.16 + 0.80 * u - 0.16 * p) + 7.0 * math.sin(wind)
    local y = (h + 24.0) * p - 12.0 + 1.8 * math.sin(wind * 2.0)
    local flutter = math.sin(wind * 1.5)
    local fade = math.min(1.0, p * 9.0, (1.0 - p) * 9.0)
    local light = isWindow and 0.54
      or (1.0 - 0.68 * canvas.smoothstep(0.22 * h, 0.43 * h, y) * canvas.smoothstep(h, h - 8.0, y))
    drawPetal(x, y, 0.48 + 0.48 * z, wind * 0.5 + 0.65 * flutter,
              0.22 + 0.78 * math.abs(flutter), (0.5 + 0.48 * z) * fade * light)
  end

  if not isWindow and (oy + h < ctx.height - 2) then
    drawPetal(7, h - 1, 1.08, -0.18, 0.95, 1.0)
    drawPetal(1, h + 1, 0.71, 0.78, 0.68, 0.92)
    drawPetal(19, h + 3, 0.65, 0.52, 0.70, 0.82)
  end
  ctx:resetTransform()
end
