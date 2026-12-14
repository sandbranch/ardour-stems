// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fetch.hpp"
#include "sha256.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

namespace fs = std::filesystem;

WeightsInfo read_weights_info(const std::string &model)
{
    const fs::path sidecar = fs::path(model).replace_extension(".weights");
    std::ifstream f(sidecar);
    if (!f) throw std::runtime_error("cannot open " + sidecar.string() + " (it says where the weights come from)");
    WeightsInfo w;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "file") w.file = v;
        else if (k == "size") w.size = std::stoull(v);
        else if (k == "sha256") w.sha256 = v;
        else if (k == "url") w.url = v;
        else if (k == "page") w.page = v;
    }
    if (w.file.empty() || w.size == 0 || w.sha256.size() != 64 || w.url.empty()
        || w.file.find_first_of("/\\") != std::string::npos)
        throw std::runtime_error(sidecar.string() + " is incomplete");
    return w;
}

namespace {

bool is_the_file(const WeightsInfo &w, const fs::path &p)
{
    std::error_code ec;
    return fs::is_regular_file(p, ec) && fs::file_size(p, ec) == w.size && sha256_file(p.string()) == w.sha256;
}

std::string read_text(const fs::path &p)
{
    std::ifstream f(p);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

#ifdef _WIN32
std::wstring widen(const std::string &s)
{
    // The program runs with UTF-8 as its code page (src/windows.manifest).
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// One argument for a Windows command line: quoted, with the backslashes
// before a quote doubled, as CommandLineToArgvW reads it back.
std::wstring quote(const std::wstring &a)
{
    std::wstring q = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        q.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        q += c;
    }
    q.append(2 * slashes, L'\\');
    return q + L"\"";
}

// Starts Windows' own curl.exe (part of Windows 10 1803 and later) with no
// console window, stdout to NUL and stderr to log.
HANDLE start_curl(const std::vector<std::string> &args, const fs::path &log)
{
    wchar_t sysdir[MAX_PATH];
    const UINT len = GetSystemDirectoryW(sysdir, MAX_PATH);
    const std::wstring exe = std::wstring(sysdir, len) + L"\\curl.exe";
    if (!fs::exists(exe)) return nullptr;
    std::wstring cmd = quote(exe);
    for (const auto &a : args) cmd += L" " + quote(widen(a));

    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE err = CreateFileW(log.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = INVALID_HANDLE_VALUE;
    si.hStdOutput = out;
    si.hStdError = err;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
    const DWORD why = GetLastError();
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (err != INVALID_HANDLE_VALUE) CloseHandle(err);
    if (!ok) throw std::runtime_error("cannot start curl.exe (error " + std::to_string(why) + ")");
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
#else
// Starts args[0] (looked up in PATH) with stderr to log; -1 if it is not installed.
pid_t start(const std::vector<std::string> &args, const fs::path &log)
{
    std::vector<char *> argv;
    for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    pid_t pid = -1;
    int err = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (err == ENOENT) return -1;
    if (err) throw std::runtime_error("cannot start " + args[0] + ": " + std::strerror(err));
    return pid;
}
#endif

} // namespace

void fetch_weights(const WeightsInfo &w, const std::string &dest_path, Status &status)
{
    const fs::path dest(dest_path);
    if (is_the_file(w, dest)) return;
    fs::create_directories(dest.parent_path());
    const fs::path part = dest.string() + ".part", log = dest.string() + ".log";

#ifdef _WIN32
    HANDLE proc = start_curl({"-fsSL", "--retry", "3", "-o", part.string(), w.url}, log);
    if (!proc) throw std::runtime_error("downloading needs curl.exe, which comes with Windows 10 (1803) and later");
    status.on_cancel([proc, part, log] {
        TerminateProcess(proc, 1);
        WaitForSingleObject(proc, 5000);
        std::error_code ec;
        fs::remove(part, ec);
        fs::remove(log, ec);
    });
    while (WaitForSingleObject(proc, 200) == WAIT_TIMEOUT) {
        std::error_code ec;
        const auto got = fs::file_size(part, ec);
        if (!ec) status.set(0.98 * (double)got / (double)w.size);
    }
    status.on_cancel(nullptr);
    DWORD code = 1;
    GetExitCodeProcess(proc, &code);
    CloseHandle(proc);
    const bool failed = code != 0;
#else
    pid_t pid = start({"curl", "-fsSL", "--retry", "3", "-o", part.string(), w.url}, log);
    if (pid < 0) pid = start({"wget", "-q", "-O", part.string(), w.url}, log);
    if (pid < 0) throw std::runtime_error("downloading needs curl or wget, and neither is installed");
    status.on_cancel([pid, part, log] {
        kill(pid, SIGTERM);
        waitpid(pid, nullptr, 0);
        std::error_code ec;
        fs::remove(part, ec);
        fs::remove(log, ec);
    });

    int st = 0;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) throw std::runtime_error("lost track of the download");
        std::error_code ec;
        const auto got = fs::file_size(part, ec);
        if (!ec) status.set(0.98 * (double)got / (double)w.size);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    status.on_cancel(nullptr);
    const bool failed = !WIFEXITED(st) || WEXITSTATUS(st) != 0;
#endif
    std::error_code ec;
    if (failed) {
        std::string why = read_text(log);
        fs::remove(part, ec);
        fs::remove(log, ec);
        throw std::runtime_error("downloading " + w.url + " failed" + (why.empty() ? "" : ": " + why));
    }
    fs::remove(log, ec);
    if (!is_the_file(w, part)) {
        fs::remove(part, ec);
        throw std::runtime_error("the download from " + w.url + " is not the expected file (size or SHA-256 differs)");
    }
    fs::rename(part, dest);
}
