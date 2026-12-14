// ardour-stems: split audio into stems (drums, bass, other, vocals) with Demucs v4
// running on ONNX Runtime. Built to be called from the Ardour Lua action in
// lua/ardour_stems.lua, but usable on its own.
//
// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fetch.hpp"
#include "sha256.hpp"
#include "status.hpp"

#include <demucs.hpp>
#include <dsp.hpp>

#include <samplerate.h>
#include <sndfile.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

enum class Mode { Separate, Fetch, RemoveWork };

struct Options {
    Mode mode = Mode::Separate;
    std::string model;
    std::string weights;      // safetensors file for a model built without weights
    std::string out_dir;
    std::string name = "stems";
    std::string progress_file;
    std::string cancel_file;
    std::string list_file;
    std::string work_dir;     // for --remove-work
    std::vector<std::string> inputs;
    long long start = 0;      // in session samples
    long long length = -1;    // in session samples, -1 = to end of file
    double session_rate = 0;  // 0 = start/length are already in file samples
    double gain = 1.0;        // applied to the stems, e.g. the region's own gain
    int threads = 0;          // 0 = ONNX Runtime default
};

void usage(const char *argv0)
{
    std::cout <<
        "usage: " << argv0 << " --model FILE --out DIR [options] INPUT [INPUT2]\n"
        "       " << argv0 << " --fetch --model FILE --weights FILE [--progress FILE] [--cancel FILE]\n"
        "       " << argv0 << " --remove-work DIR\n"
        "\n"
        "Splits INPUT into stems with Demucs v4. Two mono INPUTs are treated as\n"
        "left and right, which is how Ardour stores a stereo region. Prints the\n"
        "path of each stem written, one per line, on stdout.\n"
        "\n"
        "  --model FILE        htdemucs .ort or .onnx model\n"
        "  --weights FILE      the weights, for a model made without them\n"
        "                      (the Demucs author's .safetensors file)\n"
        "  --fetch             download the weights named in the model's .weights\n"
        "                      file to --weights FILE, and check them\n"
        "  --remove-work DIR   delete a work folder of the Ardour action\n"
        "                      (its name must start with 'stems-work-')\n"
        "  --out DIR           where to write '<name> <stem>.wav'\n"
        "  --name NAME         file name prefix (default: stems)\n"
        "  --start N           first sample to use (default: 0)\n"
        "  --length N          number of samples to use (default: to the end)\n"
        "  --session-rate HZ   start/length are at this rate, not the file's\n"
        "  --gain G            multiply the stems by G (default: 1)\n"
        "  --progress FILE     keep FILE updated with '<progress 0..1> <beat>' twice\n"
        "                      a second, then 'done', 'cancelled' or 'error: ...'\n"
        "  --cancel FILE       stop as soon as FILE exists\n"
        "  --list FILE         also write the stems' paths to FILE, before 'done'\n"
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
        else if (a == "--fetch") o.mode = Mode::Fetch;
        else if (a == "--remove-work") { o.mode = Mode::RemoveWork; o.work_dir = next(); }
        else if (a == "--cancel") o.cancel_file = next();
        else if (a == "--list") o.list_file = next();
        else if (a == "--weights") o.weights = next();
        else if (a == "--out") o.out_dir = next();
        else if (a == "--name") o.name = next();
        else if (a == "--start") o.start = std::stoll(next());
        else if (a == "--length") o.length = std::stoll(next());
        else if (a == "--session-rate") o.session_rate = std::stod(next());
        else if (a == "--gain") o.gain = std::stod(next());
        else if (a == "--progress") o.progress_file = next();
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "-h" || a == "--help") { usage(argv[0]); std::exit(0); }
        else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option " + a);
        else o.inputs.push_back(a);
    }
    if (o.mode == Mode::RemoveWork) return o;
    if (o.mode == Mode::Fetch) {
        if (o.model.empty() || o.weights.empty())
            throw std::runtime_error("--fetch needs --model and --weights (see --help)");
        return o;
    }
    if (o.model.empty() || o.out_dir.empty() || o.inputs.empty() || o.inputs.size() > 2)
        throw std::runtime_error("need --model, --out and one or two inputs (see --help)");
    if (o.start < 0 || o.session_rate < 0 || o.threads < 0 || !std::isfinite(o.gain))
        throw std::runtime_error("--start, --session-rate, --threads and --gain must be sensible numbers");
    return o;
}

struct SndFile {
    SNDFILE *f = nullptr;
    SF_INFO info{};
    explicit SndFile(const std::string &path)
    {
        f = sf_open(path.c_str(), SFM_READ, &info);
        if (!f) throw std::runtime_error("cannot open " + path + ": " + sf_strerror(nullptr));
    }
    ~SndFile() { sf_close(f); }
    SndFile(const SndFile &) = delete;
    SndFile &operator=(const SndFile &) = delete;
};

// Interleaved stereo audio.
struct Stereo {
    int rate = 0;
    std::vector<float> samples;
    size_t frames() const { return samples.size() / 2; }
};

// Reads [start, start+length) of the inputs as stereo. One stereo file is used
// as is (extra channels ignored), one mono file is copied to both sides, two
// mono files become left and right.
Stereo read_input(const Options &o)
{
    std::vector<std::unique_ptr<SndFile>> files;
    for (auto &p : o.inputs) files.push_back(std::make_unique<SndFile>(p));

    const int rate = files[0]->info.samplerate;
    const sf_count_t frames = files[0]->info.frames;
    for (auto &f : files)
        if (f->info.samplerate != rate || f->info.frames != frames)
            throw std::runtime_error("inputs differ in sample rate or length");
    if (files.size() == 2 && (files[0]->info.channels != 1 || files[1]->info.channels != 1))
        throw std::runtime_error("two inputs must both be mono (left and right)");

    // Ardour positions are in session samples; sources can be at another rate.
    const double scale = o.session_rate > 0 ? rate / o.session_rate : 1.0;
    sf_count_t start = std::clamp<sf_count_t>(std::llround(o.start * scale), 0, frames);
    sf_count_t count = o.length < 0 ? frames - start : std::llround(o.length * scale);
    count = std::clamp<sf_count_t>(count, 0, frames - start);
    if (count == 0) throw std::runtime_error("nothing to separate (empty range)");

    Stereo a;
    a.rate = rate;
    a.samples.resize((size_t)count * 2);
    for (size_t k = 0; k < files.size(); ++k) {
        SndFile &f = *files[k];
        const int ch = f.info.channels;
        std::vector<float> buf((size_t)count * ch);
        if (sf_seek(f.f, start, SEEK_SET) < 0 || sf_readf_float(f.f, buf.data(), count) != count)
            throw std::runtime_error("cannot read " + o.inputs[k] + ": " + sf_strerror(f.f));
        for (sf_count_t i = 0; i < count; ++i) {
            if (files.size() == 2) {
                a.samples[2 * i + k] = buf[i];
            } else {
                a.samples[2 * i] = buf[i * ch];
                a.samples[2 * i + 1] = buf[i * ch + (ch > 1 ? 1 : 0)];
            }
        }
    }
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
    SNDFILE *f = sf_open(path.string().c_str(), SFM_WRITE, &info);  // UTF-8 on Windows too (windows.manifest)
    if (!f) throw std::runtime_error("cannot write " + path.string() + ": " + sf_strerror(nullptr));
    const sf_count_t frames = (sf_count_t)(interleaved.size() / 2);
    const sf_count_t written = sf_writef_float(f, interleaved.data(), frames);
    sf_close(f);
    if (written != frames) throw std::runtime_error("cannot write " + path.string() + " (disk full?)");
}

std::string stem_name(int i, int n)
{
    static const char *names[] = {"drums", "bass", "other", "vocals", "guitar", "piano"};
    if ((n == 4 || n == 6) && i < n) return names[i];
    return "stem " + std::to_string(i + 1);
}

// Demucs normalises its input by the standard deviation of the mono mix, so
// input whose mix never varies (digital silence, a constant offset, or a stereo
// pair with one side polarity-inverted) comes back as NaN.
bool mix_is_constant(const std::vector<float> &v)
{
    if (v.size() < 4) return true;  // fewer than two frames: no deviation to divide by
    const float first = v[0] + v[1];
    for (size_t i = 2; i + 1 < v.size(); i += 2)
        if (v[i] + v[i + 1] != first) return false;
    return true;
}

std::vector<char> read_bytes(const std::string &path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::vector<char> data((size_t)f.tellg());
    f.seekg(0);
    if (!f.read(data.data(), (std::streamsize)data.size()))
        throw std::runtime_error("cannot read " + path);
    return data;
}

// The name a weightless model gives its weights file (see scripts/make-weightless-model.py).
const ORTCHAR_T *WEIGHTS_NAME = ORT_TSTR("weights.safetensors");  // wide on Windows

// A weightless model records the size and header of the weights file it was
// made from (see scripts/make-weightless-model.py); a file for another model
// could otherwise load without error and give nonsense.
void check_weights(Ort::Session &sess, const std::vector<char> &weights, const Options &o)
{
    Ort::AllocatorWithDefaultOptions alloc;
    Ort::ModelMetadata meta = sess.GetModelMetadata();
    auto size = meta.LookupCustomMetadataMapAllocated("weights_size", alloc);
    auto header = meta.LookupCustomMetadataMapAllocated("weights_header", alloc);
    if (!size || !header)
        throw std::runtime_error(o.model + " does not take a weights file; leave out --weights");
    uint64_t n = 0;
    if (weights.size() >= 8)
        for (int i = 7; i >= 0; --i) n = (n << 8) | (unsigned char)weights[(size_t)i];
    const std::string want = header.get();
    if (std::to_string(weights.size()) != size.get() || n != want.size() ||
        weights.size() < 8 + n || std::string(weights.data() + 8, (size_t)n) != want)
        throw std::runtime_error(o.weights + " is not the weights file for " + o.model);
}

std::unique_ptr<demucsonnx::demucs_model> load(const Options &o)
{
    Ort::SessionOptions opts;
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    opts.SetExecutionMode(ExecutionMode::ORT_PARALLEL);  // sequential mode peaked at 3.7x the memory (5.2 GB vs 1.4 GB on 30 s)
    opts.SetIntraOpNumThreads(o.threads);
    auto model = std::make_unique<demucsonnx::demucs_model>();
    std::vector<char> data = read_bytes(o.model);
    // Only needed while the session is made: ONNX Runtime copies the weights
    // (checked by overwriting this buffer with NaN after loading).
    std::vector<char> weights;
    if (!o.weights.empty()) {
        weights = read_bytes(o.weights);
        // The model's .weights file, if there is one, has the checksum: a
        // damaged file of the right size would otherwise give bad stems.
        if (fs::exists(fs::path(o.model).replace_extension(".weights"))) {
            Sha256 sum;
            sum.update(weights.data(), weights.size());
            if (sum.hex() != read_weights_info(o.model).sha256)
                throw std::runtime_error(o.weights + " is damaged or belongs to another model; "
                                         "delete it and Separate Stems will download it again");
        }
        opts.AddExternalInitializersFromFilesInMemory({WEIGHTS_NAME}, {weights.data()}, {weights.size()});
    }
    try {
        if (!demucsonnx::load_model(data, *model, opts))
            throw std::runtime_error("cannot load model " + o.model);
    } catch (const Ort::Exception &e) {
        const std::string what = e.what();
        if (o.weights.empty() && what.find("xternal data") != std::string::npos)
            throw std::runtime_error(o.model + " has no weights in it; give them with --weights FILE");
        if (!o.weights.empty() && what.find("xternal initializer") != std::string::npos)
            throw std::runtime_error(o.weights + " is not the weights file for " + o.model);
        throw std::runtime_error("cannot load model " + o.model + ": " + what);
    }
    if (!weights.empty())
        check_weights(*model->sess, weights, o);
    return model;
}

// Runs Demucs on interleaved stereo at the model rate; returns one interleaved
// stereo vector per stem, the same length as the input.
std::vector<std::vector<float>> separate(Status &status, demucsonnx::demucs_model &model,
                                         const std::vector<float> &mix)
{
    const size_t frames = mix.size() / 2;
    std::vector<std::vector<float>> stems(model.nb_sources, std::vector<float>(frames * 2, 0.0f));
    if (mix_is_constant(mix)) return stems;  // nothing to separate: silent stems

    Eigen::MatrixXf audio(2, (Eigen::Index)frames);
    for (size_t i = 0; i < frames; ++i) { audio(0, i) = mix[2 * i]; audio(1, i) = mix[2 * i + 1]; }

    Eigen::Tensor3dXf out = demucsonnx::demucs_inference(model, audio,
        [&](float p, const std::string &) { status.set(p); });

    for (int s = 0; s < model.nb_sources; ++s)
        for (size_t i = 0; i < frames; ++i) {
            stems[s][2 * i] = out(s, 0, (Eigen::Index)i);
            stems[s][2 * i + 1] = out(s, 1, (Eigen::Index)i);
        }
    return stems;
}

void run(const Options &o, std::ostream &results, Status &status)
{
    const Stereo in = read_input(o);
    auto model = load(o);
    const int model_rate = demucsonnx::SUPPORTED_SAMPLE_RATE;
    const size_t model_frames = (size_t)std::llround((double)in.frames() * model_rate / in.rate);
    const std::vector<std::vector<float>> stems =
        separate(status, *model, resample(in.samples, in.rate, model_rate, model_frames));
    model.reset();

    fs::create_directories(o.out_dir);
    const int n = (int)stems.size();
    std::string list;
    for (int s = 0; s < n; ++s) {
        // Back to the source's rate and exact length, so the stems line up with the region.
        std::vector<float> back = resample(stems[s], model_rate, in.rate, in.frames());
        if (o.gain != 1.0)
            for (float &x : back) x *= (float)o.gain;
        fs::path p = fs::path(o.out_dir) / (o.name + " " + stem_name(s, n) + ".wav");
        write_wav(p, back, in.rate);
        results << p.string() << std::endl;
        list += (s ? "\n" : "") + p.string();
    }
    if (!o.list_file.empty()) write_atomically(o.list_file, list);
}

// Only folders the Ardour action makes, so a wrong argument cannot delete anything else.
int remove_work(const std::string &dir)
{
    const fs::path p = fs::path(dir).lexically_normal();
    const std::string name = (p.has_filename() ? p : p.parent_path()).filename().string();
    if (name.rfind("stems-work-", 0) != 0 || !fs::is_directory(p)) {
        std::cerr << "ardour-stems: not removing " << dir << ": not a stems-work- folder\n";
        return 1;
    }
    std::error_code ec;
    fs::remove_all(p, ec);
    if (ec) {
        std::cerr << "ardour-stems: cannot remove " << dir << ": " << ec.message() << '\n';
        return 1;
    }
    return 0;
}

// Ardour's os.forkexec starts programs with stderr closed. The next file we
// opened would then become stderr and collect ONNX Runtime's log lines, so
// any closed standard stream is pointed at /dev/null first.
void ensure_standard_streams()
{
#ifndef _WIN32
    for (int fd = 0; fd <= 2; ++fd)
        if (fcntl(fd, F_GETFD) == -1) {
            const int n = open("/dev/null", O_RDWR);
            if (n >= 0 && n != fd) { dup2(n, fd); close(n); }
        }
#elif defined(ARDOUR_STEMS_WINDOWLESS)
    // ardour-stemsw.exe, the build Ardour starts on Windows: Ardour gives it a
    // stderr pipe that nothing reads, so enough log lines would block it.
    // Everything that matters goes to the progress file.
    std::freopen("NUL", "w", stderr);
#endif
}

} // namespace

int main(int argc, char **argv)
{
    ensure_standard_streams();
    Options o;
    try {
        o = parse(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "ardour-stems: " << e.what() << '\n';
        // The caller may be watching the progress file (with stderr closed).
        for (int i = 1; i + 1 < argc; ++i)
            if (std::string(argv[i]) == "--progress") {
                std::error_code ec;
                fs::create_directories(fs::path(argv[i + 1]).parent_path(), ec);
                write_atomically(argv[i + 1], std::string("error: ") + e.what());
            }
        return 1;
    }
    if (o.mode == Mode::RemoveWork) return remove_work(o.work_dir);

    Status status(o.progress_file, o.cancel_file);
    try {
        // stdout carries only the list of stems written. demucs.onnx prints
        // status lines on std::cout, so those go to stderr instead.
        std::ostream results(std::cout.rdbuf());
        std::cout.rdbuf(std::cerr.rdbuf());
        if (o.mode == Mode::Fetch)
            fetch_weights(read_weights_info(o.model), o.weights, status);
        else
            run(o, results, status);
        status.finish("done");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "ardour-stems: " << e.what() << '\n';
        status.finish(std::string("error: ") + e.what());
        return 1;
    }
}
