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
#include <map>
#include <string>
#include <vector>

namespace seqstream {

namespace sf2 {

// Generators that the reader handles itself (SoundFont 2.04, 8.1.2)
const uint16_t GEN_INSTRUMENT = 41;
const uint16_t GEN_KEY_RANGE = 43;
const uint16_t GEN_VELOCITY_RANGE = 44;
const uint16_t GEN_SAMPLE_ID = 53;
const uint16_t GEN_COUNT = 61;

struct Generator
{
    uint16_t type = 0;
    int16_t amount = 0;
};

// Raw fields of the file, converted when a voice starts
struct Modulator
{
    uint16_t source = 0;
    uint16_t destination = 0;
    int16_t amount = 0;
    uint16_t amount_source = 0;
    uint16_t transform = 0;

    bool same_as(const Modulator &o) const
    {
        return source == o.source && destination == o.destination
                && amount_source == o.amount_source && transform == o.transform;
    }
};

struct Zone
{
    uint8_t key_low = 0, key_high = 127;
    uint8_t velocity_low = 0, velocity_high = 127;
    std::vector<Generator> generators; // without the ranges and the target
    std::vector<Modulator> modulators;
    uint32_t target = 0; // instrument of a preset zone, sample of an instrument zone

    bool covers(int key, int velocity) const
    {
        return key >= key_low && key <= key_high && velocity >= velocity_low
                && velocity <= velocity_high;
    }
};

struct Instrument
{
    std::string name;
    Zone global;
    std::vector<Zone> zones;
};

struct Preset
{
    std::string name;
    uint16_t bank = 0; // 128: percussion
    uint16_t program = 0;
    Zone global;
    std::vector<Zone> zones;
};

struct Sample
{
    std::string name;
    uint32_t start = 0, end = 0; // frames in Font::data, without the padding
    uint32_t loop_start = 0, loop_end = 0;
    uint32_t rate = 0;
    uint8_t pitch = 60;
    int8_t correction = 0; // cents
    bool playable = false; // in RAM, mono or linked, with a valid range
};

// Frames of silence before and after the sample data, for the interpolation
const size_t PADDING = 64;

class Font
{
public:
    bool load(const uint8_t *data, size_t size, std::string &error);

    const Preset *find(unsigned bank, unsigned program) const;

    std::string name;
    std::vector<int16_t> data; // smpl, between PADDING frames of silence
    std::vector<Sample> samples;
    std::vector<Instrument> instruments;
    std::vector<Preset> presets;

private:
    std::map<uint32_t, size_t> m_presets; // bank * 128 + program, first one in the file
};

} // namespace sf2

} // namespace seqstream
