-- SPDX-License-Identifier: GPL-2.0-or-later

-- @file
-- @brief Display saved RawTherapee PP3 settings in Geeqie's info sidebar.
-- @details Install with rawtherapee-info.py in the Geeqie configuration's lua
-- directory. Alias this script as rawtherapee-rating.lua, rawtherapee-tags.lua, etc.
-- Requires Lua and Python 3. Reads saved metadata only; never edits any files.

local source = debug.getinfo(1, "S").source:sub(2)
local directory = source:match("^(.*[/\\])") or ""
local field = source:match("rawtherapee%-([%w%-]+)%.lua$") or "status"
local path = Image:get_path()
local now = os.time()
-- Geeqie shares its Lua state between display entries. Reuse a single sidecar
-- read for entries requested in the same second; expire it for later refreshes.
local cache = _G.geeqie_rawtherapee_sidebar_cache
if not cache or cache.path ~= path or cache.time ~= now then
	local function quote(value)
		return "'" .. value:gsub("'", "'\\''") .. "'"
	end
	local report = {}
	local pipe = io.popen("python3 " .. quote(directory .. "rawtherapee-info.py") .. " " .. quote(path), "r")
	if pipe then
		for line in pipe:lines() do
			local key, value = line:match("^([^\t]+)\t(.*)$")
			if key then report[key] = value end
			end
		if not pipe:close() then report = {} end
		end
	cache = {path = path, time = now, report = report}
	_G.geeqie_rawtherapee_sidebar_cache = cache
	end
local value = cache.report[field]
return value or "Unknown (information unavailable)"
