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

/* Sequence of a song: a DirectMusic segment (.sgt) with sequence, tempo and band tracks, or a
   standard MIDI file; times in ticks, ppq per quarter note */
struct Segment
{
    static const int DMUS_PPQ = 768; // music time of DirectMusic

    enum EventType : uint8_t {
        BAND, // instrument, pan, volume of a pchannel
        CONTROL, // CC: a = number, value = 0-127
        PITCH_BEND, // value = 0-16383
        CHANNEL_PRESSURE,
        NOTE
    };

    struct Event
    {
        int32_t time = 0;
        EventType type = NOTE;
        uint8_t pchannel = 0;
        uint8_t a = 0; // CC number, note key
        uint16_t value = 0; // CC value, velocity
        int32_t duration = 0; // NOTE
        uint32_t band = 0; // BAND: index in bands
    };

    struct BandInstrument
    {
        uint32_t patch = 0; // MSB << 16 | LSB << 8 | program, bit 31 for drums
        uint32_t flags = 0;
        int reference = -1; // index in references, -1: default collection
        uint8_t pan = 64;
        uint8_t volume = 100;
        int16_t transpose = 0;

        enum : uint32_t {
            HAS_PATCH = 0x1,
            HAS_BANK_SELECT = 0x2,
            HAS_PAN = 0x20,
            HAS_VOLUME = 0x40,
            HAS_TRANSPOSE = 0x80,
            GM = 0x100
        };
        unsigned msb() const { return patch >> 16 & 0x7f; }
        unsigned lsb() const { return patch >> 8 & 0x7f; }
        unsigned program() const { return patch & 0x7f; }
        bool drum() const { return patch & 0x80000000u; }
    };

    struct Tempo
    {
        int32_t time = 0;
        double bpm = 120.0;
    };

    bool load(const uint8_t *data, size_t size, std::string &error);
    // Standard MIDI file, looped between the loopStart and loopEnd markers (FF7)
    bool load_midi(const uint8_t *data, size_t size, std::string &error);

    int ppq = DMUS_PPQ;
    uint32_t repeats = 0;
    int32_t length = 0;
    int32_t play_start = 0;
    int32_t loop_start = 0;
    int32_t loop_end = 0;
    std::vector<Tempo> tempos; // sorted
    std::vector<Event> events; // sorted by time, then type
    std::vector<BandInstrument> bands;
    std::vector<std::string> references; // file names (or object names) of the collections

    bool loops() const { return repeats > 0; }
    int32_t effective_loop_end() const { return loop_end > loop_start ? loop_end : length; }
};

} // namespace seqstream
