-- Stress test (copy to out/selftest.lua): crowds of enemies and projectiles, recorder off and on in turn at every level.
local ffi = require("ffi")
local cap = ...
cap.cap_show(63)                                                   -- every kind of hitbox data, whatever the settings say
local F5, F9, E, ENTER, ESC, TAB = 62, 66, 8, 40, 41, 43
local FOES = { "bat", "shotgunner", "miner", "slimeshooter", "firemage", "zombie", "rat" }
local SHOTS = { "light_bullet", "bubbleshot", "light_bullet_blue", "spitter" }      -- nothing that leaves a physics body behind
local LEVELS = { { 20, 60 }, { 40, 150 }, { 80, 300 } }           -- enemies, projectiles to keep near the player
local ONLY = tonumber(os.getenv("NCT_LEVEL") or "")               -- one level only, off and on in balanced order (the game itself slows down over time)
local ORDER = { 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0 }
local PHASE, SETTLE = ONLY and 4 or 6, ONLY and 1 or 1.5            -- seconds; the first ones do not count
local live, step, t0, last, done
local ft, ents, boxes, lua, lua_max = {}, 0, 0, 0, 0
local home_x, home_y
local function log(s) cap.cap_log("stress: " .. s) end

local function near(tag) return EntityGetInRadiusWithTag(home_x, home_y, 230, tag) or {} end

local function populate(level)
	local foes, shots = near("enemy"), near("projectile")
	for i = 1, math.min(10, level[1] - #foes) do
		local e = EntityLoad("data/entities/animals/" .. FOES[math.random(#FOES)] .. ".xml", home_x + math.random(-190, 190), home_y + math.random(-100, 40))
		local d = EntityGetFirstComponent(e, "DamageModelComponent")   -- no corpses: they pile up until the game crawls by itself
		if d then ComponentSetValue2(d, "max_hp", 1e6); ComponentSetValue2(d, "hp", 1e6) end
		foes[#foes + 1] = e
	end
	for i = 1, math.min(40, level[2] - #shots) do
		local who = foes[math.random(math.max(1, #foes))]
		local x, y = home_x + math.random(-200, 200), home_y + math.random(-110, 60)
		local p = EntityLoad("data/entities/projectiles/deck/" .. SHOTS[math.random(#SHOTS)] .. ".xml", x, y)
		if p and p ~= 0 and who then
			local a = math.random() * 6.283
			GameShootProjectile(who, x, y, x + math.cos(a) * 100, y + math.sin(a) * 100, p)
		end
	end
end

return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if n < 90 or not pl or done then if done and n == done then log("done") end return end
	if not home_x then
		live = ffi.cast("nc_live*", cap.cap_live())
		home_x, home_y = EntityGetTransform(pl)
		home_y = home_y - 60
		step, t0, last = 0, cap.cap_now(), cap.cap_now()
		cap.cap_mode("1080p60"); cap.cap_buffer(0)
	end
	local dm = EntityGetFirstComponent(pl, "DamageModelComponent")
	if dm then ComponentSetValue2(dm, "max_hp", 1e6); ComponentSetValue2(dm, "hp", 1e6) end
	EntitySetTransform(pl, home_x, home_y)
	local cd = EntityGetFirstComponent(pl, "CharacterDataComponent")
	if cd then ComponentSetValue2(cd, "mVelocity", 0, 0) end

	local now = cap.cap_now()
	local dt = (now - last) * 1000
	last = now
	local lv = ONLY or math.floor(step / 4) + 1
	local on = ONLY and ORDER[step + 1] or step % 2
	local level = LEVELS[lv]
	if now - t0 > SETTLE then
		ft[#ft + 1] = dt
		ents, boxes, lua = ents + live.n_ent, boxes + live.n_box, lua + live.lua_ms
		lua_max = math.max(lua_max, live.lua_ms)
	end
	if now - t0 > PHASE then
		local sum, slow, c = 0, 0, #ft
		for _, t in ipairs(ft) do sum = sum + t; if t > 20 then slow = slow + 1 end end
		table.sort(ft)
		log(string.format("level %d %-3s | %4.0f entities %4.0f boxes | %5.1f fps, average %.2f ms, median %.2f, p99 %.2f, max %.1f, %d of %d over 20 ms | mod lua %.3f ms, worst %.2f",
			lv, on == 0 and "off" or "ON", ents / c, boxes / c, 1000 * c / sum, sum / c, ft[math.ceil(c / 2)], ft[math.ceil(c * 0.99)], ft[c], slow, c, lua / c, lua_max))
		ft, ents, boxes, lua, lua_max = {}, 0, 0, 0, 0
		step, t0 = step + 1, now
		if ONLY and step == #ORDER then done = n + 5 return end
		if step == #LEVELS * 4 then
			cap.cap_press(F5, 0); cap.cap_press(F9, 3); cap.cap_press(TAB, 3.2); cap.cap_press(F9, 5); cap.cap_press(TAB, 5.2)
			cap.cap_press(E, 6); cap.cap_press(ENTER, 6.3); cap.cap_press(ESC, 24)
			done = n + 20
			return
		end
		cap.cap_buffer(ONLY and ORDER[step + 1] or step % 2)
	end
	if level then populate(level) end
end
