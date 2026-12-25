local e, n = GetUpdatedEntityID(), GameGetFrameNum()
local bx, by = tonumber(GlobalsGetValue("nct_x", "0")), tonumber(GlobalsGetValue("nct_y", "0"))
EntitySetTransform(e, bx + 60 * math.sin(n / 9), by - 40 + 25 * math.cos(n / 7))
