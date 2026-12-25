-- smooth.lua: demo.lua with a moving player, for the pictures made in between (out/smooth_test: a DLL with NC_DUMP measures them)
-- For trying the mod by hand (copy to out/selftest.lua): a medium fight around the player that never ends.
-- N: 20 nukes one after the other while the game crawls. B: fight off/on. Env NCT_AUTO=1: presses N by itself and ends (checks this script).
local cap = ...
ModSettingSet("noita_capture.smooth", true); ModSettingSetNextValue("noita_capture.smooth", true, false)
if os.getenv("NCT_TRACKS") == "0" then cap.cap_tracks(0) end
local FOES = { "bat", "shotgunner", "miner", "slimeshooter", "firemage", "zombie", "rat" }
local SHOTS = { "light_bullet", "bubbleshot", "light_bullet_blue", "spitter" }
local N_FOES, N_SHOTS, KEY_N, KEY_B = 18, 45, 17, 5
local AUTO = os.getenv("NCT_AUTO") == "1"
local aimer, soak_t
local fight, left, slow_until, said = true, 0, 0, false
local MODES, STEP = { "1080p60", "1080p30", "720p60", "270p30", "off" }, 330
-- env NCT_PASS=1: every mode, every speed, with quick pausing, stepping, looping and an export
local function pass(n, pl, x, y)
	local m, k = math.floor((n - 200) / STEP) + 1, (n - 200) % STEP
	if n < 200 then return end
	if m > #MODES then if k == 60 then cap.cap_log("pass: done") end return end
	if k == 0 then cap.cap_log("pass: " .. MODES[m]); cap.cap_mode(MODES[m]) end
	if m == 1 and k == 60 then left = 20 end
	if k == 280 then EntitySetTransform(pl, x + 130, y) elseif k == 300 then EntitySetTransform(pl, x - 130, y) end
	if k ~= STEP - 1 then return end
	local function at(d, ...) for i, key in ipairs({ ... }) do cap.cap_press(key, d + (i - 1) * 0.09) end end
	local SPEED, LAST, SMOOTH = 1330 * 10000 + 912, 1815 * 10000 + 975, 1230 * 10000 + 912
	at(0, 62); at(1, SPEED); at(1.5, 44, 44, 44, 44, 44, 44); at(2.3, 44, 79, 79, 79, 80, 80, 44)
	at(3.6, SPEED); at(4.2, SMOOTH); at(4.6, SMOOTH); at(5, 43); at(5.7, 43); at(6.4, SPEED); at(6.6, LAST); at(8.6, 66); at(8.8, 8); at(9.2, 40); at(12.5, 41)
end
return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if n < 150 or not pl then return end
	local x, y = EntityGetTransform(pl)
	local d = EntityGetFirstComponentIncludingDisabled(pl, "DamageModelComponent")
	if d and os.getenv("NCT_CAM") then EntitySetComponentIsEnabled(pl, d, true) end      -- off until the first key press
	if d and not (os.getenv("NCT_KILL") and n >= 480) and ComponentGetValue2(d, "hp") < 200 then ComponentSetValue2(d, "max_hp", 400); ComponentSetValue2(d, "hp", 400) end
	local c = EntityGetFirstComponent(pl, "CharacterDataComponent")
	if c then ComponentSetValue2(c, "mVelocity", math.sin(n / 70) * 150, math.sin(n / 45) * 90 - 6) end
	if n == 60 then cap.cap_log("menu: running") end
	if os.getenv("NCT_CAM") then      -- navigator and kill cam; NCT_KILL=1: after the player's death
		-- an enemy with a clear line to the player shoots, so that some shots are certain to hit
		if n > 330 and n % 25 == 0 and (n <= 440 or os.getenv("NCT_KILL")) then
			for k = 0, 15 do
				local a = k * 0.3927 + n
				local ax, ay = x + math.cos(a) * 60, y - 4 + math.sin(a) * 60
				if not RaytracePlatforms(x, y - 4, ax, ay) then
					if not (aimer and EntityGetIsAlive(aimer)) then aimer = EntityLoad("data/entities/animals/shotgunner.xml", ax, ay) end
					EntitySetTransform(aimer, ax, ay)
					local sx, sy = x + math.cos(a) * 45, y - 4 + math.sin(a) * 45
					GameShootProjectile(aimer, sx, sy, x + math.sin(n / 70) * 12, y - 4 + math.sin(n / 45) * 7, EntityLoad("data/entities/projectiles/deck/light_bullet.xml", sx, sy))
					break
				end
			end
		end
		if d and n % 20 == 0 then cap.cap_log(string.format("hp %.2f", ComponentGetValue2(d, "hp"))) end
		if n > 330 and n % 45 == 5 and aimer and EntityGetIsAlive(aimer) then      -- Mina shoots back
			local ax, ay = EntityGetTransform(aimer)
			local l = math.max(1, math.sqrt((ax - x) ^ 2 + (ay - y) ^ 2))
			local sx, sy = x + (ax - x) / l * 12, y - 4 + (ay - y) / l * 12
			GameShootProjectile(pl, sx, sy, ax, ay, EntityLoad("data/entities/projectiles/deck/light_bullet.xml", sx, sy))
		end
		if os.getenv("NCT_CAM") == "2" then      -- every option of the auto cam in turn (F6: a DLL with NC_DUMP clicks on an enemy that shoots)
			if n == 480 then
				local function at(s, code) cap.cap_press(code, s) end
				at(0, 62); at(0.8, 17)
				at(1.2, 14500595 + 33 * 4); at(1.4, 63)                       -- enemy: chosen as soon as one shoots
				at(9, 14500802)
				for i = 0, 5 do at(9.3 + i * 0.4, 66) end
				at(12, 14500595 + 33 * 5); at(12.5, 14500802)
				for i = 0, 11 do at(12.9 + i * 0.3, 66) end
				at(17, 5000400); at(17.1, 100000014); at(17.8, 14); at(18.5, 14); at(19, 8); at(19.6, 40); at(29, 41)
			end
			return
		end
		if n == 480 then
			local w = os.getenv("NCT_KILL") and 4 or 0
			if w > 0 and d then ComponentSetValue2(d, "hp", 0.01) end
			for _, e in ipairs({ { 0, 62 }, { 1, 17 }, { 1.3, 14 }, { 1.8, 14500802 }, { 2.1, 66 }, { 2.5, 66 }, { 2.9, 66 }, { 3.3, 66 }, { 3.7, 66 }, { 4.1, 66 }, { 4.5, 66 },
				{ 5.4, 14 }, { 5.8, 5000400 }, { 6, 100000016 }, { 6.5, 66 }, { 7, 14 }, { 7.3, 8 }, { 7.6, 66 }, { 7.9, 40 }, { 14, 41 } }) do cap.cap_press(e[2], e[1] + w) end
		end
	elseif os.getenv("NCT_SOAK") then      -- endurance: 20 s of fighting, then the replay menu with zoom, auto cam, slow motion and an export; again and again
		local c = math.floor(n / 1200)
		local ctrl = os.getenv("NCT_CTRL")      -- the same fight without the menu; 0: the recorder off too
		if ctrl == "0" and n == 200 then cap.cap_buffer(0) end
		if ctrl == "2" and n == 600 then cap.cap_press(62, 0); cap.cap_press(41, 3) end      -- 2: one short visit to the menu, early
		if n == 1500 and (ctrl == "L" or ctrl == "G") then for _, e in ipairs({ { 0, 62 }, { 1, ctrl == "L" and 13300912 or 5000400 }, { 1.5, 8 }, { 2, 40 }, { ctrl == "L" and 40 or 24, 41 } }) do cap.cap_press(e[2], e[1]) end end      -- a long smooth export
		if n == 600 and ctrl then      -- S: slow motion, Z: navigator and auto cam, X: an export, one by one
			for _, e in ipairs(({ S = { { 0, 62 }, { 1, 13300912 }, { 5, 41 } }, Z = { { 0, 62 }, { 1, 17 }, { 1.4, 14500628 }, { 5, 41 } },
				M = { { 0, 62 }, { 1, 13300912 }, { 17, 41 } }, F = { { 0, 62 }, { 1.5, 8 }, { 2, 40 }, { 12, 41 } }, Y = { { 0, 62 }, { 1, 13300912 }, { 1.5, 8 }, { 2, 40 }, { 18, 41 } },
				X = { { 0, 62 }, { 1, 18150975 }, { 1.5, 8 }, { 2, 40 }, { 7, 41 } } })[ctrl] or {}) do cap.cap_press(e[2], e[1]) end
		end
		if n % 1200 == 1 then soak_t = cap.cap_now() end
		if n % 1200 == 0 and c > 0 and soak_t then
			cap.cap_log(string.format("soak: round %d, %.1f fps", c, 1199 / (cap.cap_now() - soak_t)))
			for _, e in ipairs(ctrl and {} or { { 0, 62 }, { 0.8, 18150975 }, { 1.2, c == 1 and 17 or 5000400 }, { 1.6, 14500595 + 33 * (c % 4) }, { 2, 13300912 }, { 2.5, 5000400 }, { 2.6, 100000012 }, { 4, 8 }, { 4.4, 40 }, { 13, 41 } }) do cap.cap_press(e[2], e[1]) end
		end
		if n == 1200 * tonumber(os.getenv("NCT_SOAK")) + 60 then cap.cap_log("stress: done") end
	elseif os.getenv("NCT_EXP") then      -- exports of one second at 25%, 50% and, smoothing switched off, at normal speed
		if n == 480 then
			local SPEED, LAST, SMOOTH = 1330 * 10000 + 912, 1815 * 10000 + 975, 1230 * 10000 + 912
			for _, e in ipairs({ { 0, 62 }, { 1, SPEED }, { 1.3, LAST }, { 2.5, 8 }, { 3, 66 }, { 3.4, 40 }, { 11, SPEED }, { 11.4, 8 }, { 11.8, 40 }, { 17, SMOOTH }, { 17.4, 8 }, { 17.8, 40 }, { 21, 41 } }) do cap.cap_press(e[2], e[1]) end
		end
	elseif os.getenv("NCT_PASS") then pass(n, pl, x, y) elseif n == 900 then cap.cap_log("smooth: press"); cap.cap_press(62, 0); if os.getenv("NCT_LIVE") then
		cap.cap_press(1330 * 10000 + 912, 1.5); for i, v in ipairs(os.getenv("NCT_LIVE") == "2" and {} or { 3, 3.27, 3.54, 3.81, 4.08, 4.35 }) do cap.cap_press(66, v) end
		cap.cap_press(43, 6); cap.cap_press(66, 7.5); cap.cap_press(66, 7.77); cap.cap_press(44, 9); cap.cap_press(66, 9.5) cap.cap_press(43, 10); cap.cap_press(41, 12) end end
	if not said then said = true; cap.cap_log("demo: running"); GamePrintImportant("Replay test", "F5 replay - N 20 nukes with lag - B fight off/on") end
	if InputIsKeyJustDown(KEY_B) then fight = not fight; GamePrint(fight and "fight on" or "fight off") end
	if (InputIsKeyJustDown(KEY_N) or AUTO and n == 500) and left == 0 then left = 20; cap.cap_log("demo: nukes") end
	if left > 0 and n % 4 == 0 then
		left = left - 1; slow_until = n + 40
		local side = math.random() < 0.5 and -1 or 1
		local e = EntityLoad("data/entities/projectiles/deck/nuke.xml", x + side * math.random(110, 200), y - math.random(20, 100))
		local p = e and EntityGetFirstComponent(e, "ProjectileComponent")
		if p then ComponentSetValue2(p, "on_death_explode", true); ComponentSetValue2(p, "lifetime", 2) end
	end
	if n < slow_until then local t = cap.cap_now(); while cap.cap_now() - t < 0.08 do end end
	if AUTO and n == 750 then cap.cap_press(62, 0); cap.cap_press(41, 2) end
	if n == 925 and not (os.getenv("NCT_PASS") or os.getenv("NCT_EXP") or os.getenv("NCT_CAM") or os.getenv("NCT_SOAK")) then cap.cap_log("stress: done") end
	if not fight then return end
	local foes = EntityGetInRadiusWithTag(x, y, 260, "enemy") or {}
	if n % 20 == 0 and #foes < N_FOES then
		foes[#foes + 1] = EntityLoad("data/entities/animals/" .. FOES[math.random(#FOES)] .. ".xml", x + math.random(-190, 190), y - math.random(20, 100))
	end
	local shots = EntityGetInRadiusWithTag(x, y, 260, "projectile") or {}
	if #foes > 0 then for _ = 1, math.min(4, N_SHOTS - #shots) do
		local sx, sy = x + math.random(-200, 200), y + math.random(-120, 40)
		local p = EntityLoad("data/entities/projectiles/deck/" .. SHOTS[math.random(#SHOTS)] .. ".xml", sx, sy)
		if p and p ~= 0 then
			local a = math.random() * 6.283
			GameShootProjectile(foes[math.random(#foes)], sx, sy, sx + math.cos(a) * 100, sy + math.sin(a) * 100, p)
		end
	end end
end
