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

#include "dls.h"

#include "riff.h"

#include <algorithm>
#include <map>

namespace seqstream {

namespace dls {

namespace {

// Items of item_size that fit in a chunk of size after offset, at most count
size_t items_after(size_t size, uint32_t offset, uint32_t count, size_t item_size)
{
    if (offset > size) {
        return 0;
    }
    return std::min<size_t>(count, (size - offset) / item_size);
}

WaveSample read_wsmp(const Chunk &c)
{
    WaveSample s;
    if (c.size < 20) {
        return s;
    }
    const uint32_t header = rd32(c.data);
    s.present = true;
    s.unity_note = rd16(c.data + 4);
    s.fine_tune = rds16(c.data + 6);
    s.gain = rds32(c.data + 8);
    const uint32_t loops = rd32(c.data + 16);
    if (loops != 0 && items_after(c.size, header, 1, 16) == 1) {
        const uint8_t *l = c.data + header;
        s.loop = true;
        s.loop_start = rd32(l + 8);
        s.loop_length = rd32(l + 12);
    }
    return s;
}

bool read_articulation(const Chunk &parent, std::vector<Connection> &out)
{
    const Chunk lart = parent.find(fourcc("lart"), true);
    if (!lart) {
        return false;
    }
    for (const Chunk &art : lart.find_all(fourcc("art1"))) {
        if (art.size < 8) {
            continue;
        }
        const uint32_t header = rd32(art.data);
        const uint32_t count = rd32(art.data + 4);
        const size_t n = items_after(art.size, header, count, 12);
        for (size_t i = 0; i < n; ++i) {
            const uint8_t *p = art.data + header + i * 12;
            Connection c;
            c.source = rd16(p);
            c.control = rd16(p + 2);
            c.destination = rd16(p + 4);
            c.transform = rd16(p + 6);
            c.scale = rds32(p + 8);
            out.push_back(c);
        }
    }
    return true;
}

bool read_wave(const Chunk &list, Wave &w, std::string &error)
{
    const Chunk fmt = list.find(fourcc("fmt "));
    const Chunk data = list.find(fourcc("data"));
    if (!fmt || fmt.size < 16 || !data) {
        error = "DLS wave without format or data";
        return false;
    }
    const unsigned tag = rd16(fmt.data);
    const unsigned channels = rd16(fmt.data + 2);
    const unsigned bits = rd16(fmt.data + 14);
    w.rate = rd32(fmt.data + 4);
    if (tag != 1 || !channels || (bits != 8 && bits != 16) || !w.rate) {
        error = "unsupported DLS wave format";
        return false;
    }
    const unsigned frame_size = channels * bits / 8;
    w.frames = uint32_t(data.size / frame_size);
    w.pcm.assign(w.frames + 2 * Wave::PAD, 0);
    // Mixed down to mono 16 bits
    for (uint32_t i = 0; i < w.frames; ++i) {
        const uint8_t *p = data.data + i * frame_size;
        int sum = 0;
        for (unsigned c = 0; c < channels; ++c) {
            sum += bits == 8 ? (int(p[c]) - 128) * 256 : rds16(p + 2 * c);
        }
        w.pcm[Wave::PAD + i] = int16_t(sum / int(channels));
    }
    w.sample = read_wsmp(list.find(fourcc("wsmp")));
    const Chunk info = list.find(fourcc("INFO"), true);
    if (info) {
        w.name = info.find(fourcc("INAM")).text();
    }
    return true;
}

} // namespace

bool Collection::load(const uint8_t *data, size_t size, std::string &error)
{
    const Chunk root = riff_root(data, size);
    if (!root || root.id != fourcc("DLS ")) {
        error = "not a DLS file";
        return false;
    }
    const Chunk info = root.find(fourcc("INFO"), true);
    if (info) {
        name = info.find(fourcc("INAM")).text();
    }

    // Waves, indexed by their offset in the pool for ptbl
    const Chunk pool = root.find(fourcc("wvpl"), true);
    if (!pool) {
        error = "DLS without wave pool";
        return false;
    }
    std::map<size_t, uint32_t> by_offset;
    for (const Chunk &c : pool.children()) {
        if (!c.list || c.id != fourcc("wave")) {
            continue;
        }
        Wave w;
        if (!read_wave(c, w, error)) {
            return false;
        }
        by_offset[size_t(c.data - 12 - pool.data)] = uint32_t(waves.size());
        waves.push_back(std::move(w));
    }
    std::vector<uint32_t> cues;
    const Chunk ptbl = root.find(fourcc("ptbl"));
    if (ptbl && ptbl.size >= 8) {
        const uint32_t header = rd32(ptbl.data);
        const uint32_t count = rd32(ptbl.data + 4);
        const size_t n = items_after(ptbl.size, header, count, 4);
        for (size_t i = 0; i < n; ++i) {
            const auto it = by_offset.find(rd32(ptbl.data + header + i * 4));
            cues.push_back(it != by_offset.end() ? it->second : UINT32_MAX);
        }
    }

    const Chunk lins = root.find(fourcc("lins"), true);
    if (!lins) {
        error = "DLS without instruments";
        return false;
    }
    for (const Chunk &ic : lins.find_all(fourcc("ins "), true)) {
        Instrument ins;
        const Chunk insh = ic.find(fourcc("insh"));
        if (!insh || insh.size < 12) {
            continue;
        }
        ins.bank = rd32(insh.data + 4);
        ins.program = rd32(insh.data + 8) & 0x7f;
        const Chunk iinfo = ic.find(fourcc("INFO"), true);
        if (iinfo) {
            ins.name = iinfo.find(fourcc("INAM")).text();
        }
        ins.has_articulation = read_articulation(ic, ins.articulation);
        if (ic.find(fourcc("lar2"), true)) {
            velocity_ranges = true;
        }
        const Chunk lrgn = ic.find(fourcc("lrgn"), true);
        if (lrgn) {
            for (const Chunk &rc : lrgn.find_all(fourcc("rgn "), true)) {
                const Chunk rgnh = rc.find(fourcc("rgnh"));
                const Chunk wlnk = rc.find(fourcc("wlnk"));
                if (!rgnh || rgnh.size < 12 || !wlnk || wlnk.size < 12) {
                    continue;
                }
                Region r;
                r.key_low = rd16(rgnh.data);
                r.key_high = rd16(rgnh.data + 2);
                r.velocity_low = rd16(rgnh.data + 4);
                r.velocity_high = rd16(rgnh.data + 6);
                r.options = rd16(rgnh.data + 8);
                r.key_group = rd16(rgnh.data + 10);
                const uint32_t cue = rd32(wlnk.data + 8);
                if (cue >= cues.size() || cues[cue] == UINT32_MAX) {
                    continue;
                }
                r.wave = cues[cue];
                r.sample = read_wsmp(rc.find(fourcc("wsmp")));
                r.has_articulation = read_articulation(rc, r.articulation);
                if (rc.find(fourcc("lar2"), true)) {
                    velocity_ranges = true;
                }
                ins.regions.push_back(std::move(r));
            }
        }
        instruments.push_back(std::move(ins));
    }
    return true;
}

const Instrument *Collection::find(unsigned msb, unsigned lsb, unsigned program, bool drum) const
{
    for (const Instrument &ins : instruments) {
        if (ins.program == program && ins.msb() == msb && ins.lsb() == lsb && ins.drum() == drum) {
            return &ins;
        }
    }
    return nullptr;
}

} // namespace dls

} // namespace seqstream
