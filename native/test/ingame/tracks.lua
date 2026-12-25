-- Separate sound tracks (copy to out/selftest.lua): the crowd scene, then every toggle in the editor, then an export with all five tracks.
-- Env: NCT_LEVEL 0-3, NCT_SECS, NCT_WAIT, NCT_TRACKS=0, NCT_NOEDIT. test/ingame/tracks.py checks levels and sync.
local ffi = require("ffi")
local cap = ...
local P = "mods/noita_capture/out/"
if os.getenv("NCT_ZOOM") == "1" then ModMagicNumbersFileAdd(P .. "magic.xml") end
local F5, F9, E, ENTER, ESC, TAB = 62, 66, 8, 40, 41, 43
local FOES = { "bat", "shotgunner", "miner", "slimeshooter", "firemage", "zombie", "rat" }
local SHOTS = { "light_bullet", "bubbleshot", "light_bullet_blue", "spitter" }
local LEVEL = ({ [0] = { 0, 0 }, { 20, 60 }, { 40, 150 }, { 80, 300 } })[tonumber(os.getenv("NCT_LEVEL") or "2")]
local SECS = tonumber(os.getenv("NCT_SECS") or "14")
if os.getenv("NCT_TRACKS") == "0" then cap.cap_tracks(0) end                                  -- to compare: without separate tracks
local live, t0, last, done, hx, hy, magenta, cyan
local ft, ents, most = {}, 0, 0
local st = { n = 0, bad = 0, worst = 0, sized = 0, missing = 0 }
local function log(s) cap.cap_log("stress: " .. s) end
local function near(tag) return EntityGetInRadiusWithTag(hx, hy, 230, tag) or {} end

local function populate()
	local foes, shots = near("enemy"), near("projectile")
	for i = 1, math.min(10, LEVEL[1] - #foes) do
		local e = EntityLoad("data/entities/animals/" .. FOES[math.random(#FOES)] .. ".xml", hx + math.random(-190, 190), hy + math.random(-100, 40))
		local d = EntityGetFirstComponent(e, "DamageModelComponent")
		if d then ComponentSetValue2(d, "max_hp", 1e6); ComponentSetValue2(d, "hp", 1e6) end
		foes[#foes + 1] = e
	end
	for i = 1, math.min(40, LEVEL[2] - #shots) do
		local who = foes[math.random(math.max(1, #foes))]
		local x, y = hx + math.random(-200, 200), hy + math.random(-110, 60)
		local p = EntityLoad("data/entities/projectiles/deck/" .. SHOTS[math.random(#SHOTS)] .. ".xml", x, y)
		if p and p ~= 0 and who then
			local a = math.random() * 6.283
			GameShootProjectile(who, x, y, x + math.cos(a) * 100, y + math.sin(a) * 100, p)
		end
	end
end

-- what was reported for the last frame against what the components say now: sizes that are out of date
local function check_reported()
	local b = 0
	for i = 0, live.n_ent - 1 do
		local en = live.ent[i]
		local comps = EntityGetIsAlive(en.eid) and EntityGetComponent(en.eid, "HitboxComponent") or nil
		if comps then
			local _, _, _, sx, sy = EntityGetTransform(en.eid)
			if #comps ~= en.nbox then st.missing = st.missing + 1 else
				for j = 1, #comps do
					local h, r = comps[j], live.box[b + j - 1]
					local w = (ComponentGetValue2(h, "aabb_max_x") - ComponentGetValue2(h, "aabb_min_x")) * math.abs(sx)
					local t = (ComponentGetValue2(h, "aabb_max_y") - ComponentGetValue2(h, "aabb_min_y")) * math.abs(sy)
					local d = math.max(math.abs(w - (r.x1 - r.x0)), math.abs(t - (r.y1 - r.y0)))
					st.n = st.n + 1
					if en.kind >= 2 then st.sized = st.sized + 1 end
					if d > 0.05 then st.bad = st.bad + 1; if d > st.worst then st.worst = d; log(string.format("size off by %.2f: %s", d, EntityGetFilename(en.eid))) end end
				end
			end
		end
		b = b + en.nbox
	end
end

return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if done then if n == done then log("done") end return end
	if n < 90 or not pl then return end
	if not hx then
		live = ffi.cast("nc_live*", cap.cap_live())
		hx, hy = EntityGetTransform(pl)
		hy = hy - 60
		GlobalsSetValue("nct_x", tostring(hx)); GlobalsSetValue("nct_y", tostring(hy + 20))
		magenta, cyan = EntityLoad(P .. "magenta.xml", hx, hy - 20), EntityLoad(P .. "cyan.xml", hx, hy - 60)
		if os.getenv("NCT_MODE") then cap.cap_mode(os.getenv("NCT_MODE")) end
		t0, last = cap.cap_now(), cap.cap_now()
	end
	local dm = EntityGetFirstComponent(pl, "DamageModelComponent")
	if dm then EntitySetComponentIsEnabled(pl, dm, false) end                                -- no red flash over the picture
	EntitySetTransform(pl, hx + 50 * math.sin(n / 23), hy + 25 * math.cos(n / 17))          -- the camera follows
	local v = EntityGetFirstComponent(cyan, "VelocityComponent")
	local x, y = EntityGetTransform(cyan)
	if v and x and n % 15 == 0 then ComponentSetValue2(v, "mVelocity", math.max(-300, math.min(300, (hx - x) * 4 + 90)), math.max(-200, math.min(200, (hy - 30 - y) * 4 + 40))) end
	local now = cap.cap_now()
	if now - t0 > 1.5 then ft[#ft + 1] = (now - last) * 1000; ents = ents + live.n_ent; most = math.max(most, live.n_ent) end
	last = now
	if n % 7 == 0 then check_reported() end
	if now - t0 > SECS then
		local sum = 0
		for _, t in ipairs(ft) do sum = sum + t end
		log(string.format("%d entities on average, %d at most, %.1f fps", ents / #ft, most, 1000 * #ft / sum))
		log(string.format("reported sizes: %d checked (%d of projectiles), %d out of date, worst %.2f, %d box counts differ", st.n, st.sized, st.bad, st.worst, st.missing))
		if os.getenv("NCT_NOEDIT") then done = n + 5 return end
		local function click(x, y, t) cap.cap_press(x * 10000 + y, t) end
		cap.cap_press(F5, 0)
		click(1790, 106, 1.5); cap.cap_press(F9, 2)                                     -- Audio Tracks
		for i = 1, 4 do click(1300, 268 + 33 * i, 2 + 0.7 * i) end                      -- main goes off, the others come on
		cap.cap_press(F9, 5.3); click(1300, 268, 5.6); cap.cap_press(F9, 6)             -- main again
		cap.cap_press(E, 6.5)
		cap.cap_press(F9, 8.3); cap.cap_press(ENTER, 8.6); cap.cap_press(ESC, 8.6 + tonumber(os.getenv("NCT_WAIT") or "20"))
		done = n + 6
		return
	end
	local lag = tonumber(os.getenv("NCT_LAG") or "0")                                      -- a slow game without a crowd: ms per frame
	if lag > 0 then local t = cap.cap_now(); while cap.cap_now() - t < lag / 1000 do end end
	populate()
end
