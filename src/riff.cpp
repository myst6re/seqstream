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

#include "riff.h"

namespace seqstream {

namespace {

const uint32_t ID_RIFF = fourcc("RIFF");
const uint32_t ID_LIST = fourcc("LIST");

} // namespace

Chunk Chunk::next_child(size_t &offset) const
{
    if (!list || offset + 8 > size) {
        return Chunk();
    }
    const uint32_t id = rd32(data + offset);
    const size_t sz = rd32(data + offset + 4);
    if (sz > size - offset - 8) {
        return Chunk();
    }
    Chunk c;
    if ((id == ID_RIFF || id == ID_LIST) && sz >= 4) {
        c.id = rd32(data + offset + 8);
        c.list = true;
        c.data = data + offset + 12;
        c.size = sz - 4;
    } else {
        c.id = id;
        c.data = data + offset + 8;
        c.size = sz;
    }
    offset += 8 + sz + (sz & 1);
    return c;
}

std::vector<Chunk> Chunk::children() const
{
    std::vector<Chunk> out;
    size_t offset = 0;
    for (Chunk c = next_child(offset); c; c = next_child(offset)) {
        out.push_back(c);
    }
    return out;
}

Chunk Chunk::find(uint32_t child_id, bool child_list) const
{
    size_t offset = 0;
    for (Chunk c = next_child(offset); c; c = next_child(offset)) {
        if (c.id == child_id && c.list == child_list) {
            return c;
        }
    }
    return Chunk();
}

std::vector<Chunk> Chunk::find_all(uint32_t child_id, bool child_list) const
{
    std::vector<Chunk> out;
    size_t offset = 0;
    for (Chunk c = next_child(offset); c; c = next_child(offset)) {
        if (c.id == child_id && c.list == child_list) {
            out.push_back(c);
        }
    }
    return out;
}

std::string Chunk::text() const
{
    size_t n = 0;
    while (n < size && data[n]) {
        ++n;
    }
    return std::string(reinterpret_cast<const char *>(data), n);
}

std::string Chunk::wide_text() const
{
    std::string s;
    for (size_t i = 0; i + 1 < size; i += 2) {
        const uint16_t c = rd16(data + i);
        if (!c) {
            break;
        }
        s += c < 256 ? char(c) : '?';
    }
    return s;
}

Chunk riff_root(const uint8_t *data, size_t size)
{
    if (size < 12 || rd32(data) != ID_RIFF) {
        return Chunk();
    }
    Chunk c;
    c.id = rd32(data + 8);
    c.list = true;
    c.data = data + 12;
    const size_t sz = rd32(data + 4);
    c.size = sz >= 4 && sz - 4 <= size - 12 ? sz - 4 : size - 12;
    return c;
}

} // namespace seqstream
