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

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>

namespace seqstream {

namespace {

const size_t EVENTS_MAX = 4 * 1024 * 1024;
const double TEMPO_MIN = 1.0;
const double TEMPO_MAX = 1000.0;

uint32_t read_be32(const uint8_t *p)
{
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

uint16_t read_be16(const uint8_t *p)
{
    return uint16_t(p[0] << 8 | p[1]);
}

// Variable length quantity, at most 4 bytes
bool read_vlq(const uint8_t *data, size_t size, size_t &pos, uint32_t &value)
{
    value = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= size) {
            return false;
        }
        const uint8_t b = data[pos];
        ++pos;
        value = value << 7 | (b & 0x7f);
        if ((b & 0x80) == 0) {
            return true;
        }
    }
    return false;
}

bool equal_nocase(const uint8_t *text, size_t size, const char *word)
{
    const size_t n = std::strlen(word);
    if (size != n) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        const char c = char(text[i]);
        const char l = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        const char w = word[i] >= 'A' && word[i] <= 'Z' ? char(word[i] - 'A' + 'a') : word[i];
        if (l != w) {
            return false;
        }
    }
    return true;
}

struct Parser
{
    Segment &segment;
    std::map<uint32_t, uint32_t> band_of_patch;
    int64_t end = 0;
    int64_t loop_start = -1;
    int64_t loop_end = -1;

    uint32_t band(uint32_t patch)
    {
        const auto it = band_of_patch.find(patch);
        if (it != band_of_patch.end()) {
            return it->second;
        }
        Segment::BandInstrument b;
        b.patch = patch;
        b.flags = Segment::BandInstrument::HAS_PATCH;
        const uint32_t index = uint32_t(segment.bands.size());
        segment.bands.push_back(b);
        band_of_patch[patch] = index;
        return index;
    }

    bool add(Segment::Event e, std::string &error)
    {
        if (segment.events.size() >= EVENTS_MAX) {
            error = "too many MIDI events";
            return false;
        }
        segment.events.push_back(e);
        return true;
    }

    bool track(const uint8_t *data, size_t size, std::string &error);
};

int32_t clamp_time(int64_t t)
{
    return int32_t(std::clamp<int64_t>(t, 0, INT32_MAX));
}

bool Parser::track(const uint8_t *data, size_t size, std::string &error)
{
    size_t pos = 0;
    int64_t tick = 0;
    uint8_t status = 0;
    uint8_t bank_msb[16] = {};
    uint8_t bank_lsb[16] = {};
    // Note-ons waiting for their note-off, by channel and key: indices in segment.events
    std::map<int, std::deque<size_t>> pending;
    while (pos < size) {
        uint32_t delta = 0;
        if (!read_vlq(data, size, pos, delta) || pos >= size) {
            break; // truncated track: keep what was read
        }
        tick += delta;
        uint8_t b = data[pos];
        if (b == 0xff) {
            uint32_t length = 0;
            if (pos + 1 >= size) {
                break;
            }
            const uint8_t type = data[pos + 1];
            pos += 2;
            if (!read_vlq(data, size, pos, length) || length > size - pos) {
                break;
            }
            const uint8_t *meta = data + pos;
            pos += length;
            if (type == 0x2f) {
                break;
            } else if (type == 0x51 && length == 3) {
                const uint32_t us = uint32_t(meta[0]) << 16 | uint32_t(meta[1]) << 8 | meta[2];
                if (us != 0) {
                    const double bpm = 60000000.0 / us;
                    if (bpm >= TEMPO_MIN && bpm <= TEMPO_MAX) {
                        segment.tempos.push_back({ clamp_time(tick), bpm });
                    }
                }
            } else if (type == 0x06) {
                if (equal_nocase(meta, length, "loopStart")) {
                    loop_start = tick;
                } else if (equal_nocase(meta, length, "loopEnd")) {
                    loop_end = tick;
                }
            }
            continue;
        }
        if (b == 0xf0 || b == 0xf7) {
            uint32_t length = 0;
            ++pos;
            if (!read_vlq(data, size, pos, length) || length > size - pos) {
                break;
            }
            pos += length; // system exclusive: ignored
            status = 0;
            continue;
        }
        if (b & 0x80) {
            status = b;
            ++pos;
        } else if (status == 0) {
            error = "MIDI data without status";
            return false;
        }
        const uint8_t type = status & 0xf0;
        const uint8_t channel = status & 0x0f;
        const size_t count = type == 0xc0 || type == 0xd0 ? 1 : 2;
        if (pos + count > size) {
            break;
        }
        const uint8_t d1 = data[pos] & 0x7f;
        const uint8_t d2 = count == 2 ? data[pos + 1] & 0x7f : 0;
        pos += count;

        Segment::Event e;
        e.time = clamp_time(tick);
        e.pchannel = channel;
        const int key = channel << 7 | d1;
        if (type == 0x90 && d2 != 0) {
            e.type = Segment::NOTE;
            e.a = d1;
            e.value = d2;
            pending[key].push_back(segment.events.size());
            if (!add(e, error)) {
                return false;
            }
        } else if (type == 0x80 || type == 0x90) {
            auto it = pending.find(key);
            if (it != pending.end() && !it->second.empty()) {
                Segment::Event &on = segment.events[it->second.front()];
                on.duration = clamp_time(tick - on.time);
                it->second.pop_front();
            }
        } else if (type == 0xb0) {
            // Bank select goes with the next program change
            if (d1 == 0) {
                bank_msb[channel] = d2;
            } else if (d1 == 32) {
                bank_lsb[channel] = d2;
            } else {
                e.type = Segment::CONTROL;
                e.a = d1;
                e.value = d2;
                if (!add(e, error)) {
                    return false;
                }
            }
        } else if (type == 0xc0) {
            e.type = Segment::BAND;
            e.band = band(uint32_t(bank_msb[channel]) << 16 | uint32_t(bank_lsb[channel]) << 8 | d1
                          | (channel == 9 ? 0x80000000u : 0));
            if (!add(e, error)) {
                return false;
            }
        } else if (type == 0xe0) {
            e.type = Segment::PITCH_BEND;
            e.value = uint16_t(d2 << 7 | d1);
            if (!add(e, error)) {
                return false;
            }
        } else if (type == 0xd0) {
            e.type = Segment::CHANNEL_PRESSURE;
            e.value = d1;
            if (!add(e, error)) {
                return false;
            }
        }
        // Polyphonic key pressure: ignored
    }
    end = std::max(end, tick);
    // Notes never released: held to the end of the track
    for (auto &p : pending) {
        for (size_t i : p.second) {
            Segment::Event &on = segment.events[i];
            on.duration = clamp_time(tick - on.time);
        }
    }
    return true;
}

} // namespace

bool Segment::load_midi(const uint8_t *data, size_t size, std::string &error)
{
    if (size < 14 || std::memcmp(data, "MThd", 4) != 0) {
        error = "not a MIDI file";
        return false;
    }
    const uint32_t header = read_be32(data + 4);
    if (header < 6 || header > size - 8) {
        error = "bad MIDI header";
        return false;
    }
    const uint16_t format = read_be16(data + 8);
    const uint16_t tracks = read_be16(data + 10);
    const uint16_t division = read_be16(data + 12);
    if (format > 1) {
        error = "MIDI format 2 not supported";
        return false;
    }
    if ((division & 0x8000) != 0 || division == 0) {
        error = "SMPTE time division not supported";
        return false;
    }
    ppq = division;

    Parser parser{ *this, {}, 0, -1, -1 };
    size_t pos = 8 + size_t(header);
    for (uint16_t t = 0; t < tracks && pos + 8 <= size; ++t) {
        const uint32_t length = read_be32(data + pos + 4);
        const bool is_track = std::memcmp(data + pos, "MTrk", 4) == 0;
        pos += 8;
        const size_t available = std::min<size_t>(length, size - pos);
        if (is_track && !parser.track(data + pos, available, error)) {
            return false;
        }
        if (!is_track) {
            --t; // unknown chunk: skipped
        }
        pos += available;
    }

    /* Channels that play before any program change: program 0 (the standard kit on channel
       10), as at the reset of a GM synth */
    bool programmed[16] = {};
    std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) {
        return a.time != b.time ? a.time < b.time : a.type < b.type;
    });
    std::vector<Event> defaults;
    for (const Event &e : events) {
        if (e.type == BAND) {
            programmed[e.pchannel] = true;
        } else if (e.type == NOTE && !programmed[e.pchannel]) {
            programmed[e.pchannel] = true;
            Event d;
            d.type = BAND;
            d.pchannel = e.pchannel;
            d.band = parser.band(e.pchannel == 9 ? 0x80000000u : 0);
            defaults.push_back(d);
        }
    }
    events.insert(events.begin(), defaults.begin(), defaults.end());
    std::stable_sort(tempos.begin(), tempos.end(),
                     [](const Tempo &a, const Tempo &b) { return a.time < b.time; });

    length = clamp_time(parser.end);
    if (length <= 0) {
        error = "empty MIDI file";
        return false;
    }
    if (parser.loop_start >= 0 && parser.loop_start < length) {
        loop_start = clamp_time(parser.loop_start);
        loop_end = parser.loop_end > parser.loop_start
                ? clamp_time(std::min<int64_t>(parser.loop_end, length))
                : length;
        repeats = loop_end > loop_start ? 1 : 0;
    }
    return true;
}

} // namespace seqstream
