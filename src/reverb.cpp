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

#include "reverb.h"

#include <algorithm>
#include <cmath>

namespace seqstream {

namespace {

// Defaults of the Microsoft synth (DMUS_WAVES_REVERB_PARAMS)
const double IN_GAIN = 0.0; // dB
const double REVERB_MIX = -10.0; // dB
const double REVERB_TIME = 1000.0; // ms
const double HIGH_FREQ_RT_RATIO = 0.001;

const float ALLPASS_COEF = 0.61803401f;
// Rate of the synth of FF8, which sets the response of the damping filter
const double SYNTH_RATE = 22050.0;

size_t delayed(const std::vector<float> &buffer, size_t pos, size_t delay)
{
    return (pos + buffer.size() - delay) % buffer.size();
}

} // namespace

void Reverb::open(int sample_rate)
{
    m_factor = std::max<size_t>(size_t(std::lround(sample_rate / SYNTH_RATE)), 1);
    m_phase = 0;
    const double rate = double(sample_rate) / double(m_factor);
    // Loops of 45 ms, then steps of 2^(1/4), each made of a line and an allpass
    const int loop0 = int(rate * 0.045 + 0.5);
    const int loop2 = int(loop0 * 1.189207077026367 + 0.5);
    const int loop1 = int(loop2 * 1.189207077026367 + 0.5);
    const int loop3 = int(loop1 * 1.189207077026367 + 0.5);
    const int ap0 = int((loop1 + loop0) * 0.1154666692018509 + 0.5);
    const int ap1 = int((loop3 + loop2) * 0.1154666692018509 + 0.5);
    const int lengths[4] = { loop0 - ap0, loop1 - ap0, loop2 - ap1, loop3 - ap1 };
    const int allpass[2] = { ap0, ap1 };

    // Gain over n samples: 10^(n * db), -60 dB after REVERB_TIME
    const double db = -3000.0 / (REVERB_TIME * rate);
    const double high = 1.0 / HIGH_FREQ_RT_RATIO - 1.0;
    double norm = 0.0;
    for (int i = 0; i < 4; ++i) {
        Line &l = m_lines[i];
        const int ap = allpass[i / 2];
        l.delay = size_t(lengths[i]);
        l.buffer.assign(l.delay + 2, 0.0f);
        l.pos = 0;
        const double gain = std::pow(10.0, db * lengths[i]);
        // Gain at the top of the band: the loop decays HIGH_FREQ_RT_RATIO times faster there
        const double c = (1.0 - std::pow(10.0, high * db * (lengths[i] + ap))) * 0.5;
        l.current = float(gain * (1.0 - c));
        l.previous = float(gain * c);
        const double x = gain * std::pow(10.0, db * ap);
        const double sum = 1.0 + x * (1.0 + x * (1.0 + x * (1.0 + x)));
        norm += sum * sum;
    }
    for (int i = 0; i < 2; ++i) {
        Allpass &ap = m_allpass[i];
        ap.buffer.assign(size_t(allpass[i]) * 2, 0.0f);
        ap.pos = 0;
        ap.gain = float(std::pow(10.0, db * allpass[i]));
    }
    const double in_gain = std::pow(10.0, IN_GAIN / 20.0);
    const double mix = std::pow(10.0, REVERB_MIX / 10.0);
    m_dry = float(std::sqrt(1.0 - mix) * in_gain);
    m_wet = float(std::sqrt(mix) * 4.0 / std::sqrt(norm) * in_gain);
}

void Reverb::reset()
{
    m_phase = 0;
    std::fill(&m_sum[0], &m_sum[0] + 2, 0.0f);
    std::fill(&m_out[0][0], &m_out[0][0] + 4, 0.0f);
    for (Line &l : m_lines) {
        std::fill(l.buffer.begin(), l.buffer.end(), 0.0f);
        l.pos = 0;
    }
    for (Allpass &ap : m_allpass) {
        std::fill(ap.buffer.begin(), ap.buffer.end(), 0.0f);
        ap.pos = 0;
    }
}

void Reverb::step(Line &a, Line &b, Allpass &ap, float in_a, float in_b, float &out_a, float &out_b)
{
    // Ends of the lines, replaced by the outputs of the allpass
    const size_t ia = delayed(a.buffer, a.pos, a.delay);
    const size_t ib = delayed(b.buffer, b.pos, b.delay);
    const float ta = a.buffer[ia];
    const float tb = b.buffer[ib];
    float *state = &ap.buffer[ap.pos * 2];
    const float ua = ap.gain * state[0] + ALLPASS_COEF * tb;
    const float ub = ap.gain * state[1] - ALLPASS_COEF * ta;
    state[0] = ta + ALLPASS_COEF * ub;
    state[1] = tb - ALLPASS_COEF * ua;
    ap.pos = ap.pos + 1 < ap.buffer.size() / 2 ? ap.pos + 1 : 0;
    a.buffer[ia] = ua;
    b.buffer[ib] = ub;
    out_a = ua;
    out_b = ub;

    // Back into the lines, through the damping filter
    const float pa = a.buffer[delayed(a.buffer, a.pos, a.delay + 1)];
    const float pb = b.buffer[delayed(b.buffer, b.pos, b.delay + 1)];
    a.buffer[a.pos] = in_a + a.current * ua + a.previous * pa;
    b.buffer[b.pos] = in_b + b.current * ub + b.previous * pb;
    a.pos = a.pos + 1 < a.buffer.size() ? a.pos + 1 : 0;
    b.pos = b.pos + 1 < b.buffer.size() ? b.pos + 1 : 0;
}

void Reverb::process(float *buffer, size_t frames)
{
    if (m_allpass[0].buffer.empty()) {
        return;
    }
    const float scale = 1.0f / float(m_factor);
    for (size_t f = 0; f < frames; ++f) {
        const float left = buffer[f * 2];
        const float right = buffer[f * 2 + 1];
        // Output one step late, interpolated between the last two steps of the reverb
        const float t = float(m_phase) * scale;
        buffer[f * 2] = left * m_dry + m_out[0][0] + (m_out[1][0] - m_out[0][0]) * t;
        buffer[f * 2 + 1] = right * m_dry + m_out[0][1] + (m_out[1][1] - m_out[0][1]) * t;
        m_sum[0] += left;
        m_sum[1] += right;
        ++m_phase;
        if (m_phase < m_factor) {
            continue;
        }
        m_phase = 0;
        const float wet_left = m_sum[0] * scale * m_wet;
        const float wet_right = m_sum[1] * scale * m_wet;
        m_sum[0] = 0.0f;
        m_sum[1] = 0.0f;
        float a0 = 0.0f;
        float a1 = 0.0f;
        float b0 = 0.0f;
        float b1 = 0.0f;
        step(m_lines[0], m_lines[1], m_allpass[0], wet_left, wet_right, a0, a1);
        step(m_lines[2], m_lines[3], m_allpass[1], -wet_right, wet_left, b0, b1);
        m_out[0][0] = m_out[1][0];
        m_out[0][1] = m_out[1][1];
        m_out[1][0] = a0 + b0;
        m_out[1][1] = a1 + b1;
    }
}

} // namespace seqstream
