-- For trying the mod by hand (copy to out/selftest.lua): a medium fight around the player that never ends.
-- N: 20 nukes one after the other while the game crawls. B: fight off/on. Env NCT_AUTO=1: presses N by itself and ends (checks this script).
local cap = ...
cap.cap_show(63)                                                   -- every kind of hitbox data, whatever the settings say
if os.getenv("NCT_TRACKS") == "0" then cap.cap_tracks(0) end
local FOES = { "bat", "shotgunner", "miner", "slimeshooter", "firemage", "zombie", "rat" }
local SHOTS = { "light_bullet", "bubbleshot", "light_bullet_blue", "spitter" }
local N_FOES, N_SHOTS, KEY_N, KEY_B = 18, 45, 17, 5
local AUTO = os.getenv("NCT_AUTO") == "1"
local fight, left, slow_until, said = true, 0, 0, false
return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if n < 150 or not pl then return end
	local x, y = EntityGetTransform(pl)
	local d = EntityGetFirstComponent(pl, "DamageModelComponent")
	if d and ComponentGetValue2(d, "hp") < 200 then ComponentSetValue2(d, "max_hp", 400); ComponentSetValue2(d, "hp", 400) end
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
	if AUTO and n == 770 then cap.cap_log("stress: done") end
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
