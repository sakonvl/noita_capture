-- In-game test (copy this folder's files to out/): markers with a sprite inside a hitbox, a flying player, real enemies, hits.
local cap = ...
cap.cap_show(63)                                                   -- every kind of hitbox data, whatever the settings say
local F5, F9, F10, E, ENTER, ESC, SPACE = 62, 66, 67, 8, 40, 41, 44
local P = "mods/noita_capture/out/"
if os.getenv("NCT_ZOOM") == "1" then ModMagicNumbersFileAdd(P .. "magic.xml") end
local cyan, foes = nil, {}
local worst, checked, extra = 0, 0, 0
local function log(s) cap.cap_log("test: " .. s) end

local function check_boxes(e)                    -- our formula against the game's own idea of where the first hitbox is
	local h = (EntityGetComponent(e, "HitboxComponent") or {})[1]
	local x, y, _, sx, sy = EntityGetTransform(e)
	local gx, gy = EntityGetFirstHitboxCenter(e)
	if not (h and x and gx) then return end
	local ox, oy = ComponentGetValue2(h, "offset")
	local mx = x + ((ComponentGetValue2(h, "aabb_min_x") + ComponentGetValue2(h, "aabb_max_x")) / 2 + ox) * sx
	local my = y + ((ComponentGetValue2(h, "aabb_min_y") + ComponentGetValue2(h, "aabb_max_y")) / 2 + oy) * sy
	local d = math.max(math.abs(mx - gx), math.abs(my - gy))
	checked = checked + 1
	if d > worst then worst = d; log(string.format("hitbox centre off by %.2f: %s scale %.2f %.2f offset %.1f %.1f", d, EntityGetFilename(e), sx, sy, ox, oy)) end
end

local cam = io.open(P .. "cam.txt", "w")
local magenta
local times, last = {}, 0
local AB = os.getenv("NCT_AB")          -- "off against this mode", five times 6 s each, in a quiet world
local gui
local function settings_page(n)            -- the real settings page, drawn over the game
	if not gui then gui = GuiCreate(); dofile("mods/noita_capture/settings.lua"); ModSettingsUpdate(MOD_SETTING_SCOPE_NEW_GAME) end
	GuiStartFrame(gui)
	GuiLayoutBeginVertical(gui, 10, 20)
	ModSettingsGui(gui, false)
	GuiLayoutEnd(gui)
	if n == 860 then cap.cap_press(F9, 0) end
end
local slow, before = {}, 0
return function(n)
	do
		local t = cap.cap_now()
		if n > 60 and t - before > 0.02 then slow[#slow + 1] = string.format("%d:%.0f", n, (t - before) * 1000) end
		before = t
		if n == 880 then log("slow frames " .. table.concat(slow, " ")) end
	end
	if n >= 840 and n < 865 and os.getenv("NCT_SHORT") then settings_page(n) end
	if AB then
		local now, k = cap.cap_now(), (n - 300) % 360
		if n > 300 and (k > 60 or k == 0) then times[#times + 1] = (now - last) * 1000 end
		last = now
		if n >= 300 and k == 0 then
			local p = (n - 300) / 360
			if #times > 0 then
				table.sort(times)
				local sum, slow = 0, 0
				for _, t in ipairs(times) do sum = sum + t; if t > 20 then slow = slow + 1 end end
				log(string.format("%-8s average %.2f ms, p99 %.2f, max %.2f, %d of %d over 20 ms", p % 2 == 1 and "off" or AB, sum / #times, times[math.ceil(#times * 0.99)], times[#times], slow, #times))
				times = {}
			end
			if p == 10 then log("done") elseif p % 2 == 0 then cap.cap_buffer(0) else cap.cap_mode(AB); cap.cap_buffer(1) end
		end
		return
	end
	if magenta and n < 730 then            -- what the game says about its camera, and where the markers are
		local bx, by, bw, bh = GameGetCameraBounds()
		local cx, cy = GameGetCameraPos()
		local mx, my = EntityGetTransform(magenta)
		local qx, qy = EntityGetTransform(cyan)
		if mx and qx then cam:write(string.format("%d %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", n, bx, by, bw, bh, cx, cy, mx, my, qx, qy)) end
	elseif n == 730 then cam:close() end
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if n == 30 and pl then
		local x, y = EntityGetTransform(pl)
		GlobalsSetValue("nct_x", tostring(x)); GlobalsSetValue("nct_y", tostring(y))
		log(string.format("player at %.0f %.0f", x, y))
		local dm = EntityGetFirstComponent(pl, "DamageModelComponent")
		EntityAddComponent2(pl, "LuaComponent", { script_damage_received = P .. "dmg.lua", execute_every_n_frame = -1 })
		ComponentSetValue2(dm, "max_hp", 4000); ComponentSetValue2(dm, "hp", 4000)
		magenta = EntityLoad(P .. "magenta.xml", x, y - 40)
		cyan = EntityLoad(P .. "cyan.xml", x, y - 100)
		for i, f in ipairs({ "shotgunner", "zombie", "rat", "firemage", "bat", "slimeshooter", "miner" }) do
			foes[#foes + 1] = EntityLoad("data/entities/animals/" .. f .. ".xml", x + 20 * i - 80, y - 30)
		end
	end
	if pl and n > 60 and n < 900 then
		local cd = EntityGetFirstComponent(pl, "CharacterDataComponent")
		ComponentSetValue2(cd, "mVelocity", 150 * math.sin(n / 40), -20 + 60 * math.cos(n / 25))
	end
	if cyan and n % 30 == 0 then
		local v = EntityGetFirstComponent(cyan, "VelocityComponent")
		local x, y = EntityGetTransform(cyan)
		local px, py = EntityGetTransform(pl or cyan)
		if v and x then ComponentSetValue2(v, "mVelocity", math.max(-300, math.min(300, (px - x) * 3 + 80)), math.max(-200, math.min(200, (py - 70 - y) * 3))) end
	end
	if n > 60 and n < 900 then for _, e in ipairs(foes) do if EntityGetIsAlive(e) then check_boxes(e) end end end
	if pl and (n == 400 or n == 405 or n == 520) and EntityGetIsAlive(foes[1]) then EntityInflictDamage(pl, 0.4, "DAMAGE_PROJECTILE", "test", "NONE", 0, 0, foes[1]) end
	if n == 560 and foes[2] and EntityGetIsAlive(foes[2]) then EntityKill(foes[2]) end
	if n == 565 and pl then EntityInflictDamage(pl, 1, "DAMAGE_EXPLOSION", "test", "NONE", 0, 0, foes[2]) end  -- dead by now
	if n == 200 then cap.cap_press(F10, 0) end
	if n == 700 then cap.cap_press(F10, 0) end
	if n == 720 then log("enemies " .. table.concat(foes, " ") .. " | " .. GlobalsGetValue("nct_dmg", "")) end
	if n == 720 then log(string.format("hitbox centres: %d checked, worst difference %.3f", checked, worst)) end
	if n == 730 then
		cap.cap_press(F5, 0); cap.cap_press(F9, 2); cap.cap_press(E, 2.2); cap.cap_press(ENTER, 2.4)
		cap.cap_press(18000072, 6); cap.cap_press(F9, 6.5); cap.cap_press(17600042, 6.8); cap.cap_press(F9, 7.3); cap.cap_press(ESC, 14)
	end
	if n == 890 and os.getenv("NCT_SHORT") then log("done") end
	-- frame times, 8 s per mode; the first second after a change does not count
	local modes = { "recorder off", "1080p60", "1080p30", "720p60", "270p30", "off", "recorder off" }
	local now = cap.cap_now()
	if n > 960 and (n - 900) % 480 > 60 then times[#times + 1] = (now - last) * 1000 end
	last = now
	if n >= 900 and (n - 900) % 480 == 0 then
		if #times > 0 then
			table.sort(times)
			local sum, slow = 0, 0
			for _, t in ipairs(times) do sum = sum + t; if t > 20 then slow = slow + 1 end end
			log(string.format("frame times %-12s: average %.2f ms, p99 %.2f, max %.2f, %d of %d over 20 ms", modes[(n - 900) / 480], sum / #times, times[math.ceil(#times * 0.99)], times[#times], slow, #times))
			times = {}
		end
		local m = modes[(n - 900) / 480 + 1]
		if m == "recorder off" then cap.cap_buffer(0) elseif m then cap.cap_mode(m); cap.cap_buffer(1) else log("done") end
	end
end
