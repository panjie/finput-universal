-- Keep the brightest points along the lower edge, away from the reading.
function on_draw(ctx)
  local w, h = ctx.width, ctx.height
  local height = math.min(h * 0.18, ctx.layer == "window" and 72 or 14)
  local t = ctx.time * (ctx.options.speed or 1)
  local warm = ctx.options.warm == 1 or ctx.options.warm == true
  local tint = warm and (ctx.dark and 0xFFBD74 or 0xCB6428)
                    or (ctx.dark and 0x70DCCF or 0x177F9F)
  local function wave(x, i)
    return h - height * (0.56 + 0.22 * math.sin(6.28*x + t*0.68 + i)
                          + 0.15 * math.cos(14*x - t*0.33 + i*2))
  end
  for i = 1, 3 do
    local path = canvas.path()
    path:moveTo(0, wave(0, i))
    for step = 1, 64 do
      local u = step / 64
      path:lineTo(w*u, wave(u, i))
    end
    ctx:strokePath(path, tint, 0.8, 0.09 + 0.04*i)
  end
  for j = 1, math.min(64, math.floor(w/13)) do
    local u = (canvas.hash(j*7) + t * (0.012 + 0.022*canvas.hash(j))) % 1
    local pulse = 0.5 + 0.5 * math.cos(j*4.7 + t*1.55)
    local x, y = w*u, wave(u, j%3 + 1)
    local radius = 0.45 + pulse * 0.85
    ctx:fillEllipse(x, y, radius*3, radius*3, tint, pulse*0.095)
    ctx:fillEllipse(x, y, radius, radius, tint, 0.28 + pulse*0.52)
  end
end
