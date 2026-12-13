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

	local home = os.getenv ("HOME") or ""
	local binary = first_existing ({
		home .. "/.local/bin/ardour-stems",
		"/usr/local/bin/ardour-stems",
		"/usr/bin/ardour-stems",
	})
	local model = first_existing ({
		home .. "/.local/share/ardour-stems/htdemucs.ort",
		"/usr/local/share/ardour-stems/htdemucs.ort",
		"/usr/share/ardour-stems/htdemucs.ort",
	})
	if not binary then
		fail ("Cannot find the ardour-stems program. Install it to ~/.local/bin or /usr/bin.")
		return
	end
	if not model then
		fail ("Cannot find the Demucs model (htdemucs.ort). Install it to ~/.local/share/ardour-stems or /usr/share/ardour-stems.")
		return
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

	local rate = Session:nominal_sample_rate ()
	local pdialog = LuaDialog.ProgressWindow ("Separate Stems", true)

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
			.. " --out " .. q (dir)
			.. " --name " .. q ((string.gsub (r:name (), "[/\\]", "_")))
			.. " --start " .. r:start ():samples ()
			.. " --length " .. r:length ():samples ()
			.. " --session-rate " .. rate
			.. " --gain " .. ar:scale_amplitude ()
			.. " --progress " .. q (progress)
			.. inputs
			.. " > " .. q (dir .. ".files") .. " 2> " .. q (dir .. ".log")
		-- Run in the background so the progress window stays alive. The wrapper
		-- keeps the program's pid (for cancel) and its exit status, so a crash
		-- is noticed even though it never writes 'done' or 'error:'. Both files
		-- are written under another name and renamed, so they are never read half
		-- written.
		local pidf, statusf = dir .. ".pid", dir .. ".status"
		os.execute ("( " .. cmd .. " & echo $! > " .. q (pidf .. ".tmp") .. "; mv " .. q (pidf .. ".tmp") .. " " .. q (pidf)
			.. "; wait $!; echo $? > " .. q (statusf .. ".tmp") .. "; mv " .. q (statusf .. ".tmp") .. " " .. q (statusf) .. " ) &")

		local label = string.format ("Separating '%s' (%d of %d)", r:name (), i, #regions)
		local status
		while true do
			status = read_file (statusf)
			if status then break end
			local frac = ((tonumber (read_file (progress)) or 0) + i - 1) / #regions
			if pdialog:progress (frac, label) or pdialog:canceled () then
				local pid = wait_for (pidf, 5)
				if pid then os.execute ("kill " .. pid) end
				-- Delete the work folder only once the program has gone, or it
				-- would create it again.
				wait_for (statusf, 10)
				pdialog:done ()
				cleanup ()
				return
			end
			ARDOUR.LuaAPI.usleep (200000)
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
