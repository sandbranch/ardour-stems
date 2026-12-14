// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "status.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

void write_atomically(const std::string &path, const std::string &text)
{
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << text << '\n';
        if (!f) return;  // best effort: the next beat tries again
    }
    // On Windows the rename fails while the reader has the file open, which it
    // does for a moment five times a second. A missed beat is harmless, a
    // missed "done" is not, so try for up to a second.
    std::error_code ec;
    for (int i = 0; i < 50; ++i) {
        fs::rename(tmp, path, ec);
        if (!ec) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

Status::Status(std::string progress_file, std::string cancel_file)
    : progress_(std::move(progress_file)), cancel_(std::move(cancel_file))
{
    if (!progress_.empty()) {
        std::error_code ec;
        fs::create_directories(fs::path(progress_).parent_path(), ec);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        write("0 0");
    }
    if (!progress_.empty() || !cancel_.empty())
        thread_ = std::thread([this] { loop(); });
}

Status::~Status()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        finished_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Status::write(const std::string &text)
{
    if (!progress_.empty()) write_atomically(progress_, text);
}

void Status::set(double fraction)
{
    std::lock_guard<std::mutex> lock(mutex_);
    fraction_ = std::clamp(fraction, 0.0, 1.0);
}

void Status::finish(const std::string &state)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finished_) return;
        finished_ = true;
        write(state);
    }
    wake_.notify_all();
}

void Status::on_cancel(std::function<void()> hook)
{
    std::lock_guard<std::mutex> lock(mutex_);
    hook_ = std::move(hook);
}

void Status::loop()
{
    std::unique_lock<std::mutex> lock(mutex_);
    while (!finished_) {
        if (!cancel_.empty() && fs::exists(cancel_)) {
            if (hook_) hook_();  // first, so "cancelled" means everything has stopped
            write("cancelled");
            std::fflush(nullptr);
            std::_Exit(3);
        }
        char line[64];
        std::snprintf(line, sizeof line, "%.4f %ld", fraction_, ++beat_);
        write(line);
        wake_.wait_for(lock, std::chrono::milliseconds(500));
    }
}
