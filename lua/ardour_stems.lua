ardour {
	["type"]    = "EditorAction",
	name        = "Separate Stems",
	license     = "GPL-2.0-or-later",
	author      = "ardour-stems",
	description = [[Split each selected audio region into drums, bass, other and vocals with Demucs, and add the stems as new tracks at the region's position.]]
}

-- This script only starts the ardour-stems program (os.forkexec) and reads the
-- files it writes, so it needs no shell. The program reports through a
-- progress file: "<fraction> <beat>" while it runs, then "done", "cancelled"
-- or "error: <message>". The beat changes twice a second while the program
-- lives, so a file that stops changing means it has died.

function factory () return function ()

	local function fail (msg)
		LuaDialog.Message ("Separate Stems", msg, LuaDialog.MessageType.Error, LuaDialog.ButtonType.Close):run ()
	end

	-- os.forkexec is missing when Ardour's Lua sandbox is on.
	if not os.forkexec then
		fail ("Separate Stems runs an external program, which Ardour's Lua sandbox does not allow. Set sandbox-all-lua-scripts to 0 in Ardour's ui_config file to turn the sandbox off.")
		return
	end

	local function exists (path)
		return path ~= "" and ARDOUR.LuaAPI.file_test (path, ARDOUR.LuaAPI.FileTest.Exists)
	end

	local function first_existing (list)
		for _, f in ipairs (list) do
			if exists (f) then return f end
		end
		return nil
	end

	local function read_file (path)
		local f = io.open (path, "r")
		if not f then return nil end
		local s = f:read ("*a")
		f:close ()
		s = string.gsub (s, "%s+$", "")
		if s == "" then return nil end
		return s
	end

	local function file_size (path)
		local f = io.open (path, "rb")
		if not f then return 0 end
		local n = f:seek ("end")
		f:close ()
		return n or 0
	end

	local function touch (path)
		local f = io.open (path, "w")
		if f then f:close () end
	end

	-- key=value lines, # comments
	local function read_settings (path)
		local t = {}
		for line in string.gmatch (read_file (path) or "", "[^\r\n]+") do
			local k, v = string.match (line, "^([%w_]+)=(.*)$")
			if k then t[k] = v end
		end
		return t
	end

	local function finished (state)
		return state == "done" or state == "cancelled" or (state ~= nil and string.sub (state, 1, 6) == "error:")
	end

	-- Follows a program started with forkexec until it finishes. Returns
	-- "done", "cancelled" or "error: ...". Its progress (0..1) is mapped
	-- through scale () for the progress window.
	local function follow (pdialog, progress, cancel, label, scale)
		local last, quiet = nil, 0
		while true do
			local state = read_file (progress)
			if finished (state) then return state end
			if state ~= last then last, quiet = state, 0 else quiet = quiet + 1 end
			-- 150 polls of 0.2 s: 30 s without a beat
			if quiet > 150 then
				return "error: the program stopped answering (it may have crashed or run out of memory)"
			end
			local frac = tonumber (string.match (state or "", "^(%S+)")) or 0
			if pdialog:progress (scale (frac), label) or pdialog:canceled () then
				touch (cancel)
				-- The program stops within a second; wait for it, so nothing
				-- writes into the work folder after it is removed.
				for _ = 1, 50 do
					if finished (read_file (progress)) then break end
					ARDOUR.LuaAPI.usleep (200000)
				end
				return "cancelled"
			end
			ARDOUR.LuaAPI.usleep (200000)
		end
	end

	local home = os.getenv ("HOME") or ""
	local data_home = os.getenv ("XDG_DATA_HOME") or ""
	if data_home == "" then data_home = home .. "/.local/share" end
	local user_dir = data_home .. "/ardour-stems"
	local share_dirs = { user_dir, "/usr/local/share/ardour-stems", "/usr/share/ardour-stems" }
	local function find_data (name)
		local list = {}
		for _, d in ipairs (share_dirs) do table.insert (list, d .. "/" .. name) end
		return first_existing (list)
	end

	local binary = first_existing ({
		home .. "/.local/bin/ardour-stems",
		"/usr/local/bin/ardour-stems",
		"/usr/bin/ardour-stems",
	})
	if not binary then
		fail ("Cannot find the ardour-stems program. Install it to ~/.local/bin or /usr/bin.")
		return
	end

	-- A model built locally with scripts/make-model.sh has the weights inside.
	-- The model we ship has none; its .weights file says where the Demucs
	-- author publishes them, and they are fetched once, with consent.
	local model = find_data ("htdemucs.ort")
	local source = nil
	local weights = nil
	if not model then
		model = find_data ("htdemucs.onnx")
		if not model then
			fail ("Cannot find the Demucs model (htdemucs.onnx). Install it to ~/.local/share/ardour-stems or /usr/share/ardour-stems.")
			return
		end
		local sidecar = string.gsub (model, "%.onnx$", ".weights")
		source = read_settings (sidecar)
		if not source.file or not tonumber (source.size) then
			fail ("Cannot read " .. sidecar .. ", which says where the model's weights come from.")
			return
		end
		for _, d in ipairs (share_dirs) do
			local p = d .. "/" .. source.file
			if exists (p) and file_size (p) == tonumber (source.size) then weights = p break end
		end
	end

	local regions = {}
	for r in Editor:get_selection ().regions:regionlist ():iter () do
		if not r:to_audioregion ():isnil () then
			table.insert (regions, r)
		end
	end
	if #regions == 0 then
		fail ("Select one or more audio regions first.")
		return
	end

	-- Work inside the session folder: it is ours, writable, and on the disk the
	-- audio lives on. The program makes the folder; import copies the stems
	-- into the session, so it is removed again at the end.
	local work = string.gsub (Session:path (), "/+$", "") .. "/stems-work-" .. os.time ()
	local function cleanup ()
		os.forkexec (binary, "--remove-work", work)
	end

	local pdialog = nil

	if source and not weights then
		local mb = math.floor (tonumber (source.size) / 1e6 + 0.5)
		local where = source.page or source.url
		local ok = LuaDialog.Message ("Separate Stems",
			"Separate Stems needs the Demucs model weights (" .. mb .. " MB). They are downloaded once from "
			.. "the Demucs author's page, " .. where .. ", and kept in " .. user_dir .. ".\n\n"
			.. "The author has not given the weights a licence: the Demucs README says their licence "
			.. "is unclear, because some of the training data was for research use only.\n\n"
			.. "Download them now?",
			LuaDialog.MessageType.Question, LuaDialog.ButtonType.Yes_No):run ()
		if ok ~= LuaDialog.Response.Yes then return end
		local target = user_dir .. "/" .. source.file
		local progress, cancel = work .. "/download.progress", work .. "/cancel"
		pdialog = LuaDialog.ProgressWindow ("Separate Stems", true)
		if not os.forkexec (binary, "--fetch", "--model", model, "--weights", target,
				"--progress", progress, "--cancel", cancel) then
			pdialog:done ()
			fail ("Cannot start " .. binary .. ".")
			return
		end
		local state = follow (pdialog, progress, cancel,
			"Downloading the Demucs weights (" .. mb .. " MB)", function (f) return f end)
		if state ~= "done" then
			pdialog:done ()
			if state ~= "cancelled" then
				fail ("Downloading the weights from " .. where .. " failed:\n" .. string.gsub (state, "^error: ", ""))
			end
			cleanup ()
			return
		end
		weights = target
	end

	local rate = Session:nominal_sample_rate ()
	pdialog = pdialog or LuaDialog.ProgressWindow ("Separate Stems", true)

	for i, r in ipairs (regions) do
		local ar = r:to_audioregion ()
		local dir = work .. "/" .. i
		local progress, list, cancel = dir .. ".progress", dir .. ".list", work .. "/cancel"
		local args = {
			binary,
			"--model", model,
			"--out", dir,
			"--name", (string.gsub (r:name (), "[/\\]", "_")),
			"--start", tostring (r:start ():samples ()),
			"--length", tostring (r:length ():samples ()),
			"--session-rate", tostring (rate),
			"--gain", tostring (ar:scale_amplitude ()),
			"--progress", progress,
			"--list", list,
			"--cancel", cancel,
		}
		if weights then
			table.insert (args, "--weights")
			table.insert (args, weights)
		end
		-- Ardour keeps a stereo region as one mono file per channel.
		for c = 0, math.min (ar:n_channels (), 2) - 1 do
			table.insert (args, r:source (c):to_filesource ():path ())
		end

		if not os.forkexec (table.unpack (args)) then
			pdialog:done ()
			fail ("Cannot start " .. binary .. ".")
			cleanup ()
			return
		end
		local label = string.format ("Separating '%s' (%d of %d)", r:name (), i, #regions)
		local state = follow (pdialog, progress, cancel, label,
			function (f) return (f + i - 1) / #regions end)

		if state == "cancelled" then
			pdialog:done ()
			cleanup ()
			return
		end

		-- The program lists one stem path per line, written before "done".
		local files = C.StringVector ()
		for line in string.gmatch (read_file (list) or "", "[^\n]+") do
			if exists (line) then files:push_back (line) end
		end

		if state ~= "done" or files:empty () then
			pdialog:done ()
			local why = "the program wrote no stems"
			if state ~= "done" then why = string.gsub (state, "^error: ", "") end
			fail ("Separating '" .. r:name () .. "' failed:\n" .. why)
			cleanup ()
			return
		end

		Editor:do_import (files,
			Editing.ImportDistinctFiles, Editing.ImportAsTrack, ARDOUR.SrcQuality.SrcBest,
			ARDOUR.MidiTrackNameSource.SMFFileAndTrackName, ARDOUR.MidiTempoMapDisposition.SMFTempoIgnore,
			r:position (), ARDOUR.PluginInfo (), ARDOUR.Track (), false)
	end

	pdialog:done ()
	cleanup ()
end end
