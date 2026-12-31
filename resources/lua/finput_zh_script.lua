-- Keep the displayed script consistent, including older Traditional custom and learned words.
local words = require("finput_words")
local filter = {}

function filter.init(env)
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local converter
  if ctx:get_option("simplification") then converter = words.opencc_t2s() else converter = words.opencc_s2t() end
  if ctx:get_option("ascii_mode") or not converter then
    for c in stream:iter() do yield(c) end
    return
  end
  for c in stream:iter() do
    local converted = words.convert_opencc(converter, c.text)
    if converted ~= c.text then
      local shadow = ShadowCandidate(c, c.type, converted, c.comment)
      shadow.preedit = c.preedit
      yield(shadow)
    else
      yield(c)
    end
  end
end

return {filter = filter}
