-- Runs as a LuaComponent on the player (script_damage_received). Puts every hit into a global queue; the mod's main script takes it
-- in the same game frame. An enemy that no longer exists (it exploded, or died before its shot landed) is passed on by its id: the
-- main script remembers who that was.
function damage_received(damage, message, responsible, is_fatal, projectile)
	if not damage or damage <= 0 then return end
	local e = responsible or 0
	if e == 0 and projectile and projectile ~= 0 then
		local pc = EntityGetFirstComponentIncludingDisabled(projectile, "ProjectileComponent")
		e = pc and ComponentGetValue2(pc, "mWhoShot") or 0
	end
	if e == GetUpdatedEntityID() then e = 0 end
	local file, name = "", ""
	if e ~= 0 and EntityGetIsAlive(e) and not (EntityHasTag(e, "enemy") or EntityHasTag(e, "boss")) then e = 0 end
	if e == 0 and not is_fatal then return end                       -- a death is always told, for the auto cam
	if e ~= 0 and EntityGetIsAlive(e) then
		file = (EntityGetFilename(e) or ""):gsub("[|\n]", "")
		name = (EntityGetName(e) or ""):gsub("[|\n]", "")
	end
	local q = GlobalsGetValue("nc_dmg_q", "")
	if #q < 16000 then GlobalsSetValue("nc_dmg_q", q .. string.format("%.6f|%d|%s|%s|%d|%d\n", damage, e, file, name, projectile or 0, is_fatal and 1 or 0)) end
end
