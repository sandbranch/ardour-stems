// ardour-stems: split audio into stems (drums, bass, other, vocals) with Demucs v4
// running on ONNX Runtime. Built to be called from the Ardour Lua action in
// lua/ardour_stems.lua, but usable on its own.
//
// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <demucs.hpp>
#include <dsp.hpp>

#include <samplerate.h>
#include <sndfile.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Options {
    std::string model;
    std::string out_dir;
    std::string name = "stems";
    std::string progress_file;
    std::vector<std::string> inputs;
    long long start = 0;      // in session samples
    long long length = -1;    // in session samples, -1 = to end of file
    double session_rate = 0;  // 0 = start/length are already in file samples
    int threads = 0;          // 0 = ONNX Runtime default
};

void usage(const char *argv0)
{
    std::cerr <<
        "usage: " << argv0 << " --model FILE --out DIR [options] INPUT [INPUT2]\n"
        "\n"
        "Splits INPUT into stems with Demucs v4. Two mono INPUTs are treated as\n"
        "left and right, which is how Ardour stores a stereo region.\n"
        "\n"
        "  --model FILE        htdemucs .ort or .onnx model\n"
        "  --out DIR           where to write '<name> <stem>.wav'\n"
        "  --name NAME         file name prefix (default: stems)\n"
        "  --start N           first sample to use (default: 0)\n"
        "  --length N          number of samples to use (default: to the end)\n"
        "  --session-rate HZ   start/length are at this rate, not the file's\n"
        "  --progress FILE     keep FILE updated with progress 0..1, then 'done'\n"
        "                      or 'error: ...'; for callers that poll\n"
        "  --threads N         CPU threads (default: all cores)\n";
}

Options parse(int argc, char **argv)
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
            return argv[++i];
        };
        if (a == "--model") o.model = next();
        else if (a == "--out") o.out_dir = next();
        else if (a == "--name") o.name = next();
        else if (a == "--start") o.start = std::stoll(next());
        else if (a == "--length") o.length = std::stoll(next());
        else if (a == "--session-rate") o.session_rate = std::stod(next());
        else if (a == "--progress") o.progress_file = next();
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "-h" || a == "--help") { usage(argv[0]); std::exit(0); }
        else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option " + a);
        else o.inputs.push_back(a);
    }
    if (o.model.empty() || o.out_dir.empty() || o.inputs.empty() || o.inputs.size() > 2)
        throw std::runtime_error("need --model, --out and one or two inputs (see --help)");
    return o;
}

// Written to a temp file and renamed, so a poller never reads half a line.
void report(const std::string &path, const std::string &text)
{
    if (path.empty()) return;
    std::string tmp = path + ".tmp";
    { std::ofstream f(tmp, std::ios::trunc); f << text << '\n'; }
    fs::rename(tmp, path);
}

struct Audio {
    int rate = 0;
    std::vector<float> left, right;
};

// Reads [start, start+length) of the inputs as stereo. One stereo file is used
// as is, one mono file is duplicated to both sides, two mono files become L and R.
Audio read_input(const Options &o)
{
    struct File { SNDFILE *f; SF_INFO info; };
    std::vector<File> files;
    for (auto &p : o.inputs) {
        SF_INFO info{};
        SNDFILE *f = sf_open(p.c_str(), SFM_READ, &info);
        if (!f) throw std::runtime_error("cannot open " + p + ": " + sf_strerror(nullptr));
        files.push_back({f, info});
    }
    auto close_all = [&] { for (auto &f : files) sf_close(f.f); };

    const int rate = files[0].info.samplerate;
    const sf_count_t frames = files[0].info.frames;
    for (auto &f : files) {
        if (f.info.samplerate != rate || f.info.frames != frames) {
            close_all();
            throw std::runtime_error("inputs differ in sample rate or length");
        }
    }
    if (files.size() == 2 && (files[0].info.channels != 1 || files[1].info.channels != 1)) {
        close_all();
        throw std::runtime_error("two inputs must both be mono (left and right)");
    }

    // Ardour positions are in session samples; sources can be at another rate.
    const double scale = o.session_rate > 0 ? rate / o.session_rate : 1.0;
    sf_count_t start = (sf_count_t)(o.start * scale + 0.5);
    sf_count_t count = o.length < 0 ? frames - start : (sf_count_t)(o.length * scale + 0.5);
    start = std::clamp<sf_count_t>(start, 0, frames);
    count = std::clamp<sf_count_t>(count, 0, frames - start);
    if (count == 0) { close_all(); throw std::runtime_error("nothing to separate (empty range)"); }

    Audio a;
    a.rate = rate;
    a.left.resize(count);
    a.right.resize(count);
    for (size_t k = 0; k < files.size(); ++k) {
        const int ch = files[k].info.channels;
        std::vector<float> buf((size_t)count * ch);
        sf_seek(files[k].f, start, SEEK_SET);
        sf_count_t got = sf_readf_float(files[k].f, buf.data(), count);
        for (sf_count_t i = 0; i < got; ++i) {
            if (files.size() == 2) {
                (k == 0 ? a.left : a.right)[i] = buf[i];
            } else {
                a.left[i] = buf[i * ch];
                a.right[i] = buf[i * ch + (ch > 1 ? 1 : 0)];
            }
        }
    }
    close_all();
    return a;
}

// Stereo resample with libsamplerate at its best quality; output is exactly `out_frames` long.
std::vector<float> resample(const std::vector<float> &interleaved, int from, int to, size_t out_frames)
{
    std::vector<float> out(out_frames * 2, 0.0f);
    if (from == to) {
        std::copy_n(interleaved.begin(), std::min(interleaved.size(), out.size()), out.begin());
        return out;
    }
    SRC_DATA d{};
    d.data_in = interleaved.data();
    d.input_frames = (long)(interleaved.size() / 2);
    d.data_out = out.data();
    d.output_frames = (long)out_frames;
    d.src_ratio = (double)to / from;
    if (int err = src_simple(&d, SRC_SINC_BEST_QUALITY, 2))
        throw std::runtime_error(std::string("resampling failed: ") + src_strerror(err));
    return out;
}

void write_wav(const fs::path &path, const std::vector<float> &interleaved, int rate)
{
    SF_INFO info{};
    info.samplerate = rate;
    info.channels = 2;
    info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    SNDFILE *f = sf_open(path.c_str(), SFM_WRITE, &info);
    if (!f) throw std::runtime_error("cannot write " + path.string() + ": " + sf_strerror(nullptr));
    sf_writef_float(f, interleaved.data(), (sf_count_t)(interleaved.size() / 2));
    sf_close(f);
}

const char *stem_name(int i, int n)
{
    static const char *four[] = {"drums", "bass", "other", "vocals"};
    static const char *six[] = {"drums", "bass", "other", "vocals", "guitar", "piano"};
    return n == 6 ? six[i] : four[i];
}

int run(const Options &o)
{
    report(o.progress_file, "0");
    Audio in = read_input(o);
    const size_t frames = in.left.size();
    const int model_rate = demucsonnx::SUPPORTED_SAMPLE_RATE;

    std::vector<float> inter(frames * 2);
    for (size_t i = 0; i < frames; ++i) { inter[2 * i] = in.left[i]; inter[2 * i + 1] = in.right[i]; }
    const size_t model_frames = (size_t)((double)frames * model_rate / in.rate + 0.5);
    std::vector<float> at_model = resample(inter, in.rate, model_rate, model_frames);

    Eigen::MatrixXf audio(2, (Eigen::Index)model_frames);
    for (size_t i = 0; i < model_frames; ++i) { audio(0, i) = at_model[2 * i]; audio(1, i) = at_model[2 * i + 1]; }

    std::ifstream mf(o.model, std::ios::binary | std::ios::ate);
    if (!mf) throw std::runtime_error("cannot open model " + o.model);
    std::vector<char> model_data((size_t)mf.tellg());
    mf.seekg(0);
    mf.read(model_data.data(), (std::streamsize)model_data.size());

    Ort::SessionOptions opts;
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    opts.SetExecutionMode(ExecutionMode::ORT_PARALLEL);  // sequential mode peaked at 3.7x the memory (5.2 GB vs 1.4 GB on 30 s)
    opts.SetIntraOpNumThreads(o.threads);
    demucsonnx::demucs_model model;
    if (!demucsonnx::load_model(model_data, model, opts))
        throw std::runtime_error("cannot load model " + o.model);
    model_data.clear();
    model_data.shrink_to_fit();

    const std::string progress_file = o.progress_file;
    Eigen::Tensor3dXf out = demucsonnx::demucs_inference(model, audio,
        [&](float p, const std::string &) { report(progress_file, std::to_string(std::min(p, 1.0f))); });

    fs::create_directories(o.out_dir);
    const int n = model.nb_sources;
    for (int s = 0; s < n; ++s) {
        std::vector<float> stem(model_frames * 2);
        for (size_t i = 0; i < model_frames; ++i) {
            stem[2 * i] = out(s, 0, (Eigen::Index)i);
            stem[2 * i + 1] = out(s, 1, (Eigen::Index)i);
        }
        // Back to the source's rate and exact length, so the stems line up with the region.
        std::vector<float> back = resample(stem, model_rate, in.rate, frames);
        fs::path p = fs::path(o.out_dir) / (o.name + " " + stem_name(s, n) + ".wav");
        write_wav(p, back, in.rate);
        std::cout << p.string() << '\n';
    }
    report(o.progress_file, "done");
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    Options o;
    try {
        o = parse(argc, argv);
        return run(o);
    } catch (const std::exception &e) {
        std::cerr << "ardour-stems: " << e.what() << '\n';
        try { report(o.progress_file, std::string("error: ") + e.what()); } catch (...) {}
        return 1;
    }
}
