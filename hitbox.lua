-- Reports the camera, all entities near the screen and their hitboxes to the DLL, in world coordinates, once per game frame.
-- Only what can change from frame to frame is asked again; names, labels, owners are looked up once per entity. How it all looks
-- (labels, fading, trails) is worked out when a replay is shown, not while playing.
local ffi = require("ffi")

ffi.cdef [[
typedef struct { uint32_t eid, born; float x, y; uint16_t label; uint8_t kind, nbox; uint32_t owner; } nc_ent;
typedef struct { float x0, y0, x1, y1; } nc_box;
typedef struct { uint32_t seq; float cx, cy, cw, ch; int n_ent, n_box; float lua_ms; nc_ent ent[2048]; nc_box box[2048]; } nc_live;
]]

local MAX_ENT, MAX_BOX = 2048, 2048
local PLAYER, ENEMY, PROJ_ENEMY, PROJ_PLAYER = 0, 1, 2, 3
local REFRESH = 16           -- projectiles: hitbox sizes are read again every this many frames (enemies and the player: every frame)

local M = {}
local cap, live
local cache = {}             -- entity id -> what does not change
local known = {}             -- enemy id -> { key, name, frame }, kept for a while after its death (damage log, "Origin:" labels)
local frame = 0
local E, B = {}, {}          -- this frame, flat: 8 numbers per entity, 4 per box
local ne, nb = 0, 0
local vw, vh                 -- size of the view in world pixels (camera zoom mods change it)

local EntityGetTransform, EntityGetComponent, ComponentGetValue2 = EntityGetTransform, EntityGetComponent, ComponentGetValue2
local EntityGetInRadiusWithTag, EntityHasTag, EntityGetIsAlive = EntityGetInRadiusWithTag, EntityHasTag, EntityGetIsAlive

local function translate(raw)
	if raw:sub(1, 1) == "$" then
		local t = GameTextGetTranslatedOrNot(raw)
		if t and t ~= "" then return t end
	end
	return raw
end

local function stem(file) return (file or ""):match("([^/]+)%.xml$") or "unnamed" end

local function name_of(e)    -- shown name, internal key (or nil)
	local raw = EntityGetName(e)
	if not raw or raw == "" or raw:gsub("^%$", "") == "projectile_default" then return stem(EntityGetFilename(e)), nil end
	return translate(raw), (raw:gsub("^%$", ""):gsub("^animal_", ""))
end

local spells                 -- projectile file -> spell name
local function spell_name(file)
	if not spells then
		spells = {}
		local env = setmetatable({}, { __index = _G })          -- gun_actions.lua defines globals: keep them out of ours
		local f = loadfile("data/scripts/gun/gun_actions.lua")
		if f and pcall(setfenv(f, env)) and type(env.actions) == "table" then
			for _, a in ipairs(env.actions) do
				for _, p in ipairs(type(a.related_projectiles) == "table" and a.related_projectiles or {}) do
					if a.name and not spells[p] then spells[p] = a.name end
				end
			end
		end
	end
	return spells[file]
end

local function is_player(e) return EntityHasTag(e, "player_unit") or EntityHasTag(e, "polymorphed_player") end

local function describe(ext, key) return key and (ext .. " (" .. key .. ")") or ext end

local function resolve(e, kind, c)
	if kind == PLAYER then
		c.kind, c.label = PLAYER, cap.cap_label("Min\195\164 (player)")
	elseif kind == ENEMY then
		local ext, key = name_of(e)
		known[e] = { key = stem(EntityGetFilename(e)), name = ext, origin = key or ext }
		c.kind, c.label, c.who = ENEMY, cap.cap_label(describe(ext, key)), known[e]
	else
		local pc = EntityGetFirstComponentIncludingDisabled(e, "ProjectileComponent")
		local shooter = pc and ComponentGetValue2(pc, "mWhoShot") or 0
		c.owner = shooter > 0 and shooter or 0                          -- the auto cam follows the shots of one enemy
		local origin
		c.kind = PROJ_ENEMY
		if shooter ~= 0 then
			if known[shooter] then
				origin = known[shooter].origin
			elseif EntityGetIsAlive(shooter) then
				if is_player(shooter) then
					c.kind, origin = PROJ_PLAYER, "player"
				else
					local ext, key = name_of(shooter)
					origin = key or ext
				end
			end
		elseif frame - c.born < 5 then
			c.retry = frame + 1                                     -- the owner is sometimes set a moment after the projectile appears
		end
		local file = EntityGetFilename(e) or ""
		local spell = spell_name(file)
		local text
		if spell then text = describe(translate(spell), stem(file)) else text = describe(name_of(e)) end
		if origin then text = text .. " (Origin: " .. origin .. ")" end
		c.label = cap.cap_label(text)
	end
end

local function read_boxes(e, c)
	local comps = EntityGetComponent(e, "HitboxComponent")       -- enabled ones only
	local n = 0
	if comps then
		for i = 1, #comps do
			local h = comps[i]
			local ox, oy = ComponentGetValue2(h, "offset")
			ox, oy = ox or 0, oy or 0
			c[n + 1] = ComponentGetValue2(h, "aabb_min_x") + ox
			c[n + 2] = ComponentGetValue2(h, "aabb_min_y") + oy
			c[n + 3] = ComponentGetValue2(h, "aabb_max_x") + ox
			c[n + 4] = ComponentGetValue2(h, "aabb_max_y") + oy
			n = n + 4
		end
	end
	c.n = n
end

local function scan(list, kind)
	if not list then return end
	for i = 1, #list do
		local e = list[i]
		local c = cache[e]
		if not c then
			c = { born = frame, seen = 0, n = 0, owner = 0 }
			cache[e] = c
			resolve(e, kind, c)
			read_boxes(e, c)
		elseif c.seen ~= frame then
			if c.retry == frame then c.retry = nil; resolve(e, kind, c) end
			if kind ~= PROJ_ENEMY or (frame + e) % REFRESH == 0 then read_boxes(e, c) end
		end
		if c.seen ~= frame and ne < MAX_ENT then
			c.seen = frame
			local x, y, _, sx, sy = EntityGetTransform(e)
			local n = c.n
			if x and nb + n / 4 <= MAX_BOX then
				local k = ne * 8
				E[k + 1], E[k + 2], E[k + 3], E[k + 4], E[k + 5], E[k + 6], E[k + 7], E[k + 8] = e, c.born, x, y, c.label, c.kind, n / 4, c.owner
				ne = ne + 1
				for j = 1, n, 4 do
					local q = nb * 4
					local x0, x1, y0, y1 = x + c[j] * sx, x + c[j + 2] * sx, y + c[j + 1] * sy, y + c[j + 3] * sy
					if x0 > x1 then x0, x1 = x1, x0 end
					if y0 > y1 then y0, y1 = y1, y0 end
					B[q + 1], B[q + 2], B[q + 3], B[q + 4] = x0, y0, x1, y1
					nb = nb + 1
				end
			end
		end
	end
end

-- no game functions in here, so LuaJIT compiles these loops
local function pack_ents(d, t, n)
	for i = 0, n - 1 do
		local k, p = i * 8, d[i]
		p.eid, p.born, p.x, p.y, p.label, p.kind, p.nbox, p.owner = t[k + 1], t[k + 2], t[k + 3], t[k + 4], t[k + 5], t[k + 6], t[k + 7], t[k + 8]
	end
end
local function pack_boxes(d, t, n)
	for i = 0, n - 1 do
		local k, p = i * 4, d[i]
		p.x0, p.y0, p.x1, p.y1 = t[k + 1], t[k + 2], t[k + 3], t[k + 4]
	end
end

function M.init(lib)
	cap = lib
	live = ffi.cast("nc_live*", lib.cap_live())
end

function M.known(e) return known[e] end

function M.update()
	frame = frame + 1
	ne, nb = 0, 0
	if not vw then
		vw = tonumber(MagicNumbersGetValue("VIRTUAL_RESOLUTION_X") or "") or 427
		vh = tonumber(MagicNumbersGetValue("VIRTUAL_RESOLUTION_Y") or "") or 242
		cap.cap_log(string.format("view: %g x %g", vw, vh))
	end
	-- What is really on the screen, measured against sprites in recorded pictures (GameGetCameraBounds is rounded and padded: up
	-- to 9 pixels off at 1080p). The scale is the same in both directions.
	local px, py = GameGetCameraPos()
	local cx, cy, cw, ch = px - 1 - vw / 2, py + 1 - vh / 2, vw, vh
	local mx, my, r = cx + cw / 2, cy + ch / 2, math.sqrt(cw * cw + ch * ch) / 2 + 64
	scan(EntityGetInRadiusWithTag(mx, my, r, "player_unit"), PLAYER)
	scan(EntityGetInRadiusWithTag(mx, my, r, "polymorphed_player"), PLAYER)
	scan(EntityGetInRadiusWithTag(mx, my, r, "enemy"), ENEMY)
	scan(EntityGetInRadiusWithTag(mx, my, r, "boss"), ENEMY)
	scan(EntityGetInRadiusWithTag(mx, my, r, "projectile"), PROJ_ENEMY)
	live.cx, live.cy, live.cw, live.ch = cx, cy, cw, ch
	live.n_ent, live.n_box = ne, nb
	pack_ents(live.ent, E, ne)
	pack_boxes(live.box, B, nb)
	if frame % 600 == 0 then
		for e, c in pairs(cache) do
			if c.who then c.who.last = c.seen end
			if frame - c.seen > 600 then cache[e] = nil end
		end
		for e, k in pairs(known) do
			if not cache[e] and frame - (k.last or frame) > 3600 then known[e] = nil end
		end
	end
	return live
end

return M
