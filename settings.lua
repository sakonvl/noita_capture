dofile("data/scripts/lib/mod_settings.lua")

local mod_id = "noita_capture"

-- One row: where videos go, a button to change it and one to open it. This page has no access to files or windows, init.lua does it.
local function folder_row(_, gui, in_main_menu, im_id)
	local x, dir = mod_setting_group_x_offset, ModSettingGet("noita_capture.save_dir") or ""
	local id = 0
	local function button(text, request)
		id = id + 1
		if GuiButton(gui, id, 0, 0, text) then
			if request then
				ModSettingSet("noita_capture.request", request)
			else
				ModSettingSetNextValue("noita_capture.save_dir", "", false)
				ModSettingSet("noita_capture.save_dir", "")
			end
		end
	end
	GuiIdPush(gui, im_id + 7000)
	GuiLayoutBeginHorizontal(gui, 0, 0)
	GuiText(gui, x, 0, "Folder: ")
	GuiTooltip(gui, "Exported clips and recordings (F10) are saved here.", "")
	if in_main_menu then                                              -- Noita runs mods only during a run, nobody could open a window
		GuiColorSetForNextWidget(gui, 0.6, 0.6, 0.6, 1)
		GuiText(gui, 0, 0, "(to choose or open it, start a run and pause)")
	else
		button("[Choose]", "choose")
		button("[Open]", "open")
	end
	if dir ~= "" then button("[Default]") end
	GuiLayoutEnd(gui)
	if #dir > 60 then dir = dir:sub(1, 3) .. "..." .. dir:sub(-54):gsub("^[\128-\191]+", "") end
	GuiColorSetForNextWidget(gui, 0.6, 0.6, 0.6, 1)
	GuiText(gui, x + 6, 0, dir ~= "" and dir or "Noita\\mods\\noita_capture\\out\\clips")
	GuiIdPop(gui)
end

local NAME = "Noita_Replay_$MM-DD-YY$_($SEED$)"

local FLAGS = {
	{ "$MM-DD-YY$", "Date. Any order works, also with YYYY." },
	{ "$HH-MM-SS$", "Time." },
	{ "$SEED$", "Seed of the world." },
	{ "$VERSION$", "Noita's build date, such as Jan-25-2025." },
	{ "$COORDS$", "Where you were when you opened the replay menu, such as 227,-86." },
	{ "$LENGTH$", "Length of the clip in seconds, such as 6s." },
}

local KEY_A, KEY_BACKSPACE, KEY_LCTRL, KEY_RCTRL = 4, 42, 224, 228
local all, held_since, last_cut = false, nil, 0               -- all: Ctrl+A was pressed, the next key replaces the name

local function name_row(_, gui, in_main_menu, im_id, setting)
	local id, x = "noita_capture.file_name", mod_setting_group_x_offset
	local value = ModSettingGetNextValue(id)
	if type(value) ~= "string" then value = NAME end
	local new = value
	GuiIdPush(gui, im_id + 7100)
	GuiLayoutBeginHorizontal(gui, 0, 0)
	GuiText(gui, x, 0, "Clip name: ")
	GuiTooltip(gui, "Now: " .. (value ~= "" and value or "(empty, the default name is used)"), "File name of exported clips. Recordings (F10) are named by date and time.")
	local reset = value ~= NAME and GuiButton(gui, 1, 0, 0, "[Default]")
	if all then
		GuiColorSetForNextWidget(gui, 0.4, 0.7, 1, 1)
		GuiText(gui, 0, 0, "all selected")
	end
	GuiLayoutEnd(gui)

	-- Noita's text box does not scroll: show the end of a long name, what is typed there belongs to the whole.
	-- (The "-" is needed because a text that starts with $ would be looked up as a translation.)
	local from = 1
	while GuiGetTextDimensions(gui, "-" .. value:sub(from)) > 300 do from = from + 1 end
	local shown = value:sub(from)
	local typed = GuiTextInput(gui, 2, x + 6, 0, shown, 308, 100,
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789$-_.,()[]+=#&!' ")
	local _, _, hovered = GuiGetPreviousWidgetInfo(gui)               -- the box takes keys while the mouse is on it
	local now = GameGetRealWorldTimeSinceStarted()
	if typed ~= shown then
		new = value:sub(1, from - 1) .. typed
		if all then new = #typed > #shown and typed:sub(#shown + 1) or "" end
		all = false
	end
	if not hovered then all = false end
	if hovered and InputIsKeyDown(KEY_BACKSPACE) then                 -- Noita deletes one letter per press; holding deletes on
		held_since = held_since or now
		if typed == shown and now - held_since > 0.4 and now - last_cut > 0.03 then new, last_cut = value:sub(1, -2), now end
	else
		held_since = nil
	end
	if hovered and InputIsKeyDown(KEY_A) and (InputIsKeyDown(KEY_LCTRL) or InputIsKeyDown(KEY_RCTRL)) then all = value ~= "" end

	for i, f in ipairs(FLAGS) do
		GuiColorSetForNextWidget(gui, 0.6, 0.6, 0.6, 1)
		if GuiButton(gui, 10 + i, x + 6, 0, "+ " .. f[1]) then new = value .. f[1] end
		GuiTooltip(gui, f[2], "Click to add it to the name.")
	end
	if reset then new = NAME end
	if new ~= value and #new <= 100 then
		ModSettingSetNextValue(id, new, false)
		ModSettingSet(id, new)
	end
	GuiIdPop(gui)
end

mod_settings_version = 1
mod_settings = {
	{
		category_id = "video",
		ui_name = "REPLAY BUFFER",
		ui_description = "The last 24 seconds are always kept in memory while the buffer runs. F5 opens the replay.",
		settings = {
			{
				id = "output",
				ui_name = "Video output",
				ui_description = "Size and frame rate of replays, exported clips (F5, then Export) and recordings (F10).\n"
					.. "In-game replays only: nothing is ever written to disk, replays are watched in the game (720p60).\n"
					.. "Changing this restarts the buffer.",
				value_default = "1080p60",
				values = {
					{ "1080p60", "1080p 60 fps" },
					{ "1080p30", "1080p 30 fps" },
					{ "720p60", "720p 60 fps" },
					{ "270p30", "270p 30 fps" },
					{ "off", "No output, in-game replays only" },
				},
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "tracks",
				ui_name = "Separate audio tracks",
				ui_description = "Also record projectiles, enemies, environment and music as tracks of their own.\n"
					.. "Listen to them in the replay (F5, Audio Tracks) or export them with a clip.",
				value_default = true,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "smooth",
				ui_name = "Smooth slow motion (experimental)",
				ui_description = "Replays at 25, 50 and 75% get pictures made in between, instead of repeating each one.\n"
					.. "They are guesses: explosions and sparks may smear. Exports have the speed the replay is set to.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "autostart",
				ui_name = "Start automatically",
				ui_description = "Start the replay buffer when a world is loaded. Otherwise F6 starts it.",
				value_default = true,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
		},
	},
	{
		category_id = "show",
		ui_name = "SHOWN WHEN A REPLAY OPENS",
		ui_description = "What is switched on each time you open the replay menu.\nToggle Hitbox Data in the menu changes it until you close the menu.",
		settings = {
			{
				id = "show_entity_box",
				ui_name = "Entity hitboxes",
				ui_description = "Boxes around Mina and enemies.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "show_entity_label",
				ui_name = "Entity labels",
				ui_description = "Names of Mina and enemies.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "show_enemy_proj_box",
				ui_name = "Enemy projectile hitboxes",
				ui_description = "Boxes around what enemies shoot.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "show_player_proj_box",
				ui_name = "Player projectile hitboxes",
				ui_description = "Boxes around what you shoot.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "show_proj_label",
				ui_name = "Projectile labels",
				ui_description = "Names of projectiles and who fired them.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "show_trail",
				ui_name = "Projectile trails",
				ui_description = "The path each projectile took.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
		},
	},
	{
		category_id = "files",
		ui_name = "SAVED VIDEOS",
		settings = {
			{
				ui_fn = folder_row,
			},
			{
				id = "by_run",
				ui_name = "One folder per run",
				ui_description = "Videos of the same run go into a folder of their own.\n"
					.. "A run with a single video gets no folder: it is made when the second one is saved.",
				value_default = false,
				scope = MOD_SETTING_SCOPE_RUNTIME,
			},
			{
				id = "file_name",
				value_default = NAME,
				scope = MOD_SETTING_SCOPE_RUNTIME,
				ui_fn = name_row,
			},
		},
	},
}

function ModSettingsUpdate(init_scope)
	mod_settings_update(mod_id, mod_settings, init_scope)
end

function ModSettingsGuiCount()
	return mod_settings_gui_count(mod_id, mod_settings)
end

function ModSettingsGui(gui, in_main_menu)
	mod_settings_gui(mod_id, mod_settings, gui, in_main_menu)
end
