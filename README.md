# ardour-stems

Stem separation for [Ardour](https://ardour.org). Select audio regions, run
**Separate Stems**, and each region comes back as four new tracks (drums, bass,
other, vocals) lined up under the original.

The separation is [Demucs v4](https://github.com/adefossez/demucs) (htdemucs)
running on [ONNX Runtime](https://onnxruntime.ai) through
[demucs.onnx](https://github.com/sevagh/demucs.onnx): no Python at run time, and
it works on any recent CPU. A 3:53 song takes about a minute on a 12-core desktop.

Status: early, being built and tested on Ubuntu 26.04 with Ardour 9.8. A second
mode that sends the work to your own GPU server is planned.

## How it fits together

- `lua/ardour_stems.lua`: the Ardour editor action. It hands the region's audio
  files to the program, shows progress, and imports the stems as tracks.
- `src/main.cpp`: the `ardour-stems` program. Reads the region with libsndfile,
  resamples with libsamplerate (the same two libraries Ardour uses), runs Demucs,
  and writes one WAV per stem at the region's own sample rate and exact length.
- `third_party/demucs.onnx`: upstream inference code, used unmodified.

## Build

Needs CMake 3.20+, a C++20 compiler, and the dev packages for libsndfile,
libsamplerate and Eigen 3.4. On Ubuntu or Debian:

    sudo apt install cmake g++ pkg-config libsndfile1-dev libsamplerate0-dev libeigen3-dev
    git clone --recurse-submodules https://github.com/sandbranch/ardour-stems
    cd ardour-stems
    cmake -S . -B build
    cmake --build build

CMake downloads Microsoft's ONNX Runtime 1.30 CPU release (pinned by hash).
Point `-DONNXRUNTIME_ROOT=` at another install to use that instead.

## Model

    scripts/make-model.sh

converts Meta's official htdemucs weights into `build/models/htdemucs.ort`
(needs [uv](https://docs.astral.sh/uv/)). Add `--six-source` for the model that
also separates guitar and piano (`build/models/htdemucs_6s.ort`); the program
handles its six stems as is.

## Install (per user, for now)

    install -Dm755 build/ardour-stems ~/.local/bin/ardour-stems
    install -Dm644 build/models/htdemucs.ort ~/.local/share/ardour-stems/htdemucs.ort
    install -Dm644 lua/ardour_stems.lua ~/.config/ardour9/scripts/ardour_stems.lua

The program finds ONNX Runtime inside `build/`, so keep the build tree in
place; proper packages come later.

Then in Ardour: **Edit > Lua Scripts > Script Manager**, add **Separate Stems**
to an action button, select regions, press it.

## Command line

    ardour-stems --model htdemucs.ort --out stems/ song.wav

See `ardour-stems --help` for region offsets and progress reporting.

## Licence

GPL-2.0-or-later, like Ardour. Demucs and demucs.onnx are MIT licensed.
