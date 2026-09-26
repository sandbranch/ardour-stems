ardour {
	["type"]    = "EditorAction",
	name        = "Separate Stems",
	license     = "GPL-2.0-or-later",
	author      = "ardour-stems",
	description = [[Split each selected audio region into drums, bass, other and vocals with Demucs, and add the stems as new tracks at the region's position.]]
}

-- Settings shown when the action is assigned to a button. Empty means "look in
-- the usual install locations".
function action_params ()
	return
	{
		["binary"] = { title = "ardour-stems program (empty = auto)", default = "" },
		["model"]  = { title = "Model file, .ort (empty = auto)",     default = "" },
	}
end

function factory (params) return function ()
	local p = params or {}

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
		return s
	end

	local function fail (msg)
		LuaDialog.Message ("Separate Stems", msg, LuaDialog.MessageType.Error, LuaDialog.ButtonType.Close):run ()
	end

	local home = os.getenv ("HOME") or ""
	local binary = (p["binary"] ~= nil and p["binary"] ~= "") and p["binary"] or first_existing ({
		home .. "/.local/bin/ardour-stems",
		"/usr/local/bin/ardour-stems",
		"/usr/bin/ardour-stems",
	})
	local model = (p["model"] ~= nil and p["model"] ~= "") and p["model"] or first_existing ({
		home .. "/.local/share/ardour-stems/htdemucs.ort",
		"/usr/local/share/ardour-stems/htdemucs.ort",
		"/usr/share/ardour-stems/htdemucs.ort",
	})
	if not binary or not exists (binary) then
		fail ("Cannot find the ardour-stems program. Install it, or set its path in this action's settings.")
		return
	end
	if not model or not exists (model) then
		fail ("Cannot find the Demucs model (htdemucs.ort). Install it, or set its path in this action's settings.")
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

	local rate = Session:nominal_sample_rate ()
	local work = "/tmp/ardour-stems/" .. os.time ()
	os.execute ("mkdir -p " .. q (work))

	local pdialog = LuaDialog.ProgressWindow ("Separate Stems", true)
	local canceled = false

	for i, r in ipairs (regions) do
		local ar = r:to_audioregion ()
		-- Ardour keeps a stereo region as one mono file per channel.
		local inputs = ""
		for c = 0, math.min (ar:n_channels (), 2) - 1 do
			inputs = inputs .. " " .. q (r:source (c):to_filesource ():path ())
		end

		local name = string.gsub (r:name (), "[/\\]", "_")
		local dir = work .. "/" .. i
		local progress = dir .. ".progress"
		local cmd = q (binary)
			.. " --model " .. q (model)
			.. " --out " .. q (dir)
			.. " --name " .. q (name)
			.. " --start " .. r:start ():samples ()
			.. " --length " .. r:length ():samples ()
			.. " --session-rate " .. rate
			.. " --progress " .. q (progress)
			.. inputs
			.. " > " .. q (dir .. ".files") .. " 2> " .. q (dir .. ".log")
		-- Run in the background so the progress window stays alive; keep the pid for cancel.
		os.execute (cmd .. " & echo $! > " .. q (dir .. ".pid"))

		local label = string.format ("Separating '%s' (%d of %d)", r:name (), i, #regions)
		local state = "0"
		while true do
			state = read_file (progress) or "0"
			state = string.gsub (state, "%s+$", "")
			if state == "done" or string.sub (state, 1, 6) == "error:" then break end
			local frac = (tonumber (state) or 0) / #regions + (i - 1) / #regions
			if pdialog:progress (frac, label) or pdialog:canceled () then
				local pid = read_file (dir .. ".pid")
				if pid then os.execute ("kill " .. string.gsub (pid, "%s+", "")) end
				canceled = true
				break
			end
			ARDOUR.LuaAPI.usleep (200000)
		end
		if canceled then break end

		if state ~= "done" then
			pdialog:done ()
			fail ("Separating '" .. r:name () .. "' failed:\n" .. (read_file (dir .. ".log") or state))
			return
		end

		-- The program prints one stem path per line on stdout.
		local files = C.StringVector ()
		for line in string.gmatch (read_file (dir .. ".files") or "", "[^\n]+") do
			if string.sub (line, -4) == ".wav" and exists (line) then
				files:push_back (line)
			end
		end

		Editor:do_import (files,
			Editing.ImportDistinctFiles, Editing.ImportAsTrack, ARDOUR.SrcQuality.SrcBest,
			ARDOUR.MidiTrackNameSource.SMFFileAndTrackName, ARDOUR.MidiTempoMapDisposition.SMFTempoIgnore,
			r:position (), ARDOUR.PluginInfo (), ARDOUR.Track (), false)
	end

	pdialog:done ()
end end
