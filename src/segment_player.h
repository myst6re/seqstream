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

#include "segment.h"
#include "synth.h"

#include <cstdint>
#include <memory>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace seqstream {

struct PlayerConfig
{
    int sample_rate = 44100;
    int loop_count = 0; // -1 forever
    double fade_seconds = 0.0;
    bool reverb = true;
};

// Plays a segment through the synth: tempo, band changes, notes, loops and the final fade
class SegmentPlayer
{
public:
    /* references[i]: collection of segment reference i (may be empty), banks: the ones searched
       in order for the instruments without a collection and those missing from it */
    bool open(Segment segment, const std::vector<Source> &references,
              const std::vector<Source> &banks, const PlayerConfig &config, std::string &error);

    size_t render(float *buffer, size_t frames);
    bool seek(int64_t sample);
    // See Stream::set_tempo
    bool set_tempo(double ratio, int transition_ms);
    double tempo() const { return m_tempo; }

    int sample_rate() const { return m_config.sample_rate; }
    int64_t position() const { return m_rendered; }
    int loops_done() const { return m_loops_done; }

    int64_t length() const { return m_length; }
    int64_t loop_start() const { return m_loop_start; }
    int64_t loop_end() const { return m_loop_end; }
    int64_t total_length() const { return m_total_length; }

private:
    struct NoteOff
    {
        double clock;
        uint8_t channel;
        uint8_t key;
        bool operator>(const NoteOff &o) const { return clock > o.clock; }
    };

    bool build_synth(std::string &error);
    bool restart();
    double tempo_at(int32_t time) const;
    double samples_between(int32_t from, int32_t to) const;
    void set_bpm(double bpm);
    void update_tempo();
    int64_t until_tempo_step(int64_t frames) const;
    void fire(const Segment::Event &e);
    size_t render_synth(float *buffer, size_t frames);
    size_t render_tail(float *buffer, size_t frames);

    Segment m_segment;
    PlayerConfig m_config;
    std::unique_ptr<Synth> m_synth;
    std::vector<Patch> m_band_instruments;
    std::vector<int> m_band_slots; // synth slot of each band instrument, -1: none

    // Playback state
    size_t m_next = 0; // next event
    size_t m_tempo_next = 0;
    double m_pos = 0.0; // segment position, music time
    double m_clock = 0.0; // music time elapsed since the start, for note offs
    double m_spos = 0.0; // exact sample position of m_pos
    double m_bpm = 120.0; // tempo of the song at m_pos
    double m_samples_per_tick = 0.0;
    int64_t m_rendered = 0;
    int m_loops_done = 0;
    bool m_ended = false;
    int m_idle_jumps = 0; // loop jumps since the last rendered frame
    int64_t m_tail_start = -1; // end of the song reached: releasing the last notes since then
    bool m_finishing = false; // no more loop: plays on to the end of the segment
    int64_t m_fade_start = -1;
    int16_t m_transpose[16] = {};
    std::priority_queue<NoteOff, std::vector<NoteOff>, std::greater<NoteOff>> m_offs;

    // set_tempo()
    double m_tempo = 1.0;
    double m_tempo_from = 1.0, m_tempo_to = 1.0; // transition
    int64_t m_tempo_start = -1, m_tempo_frames = 0; // -1: no transition
    int64_t m_tempo_step = 0; // position of the next change

    int64_t m_length = 0, m_loop_start = -1, m_loop_end = -1, m_total_length = -1,
            m_fade_frames = 0;
};

} // namespace seqstream
