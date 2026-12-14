# ardour-stems

Stem separation for [Ardour](https://ardour.org). Select audio regions, run
**Edit > Lua Scripts > Separate Stems**, and each region comes back as four new
tracks (drums, bass, other, vocals) lined up under the original.

The separation is [Demucs v4](https://github.com/adefossez/demucs) (htdemucs)
running on [ONNX Runtime](https://onnxruntime.ai) through
[demucs.onnx](https://github.com/sevagh/demucs.onnx): no Python, no GPU, no
server. A 3:50 song takes about two minutes on a 12-core Ryzen 9 5900X and
uses 3 GB of memory.

Website: https://sandbranch.github.io/ardour-stems/

**This is a working proof of concept.** It shows that stem separation can run inside
Ardour today, with no Python and no change to Ardour, and that the model can be
fetched on demand without anyone hosting it. It works on Linux, tested with
Ardour 9.8 on Ubuntu 26.04. Ready-built downloads for Linux (x86_64 and arm64),
macOS (Apple Silicon) and Windows (x64) are on the
[Releases](https://github.com/sandbranch/ardour-stems/releases) page. The macOS
and Windows builds pass the same automatic separation test as Linux on
GitHub's machines, but have not been tried in Ardour yet; reports are welcome.

This PoC was written in collaboration with Claude Code, Anthropic's AI coding
tool. Because of this, the code is not suitable for direct integration into
Ardour, but it is offered as a separate tool for now. The approach is described
in [Notes for Ardour developers](#notes-for-ardour-developers) for anyone who
wants to build it differently.

**Read [the licence questions](#the-licence-questions) before you use the
stems for anything you release.** The code is free software; the trained model
weights have no clear licence.

## Using it

1. Select one or more audio regions.
2. Run **Edit > Lua Scripts > Separate Stems**.
3. The first time only, it asks to download the model weights (84 MB) from the
   Demucs author's page. See [Model and weights](#model-and-weights).
4. A progress dialog follows each region. **Cancel** stops the work and leaves
   nothing behind.
5. The stems arrive as new tracks named after the region, at the region's
   position, sample rate and exact length. The region's gain is applied to
   them; its envelope and fades are not.

While it runs, the work happens in a `stems-work-...` folder inside the session,
which is removed when it finishes or is cancelled.

## How it fits together

- `lua/ardour_stems.lua`: the Ardour editor action. It starts the program with
  Ardour's `os.forkexec`, shows progress, and imports the stems as tracks. It
  needs no shell, so the same script can serve Linux, macOS and Windows.
- `src/main.cpp`: the `ardour-stems` program. Reads the region with libsndfile,
  resamples with libsamplerate (the same two libraries Ardour uses), runs Demucs,
  and writes one WAV per stem at the region's own sample rate and exact length.
  The region's gain is applied to the stems; its envelope and fades are not.
- `src/status.cpp`: how the two talk, through files only. The program rewrites
  a progress file twice a second (`<fraction> <beat>`, then `done`, `cancelled`
  or `error: ...`), so the action can tell a crash from a slow step, and it
  stops as soon as the action creates a cancel file.
- `src/fetch.cpp`, `src/sha256.cpp`: downloading and checking the weights.
- `third_party/demucs.onnx`: upstream inference code, used unmodified.

On Windows, Ardour's `os.forkexec` would show a console window for a
console program and gives it a stderr pipe that nothing reads, so the script
starts `ardour-stemsw.exe`, a build without a console that sends stderr to
`NUL`. Ardour passes arguments through the narrow `CreateProcess`, so session
paths with non-ASCII characters may not reach the program intact on Windows;
that is untested.

## Install from a release

Download the file for your system from
[Releases](https://github.com/sandbranch/ardour-stems/releases).

**Linux and macOS:**

    tar xzf ardour-stems-v0.2.0-linux-x86_64.tar.gz
    cd ardour-stems-v0.2.0-linux-x86_64
    ./install.sh

It installs to `~/.local` and puts the script in Ardour 9's script folder:
nothing system-wide, no sudo. It needs libsndfile and libsamplerate, which
most systems with Ardour already have, and says how to get them if not.
`./install.sh --uninstall` removes it again.

**Windows:** unzip `ardour-stems-v0.2.0-windows-x64.zip` and double-click
`install.cmd`. It installs to `%LOCALAPPDATA%\ardour-stems` and puts the
script in `%LOCALAPPDATA%\Ardour9\scripts`, without administrator rights. It
needs Microsoft's Visual C++ Redistributable (x64), which most PCs have, and
says where to get it if not. `install.cmd -Uninstall` removes it again.

Uninstalling keeps the downloaded weights; delete them by hand if you want.
Then [add the action in Ardour](#adding-the-action-in-ardour).

## Build

Needs CMake 3.20+, a C++20 compiler, and the dev packages for libsndfile,
libsamplerate and Eigen 3.4. On Ubuntu or Debian:

    sudo apt install cmake g++ pkg-config libsndfile1-dev libsamplerate0-dev libeigen3-dev
    git clone --recurse-submodules https://github.com/sandbranch/ardour-stems
    cd ardour-stems
    cmake -S . -B build
    cmake --build build

CMake downloads Microsoft's ONNX Runtime 1.30 CPU release for x86_64 or aarch64
(pinned by hash) and installs it privately next to the program. Alternatives:

- `-DUSE_SYSTEM_ONNXRUNTIME=ON` uses the distribution's package instead
  (`sudo apt install libonnxruntime-dev`; tested with Ubuntu 26.04's 1.23).
- `-DONNXRUNTIME_ROOT=/path` uses another install with `include/` and `lib/`.

## Model and weights

`models/htdemucs.onnx` (and `htdemucs_6s.onnx`, which also separates guitar
and piano) is the Demucs network **without its weights**: 6 MB of structure,
exported from Demucs's MIT code by `scripts/make-weightless-model.py`.

The weights are the Demucs author's own files on Hugging Face, the same place
Demucs itself downloads them from:

| Model | Weights file | From |
|---|---|---|
| `htdemucs.onnx` | `955717e8.safetensors`, 84 MB | huggingface.co/adefossez/HTDemucs |
| `htdemucs_6s.onnx` | `5c90dfd2.safetensors`, 55 MB | huggingface.co/adefossez/HTDemucs-6s |

Each model's `.weights` file names its weights file, URL (pinned to the
author's commit) and SHA-256. The first time you press **Separate Stems**, it
asks before downloading the weights; `ardour-stems --fetch` downloads them with
curl or wget, checks them, and keeps them in `~/.local/share/ardour-stems`.
Nothing is downloaded after that. The program reads the weights straight from
that file and checks its SHA-256 again on every run (0.3 s).

Read [the licence questions](#the-licence-questions) before you use the stems for anything you release.

Alternatively, `scripts/make-model.sh` converts Meta's checkpoint into a
complete `build/models/htdemucs.ort` with the weights inside (needs
[uv](https://docs.astral.sh/uv/) and a 2 GB Python environment; add
`--six-source` for six stems). To install it as well, configure with
`-DINSTALL_LOCAL_MODELS=ON`; the action then uses it and downloads nothing.

## Install after building

    cmake --install build --prefix ~/.local
    install -Dm644 lua/ardour_stems.lua ~/.config/ardour9/scripts/ardour_stems.lua

This copies the program, its private ONNX Runtime and the models under
`~/.local`, so the build tree can be removed afterwards.

## Adding the action in Ardour

After either kind of install, in Ardour: **Edit > Lua Scripts > Script Manager**, select an empty slot
under Action Scripts, press **Add/Set** and choose **Separate Stems**. It then
appears in **Edit > Lua Scripts**, and as a toolbar button if Ardour shows
action buttons.

**After updating the script,** remove **Separate Stems** in the Script Manager
and add it again: Ardour keeps its own compiled copy of an action script
(in `~/.config/ardour9/ui_scripts`) and does not reread the file.

If Ardour's Lua sandbox is on (`sandbox-all-lua-scripts`), the action cannot
start the program and says so.

## Command line

    ardour-stems --model htdemucs.onnx --weights 955717e8.safetensors --out stems/ song.wav

See `ardour-stems --help` for region offsets and progress reporting.

Six stems (adding guitar and piano) work from the command line with
`--model htdemucs_6s.onnx` and its own weights (`ardour-stems --fetch --model
htdemucs_6s.onnx --weights 5c90dfd2.safetensors` downloads them). The Demucs
author notes that the piano stem has "a lot of bleeding and artifacts", and in
our test much of a piano part ended up in the guitar stem, so the Ardour action
uses four stems for now.

## The licence questions

**The code** here is GPL-2.0-or-later, like Ardour, and everything it builds on
is free software (MIT, BSD, LGPL, MPL-2.0, Apache-2.0); see
[NOTICE.md](NOTICE.md) for each part.

**The trained Demucs weights are different, and nobody can give you a clear
answer on them.** Their author writes in the
[Demucs README](https://github.com/adefossez/demucs#license):

> The license of the weights is not clear: MusDB contains some data that were
> only usable for research purpose. I sadly cannot help granting a license,
> both coming from Meta custom data, or from the original MusDB data. The 6
> source variant of htdemucs was trained only on Meta internal dataset, which
> likely means CC-NC-BY license is applicable, as it was the case for all
> models released by FAIR.

The 4-stem model was trained on MUSDB18-HQ plus 800 of Meta's own songs.
[MUSDB18-HQ](https://zenodo.org/records/3338373) "is provided for educational
purposes only and the material contained in them should not be used for any
commercial purpose without the express permission of the copyright holders".

What this project does about it:

- **It does not distribute the weights.** It ships the Demucs network without
  them: structure only, exported from Demucs's MIT-licensed code.
- **Your machine downloads them from their author,** from his own Hugging Face
  pages, the same files `pip install demucs` downloads. It asks first, and says
  why.
- **It does not tell you that using them is fine,** because nobody can. What
  you may do with the stems is between you and the weights' author. If you
  plan to release music made with them, especially commercially, check first.

The only way to a model without these questions is to train one on data whose
terms allow it. We looked at the alternatives: Open-Unmix's `umxhq` weights are
MIT, but separate clearly worse (5.3 dB SDR against htdemucs's 9.0 in the
Demucs README's table, and audibly so in our test); re-uploads of htdemucs that
are tagged MIT are made from the same weights, so the tag cannot grant more
than their author did. Training our own htdemucs on MUSDB18-HQ and other
openly licensed data is possible but takes weeks of GPU time, and has not been
done yet.

## Notes for Ardour developers

What we learned that might help if Ardour ever builds this in itself:

- **No Python at run time.** Demucs v4 runs from C++ through ONNX Runtime with
  [demucs.onnx](https://github.com/sevagh/demucs.onnx). The program is 320 KB;
  ONNX Runtime adds about 29 MB.
- **On-demand weights without hosting them.** The network is exported without
  its weights (legacy `torch.onnx.export`, no constant folding, so every
  trained tensor stays a named initializer) and each weight points into the
  author's `.safetensors` file as external data. ONNX Runtime's
  `AddExternalInitializersFromFilesInMemory` fills them in at load time. See
  `scripts/make-weightless-model.py`. Its output matched the full model's
  exactly in our test.
- **Starting a program from a Lua action without a shell.** `os.execute` is
  missing on Windows, but `os.forkexec` exists on all three systems. It closes
  the child's stderr, and before Ardour 9.4 it returned false even when the
  program started (fixed in 673a2a903, 2026-03-19), so the script ignores its
  return value and follows a progress file the program rewrites twice a
  second. A cancel file stops it.
- **Action scripts are compiled when added.** Ardour stores the compiled script
  in `~/.config/ardour9/ui_scripts` and does not reread the `.lua` file, so
  users must remove and re-add the action after an update.
- **Speed.** A 3:50 song took about 2 minutes and 3 GB of memory on a 12-core
  Ryzen 9 5900X, CPU only.
- **The open question is the weights' licence,** above. Whether Ardour would
  want to start a download of weights without a clear licence is for Ardour to
  decide.
