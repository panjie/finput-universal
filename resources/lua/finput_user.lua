-- Built-in safe host for the single-file user customization script:
--   profile/lua/finput_user_custom.lua
--
-- Keeps user customizations isolated in one file outside the packaged data\lua\
-- directory so Finput upgrades never overwrite user logic and syntax/runtime
-- errors never break normal Chinese or Japanese input.
local M = {}

local words_ok, words_mod = pcall(require, "finput_words")

local kRejected, kAccepted, kNoop = 0, 1, 2
local cmd_tag = "finput_user_cmd"
local user_rel_path = (os.getenv("FINPUT_PROFILE") or "profile") .. "/lua/finput_user_custom.lua"

local loaded = false
local user_mod = nil
local non_alpha_prefixes = {}
local has_non_alpha_prefixes = false
local command_names = {}
local app_theme_map = nil
local app_theme_default = nil
local app_options_map = nil
local app_options_default = nil
local global_punct = nil
local app_punct_map = nil
local app_punct_default = nil
local blocklist_set = nil
local pangu_all = false
local pangu_apps = nil
local last_appearance_sig = nil
local last_applied_app_id = nil
local last_theme_applied_by_app = false
local hash_cache = {}
local error_logged = {}

local function log_msg(level, msg)
  local text = "[finput_user] " .. tostring(msg)
  if log then
    local fn = log[level] or log.error or log.warning or log.info
    if fn then pcall(fn, text) end
  end
end

local function log_error_once(key, err)
  local sig = key .. ":" .. tostring(err)
  if error_logged[sig] then return end
  error_logged[sig] = true
  log_msg("error", key .. ": " .. tostring(err))
end

-- Exact 64-bit FNV-1a hash matching native/tip.hpp's applicationBucket():
-- lowercase process filename hashed over UTF-16 code units.
local function app_hash(exe_name)
  if type(exe_name) ~= "string" or exe_name == "" then return "" end
  local cached = hash_cache[exe_name]
  if cached then return cached end
  -- Match the Linux frontend's canonical Windows-style process name.
  local lower = exe_name:lower():gsub("^.*[/\\]", ""):gsub("%.desktop$", "")
  if lower == "" then return "" end
  if not lower:match("%.exe$") then lower = lower .. ".exe" end
  local h = 0xcbf29ce484222325
  if utf8 and utf8.codes then
    local ok = pcall(function()
      for _, cp in utf8.codes(lower) do
        if cp <= 0xFFFF then
          h = (h ~ cp) * 0x100000001b3
        else
          local u = cp - 0x10000
          local hi = 0xD800 + (u >> 10)
          local lo = 0xDC00 + (u & 0x3FF)
          h = (h ~ hi) * 0x100000001b3
          h = (h ~ lo) * 0x100000001b3
        end
      end
    end)
    if not ok then
      h = 0xcbf29ce484222325
      for i = 1, #lower do
        h = (h ~ lower:byte(i)) * 0x100000001b3
      end
    end
  else
    for i = 1, #lower do
      h = (h ~ lower:byte(i)) * 0x100000001b3
    end
  end
  local result = string.format("%016x", h)
  hash_cache[exe_name] = result
  return result
end

local function char_class(cp)
  if (cp >= 0x30 and cp <= 0x39) or
      (cp >= 0x41 and cp <= 0x5A) or
      (cp >= 0x61 and cp <= 0x7A) then
    return "latin"
  end
  if (cp >= 0x4E00 and cp <= 0x9FFF) or
      (cp >= 0x3400 and cp <= 0x4DBF) or
      (cp >= 0x3040 and cp <= 0x309F) or
      (cp >= 0x30A0 and cp <= 0x30FF) or
      (cp >= 0x20000 and cp <= 0x2FA1F) then
    return "cjk"
  end
  return "other"
end

local function last_codepoint(s)
  if type(s) ~= "string" or s == "" or not utf8 or not utf8.codes then return nil end
  local last_cp
  pcall(function()
    for _, cp in utf8.codes(s) do last_cp = cp end
  end)
  return last_cp
end

-- Insert a single space at CJK <-> ASCII alphanumeric boundaries (internal
-- and optionally against left surrounding context). Never doubles spaces.
local function pangu_space(text, left_ctx)
  if type(text) ~= "string" or text == "" or not utf8 or not utf8.codes then
    return text
  end
  local out = {}
  local prev_cls = nil
  if type(left_ctx) == "string" and left_ctx ~= "" then
    local lcp = last_codepoint(left_ctx)
    if lcp then prev_cls = char_class(lcp) end
  end
  local ok = pcall(function()
    for _, cp in utf8.codes(text) do
      local cls = char_class(cp)
      if (prev_cls == "cjk" and cls == "latin") or (prev_cls == "latin" and cls == "cjk") then
        out[#out + 1] = " "
      end
      out[#out + 1] = utf8.char(cp)
      prev_cls = cls
    end
  end)
  if not ok then return text end
  return table.concat(out)
end

local api = {
  kRejected = kRejected,
  kAccepted = kAccepted,
  kNoop = kNoop,
  cmd_tag = cmd_tag,
  app_hash = app_hash,
  pangu_space = pangu_space,
}

function api.app_id(ctx)
  if not ctx then return "" end
  return ctx:get_property("finput_application") or ""
end

function api.app_is(ctx, target)
  local current = api.app_id(ctx)
  if current == "" then return false end
  if type(target) == "string" then
    return current == app_hash(target)
  elseif type(target) == "table" then
    for _, name in ipairs(target) do
      if type(name) == "string" and current == app_hash(name) then
        return true
      end
    end
  end
  return false
end

function api.lang(env)
  local id = env and env.engine and env.engine.schema and env.engine.schema.schema_id or ""
  if id == "finput_ja" then return "ja" end
  if id == "finput_zh" then return "zh" end
  return id
end

function api.context(ctx)
  if not ctx then return "", "" end
  local left = ctx:get_property("finput_surrounding_context") or ""
  if left == "\x01" then left = "" end
  local right = ctx:get_property("finput_right_context") or ""
  return left, right
end

function api.candidate(seg, text, comment, kind)
  local s = seg and seg.start or 0
  local e = seg and seg._end or 0
  return Candidate(kind or "finput_associate", s, e, tostring(text), comment or "")
end

function api.shadow(cand, text, comment, kind)
  if not cand then return nil end
  return ShadowCandidate(cand, kind or cand.type, text or "", comment or cand.comment)
end

function api.log(msg) log_msg("info", msg) end
function api.warn(msg) log_msg("warning", msg) end
function api.error(msg) log_msg("error", msg) end

local function safe_theme_token(v)
  if type(v) ~= "string" or #v == 0 or #v > 64 then return nil end
  if not v:match("^[A-Za-z0-9._-]+$") then return nil end
  return v
end

-- Request an asynchronous theme/mode/effect switch handled by FinputEngine.exe
-- via `Finput.Settings.exe --set-theme/--set-mode/--set-effect`.
-- Deduplicates identical consecutive requests unless opts.force == true.
function api.set_appearance(ctx, opts)
  if not ctx or type(opts) ~= "table" then return false end
  if opts.restore == true then
    last_appearance_sig = nil
    ctx:set_property("finput_user_appearance", "restore=1")
    return true
  end
  local parts = {}
  local theme = safe_theme_token(opts.theme)
  local mode = safe_theme_token(opts.mode)
  local effect = safe_theme_token(opts.effect)
  if theme then parts[#parts + 1] = "theme=" .. theme end
  if mode then parts[#parts + 1] = "mode=" .. mode end
  if effect then parts[#parts + 1] = "effect=" .. effect end
  if #parts == 0 then return false end
  if opts.ephemeral == true then parts[#parts + 1] = "ephemeral=1" end
  local payload = table.concat(parts, "\t")
  if not opts.force and payload == last_appearance_sig then
    return true
  end
  last_appearance_sig = payload
  ctx:set_property("finput_user_appearance", payload)
  return true
end

function api.set_theme(ctx, theme, opts)
  local req = {
    theme = theme,
    mode = type(opts) == "table" and opts.mode or nil,
    effect = type(opts) == "table" and opts.effect or nil,
    force = type(opts) == "table" and opts.force or false,
  }
  return api.set_appearance(ctx, req)
end

function api.set_mode(ctx, mode, force)
  return api.set_appearance(ctx, { mode = mode, force = force == true })
end

function api.set_effect(ctx, effect, force)
  return api.set_appearance(ctx, { effect = effect, force = force == true })
end

M.api = api

local function read_user_source()
  local fh, chunk_name = nil, nil
  if rime_api and rime_api.get_user_data_dir then
    local ok, dir = pcall(rime_api.get_user_data_dir)
    if ok and type(dir) == "string" and dir ~= "" then
      local full = dir .. "/lua/finput_user_custom.lua"
      fh = io.open(full, "rb")
      if fh then chunk_name = "@" .. full end
    end
  end
  if not fh then
    fh = io.open(user_rel_path, "rb")
    if fh then chunk_name = "@" .. user_rel_path end
  end
  if not fh then return nil, nil end
  local src = fh:read("*a")
  fh:close()
  if not src then return nil, nil end
  -- Strip UTF-8 BOM gracefully so Windows Notepad / PowerShell edits never fail.
  if src:sub(1, 3) == "\239\187\191" then
    src = src:sub(4)
  end
  return src, chunk_name
end

local function is_non_alpha_prefix(ch)
  if type(ch) ~= "string" or #ch ~= 1 then return false end
  local b = ch:byte(1)
  if b < 0x21 or b > 0x7e then return false end
  if (b >= 0x41 and b <= 0x5a) or (b >= 0x61 and b <= 0x7a) or (b >= 0x30 and b <= 0x39) then
    return false
  end
  return true
end

local function register_prefixes_and_commands(mod)
  non_alpha_prefixes = {}
  has_non_alpha_prefixes = false
  command_names = {}
  if type(mod) ~= "table" then return end
  if type(mod.prefixes) == "table" then
    for _, p in ipairs(mod.prefixes) do
      if is_non_alpha_prefix(p) then
        non_alpha_prefixes[p] = true
        has_non_alpha_prefixes = true
      end
    end
  end
  if type(mod.snippets) == "table" then
    for trigger in pairs(mod.snippets) do
      if type(trigger) == "string" and #trigger >= 2 then
        local first = trigger:sub(1, 1)
        if is_non_alpha_prefix(first) then
          non_alpha_prefixes[first] = true
          has_non_alpha_prefixes = true
        end
      end
    end
  end
  if type(mod.commands) == "table" then
    for name, fn in pairs(mod.commands) do
      if type(name) == "string" and #name >= 2 and type(fn) == "function" then
        command_names[#command_names + 1] = name
        local first = name:sub(1, 1)
        if is_non_alpha_prefix(first) then
          non_alpha_prefixes[first] = true
          has_non_alpha_prefixes = true
        end
      end
    end
    -- Longest command name first so /datetime beats /date.
    table.sort(command_names, function(a, b)
      if #a ~= #b then return #a > #b end
      return a < b
    end)
  end
end

local function normalize_appearance_rule(spec)
  if type(spec) == "string" then
    return { theme = spec }
  elseif type(spec) == "table" then
    return spec
  end
  return nil
end

local function register_app_themes(mod)
  app_theme_map = nil
  app_theme_default = nil
  last_appearance_sig = nil
  last_applied_app_id = nil
  last_theme_applied_by_app = false
  if type(mod) ~= "table" or type(mod.app_themes) ~= "table" then return end
  local map = {}
  local any = false
  for key, spec in pairs(mod.app_themes) do
    local rule = normalize_appearance_rule(spec)
    if rule and type(key) == "string" and key ~= "" then
      if key == "default" or key == "*" then
        app_theme_default = rule
      else
        map[app_hash(key)] = rule
        any = true
      end
    end
  end
  if any or app_theme_default then
    app_theme_map = map
  end
end

local function sanitize_option_table(tbl)
  if type(tbl) ~= "table" then return nil end
  local out = {}
  local any = false
  for k, v in pairs(tbl) do
    if type(k) == "string" and k ~= "" and type(v) == "boolean" then
      out[k] = v
      any = true
    end
  end
  return any and out or nil
end

local function register_app_options(mod)
  app_options_map = nil
  app_options_default = nil
  if type(mod) ~= "table" or type(mod.app_options) ~= "table" then return end
  local map = {}
  local any = false
  for key, spec in pairs(mod.app_options) do
    local rule = sanitize_option_table(spec)
    if rule and type(key) == "string" and key ~= "" then
      if key == "default" or key == "*" then
        app_options_default = rule
      else
        map[app_hash(key)] = rule
        any = true
      end
    end
  end
  if any or app_options_default then
    app_options_map = map
  end
end

local function sanitize_punct_table(tbl)
  if type(tbl) ~= "table" then return nil end
  local out = {}
  local any = false
  for ch, val in pairs(tbl) do
    if is_non_alpha_prefix(ch) and (type(val) == "string" or type(val) == "table" or type(val) == "function") then
      out[ch] = val
      any = true
    end
  end
  return any and out or nil
end

local function register_punct(mod)
  global_punct = nil
  app_punct_map = nil
  app_punct_default = nil
  if type(mod) ~= "table" then return end
  global_punct = sanitize_punct_table(mod.punct)
  if type(mod.app_punct) == "table" then
    local map = {}
    local any = false
    for key, spec in pairs(mod.app_punct) do
      local rule = sanitize_punct_table(spec)
      if rule and type(key) == "string" and key ~= "" then
        if key == "default" or key == "*" then
          app_punct_default = rule
        else
          map[app_hash(key)] = rule
          any = true
        end
      end
    end
    if any or app_punct_default then
      app_punct_map = map
    end
  end
end

local function register_blocklist(mod)
  blocklist_set = nil
  if type(mod) ~= "table" or type(mod.blocklist) ~= "table" then return end
  local set = {}
  local any = false
  for k, v in pairs(mod.blocklist) do
    if type(k) == "number" and type(v) == "string" and v ~= "" then
      set[v] = true
      any = true
    elseif type(k) == "string" and k ~= "" and v == true then
      set[k] = true
      any = true
    end
  end
  if any then blocklist_set = set end
end

local function register_pangu(mod)
  pangu_all = false
  pangu_apps = nil
  if type(mod) ~= "table" then return end
  if mod.pangu == true then
    pangu_all = true
  elseif type(mod.pangu) == "table" then
    local set = {}
    local any = false
    for _, name in ipairs(mod.pangu) do
      if type(name) == "string" and name ~= "" then
        set[app_hash(name)] = true
        any = true
      end
    end
    if any then pangu_apps = set end
  end
end

local function ensure_loaded()
  if loaded then return user_mod end
  loaded = true
  user_mod = nil
  non_alpha_prefixes = {}
  has_non_alpha_prefixes = false
  command_names = {}
  app_theme_map = nil
  app_theme_default = nil
  app_options_map = nil
  app_options_default = nil
  global_punct = nil
  app_punct_map = nil
  app_punct_default = nil
  blocklist_set = nil
  pangu_all = false
  pangu_apps = nil
  last_appearance_sig = nil
  last_applied_app_id = nil
  last_theme_applied_by_app = false

  local src, chunk_name = read_user_source()
  if not src then return nil end

  local chunk, syntax_err = load(src, chunk_name, "t")
  if not chunk then
    log_error_once("syntax", syntax_err)
    return nil
  end

  local ok, exported = pcall(chunk, api)
  if not ok then
    log_error_once("load", exported)
    return nil
  end

  if type(exported) == "function" then
    local ok2, built = pcall(exported, api)
    if not ok2 then
      log_error_once("factory", built)
      return nil
    end
    exported = built
  end

  if exported == nil then return nil end
  if type(exported) ~= "table" then
    log_error_once("return", "expected table or function returning table, got " .. type(exported))
    return nil
  end

  user_mod = exported
  register_prefixes_and_commands(user_mod)
  register_app_themes(user_mod)
  register_app_options(user_mod)
  register_punct(user_mod)
  register_blocklist(user_mod)
  register_pangu(user_mod)
  return user_mod
end

function M.config()
  local mod = ensure_loaded()
  return mod and type(mod.config) == "table" and mod.config or nil
end

local function in_raw_mode(input)
  if not input or input == "" then return false end
  local open = input:match(".*()\x1e")
  if not open then return false end
  local close = input:match(".*()\x1f")
  return not close or open > close
end

local function has_cmd_prefix(input)
  return has_non_alpha_prefixes and type(input) == "string" and #input > 0 and
      non_alpha_prefixes[input:sub(1, 1)] == true
end

local function normalize_key_result(res)
  if res == nil or res == false then return kNoop end
  if res == true then return kAccepted end
  if res == kRejected or res == kAccepted or res == kNoop then return res end
  if res == "reject" then return kRejected end
  if res == "accept" then return kAccepted end
  if res == "noop" then return kNoop end
  return kNoop
end

local function match_command(mod, input)
  if not mod or type(mod.commands) ~= "table" or #command_names == 0 then return nil, nil, false end
  for i = 1, #command_names do
    local name = command_names[i]
    local nlen = #name
    if input == name then
      return name, "", false
    elseif #input > nlen and input:sub(1, nlen) == name then
      local sep = input:sub(nlen + 1, nlen + 1)
      if sep == ":" or sep == "=" then
        return name, input:sub(nlen + 2), true
      elseif sep == "+" or sep == "-" then
        return name, input:sub(nlen + 1), true
      end
    end
  end
  return nil, nil, false
end

local function has_trigger_continuation(mod, next_input)
  local len = #next_input
  if mod and type(mod.snippets) == "table" then
    if mod.snippets[next_input] ~= nil then return true end
    for trigger in pairs(mod.snippets) do
      if type(trigger) == "string" and #trigger >= len and trigger:sub(1, len) == next_input then
        return true
      end
    end
  end
  if #command_names > 0 then
    for i = 1, #command_names do
      local name = command_names[i]
      if #name >= len and name:sub(1, len) == next_input then
        return true
      end
    end
  end
  return false
end

local function apply_app_options(ctx, env)
  if not app_options_map then return end
  local app = ctx:get_property("finput_application") or ""
  if app ~= env.user_opt_app then
    env.user_opt_baseline = env.user_opt_baseline or {}
    local prev = env.user_opt_active
    local next_rule = app ~= "" and (app_options_map[app] or app_options_default) or nil
    if prev then
      for k in pairs(prev) do
        if not (next_rule and next_rule[k] ~= nil) then
          local base = env.user_opt_baseline[k]
          if base ~= nil and ctx:get_option(k) ~= base then
            ctx:set_option(k, base)
          end
          env.user_opt_baseline[k] = nil
        end
      end
    end
    if next_rule then
      for k, v in pairs(next_rule) do
        if env.user_opt_baseline[k] == nil then
          env.user_opt_baseline[k] = ctx:get_option(k)
        end
        if ctx:get_option(k) ~= v then
          ctx:set_option(k, v)
        end
      end
    end
    env.user_opt_app = app
    env.user_opt_active = next_rule
  elseif env.user_opt_active then
    -- Keep per-app options pinned even when engine.hpp re-syncs appearance options
    -- (such as finput_hide_emoji) at the start of a new reading.
    for k, v in pairs(env.user_opt_active) do
      if ctx:get_option(k) ~= v then
        ctx:set_option(k, v)
      end
    end
  end
end

local function resolve_punct_rule(ctx, ch)
  local app = ctx:get_property("finput_application") or ""
  if app_punct_map and app ~= "" then
    local app_tbl = app_punct_map[app]
    if app_tbl and app_tbl[ch] ~= nil then
      return app_tbl[ch], true
    end
  end
  if app_punct_default and app_punct_default[ch] ~= nil then
    return app_punct_default[ch], false
  end
  if global_punct and global_punct[ch] ~= nil then
    return global_punct[ch], false
  end
  return nil, false
end

local function pangu_active_for(ctx)
  if pangu_all then return true end
  if not pangu_apps then return false end
  local app = ctx:get_property("finput_application") or ""
  return app ~= "" and pangu_apps[app] == true
end

local processor, segmentor, translator, filter = {}, {}, {}, {}

function processor.init(env)
  if words_ok and words_mod and words_mod.paging then
    words_mod.paging.init(env)
  end
  local mod = ensure_loaded()
  if not mod then return end
  if type(mod.init) == "function" then
    local ok, err = pcall(mod.init, env, api)
    if not ok then log_error_once("init", err) end
  end
  if type(mod.on_commit) == "function" then
    local ctx = env.engine.context
    env.user_commit_conn = ctx.commit_notifier:connect(function(c)
      local text = c:get_commit_text() or ""
      local ok, err = pcall(mod.on_commit, text, c, env, api)
      if not ok then log_error_once("on_commit", err) end
    end)
  end
end

function processor.fini(env)
  if env.user_commit_conn then
    env.user_commit_conn:disconnect()
    env.user_commit_conn = nil
  end
  local mod = user_mod
  if mod and type(mod.fini) == "function" then
    local ok, err = pcall(mod.fini, env, api)
    if not ok then log_error_once("fini", err) end
  end
end

local function apply_punct_spec(ctx, env, ch, punct_spec, has_input)
  local resolved = punct_spec
  if type(resolved) == "function" then
    local ok, r = pcall(resolved, ctx, env, api)
    if not ok then
      log_error_once("punct:" .. ch, r)
      return nil
    end
    resolved = r
  end
  if type(resolved) == "string" then
    if resolved == "" then return nil end
    if has_input and ctx:is_composing() then ctx:commit() end
    if words_ok and words_mod and words_mod.interrupt then
      words_mod.interrupt(ctx)
    end
    env.engine:commit_text(resolved)
    return kAccepted
  elseif type(resolved) == "table" and #resolved > 0 then
    if has_input and ctx:is_composing() then ctx:commit() end
    ctx:set_property("finput_user_punct", ch)
    ctx:push_input(ch)
    return kAccepted
  end
  return nil
end

function processor.func(key, env)
  local mod = ensure_loaded()
  if not mod then return kNoop end

  local ctx = env.engine.context
  if not key:release() then
    if app_theme_map then
      local app = ctx:get_property("finput_application") or ""
      if app ~= "" and app ~= last_applied_app_id then
        last_applied_app_id = app
        local rule = app_theme_map[app] or app_theme_default
        if rule then
          last_theme_applied_by_app = true
          api.set_appearance(ctx, {
            theme = rule.theme,
            mode = rule.mode,
            effect = rule.effect,
            ephemeral = true,
            force = true,
          })
        else
          last_appearance_sig = nil
          if last_theme_applied_by_app then
            last_theme_applied_by_app = false
            api.set_appearance(ctx, { restore = true })
          end
        end
      end
    end
    apply_app_options(ctx, env)
  end

  if type(mod.on_key) == "function" then
    local ok, res = pcall(mod.on_key, key, env, api)
    if not ok then
      log_error_once("on_key", res)
    else
      local norm = normalize_key_result(res)
      if norm ~= kNoop then return norm end
    end
  end

  if key:release() or key:ctrl() or key:alt() or key:super() or key:caps() then
    return kNoop
  end

  if ctx:get_option("ascii_mode") or ctx:get_property("finput_segment_layout") ~= "" then
    return kNoop
  end
  local input = ctx.input or ""
  if in_raw_mode(input) then return kNoop end

  local kc = key.keycode
  if kc < 0x21 or kc > 0x7e then return kNoop end
  local ch = string.char(kc)
  local code = key:repr()
  local is_ja = env.engine.schema.schema_id == "finput_ja"

  -- The current custom punct menu owns its selection until confirmed.
  -- Commit it before starting the next reading, numeric input, or another custom punct.
  if input ~= "" and ctx:get_property("finput_user_punct") == input then
    if (code == env.prev or code == env.next) and
        words_ok and words_mod and words_mod.paging and
        words_mod.paging.func(key, env) == kAccepted then
      return kAccepted
    end
    if kc >= 0x30 and kc <= 0x39 then
      if not is_ja or ctx:get_option("finput_ja_direct_select") then
        return kNoop
      end
      if ctx:has_menu() then ctx:commit() end
      ctx:set_property("finput_user_punct", "")
      return kNoop
    end
    if ctx:has_menu() then ctx:commit() end
    ctx:set_property("finput_user_punct", "")
    input = ctx.input or ""
    if input ~= "" then return kNoop end
  end

  if input == "" then
    ctx:set_property("finput_user_punct", "")
    local punct_spec, is_app_specific = resolve_punct_rule(ctx, ch)
    local is_cmd_prefix = has_non_alpha_prefixes and non_alpha_prefixes[ch] == true
    -- App-specific punct overrides command prefix for that app; otherwise command
    -- prefixes take precedence over global/default punct.
    if punct_spec ~= nil and (is_app_specific or not is_cmd_prefix) then
      local handled = apply_punct_spec(ctx, env, ch, punct_spec, false)
      if handled then return handled end
      return kNoop
    end
    if is_cmd_prefix then
      ctx:push_input(ch)
      return kAccepted
    end
    return kNoop
  end

  if not has_cmd_prefix(input) then
    -- Allow custom punct / app_punct at the end of an active reading too, while
    -- preserving syllable delimiters, numeric expressions, Japanese decimals and paging.
    if is_non_alpha_prefix(ch) and ch ~= "'" and not (is_ja and (ch == "-" or ch == "_")) then
      local seg = ctx.composition:back()
      local is_numeric_seg = seg and seg:has_tag("finput_numeric")
      local is_ja_decimal = is_ja and ch == "." and
          (input:match("^%d+$") ~= nil or
           (input:match("^%d+%.[0-9.]*%d$") ~= nil and not input:find("%.%.", 1, true)))
      if not is_numeric_seg and not is_ja_decimal then
        local punct_spec = resolve_punct_rule(ctx, ch)
        if punct_spec ~= nil then
          if (code == env.prev or code == env.next) and ctx:has_menu() and
              words_ok and words_mod and words_mod.paging and
              words_mod.paging.func(key, env) == kAccepted then
            return kAccepted
          end
          local handled = apply_punct_spec(ctx, env, ch, punct_spec, true)
          if handled then return handled end
        end
      end
    end
    return kNoop
  end

  -- Keep digits usable as candidate selectors unless:
  -- 1) we are inside a parameterized command argument (/date+3, /repeat:8:-), OR
  -- 2) the digit extends a snippet/command trigger name, OR
  -- 3) the prefix was explicitly declared in mod.prefixes for freeform commands.
  if kc >= 0x30 and kc <= 0x39 then
    local next_input = input .. ch
    local _, _, in_cmd_arg = match_command(mod, next_input)
    local allow_digit = in_cmd_arg or has_trigger_continuation(mod, next_input)
    if not allow_digit and type(mod.prefixes) == "table" then
      local first = input:sub(1, 1)
      for _, p in ipairs(mod.prefixes) do
        if p == first then
          allow_digit = true
          break
        end
      end
    end
    if not allow_digit then
      -- In standard Japanese mode (finput_ja_direct_select == false), speller/alphabet
      -- contains 0-9, so returning kNoop would append the digit to /cmd instead of
      -- selecting a candidate. Select directly here and consume the key.
      if is_ja and not ctx:get_option("finput_ja_direct_select") then
        local slot = (kc - 0x30 + 9) % 10
        if words_ok and words_mod and words_mod.commit_slot then
          words_mod.commit_slot(ctx, env, slot)
        end
        return kAccepted
      end
      return kNoop
    end
  end

  return ctx:push_input(ch) and kAccepted or kNoop
end

function segmentor.func(segmentation, env)
  local mod = ensure_loaded()
  if not mod then return true end

  if type(mod.on_segment) == "function" then
    local ok, res = pcall(mod.on_segment, segmentation, env, api)
    if not ok then
      log_error_once("on_segment", res)
    elseif res == false then
      return false
    end
  end

  local input = segmentation.input or ""
  local ctx = env.engine.context
  local punct_key = ctx:get_property("finput_user_punct") or ""
  local is_punct_menu = punct_key ~= "" and input == punct_key
  if not is_punct_menu and not has_cmd_prefix(input) then return true end

  local start = segmentation:get_current_start_position()
  if start == 0 and #input > 0 then
    local seg = Segment(0, #input)
    seg.tags = Set({cmd_tag})
    segmentation:add_segment(seg)
    return false
  end
  return true
end

local function emit_value(seg, val, default_comment, yield_fn)
  if val == nil then return end
  local t = type(val)
  if t == "string" then
    if val ~= "" then
      yield_fn(Candidate("finput_associate", seg.start, seg._end, val, default_comment or ""))
    end
  elseif t == "userdata" then
    yield_fn(val)
  elseif t == "table" then
    if val.text ~= nil then
      local cand = Candidate(
        val.type or "finput_associate",
        seg.start,
        seg._end,
        tostring(val.text),
        val.comment or default_comment or ""
      )
      if type(val.quality) == "number" then cand.quality = val.quality end
      yield_fn(cand)
    else
      for _, item in ipairs(val) do
        emit_value(seg, item, default_comment, yield_fn)
      end
    end
  end
end

local function eval_snippet(spec, ctx, env, input)
  if type(spec) == "function" then
    local ok, res = pcall(spec, ctx, env, input, api)
    if not ok then
      log_error_once("snippet:" .. tostring(input), res)
      return nil
    end
    return res
  end
  return spec
end

function translator.func(input, seg, env)
  local mod = ensure_loaded()
  if not mod then return end
  if not input or input == "" then return end

  local ctx = env.engine.context
  local is_cmd = seg:has_tag(cmd_tag)

  -- Handle custom punctuation menu (table value in punct / app_punct).
  local punct_key = ctx:get_property("finput_user_punct") or ""
  if is_cmd and punct_key ~= "" and input == punct_key then
    local spec = resolve_punct_rule(ctx, punct_key)
    if type(spec) == "function" then
      local ok, r = pcall(spec, ctx, env, api)
      if not ok then
        log_error_once("punct:" .. punct_key, r)
        spec = nil
      else
        spec = r
      end
    end
    if type(spec) == "table" then
      emit_value(seg, spec, "", yield)
      return
    end
  end

  -- Parameterized commands (exact match or with separator : / = / + / -).
  if #command_names > 0 then
    local cmd_name, cmd_arg = match_command(mod, input)
    if cmd_name then
      local ok, res = pcall(mod.commands[cmd_name], cmd_arg, ctx, env, api)
      if not ok then
        log_error_once("command:" .. cmd_name, res)
      elseif res ~= nil then
        emit_value(seg, res, "", yield)
      end
    elseif is_cmd then
      -- Prefix autocomplete for commands whose zero-arg invocation produces a preview.
      local len = #input
      local matches = {}
      for i = 1, #command_names do
        local name = command_names[i]
        if #name > len and name:sub(1, len) == input then
          matches[#matches + 1] = name
        end
      end
      table.sort(matches)
      for i = 1, math.min(#matches, 12) do
        local name = matches[i]
        local ok, res = pcall(mod.commands[name], "", ctx, env, api)
        if not ok then
          log_error_once("command:" .. name, res)
        elseif res ~= nil then
          emit_value(seg, res, "", yield)
        end
      end
    end
  end

  if type(mod.snippets) == "table" then
    local exact = mod.snippets[input]
    if exact ~= nil then
      emit_value(seg, eval_snippet(exact, ctx, env, input), "", yield)
    end
    if is_cmd then
      local matches = {}
      local len = #input
      for trigger in pairs(mod.snippets) do
        if type(trigger) == "string" and trigger ~= input and
            #trigger > len and trigger:sub(1, len) == input then
          matches[#matches + 1] = trigger
        end
      end
      table.sort(matches)
      for i = 1, math.min(#matches, 12) do
        local trigger = matches[i]
        emit_value(seg, eval_snippet(mod.snippets[trigger], ctx, env, trigger), "", yield)
      end
    end
  end

  if type(mod.on_translate) == "function" then
    local emitted = {}
    local function collect(c) emitted[#emitted + 1] = c end
    local function emit(text_or_cand, comment, kind, quality)
      if type(text_or_cand) == "userdata" then
        collect(text_or_cand)
      elseif type(text_or_cand) == "string" and text_or_cand ~= "" then
        local c = Candidate(kind or "finput_associate", seg.start, seg._end, text_or_cand, comment or "")
        if type(quality) == "number" then c.quality = quality end
        collect(c)
      elseif type(text_or_cand) == "table" then
        emit_value(seg, text_or_cand, comment, collect)
      end
    end
    local ok, res = pcall(mod.on_translate, input, seg, env, emit, api)
    if not ok then
      log_error_once("on_translate", res)
    else
      for _, c in ipairs(emitted) do yield(c) end
      if res ~= nil then
        emit_value(seg, res, "", yield)
      end
    end
  end

  -- In command mode, always offer the raw typed prefix as a fallback candidate
  -- so pressing Space/Enter never gets stuck when no snippet/command matches.
  if is_cmd then
    yield(Candidate("finput_associate", seg.start, seg._end, input, ""))
  end
end

function filter.tags_match(seg, env)
  local mod = ensure_loaded()
  if not mod then return false end
  return blocklist_set ~= nil or pangu_all or pangu_apps ~= nil or
      type(mod.on_filter) == "function" or type(mod.filter_stream) == "function"
end

function filter.func(stream, env)
  local mod = ensure_loaded()
  if not mod then
    for cand in stream:iter() do yield(cand) end
    return
  end

  local ctx = env.engine.context
  local seg = ctx.composition:back()
  local do_pangu = pangu_active_for(ctx) and
      not ctx:get_option("ascii_mode") and
      ctx:get_property("finput_segment_layout") == "" and
      not (seg and (seg:has_tag(cmd_tag) or seg:has_tag("finput_numeric") or seg:has_tag("finput_raw")))
  local left_ctx = do_pangu and (api.context(ctx)) or ""

  local function apply_builtin_transforms(cand)
    if blocklist_set and blocklist_set[cand.text] then
      return nil
    end
    if do_pangu and cand.text and cand.text ~= "" then
      local spaced = pangu_space(cand.text, left_ctx)
      if spaced ~= cand.text then
        return ShadowCandidate(cand, cand.type, spaced, cand.comment)
      end
    end
    return cand
  end

  if type(mod.filter_stream) == "function" then
    -- The underlying translation is single-pass. Track consumed originals
    -- lazily so a failing extension cannot discard a prefetched page.
    local pending, emitted = {}, {}
    local function read()
      for cand in stream:iter() do
        pending[#pending + 1] = cand
        coroutine.yield(cand)
      end
    end
    local next_cand = coroutine.wrap(read)
    local exhausted = false
    local view = { iter = function()
      return function()
        if exhausted then return end
        local cand = next_cand()
        exhausted = not cand
        return cand
      end
    end }
    local function wrapped_yield(cand)
      local out = apply_builtin_transforms(cand)
      if out then
        emitted[cand.text] = true
        yield(out)
      end
    end
    local ok, err = pcall(mod.filter_stream, view, env, wrapped_yield, api)
    if not ok then
      log_error_once("filter_stream", err)
      for _, cand in ipairs(pending) do
        if not emitted[cand.text] then wrapped_yield(cand) end
      end
      for cand in view:iter() do
        if not emitted[cand.text] then wrapped_yield(cand) end
      end
    end
    return
  end

  local on_filter = type(mod.on_filter) == "function" and mod.on_filter or nil
  for cand in stream:iter() do
    local base = apply_builtin_transforms(cand)
    if base then
      if not on_filter then
        yield(base)
      else
        local emitted = {}
        local function emit(item, comment, kind)
          if type(item) == "userdata" then
            emitted[#emitted + 1] = item
          elseif type(item) == "string" and item ~= "" then
            emitted[#emitted + 1] = Candidate(kind or "finput_associate", base.start, base._end, item, comment or "")
          end
        end
        local ok, res = pcall(on_filter, base, ctx, env, emit, api)
        if not ok then
          log_error_once("on_filter", res)
          yield(base)
        else
          if res == nil or res == true then
            yield(base)
          elseif type(res) == "string" then
            yield(ShadowCandidate(base, base.type, res, base.comment))
          elseif type(res) == "userdata" then
            yield(res)
          end
          -- res == false drops the candidate while still allowing emit() replacements.
          for _, extra in ipairs(emitted) do
            yield(extra)
          end
        end
      end
    end
  end
end

M.processor = processor
M.segmentor = segmentor
M.translator = translator
M.filter = filter

return M
