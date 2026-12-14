// How the Ardour action follows the program, with nothing but files, so the
// same Lua works wherever Ardour has os.forkexec (Linux, macOS and Windows).
//
// The progress file holds "<fraction> <beat>", rewritten twice a second by a
// thread for as long as the program lives; the beat counts up, so a file that
// stops changing means the program has died (crash, out of memory). At the end
// it holds "done", "cancelled" or "error: <message>". Each write goes to a temp
// file that is then renamed, so a reader never sees half a line.
//
// If the cancel file appears, the program runs the cancel hook (e.g. to stop a
// download), writes "cancelled" and exits at once.
//
// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class Status {
public:
    // Either file may be empty: no progress file, or no way to cancel.
    Status(std::string progress_file, std::string cancel_file);
    ~Status();
    Status(const Status &) = delete;
    Status &operator=(const Status &) = delete;

    void set(double fraction);
    void finish(const std::string &state);  // "done" or "error: ..."; stops the beat
    void on_cancel(std::function<void()> hook);

private:
    void loop();
    void write(const std::string &text);  // with mutex_ held

    std::string progress_, cancel_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::function<void()> hook_;
    double fraction_ = 0;
    long beat_ = 0;
    bool finished_ = false;
    std::thread thread_;
};

// Writes text to path through a temp file and a rename.
void write_atomically(const std::string &path, const std::string &text);
