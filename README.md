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

**Status:** works on Linux, tested with Ardour 9.8 on Ubuntu 26.04. There are
no packages yet: you build it from source. macOS and Windows are planned: the
script only uses what Ardour's Lua offers on all three systems, but neither it
nor the program has been built or tried there yet. A second mode that sends
the work to your own GPU server is planned too.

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

Linux is the only platform built and tested so far.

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

Read the licence note below before you use the stems commercially.

Alternatively, `scripts/make-model.sh` converts Meta's checkpoint into a
complete `build/models/htdemucs.ort` with the weights inside (needs
[uv](https://docs.astral.sh/uv/) and a 2 GB Python environment; add
`--six-source` for six stems). To install it as well, configure with
`-DINSTALL_LOCAL_MODELS=ON`; the action then uses it and downloads nothing.

## Install (per user, for now)

    cmake --install build --prefix ~/.local
    install -Dm644 lua/ardour_stems.lua ~/.config/ardour9/scripts/ardour_stems.lua

This copies the program, its private ONNX Runtime and the models under
`~/.local`, so the build tree can be removed afterwards.

Then, in Ardour: **Edit > Lua Scripts > Script Manager**, select an empty slot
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

## Licence

The code here is GPL-2.0-or-later, like Ardour. What it builds on, and what each
part allows, is listed in [NOTICE.md](NOTICE.md). In short: all the code is free
software, but **the pretrained Demucs weights have no clear licence**: their
author says so in the Demucs README, because some of the training data was for
research use only, and the 6-stem weights are likely non-commercial. So this
repository does not distribute them; your machine downloads them from their
author, as `pip install demucs` does. What you may do with them is between you
and their author.
