-- Does the mod change the sound of the game? The same sounds with and without separate tracks (NCT_TRACKS=0); drops.py compares.
if os.getenv("NCT_TRACKS") == "0" then (...).cap_tracks(0) end
-- Routing of the separate sound tracks (copy to out/selftest.lua): one kind of sound at a time. test/ingame/routing.py reads the result.
local cap = ...
local B = "data/audio/Desktop/"
local PHASES = {
	{ "projectiles", 0, { "projectiles.bank", "player_projectiles/bullet_light/create" }, { "projectiles.bank", "projectiles/fireball/create" }, { "explosion.bank", "explosion_small" } },
	{ "enemies", 0, { "animals.bank", "animals/zombie/damage/projectile" }, { "animals.bank", "animals/shotgunner/damage/projectile" }, { "animals.bank", "animals/slimeshooter/voc_shoot" } },
	{ "environment", 0, { "materials.bank", "collision/glass_potion/destroy" }, { "materials.bank", "collision/barrel_water/destroy" }, { "materials.bank", "collision/rock" } },
	{ "player", 0, { "player.bank", "player/air_whoosh" }, { "player.bank", "player/jump" }, { "player.bank", "player/kick" } },
	{ "music", 0, music = "music/oneshot/dark_01" },
}
local LEN, GAP = 4, 1.2
local t0, at, k, done
return function(n)
	local pl = (EntityGetWithTag("player_unit") or {})[1]
	if done then if n == done then cap.cap_log("stress: done") end return end
	if n < 150 or not pl then return end
	if n == 150 then for _, e in ipairs(EntityGetInRadiusWithTag(0, 0, 3000, "enemy") or {}) do EntityKill(e) end end
	local x, y = EntityGetTransform(pl)
	local t = cap.cap_now()
	if not k or t - t0 > LEN + GAP then
		k, t0, at = (k or 0) + 1, t, 0
		if not PHASES[k] then done = n + 5 return end
		cap.cap_log("phase " .. PHASES[k][1])
		if PHASES[k].music then GameTriggerMusicEvent(PHASES[k].music, true, x, y) end
	end
	local p = PHASES[k]
	if t - t0 < LEN and #p > 2 and n % 9 == 0 then
		at = n + 9
		local s = p[3 + math.floor(n / 9) % (#p - 2)]
		GamePlaySound(B .. s[1], s[2], x + p[2], y)
	end
end
