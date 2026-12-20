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

#include <cstdint>
#include <string>
#include <vector>

namespace seqstream {

namespace dls {

// Connection sources and destinations of DLS level 1 (and the DLS 2 ones kept for later)
enum : uint16_t {
    SRC_NONE = 0x0000,
    SRC_LFO = 0x0001,
    SRC_KEYONVELOCITY = 0x0002,
    SRC_KEYNUMBER = 0x0003,
    SRC_EG1 = 0x0004,
    SRC_EG2 = 0x0005,
    SRC_PITCHWHEEL = 0x0006,
    SRC_CC1 = 0x0081,
    SRC_CC7 = 0x0087,
    SRC_CC10 = 0x008a,
    SRC_CC11 = 0x008b,

    DST_ATTENUATION = 0x0001,
    DST_PITCH = 0x0003,
    DST_PAN = 0x0004,
    DST_LFO_FREQUENCY = 0x0104,
    DST_LFO_STARTDELAY = 0x0105,
    DST_EG1_ATTACKTIME = 0x0206,
    DST_EG1_DECAYTIME = 0x0207,
    DST_EG1_RELEASETIME = 0x0209,
    DST_EG1_SUSTAINLEVEL = 0x020a,
    DST_EG2_ATTACKTIME = 0x030a,
    DST_EG2_DECAYTIME = 0x030b,
    DST_EG2_RELEASETIME = 0x030d,
    DST_EG2_SUSTAINLEVEL = 0x030e
};

const uint32_t BANK_DRUM = 0x80000000u;

struct Connection
{
    uint16_t source = 0;
    uint16_t control = 0;
    uint16_t destination = 0;
    uint16_t transform = 0;
    int32_t scale = 0;
};

struct WaveSample
{
    bool present = false;
    uint16_t unity_note = 60;
    int16_t fine_tune = 0; // cents
    int32_t gain = 0; // 1/65536 of 0.1 dB, negative attenuates
    bool loop = false;
    uint32_t loop_start = 0;
    uint32_t loop_length = 0;
};

struct Wave
{
    std::vector<int16_t> pcm; // padded with PAD silent frames on both sides
    uint32_t frames = 0;
    uint32_t rate = 0;
    WaveSample sample;
    std::string name;

    static const uint32_t PAD = 64;
    const int16_t *frames_begin() const { return pcm.data() + PAD; }
};

struct Region
{
    uint16_t key_low = 0, key_high = 127;
    uint16_t velocity_low = 0, velocity_high = 127;
    uint16_t options = 0;
    uint16_t key_group = 0; // exclusive class, 0 for none
    uint32_t wave = 0; // index in Dls::waves
    WaveSample sample; // overrides the one of the wave when present
    bool has_articulation = false;
    std::vector<Connection> articulation;
};

struct Instrument
{
    uint32_t bank = 0; // DLS ulBank: MSB in bits 8-14, LSB in bits 0-6, BANK_DRUM
    uint32_t program = 0;
    std::string name;
    std::vector<Region> regions;
    bool has_articulation = false;
    std::vector<Connection> articulation;

    bool drum() const { return bank & BANK_DRUM; }
    unsigned msb() const { return bank >> 8 & 0x7f; }
    unsigned lsb() const { return bank & 0x7f; }
};

class Collection
{
public:
    bool load(const uint8_t *data, size_t size, std::string &error);

    const Instrument *find(unsigned msb, unsigned lsb, unsigned program, bool drum) const;

    std::string name;
    bool velocity_ranges = false; // DLS level 2 only: level 1 synths ignore them
    std::vector<Instrument> instruments;
    std::vector<Wave> waves;
};

} // namespace dls

} // namespace seqstream
