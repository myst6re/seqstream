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

#include "segment.h"

#include "riff.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace seqstream {

namespace {

// DirectMusic curve shapes
enum { SHAPE_LINEAR = 0, SHAPE_INSTANT = 1, SHAPE_EXP = 2, SHAPE_LOG = 3, SHAPE_SINE = 4 };
enum { CURVE_PB = 3, CURVE_CC = 4, CURVE_MAT = 5, CURVE_PAT = 6 };
const int CURVE_STEP = Segment::DMUS_PPQ / 32; // music time between two values of a curve
const int64_t CURVE_STEPS_MAX = 4096;
// Tempo range accepted, in quarter notes per minute
const double TEMPO_MIN = 1.0;
const double TEMPO_MAX = 1000.0;
const double PI = 3.14159265358979323846;

// Music time of a file value: sums are done on 64 bits, then kept in range
int32_t music_time(int64_t t)
{
    return int32_t(std::clamp<int64_t>(t, INT32_MIN, INT32_MAX));
}

struct SubChunk
{
    uint32_t id;
    const uint8_t *data;
    size_t size;
};

// Plain chunk holding subchunks (seqt)
std::vector<SubChunk> subchunks(const uint8_t *data, size_t size)
{
    std::vector<SubChunk> out;
    size_t o = 0;
    while (o + 8 <= size) {
        const size_t sz = rd32(data + o + 4);
        if (sz > size - o - 8) {
            break;
        }
        out.push_back({ rd32(data + o), data + o + 8, sz });
        o += 8 + sz + (sz & 1);
    }
    return out;
}

double shape(int s, double x)
{
    switch (s) {
    case SHAPE_INSTANT:
        return 1.0;
    case SHAPE_EXP:
        return x * x;
    case SHAPE_LOG:
        return std::sqrt(x);
    case SHAPE_SINE:
        return (1.0 - std::cos(PI * x)) / 2.0;
    default:
        return x;
    }
}

void add_curve_value(std::vector<Segment::Event> &events, int type, uint8_t pchannel, uint8_t cc,
                     int32_t time, int value)
{
    Segment::Event e;
    e.time = time;
    e.pchannel = pchannel;
    switch (type) {
    case CURVE_PB:
        e.type = Segment::PITCH_BEND;
        e.value = uint16_t(std::clamp(value, 0, 16383));
        break;
    case CURVE_CC:
        e.type = Segment::CONTROL;
        e.a = cc;
        e.value = uint16_t(std::clamp(value, 0, 127));
        break;
    case CURVE_MAT:
        e.type = Segment::CHANNEL_PRESSURE;
        e.value = uint16_t(std::clamp(value, 0, 127));
        break;
    default:
        return; // polyphonic pressure: not used by the synths we target
    }
    events.push_back(e);
}

void read_sequence(const Chunk &seqt, std::vector<Segment::Event> &events)
{
    for (const SubChunk &s : subchunks(seqt.data, seqt.size)) {
        if (s.size < 4) {
            continue;
        }
        const uint32_t item = rd32(s.data);
        if (!item) {
            continue;
        }
        const size_t count = (s.size - 4) / item;
        const uint8_t *p = s.data + 4;
        if (s.id == fourcc("evtl") && item >= 19) {
            for (size_t i = 0; i < count; ++i, p += item) {
                const uint8_t status = p[14];
                if ((status & 0xf0) != 0x90 || !p[16]) {
                    continue;
                }
                Segment::Event e;
                e.type = Segment::NOTE;
                e.time = music_time(int64_t(rds32(p)) + rds16(p + 12));
                e.duration = std::max(rds32(p + 4), 1);
                e.pchannel = uint8_t(rd32(p + 8));
                e.a = p[15] & 0x7f;
                e.value = p[16] & 0x7f;
                events.push_back(e);
            }
        } else if (s.id == fourcc("curl") && item >= 28) {
            for (size_t i = 0; i < count; ++i, p += item) {
                const int64_t start = int64_t(rds32(p)) + rds16(p + 16);
                const int64_t duration = rds32(p + 4);
                const int64_t reset_duration = rds32(p + 8);
                const uint8_t pchannel = uint8_t(rd32(p + 12));
                const int v0 = rds16(p + 18), v1 = rds16(p + 20), reset = rds16(p + 22);
                const int type = p[24], sh = p[25], cc = p[26], flags = p[27];
                if (sh == SHAPE_INSTANT || duration <= 0) {
                    add_curve_value(events, type, pchannel, uint8_t(cc), music_time(start), v1);
                } else {
                    int last = INT32_MIN;
                    const int64_t step = std::max<int64_t>(CURVE_STEP, duration / CURVE_STEPS_MAX);
                    for (int64_t t = 0; t <= duration; t += step) {
                        const double x = double(t) / duration;
                        const int v = int(std::lround(v0 + (v1 - v0) * shape(sh, x)));
                        if (v != last) {
                            add_curve_value(events, type, pchannel, uint8_t(cc),
                                            music_time(start + t), v);
                        }
                        last = v;
                    }
                    if (last != v1) {
                        add_curve_value(events, type, pchannel, uint8_t(cc),
                                        music_time(start + duration), v1);
                    }
                }
                if (flags & 1) {
                    add_curve_value(events, type, pchannel, uint8_t(cc),
                                    music_time(start + duration + reset_duration), reset);
                }
            }
        }
    }
}

void read_tempo(const Chunk &tetr, std::vector<Segment::Tempo> &tempos)
{
    if (tetr.size < 4) {
        return;
    }
    const uint32_t item = rd32(tetr.data);
    if (item < 16) {
        return;
    }
    for (size_t o = 4; o + item <= tetr.size; o += item) {
        Segment::Tempo t;
        t.time = rds32(tetr.data + o);
        std::memcpy(&t.bpm, tetr.data + o + 8, sizeof(double));
        if (std::isfinite(t.bpm) && t.bpm >= TEMPO_MIN && t.bpm <= TEMPO_MAX) {
            tempos.push_back(t);
        }
    }
}

int reference_index(Segment &seg, const Chunk &ref)
{
    std::string name = ref.find(fourcc("file")).wide_text();
    if (name.empty()) {
        name = ref.find(fourcc("name")).wide_text();
    }
    if (name.empty()) {
        return -1;
    }
    for (size_t i = 0; i < seg.references.size(); ++i) {
        if (seg.references[i] == name) {
            return int(i);
        }
    }
    seg.references.push_back(name);
    return int(seg.references.size() - 1);
}

void read_band(const Chunk &band, int32_t time, Segment &seg)
{
    const Chunk lbil = band.find(fourcc("lbil"), true);
    if (!lbil) {
        return;
    }
    for (const Chunk &lbin : lbil.find_all(fourcc("lbin"), true)) {
        const Chunk bins = lbin.find(fourcc("bins"));
        if (!bins || bins.size < 36) {
            continue;
        }
        Segment::BandInstrument b;
        b.patch = rd32(bins.data);
        const uint32_t pchannel = rd32(bins.data + 24);
        b.flags = rd32(bins.data + 28);
        b.pan = bins.data[32];
        b.volume = bins.data[33];
        b.transpose = rds16(bins.data + 34);
        const Chunk ref = lbin.find(fourcc("DMRF"), true);
        if (ref) {
            b.reference = reference_index(seg, ref);
        }
        if (pchannel > 255) {
            continue;
        }
        Segment::Event e;
        e.type = Segment::BAND;
        e.time = time;
        e.pchannel = uint8_t(pchannel);
        e.band = uint32_t(seg.bands.size());
        seg.bands.push_back(b);
        seg.events.push_back(e);
    }
}

void read_band_track(const Chunk &dmbt, Segment &seg)
{
    const Chunk lbdl = dmbt.find(fourcc("lbdl"), true);
    if (!lbdl) {
        return;
    }
    for (const Chunk &lbnd : lbdl.find_all(fourcc("lbnd"), true)) {
        int32_t time = 0;
        const Chunk bdih = lbnd.find(fourcc("bdih"));
        const Chunk bd2h = lbnd.find(fourcc("bd2h"));
        if (bd2h && bd2h.size >= 4) {
            time = rds32(bd2h.data);
        } else if (bdih && bdih.size >= 4) {
            time = rds32(bdih.data);
        }
        const Chunk band = lbnd.find(fourcc("DMBD"), true);
        if (band) {
            read_band(band, std::max(time, 0), seg);
        }
    }
}

} // namespace

bool Segment::load(const uint8_t *data, size_t size, std::string &error)
{
    const Chunk root = riff_root(data, size);
    if (!root || root.id != fourcc("DMSG")) {
        error = "not a DirectMusic segment";
        return false;
    }
    const Chunk segh = root.find(fourcc("segh"));
    if (!segh || segh.size < 20) {
        error = "segment without header";
        return false;
    }
    repeats = rd32(segh.data);
    length = rds32(segh.data + 4);
    play_start = rds32(segh.data + 8);
    loop_start = rds32(segh.data + 12);
    loop_end = rds32(segh.data + 16);

    const Chunk trkl = root.find(fourcc("trkl"), true);
    if (trkl) {
        for (const Chunk &track : trkl.find_all(fourcc("DMTK"), true)) {
            for (const Chunk &c : track.children()) {
                if (!c.list && c.id == fourcc("seqt")) {
                    read_sequence(c, events);
                } else if (!c.list && c.id == fourcc("tetr")) {
                    read_tempo(c, tempos);
                } else if (c.list && c.id == fourcc("DMBT")) {
                    read_band_track(c, *this);
                }
            }
        }
    }
    if (length <= 0) {
        error = "segment without length";
        return false;
    }
    std::stable_sort(tempos.begin(), tempos.end(),
                     [](const Tempo &a, const Tempo &b) { return a.time < b.time; });
    std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) {
        return a.time != b.time ? a.time < b.time : a.type < b.type;
    });
    return true;
}

} // namespace seqstream
