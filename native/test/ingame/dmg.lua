function damage_received(damage, message, responsible, fatal, projectile)
	GlobalsSetValue("nct_dmg", GlobalsGetValue("nct_dmg", "") .. string.format("%.2f %s resp=%s alive=%s proj=%s; ", damage, tostring(message), tostring(responsible), tostring(responsible and EntityGetIsAlive(responsible)), tostring(projectile)))
end
