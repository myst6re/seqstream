/*
 * seqstream
 * Copyright (C) 2026 seqstream contributors
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace seqstream {

// Little-endian reads, bounds already checked by the caller
inline uint16_t rd16(const uint8_t *p)
{
    return uint16_t(p[0] | p[1] << 8);
}
inline uint32_t rd32(const uint8_t *p)
{
    return uint32_t(p[0] | p[1] << 8 | p[2] << 16) | uint32_t(p[3]) << 24;
}
inline int16_t rds16(const uint8_t *p)
{
    return int16_t(rd16(p));
}
inline int32_t rds32(const uint8_t *p)
{
    return int32_t(rd32(p));
}

inline uint32_t fourcc(const char *s)
{
    return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8 | uint32_t(uint8_t(s[2])) << 16
            | uint32_t(uint8_t(s[3])) << 24;
}

// A chunk of a RIFF tree: for RIFF and LIST, id is the form type and data starts after it
struct Chunk
{
    uint32_t id = 0;
    bool list = false;
    const uint8_t *data = nullptr;
    size_t size = 0;

    explicit operator bool() const { return data != nullptr; }
    // Child at offset (0 for the first one), offset moved to the next; empty at the end
    Chunk next_child(size_t &offset) const;
    std::vector<Chunk> children() const;
    // First child with this id (a list form type when list is true)
    Chunk find(uint32_t child_id, bool child_list = false) const;
    std::vector<Chunk> find_all(uint32_t child_id, bool child_list = false) const;
    // Text of a zero-terminated chunk (8-bit) or of a wide one (UTF-16, kept as Latin-1)
    std::string text() const;
    std::string wide_text() const;
};

// Root RIFF chunk of a buffer, empty if the buffer is not RIFF
Chunk riff_root(const uint8_t *data, size_t size);

} // namespace seqstream
