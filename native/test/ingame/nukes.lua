-- Many explosions while the game crawls (copy to out/selftest.lua): is every one of them heard in the replay?
-- Env: NCT_N explosions, NCT_EVERY frames apart, NCT_LAG ms added to every frame, NCT_WHAT entity, NCT_WAIT.
local cap = ...
local F5, E, ENTER, ESC = 62, 8, 40, 41
if os.getenv("NCT_TRACKS") == "0" then cap.cap_tracks(0) end
if os.getenv("NCT_MODE") then cap.cap_mode(os.getenv("NCT_MODE")) end
local N, EVERY, LAG = tonumber(os.getenv("NCT_N") or "20"), tonumber(os.getenv("NCT_EVERY") or "4"), tonumber(os.getenv("NCT_LAG") or "80")
local WHAT = os.getenv("NCT_WHAT") or "data/entities/projectiles/deck/nuke.xml"
local k, x, y, t0, tend, done, frames = 0, nil, nil, nil, nil, nil, 0
return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if done then if n == done then cap.cap_log("stress: done") end return end
	if n < 200 or not pl then return end
	if not x then
		x, y = EntityGetTransform(pl)
		for _, e in ipairs(EntityGetInRadiusWithTag(x, y, 3000, "enemy") or {}) do EntityKill(e) end
		t0 = cap.cap_now()
		cap.cap_log("nukes: start")
	end
	local d = EntityGetFirstComponent(pl, "DamageModelComponent")
	if d then EntitySetComponentIsEnabled(pl, d, false) end
	EntitySetTransform(pl, x, y)
	local now = cap.cap_now()
	frames = frames + 1
	if k < N and n % EVERY == 0 then
		k = k + 1
		local e = EntityLoad(WHAT, x + math.random(-150, 150), y - 40 + math.random(-60, 40))
		cap.cap_log(string.format("nukes: %d", k))
		local p = EntityGetFirstComponent(e, "ProjectileComponent")
		if p then ComponentSetValue2(p, "on_death_explode", true); ComponentSetValue2(p, "lifetime", 2) end
		if k == N then tend = now end
	end
	if tend and now - tend > 5 then
		cap.cap_log(string.format("nukes: %d in %.1f s, %.1f fps", N, tend - t0, frames / (now - t0)))
		cap.cap_press(F5, 0); cap.cap_press(E, 1); cap.cap_press(ENTER, 1.4); cap.cap_press(ESC, tonumber(os.getenv("NCT_WAIT") or "8"))
		done = n + 6
		return
	end
	if LAG > 0 then local t = cap.cap_now(); while cap.cap_now() - t < LAG / 1000 do end end
end
