-- SPDX-License-Identifier: GPL-2.0-or-later

-- @file
-- @brief Display saved darktable metadata in Geeqie's info sidebar.
-- @details Install with darktable-info.py in the Geeqie configuration's lua
-- directory. Alias this script as darktable-rating.lua, darktable-tags.lua, etc.
-- Requires Lua and Python 3. Reads saved metadata only; never edits any files.

local source = debug.getinfo(1, "S").source:sub(2)
local directory = source:match("^(.*[/\\])") or ""
local field = source:match("darktable%-([%w%-]+)%.lua$") or "status"
local path = Image:get_path()
local now = os.time()
-- Geeqie shares its Lua state between display entries. Reuse a single sidecar
-- read for entries requested in the same second; expire it for later refreshes.
local cache = _G.geeqie_darktable_sidebar_cache
if not cache or cache.path ~= path or cache.time ~= now then
	local function quote(value)
		return "'" .. value:gsub("'", "'\\''") .. "'"
	end
	local report = {}
	local pipe = io.popen("python3 " .. quote(directory .. "darktable-info.py") .. " " .. quote(path), "r")
	if pipe then
		for line in pipe:lines() do
			local key, value = line:match("^([^\t]+)\t(.*)$")
			if key then report[key] = value end
			end
		if not pipe:close() then report = {} end
		end
	cache = {path = path, time = now, report = report}
	_G.geeqie_darktable_sidebar_cache = cache
	end
local report = cache.report
-- Preserve the metadata fallback for RAW sidecars associated by Geeqie under
-- other naming conventions. An invalid explicit sidecar must not fall back.
local exif = report.source == "missing" and Image:get_exif() or nil
if report.darktable == "no" then
	local found = false
	if exif then
		for _, key in ipairs({"xmp_version", "history_current_hash", "history_basic_hash", "history_auto_hash"}) do
			local value = exif:get_datum("Xmp.darktable." .. key)
			if value and value ~= "" then found = true; break end
			end
		end
	if not found then return "" end
	end
if field ~= "status" then
	local value = report[field]
	return value and value ~= "" and value or "Unknown (information unavailable)"
	end

local function history_hash(name)
	local value = report[name]
	if exif then value = exif:get_datum("Xmp.darktable.history_" .. name .. "_hash") end
	if value == nil or value == "" then return nil, false end
	if type(value) ~= "string" then return nil, true end
	value = value:match("^%s*(.-)%s*$")
	if value == "" then return nil, false end
	if #value ~= 32 or not value:match("^%x+$") then return nil, true end
	return value:lower()
end

local current = history_hash("current")
local basic, unsupported_basic = history_hash("basic")
local automatic, unsupported_auto = history_hash("auto")
if not current then return "Unknown (history unavailable)" end
if current == basic then return "Basic processing" end
if unsupported_basic then return "Unknown (unsupported history)" end
if current == automatic then return "Auto-applied processing" end
if unsupported_auto then return "Unknown (unsupported history)" end
if not basic and not automatic then return "Unknown (incomplete history)" end
return "Edited"
