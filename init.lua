-- noita_capture: Lua side. See README.md. The DLL does the recording, the replay editor and the hotkeys:
--   F5 replay editor   F6 replay buffer on/off   F8 status   F9 screenshot   F10 record to a file on/off
local ffi = require("ffi")

ffi.cdef [[
int         cap_init(const char *mod_dir);
void       *cap_live(void);
const char *cap_submit(void);
double      cap_now(void);
void        cap_mode(const char *id);
void        cap_save_dir(const char *utf8);
void        cap_file_name(const char *pattern);
void        cap_run(const char *id);
void        cap_by_run(int on);
void        cap_smooth(int on);
void        cap_show(int bits);
void        cap_folder(int choose);
const char *cap_folder_picked(void);
void        cap_buffer(int on);
void        cap_tracks(int on);
int         cap_label(const char *text);
void        cap_hit(int proj, int fatal);
void        cap_damage(const char *key, const char *name, double hp, int eid);
void        cap_seed(double seed);
void        cap_log(const char *s);
void        cap_press(int scancode, double delay);
void        cap_font(int w, int h, const uint32_t *px);
void        cap_glyph(int cp, int x, int w, int adv);
]]

local DIR = "mods/noita_capture/"
local DAMAGE_CB = DIR .. "damagelog_cb.lua"
local AUTOSTART_FRAME = 60
local cap, hitbox
local world_frames, failed = 0, false
local test                   -- out/selftest.lua, if it exists (development only)

local function say(msg) GamePrint("noita_capture: " .. msg) end

local function guarded(f, ...)                                       -- a broken part must not flood the game with errors
	local ok, err = pcall(f, ...)
	if not ok and not failed then
		failed = true
		say(tostring(err))
		if cap then cap.cap_log(tostring(err)) end
	end
end

-- the game's own pixel font, for the editor and the labels
local function load_font()
	local xml = ModTextFileGetContent("data/fonts/font_pixel_noshadow.xml")
	local id, w, h = ModImageMakeEditable("data/fonts/font_pixel_noshadow.png", 0, 0)
	local px = ffi.new("uint32_t[?]", w * h)
	for y = 0, h - 1 do
		for x = 0, w - 1 do px[y * w + x] = ModImageGetPixel(id, x, y) % 4294967296 end
	end
	cap.cap_font(w, h, px)
	for tag in xml:gmatch("<QuadChar(.-)>") do
		local function n(k) return tonumber(tag:match("%f[%w_]" .. k .. '="(%-?%d+)"')) or 0 end
		cap.cap_glyph(n("id"), n("rect_x"), n("rect_w"), n("width"))
	end
end

local SHOW = { "entity_box", "entity_label", "enemy_proj_box", "player_proj_box", "proj_label", "trail" }     -- the order of CAT_* in nc.h

local function apply_settings()
	if not cap then return end
	cap.cap_mode(tostring(ModSettingGet("noita_capture.output") or "1080p60"))
	cap.cap_tracks(ModSettingGet("noita_capture.tracks") ~= false and 1 or 0)
	cap.cap_save_dir(tostring(ModSettingGet("noita_capture.save_dir") or ""))
	cap.cap_smooth(ModSettingGet("noita_capture.smooth") == true and 1 or 0)
	local show = 0
	for i, id in ipairs(SHOW) do if ModSettingGet("noita_capture.show_" .. id) == true then show = show + 2 ^ (i - 1) end end
	cap.cap_show(show)
	cap.cap_by_run(ModSettingGet("noita_capture.by_run") == true and 1 or 0)
	cap.cap_file_name(tostring(ModSettingGet("noita_capture.file_name") or ""))
end

function OnModInit()
	local ok, lib = pcall(ffi.load, DIR .. "native/capture.dll")
	if not ok then return end                                         -- reported in OnPlayerSpawned, GamePrint needs a world
	if lib.cap_init(DIR) ~= 1 then return end
	cap = lib
	ModSettingSet("noita_capture.request", "")
	apply_settings()
	guarded(load_font)
	hitbox = dofile(DIR .. "hitbox.lua")
	hitbox.init(cap)
	local f = ModDoesFileExist(DIR .. "out/selftest.lua") and loadfile(DIR .. "out/selftest.lua")
	if f then test = f(cap) end
end

local function hook_damage(player)
	for _, c in ipairs(EntityGetComponentIncludingDisabled(player, "LuaComponent") or {}) do
		if ComponentGetValue2(c, "script_damage_received") == DAMAGE_CB then return end
	end
	EntityAddComponent2(player, "LuaComponent", { script_damage_received = DAMAGE_CB, execute_every_n_frame = -1 })
end

function OnPlayerSpawned(player)
	if not cap then say("capture.dll could not be loaded or hooked, see README.md") return end
	guarded(hook_damage, player)
end

function OnModSettingsChanged() apply_settings() end
function OnPausedChanged() apply_settings() end

local function folder_requests()                                    -- the buttons of settings.lua, which cannot open windows itself
	local r = ModSettingGet("noita_capture.request")
	if r == "open" or r == "choose" then
		ModSettingSet("noita_capture.request", "")
		apply_settings()                                                -- Default may just have been clicked
		cap.cap_folder(r == "choose" and 1 or 0)
	end
	local dir = cap.cap_folder_picked()
	if dir ~= nil then
		ModSettingSetNextValue("noita_capture.save_dir", ffi.string(dir), false)
		ModSettingSet("noita_capture.save_dir", ffi.string(dir))
		apply_settings()
	end
end
function OnPausePreUpdate() if cap then guarded(folder_requests) end end

local function collect_damage()
	local q = GlobalsGetValue("nc_dmg_q", "")
	if q == "" then return end
	GlobalsSetValue("nc_dmg_q", "")
	for dmg, eid, file, name, proj, fatal in q:gmatch("([%d%.]+)|(%d+)|([^|\n]*)|([^|\n]*)|(%d+)|(%d)\n") do
		eid = tonumber(eid)
		cap.cap_hit(tonumber(proj), tonumber(fatal))
		local who = hitbox.known(eid)
		if who then
			cap.cap_damage(who.key, who.name, tonumber(dmg) * 25, eid)
		elseif file ~= "" then
			cap.cap_damage(file:match("([^/]+)%.xml$") or file, GameTextGetTranslatedOrNot(name) or name, tonumber(dmg) * 25, eid)
		elseif fatal == "1" then
			cap.cap_damage("", "", 0, 0)                                    -- a death without an enemy, for the auto cam
		else
			cap.cap_hit(0, 0)
		end
	end
end

local function frame()
	local t0 = cap.cap_now()
	local live = hitbox.update()
	collect_damage()                                                  -- before cap_submit: the hits belong to this frame
	if world_frames % 30 == 0 then                                    -- polymorph replaces the player entity
		for _, tag in ipairs({ "player_unit", "polymorphed_player" }) do
			for _, e in ipairs(EntityGetWithTag(tag) or {}) do hook_damage(e) end
		end
	end
	if world_frames % 600 == 1 then
		local seed = tonumber(StatsGetValue("world_seed") or "")
		if seed then cap.cap_seed(seed) end
		local run = GlobalsGetValue("nc_run", "")                       -- saved with the world, so a continued run is still the same run
		if run == "" then
			run = os.date("%m-%d-%y_%H-%M-%S")
			GlobalsSetValue("nc_run", run)
		end
		cap.cap_run(run)
	end
	live.lua_ms = (cap.cap_now() - t0) * 1000
	local msg = cap.cap_submit()
	if msg ~= nil then say(ffi.string(msg)) end
end

function OnWorldPostUpdate()
	if not cap then return end
	world_frames = world_frames + 1
	if world_frames == AUTOSTART_FRAME and ModSettingGet("noita_capture.autostart") ~= false then cap.cap_buffer(1) end
	if test then guarded(test, world_frames) end
	guarded(frame)
	if world_frames % 15 == 0 then guarded(folder_requests) end       -- a folder chosen after the pause menu was closed
end
