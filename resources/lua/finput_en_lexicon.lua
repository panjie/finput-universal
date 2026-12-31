-- Read-only offline English lexicon backed by data/finput_en.tsv (sourced from
-- dicts/finput_en.tsv). Kept as a dependency-free leaf module so segmenters,
-- translators, filters, and correction passes can query it without cycles.
local M = {}
local vocab

function M.load()
  if vocab ~= nil then return vocab end
  vocab = {}
  local file = io.open((os.getenv("FINPUT_DATA") or "data") .. "/finput_en.tsv", "rb")
  if not file then return vocab end
  for line in file:lines() do
    local line = line:gsub("\r$", "")
    if line ~= "" and line:sub(1, 1) ~= "#" then
      local key, display = line:match("^([a-z]+)\t([^\t]+)$")
      if key and display then
        vocab[key] = display
      elseif line:match("^[a-z]+$") then
        vocab[line] = line
      end
    end
  end
  file:close()
  return vocab
end

function M.lookup(input)
  if not input or #input < 3 or #input > 32 or not input:match("^[a-z]+$") then return nil end
  return M.load()[input]
end

return M
