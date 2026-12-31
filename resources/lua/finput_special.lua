-- Share a Rime translation stream for mutually exclusive segment tags.
-- Keep the user hook in its own stream between the two groups: a user
-- translator may emit on any tag and Rime must still compare its quality.
local function group(...)
  local parts = {...}
  return {
    init = function(env)
      for i, part in ipairs(parts) do
        local state = {engine=env.engine, name_space=env.name_space}
        env[i] = state
        if part.init then part.init(state) end
      end
    end,
    func = function(input, seg, env)
      -- Even inactive handlers may need to invalidate composition caches.
      for i, part in ipairs(parts) do part.func(input, seg, env[i]) end
    end,
    fini = function(env)
      for i, part in ipairs(parts) do
        if part.fini then part.fini(env[i]) end
      end
    end,
  }
end

local numeric = require("finput_numeric").translator
local symbols = require("finput_symbols").translator
return {
  composition = group(require("finput_segments").translator, require("finput_raw").translator),
  zh = group(numeric, require("finput_punctuation").chinese, symbols),
  ja = group(numeric, symbols),
}
