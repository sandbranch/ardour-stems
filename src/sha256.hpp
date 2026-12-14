// SHA-256 (FIPS 180-4), to check downloaded weights without another library.
//
// Copyright (C) 2026 the ardour-stems authors
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class Sha256 {
public:
    Sha256();
    void update(const void *data, size_t len);
    std::string hex();  // finishes; call once

private:
    void block(const uint8_t *p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

// Hex SHA-256 of a whole file; throws if it cannot be read.
std::string sha256_file(const std::string &path);
