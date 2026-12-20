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
#include <vector>

namespace seqstream {

/*
 * Reverb of the Microsoft software synth (Waves SimpleVerb in dmsynth.dll), applied in place to the
 * stereo mix: two independent networks, each made of two delay lines joined by a two-channel
 * allpass
 */
class Reverb
{
public:
    void open(int sample_rate);
    void reset();

    // Interleaved stereo, in place
    void process(float *buffer, size_t frames);

private:
    struct Line
    {
        std::vector<float> buffer;
        size_t pos = 0; // next write
        size_t delay = 0;
        float current = 0.0f; // damping: current * u[n] + previous * u[n - 1]
        float previous = 0.0f;
    };

    struct Allpass
    {
        std::vector<float> buffer; // two values per frame
        size_t pos = 0;
        float gain = 0.0f;
    };

    void step(Line &a, Line &b, Allpass &ap, float in_a, float in_b, float &out_a, float &out_b);

    float m_dry = 1.0f;
    float m_wet = 0.0f;
    // Runs at the sample rate divided by m_factor, the closest to the 22050 Hz of the synth
    size_t m_factor = 1;
    size_t m_phase = 0;
    float m_sum[2] = {};
    float m_out[2][2] = {}; // previous and last outputs, interpolated between
    Line m_lines[4];
    Allpass m_allpass[2];
};

} // namespace seqstream
