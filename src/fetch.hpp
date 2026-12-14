// Downloading a weightless model's weights from their author.
//
// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "status.hpp"

#include <cstdint>
#include <string>

// What a weightless model's sidecar file (htdemucs.onnx -> htdemucs.weights)
// says about its weights; written by scripts/make-weightless-model.py.
struct WeightsInfo {
    std::string file;    // e.g. 955717e8.safetensors
    uint64_t size = 0;
    std::string sha256;
    std::string url;
    std::string page;    // where a person can read about them
};

WeightsInfo read_weights_info(const std::string &model);

// Downloads the weights to dest (with curl, or wget), reporting progress, and
// checks size and SHA-256 before putting the file in place. Does nothing if
// dest is already the right file.
void fetch_weights(const WeightsInfo &w, const std::string &dest, Status &status);
