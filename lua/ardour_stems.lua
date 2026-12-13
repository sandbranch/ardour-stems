ardour {
	["type"]    = "EditorAction",
	name        = "Separate Stems",
	license     = "GPL-2.0-or-later",
	author      = "ardour-stems",
	description = [[Split each selected audio region into drums, bass, other and vocals with Demucs, and add the stems as new tracks at the region's position.]]
}

function factory () return function ()

	local function fail (msg)
		LuaDialog.Message ("Separate Stems", msg, LuaDialog.MessageType.Error, LuaDialog.ButtonType.Close):run ()
	end

	-- os.execute is missing when Ardour's Lua sandbox is on, and on Windows.
	if not os.execute then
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

	-- single-quote for /bin/sh
	local function q (s)
		return "'" .. string.gsub (s, "'", "'\\''") .. "'"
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

	-- Polls every 0.1 s for up to `seconds`, until `path` has content.
	local function wait_for (path, seconds)
		for _ = 1, seconds * 10 do
			local s = read_file (path)
			if s then return s end
			ARDOUR.LuaAPI.usleep (100000)
		end
		return nil
	end

	local function file_size (path)
		local f = io.open (path, "rb")
		if not f then return 0 end
		local n = f:seek ("end")
		f:close ()
		return n or 0
	end

	-- Runs a shell command in the background, so the progress window stays
	-- alive. The wrapper keeps the pid (for cancel) and the exit status, so a
	-- crash is noticed even though the command never reports it. Both files
	-- are written under another name and renamed, so they are never read half
	-- written. Returns the pid and status file names.
	local function start (cmd, base)
		local pidf, statusf = base .. ".pid", base .. ".status"
		os.execute ("( " .. cmd .. " & echo $! > " .. q (pidf .. ".tmp") .. "; mv " .. q (pidf .. ".tmp") .. " " .. q (pidf)
			.. "; wait $!; echo $? > " .. q (statusf .. ".tmp") .. "; mv " .. q (statusf .. ".tmp") .. " " .. q (statusf) .. " ) 2>/dev/null &")
		return pidf, statusf
	end

	-- Waits for a command from start(), showing progress() (0..1). Returns its
	-- exit status, or nil if the user cancelled, in which case the command and
	-- its children have been stopped before this returns.
	local function wait (pdialog, pidf, statusf, label, progress)
		while true do
			local status = read_file (statusf)
			if status then return status end
			if pdialog:progress (progress (), label) or pdialog:canceled () then
				local pid = wait_for (pidf, 5)
				if pid then os.execute ("pkill -P " .. pid .. "; kill " .. pid) end
				wait_for (statusf, 10)
				return nil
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

	-- The model we ship holds no weights. They are the Demucs author's own file
	-- on Hugging Face (the source Demucs itself downloads from first), fetched
	-- once with the user's consent and checked against this hash.
	local WEIGHTS = {
		file   = "955717e8.safetensors",
		size   = 84025440,
		sha256 = "d9fa14133cfcc034a6758923bb3a8ca9f8dfd0b582134643bbf83f72c17576dd",
		page   = "huggingface.co/adefossez/HTDemucs",
		url    = "https://huggingface.co/adefossez/HTDemucs/resolve/cbc8a9b1a87023b7fd74e7b3412e6321c0eab003/955717e8.safetensors",
	}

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
	local model = find_data ("htdemucs.ort")
	local weights = nil
	local needs_weights = false
	if not model then
		model = find_data ("htdemucs.onnx")
		if not model then
			fail ("Cannot find the Demucs model (htdemucs.onnx). Install it to ~/.local/share/ardour-stems or /usr/share/ardour-stems.")
			return
		end
		weights = find_data (WEIGHTS.file)
		needs_weights = true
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
	-- audio lives on. Import copies the stems into the session, so the folder
	-- is removed again at the end.
	local work = string.gsub (Session:path (), "/+$", "") .. "/stems-work-" .. os.time ()
	os.execute ("mkdir -p " .. q (work))
	local function cleanup ()
		os.execute ("rm -rf " .. q (work))
	end

	local pdialog = nil

	if needs_weights and not weights then
		local ok = LuaDialog.Message ("Separate Stems",
			"Separate Stems needs the Demucs model weights (84 MB). They are downloaded once from "
			.. "the Demucs author's page, " .. WEIGHTS.page .. ", and kept in " .. user_dir .. ".\n\n"
			.. "The author has not given the weights a licence: the Demucs README says their licence "
			.. "is unclear, because some of the training data was for research use only.\n\n"
			.. "Download them now?",
			LuaDialog.MessageType.Question, LuaDialog.ButtonType.Yes_No):run ()
		if ok ~= LuaDialog.Response.Yes then
			cleanup ()
			return
		end
		local final = user_dir .. "/" .. WEIGHTS.file
		local part = final .. ".part"
		local script = "mkdir -p " .. q (user_dir) .. " || exit 1\n"
			.. "if command -v curl >/dev/null 2>&1; then curl -fsSL --retry 3 -o " .. q (part) .. " " .. q (WEIGHTS.url) .. " || exit 1\n"
			.. "elif command -v wget >/dev/null 2>&1; then wget -q -O " .. q (part) .. " " .. q (WEIGHTS.url) .. " || exit 1\n"
			.. "else echo 'Downloading needs curl or wget; neither is installed.' >&2; exit 1; fi\n"
			.. "if ! echo " .. q (WEIGHTS.sha256 .. "  " .. part) .. " | sha256sum -c --status; then\n"
			.. "  rm -f " .. q (part) .. "; echo 'The download does not match the expected file (SHA-256).' >&2; exit 1; fi\n"
			.. "mv " .. q (part) .. " " .. q (final) .. "\n"
		local base = work .. "/download"
		pdialog = LuaDialog.ProgressWindow ("Separate Stems", true)
		local pidf, statusf = start ("sh -c " .. q (script) .. " 2> " .. q (base .. ".log"), base)
		local status = wait (pdialog, pidf, statusf, "Downloading the Demucs weights (84 MB)",
			function () return file_size (part) / WEIGHTS.size end)
		if status ~= "0" then
			os.execute ("rm -f " .. q (part))
			pdialog:done ()
			if status then
				fail ("Downloading the weights from " .. WEIGHTS.page .. " failed:\n"
					.. (read_file (base .. ".log") or ("status " .. status)))
			end
			cleanup ()
			return
		end
		weights = final
	end

	local rate = Session:nominal_sample_rate ()
	pdialog = pdialog or LuaDialog.ProgressWindow ("Separate Stems", true)

	for i, r in ipairs (regions) do
		local ar = r:to_audioregion ()
		-- Ardour keeps a stereo region as one mono file per channel.
		local inputs = ""
		for c = 0, math.min (ar:n_channels (), 2) - 1 do
			inputs = inputs .. " " .. q (r:source (c):to_filesource ():path ())
		end

		local dir = work .. "/" .. i
		local progress = dir .. ".progress"
		local cmd = q (binary)
			.. " --model " .. q (model)
			.. (weights and (" --weights " .. q (weights)) or "")
			.. " --out " .. q (dir)
			.. " --name " .. q ((string.gsub (r:name (), "[/\\]", "_")))
			.. " --start " .. r:start ():samples ()
			.. " --length " .. r:length ():samples ()
			.. " --session-rate " .. rate
			.. " --gain " .. ar:scale_amplitude ()
			.. " --progress " .. q (progress)
			.. inputs
			.. " > " .. q (dir .. ".files") .. " 2> " .. q (dir .. ".log")
		local pidf, statusf = start (cmd, dir)
		local label = string.format ("Separating '%s' (%d of %d)", r:name (), i, #regions)
		local status = wait (pdialog, pidf, statusf, label,
			function ()
				local p = read_file (progress)
				return ((p == "done" and 1 or tonumber (p) or 0) + i - 1) / #regions
			end)
		if not status then
			-- wait() has stopped the program, so it cannot create the folder again.
			pdialog:done ()
			cleanup ()
			return
		end
		local state = read_file (progress) or ""

		-- The program prints one stem path per line on stdout.
		local files = C.StringVector ()
		for line in string.gmatch (read_file (dir .. ".files") or "", "[^\n]+") do
			if exists (line) then files:push_back (line) end
		end

		if status ~= "0" or state ~= "done" or files:empty () then
			pdialog:done ()
			local log = read_file (dir .. ".log") or ""
			if log == "" then log = "the program stopped with status " .. status end
			fail ("Separating '" .. r:name () .. "' failed:\n" .. log)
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
