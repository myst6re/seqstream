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

#include "segment_player.h"

#include <algorithm>
#include <cmath>

namespace seqstream {

namespace {

const double EPSILON = 1e-7;
const int IDLE_JUMPS_MAX = 1000;
// After the end of the song, the last notes are released until silence, at most this long
const double TAIL_SECONDS_MAX = 10.0;
const size_t TAIL_BLOCK = 512;
const float SILENCE = 1e-4f; // -80 dBFS
// Sample counts are rounded up, tolerating the drift of sums done in different orders
const double FRAME_EPSILON = 1e-4;
const double TEMPO_MIN = 1.0 / 128.0, TEMPO_MAX = 8.0;
const int TEMPO_STEPS_PER_SECOND = 100; // during a transition

} // namespace

bool SegmentPlayer::open(Segment segment, const std::vector<Source> &references,
                         const std::vector<Source> &banks, const PlayerConfig &config,
                         std::string &error)
{
    m_segment = std::move(segment);
    m_config = config;

    // Instruments of the bands: their collection (or the default one), then the GM one
    m_band_instruments.assign(m_segment.bands.size(), Patch());
    for (size_t i = 0; i < m_segment.bands.size(); ++i) {
        const Segment::BandInstrument &b = m_segment.bands[i];
        if (!(b.flags & Segment::BandInstrument::HAS_PATCH)) {
            continue;
        }
        // The collection of the band, then the banks, each once
        std::vector<Source> sources;
        if (b.reference >= 0 && size_t(b.reference) < references.size()
            && references[size_t(b.reference)]) {
            sources.push_back(references[size_t(b.reference)]);
        }
        for (const Source &bank : banks) {
            if (bank && std::find(sources.begin(), sources.end(), bank) == sources.end()) {
                sources.push_back(bank);
            }
        }
        Patch patch;
        for (size_t s = 0; s < sources.size() && !patch; ++s) {
            patch = find_patch(sources[s], b.msb(), b.lsb(), b.program(), b.drum());
        }
        // A GS or XG variation missing everywhere: its GM instrument
        for (size_t s = 0; s < sources.size() && !patch && (b.msb() || b.lsb()); ++s) {
            patch = find_patch(sources[s], 0, 0, b.program(), b.drum());
        }
        // A drum kit missing everywhere: the standard kit
        for (size_t s = 0; s < sources.size() && !patch && b.drum(); ++s) {
            patch = find_patch(sources[s], 0, 0, 0, true);
        }
        if (patch) {
            m_band_instruments[i] = patch;
        }
    }
    if (!build_synth(error)) {
        return false;
    }

    m_length = int64_t(std::ceil(samples_between(0, m_segment.length) - FRAME_EPSILON));
    m_fade_frames = int64_t(std::lround(std::max(config.fade_seconds, 0.0) * config.sample_rate));
    const int32_t loop_end = m_segment.effective_loop_end();
    if (m_segment.loops() && loop_end > m_segment.loop_start) {
        const double start = samples_between(0, m_segment.loop_start);
        const double end = samples_between(0, loop_end);
        const double body = samples_between(m_segment.loop_start, loop_end);
        m_loop_start = int64_t(std::ceil(start - FRAME_EPSILON));
        m_loop_end = int64_t(std::ceil(end - FRAME_EPSILON));
        if (config.loop_count < 0) {
            m_total_length = -1;
        } else if (config.loop_count == 0) {
            m_total_length = m_length;
        } else {
            const double plays = end + (config.loop_count - 1) * body;
            m_total_length = m_fade_frames > 0
                    ? int64_t(std::ceil(plays - FRAME_EPSILON)) + m_fade_frames
                    : int64_t(std::ceil(plays + samples_between(loop_end, m_segment.length)
                                        - FRAME_EPSILON));
        }
    } else {
        m_segment.repeats = 0;
        m_total_length = m_length;
    }
    restart();
    return true;
}

double SegmentPlayer::tempo_at(int32_t time) const
{
    double bpm = m_segment.tempos.empty() ? 120.0 : m_segment.tempos.front().bpm;
    for (const Segment::Tempo &t : m_segment.tempos) {
        if (t.time > time) {
            break;
        }
        bpm = t.bpm;
    }
    return bpm;
}

double SegmentPlayer::samples_between(int32_t from, int32_t to) const
{
    double samples = 0.0;
    int32_t t = from;
    double bpm = tempo_at(from);
    for (const Segment::Tempo &tempo : m_segment.tempos) {
        if (tempo.time <= t) {
            continue;
        }
        if (tempo.time >= to) {
            break;
        }
        samples += double(tempo.time - t) * m_config.sample_rate * 60.0 / (bpm * m_segment.ppq);
        t = tempo.time;
        bpm = tempo.bpm;
    }
    return samples + double(to - t) * m_config.sample_rate * 60.0 / (bpm * m_segment.ppq);
}

bool SegmentPlayer::build_synth(std::string &error)
{
    m_synth = std::make_unique<Synth>();
    if (!m_synth->open(m_config.sample_rate, m_config.reverb, error)) {
        return false;
    }
    m_band_slots.assign(m_band_instruments.size(), -1);
    for (size_t i = 0; i < m_band_instruments.size(); ++i) {
        if (m_band_instruments[i]) {
            m_band_slots[i] = m_synth->add_instrument(m_band_instruments[i]);
        }
    }
    return true;
}

bool SegmentPlayer::restart()
{
    // A new synth: no reverb tail nor controller left from before, the same output every time
    if (m_rendered != 0) {
        std::string error;
        if (!build_synth(error)) {
            m_ended = true;
            return false;
        }
    }
    m_next = 0;
    m_pos = 0.0;
    m_clock = 0.0;
    m_spos = 0.0;
    m_rendered = 0;
    m_loops_done = 0;
    m_ended = false;
    m_finishing = !m_segment.loops() || m_config.loop_count == 0;
    m_fade_start = -1;
    m_tempo_next = 0;
    std::fill(std::begin(m_transpose), std::end(m_transpose), 0);
    m_offs = decltype(m_offs)();
    m_tempo = m_tempo_to;
    m_tempo_start = -1;
    set_bpm(tempo_at(0));
    m_idle_jumps = 0;
    m_tail_start = -1;
    return true;
}

bool SegmentPlayer::set_tempo(double ratio, int transition_ms)
{
    // Written this way to refuse NaN
    if (!(ratio >= TEMPO_MIN && ratio <= TEMPO_MAX) || transition_ms < 0) {
        return false;
    }
    m_tempo_from = m_tempo;
    m_tempo_to = ratio;
    m_tempo_frames = int64_t(transition_ms) * m_config.sample_rate / 1000;
    m_tempo_start = m_rendered;
    m_tempo_step = m_rendered;
    update_tempo();
    return true;
}

void SegmentPlayer::set_bpm(double bpm)
{
    m_bpm = bpm;
    m_samples_per_tick = m_config.sample_rate * 60.0 / (bpm * m_segment.ppq) / m_tempo;
}

// Steps of the transition due now
void SegmentPlayer::update_tempo()
{
    if (m_tempo_start < 0 || m_rendered < m_tempo_step) {
        return;
    }
    const int64_t elapsed = m_rendered - m_tempo_start;
    if (elapsed >= m_tempo_frames) {
        m_tempo = m_tempo_to;
        m_tempo_start = -1;
    } else {
        m_tempo = m_tempo_from
                + (m_tempo_to - m_tempo_from) * double(elapsed) / double(m_tempo_frames);
        const int64_t step = std::max(m_config.sample_rate / TEMPO_STEPS_PER_SECOND, 1);
        m_tempo_step = std::min(m_rendered + step, m_tempo_start + m_tempo_frames);
    }
    set_bpm(m_bpm);
}

// Frames to render before the next step of the transition, at most frames
int64_t SegmentPlayer::until_tempo_step(int64_t frames) const
{
    return m_tempo_start < 0 ? frames : std::min(frames, m_tempo_step - m_rendered);
}

void SegmentPlayer::fire(const Segment::Event &e)
{
    const int channel = e.pchannel;
    if (channel > 15) {
        return;
    }
    switch (e.type) {
    case Segment::BAND: {
        const Segment::BandInstrument &b = m_segment.bands[e.band];
        if (b.flags & Segment::BandInstrument::HAS_PATCH) {
            m_synth->program(channel, m_band_slots[e.band]);
        }
        if (b.flags & Segment::BandInstrument::HAS_VOLUME) {
            m_synth->control(channel, 7, b.volume & 0x7f);
        }
        if (b.flags & Segment::BandInstrument::HAS_PAN) {
            m_synth->control(channel, 10, b.pan & 0x7f);
        }
        if (b.flags & Segment::BandInstrument::HAS_TRANSPOSE) {
            m_transpose[channel] = b.transpose;
        }
        break;
    }
    case Segment::CONTROL:
        m_synth->control(channel, e.a, e.value);
        break;
    case Segment::PITCH_BEND:
        m_synth->pitch_bend(channel, e.value);
        break;
    case Segment::CHANNEL_PRESSURE:
        m_synth->channel_pressure(channel, e.value);
        break;
    case Segment::NOTE: {
        const int key = e.a + m_transpose[channel];
        if (key < 0 || key > 127) {
            break;
        }
        m_synth->note_on(channel, key, e.value);
        m_offs.push({ m_clock + e.duration, uint8_t(channel), uint8_t(key) });
        break;
    }
    }
}

size_t SegmentPlayer::render_synth(float *buffer, size_t frames)
{
    m_synth->render(buffer, frames);
    if (m_fade_start < 0) {
        return frames;
    }
    for (size_t i = 0; i < frames; ++i) {
        const int64_t f = m_rendered + int64_t(i) - m_fade_start;
        if (f >= m_fade_frames) {
            m_ended = true;
            return i;
        }
        if (f >= 0) {
            const float gain = 1.0f - float(f) / float(m_fade_frames);
            buffer[2 * i] *= gain;
            buffer[2 * i + 1] *= gain;
        }
    }
    return frames;
}

size_t SegmentPlayer::render(float *buffer, size_t frames)
{
    const std::vector<Segment::Event> &events = m_segment.events;
    const std::vector<Segment::Tempo> &tempos = m_segment.tempos;
    size_t out = 0;
    while (out < frames && !m_ended) {
        if (m_tail_start >= 0) {
            out += render_tail(buffer + out * 2, frames - out);
            break;
        }
        const double bound = m_finishing ? m_segment.length : m_segment.effective_loop_end();

        // Everything due now
        update_tempo();
        while (m_tempo_next < tempos.size() && tempos[m_tempo_next].time <= m_pos + EPSILON) {
            set_bpm(tempos[m_tempo_next].bpm);
            ++m_tempo_next;
        }
        while (m_next < events.size() && events[m_next].time <= m_pos + EPSILON
               && events[m_next].time < bound) {
            fire(events[m_next]);
            ++m_next;
        }
        while (!m_offs.empty() && m_offs.top().clock <= m_clock + EPSILON) {
            m_synth->note_off(m_offs.top().channel, m_offs.top().key);
            m_offs.pop();
        }

        if (m_pos >= bound - EPSILON) {
            if (m_finishing) {
                m_tail_start = m_rendered;
                continue;
            }
            // End of the loop: jump back, or play on to the end
            const int plays = m_loops_done + 1;
            const int count = m_config.loop_count;
            if (count < 0 || plays < count || m_fade_frames > 0) {
                if (count >= 0 && plays >= count && m_fade_start < 0) {
                    m_fade_start = m_rendered;
                }
                m_pos = m_segment.loop_start;
                m_next = size_t(std::lower_bound(events.begin(), events.end(), m_segment.loop_start,
                                                 [](const Segment::Event &e, int32_t t) {
                                                     return e.time < t;
                                                 })
                                - events.begin());
                m_tempo_next =
                        size_t(std::upper_bound(tempos.begin(), tempos.end(), m_segment.loop_start,
                                                [](int32_t t, const Segment::Tempo &e) {
                                                    return t < e.time;
                                                })
                               - tempos.begin());
                set_bpm(tempo_at(m_segment.loop_start));
                ++m_loops_done;
                // A loop shorter than a sample, repeated forever, would never give back control
                ++m_idle_jumps;
                if (m_idle_jumps > IDLE_JUMPS_MAX) {
                    m_ended = true;
                    break;
                }
            } else {
                m_finishing = true;
            }
            continue;
        }

        // Next point where something happens
        double next = bound;
        if (m_next < events.size()) {
            next = std::min(next, double(events[m_next].time));
        }
        if (m_tempo_next < tempos.size()) {
            next = std::min(next, double(tempos[m_tempo_next].time));
        }
        double dt = next - m_pos;
        if (!m_offs.empty()) {
            dt = std::min(dt, m_offs.top().clock - m_clock);
        }
        dt = std::max(dt, 0.0);

        const double target = m_spos + dt * m_samples_per_tick;
        const int64_t target_frame = int64_t(std::ceil(target - FRAME_EPSILON));
        const size_t count =
                size_t(std::min<int64_t>(std::max<int64_t>(target_frame - m_rendered, 0),
                                         until_tempo_step(int64_t(frames - out))));
        const size_t done = count ? render_synth(buffer + out * 2, count) : 0;
        out += done;
        if (m_ended) {
            m_rendered += int64_t(done);
            break;
        }
        if (m_rendered + int64_t(count) >= target_frame) {
            m_pos += dt;
            m_clock += dt;
            m_spos = target;
        } else {
            const double advance =
                    (double(m_rendered + int64_t(count)) - m_spos) / m_samples_per_tick;
            m_pos += advance;
            m_clock += advance;
            m_spos = double(m_rendered + int64_t(count));
        }
        m_rendered += int64_t(count);
        if (count != 0) {
            m_idle_jumps = 0;
        }
    }
    return out;
}

size_t SegmentPlayer::render_tail(float *buffer, size_t frames)
{
    const int64_t tail_max = int64_t(TAIL_SECONDS_MAX * m_config.sample_rate);
    size_t out = 0;
    while (out < frames && !m_ended) {
        update_tempo();
        while (!m_offs.empty() && m_offs.top().clock <= m_clock + EPSILON) {
            m_synth->note_off(m_offs.top().channel, m_offs.top().key);
            m_offs.pop();
        }
        const int64_t left = tail_max - (m_rendered - m_tail_start);
        if (left <= 0) {
            m_ended = true;
            break;
        }
        int64_t count = until_tempo_step(
                std::min<int64_t>({ int64_t(frames - out), int64_t(TAIL_BLOCK), left }));
        if (!m_offs.empty()) {
            const double target = m_spos + (m_offs.top().clock - m_clock) * m_samples_per_tick;
            const int64_t to_off = int64_t(std::ceil(target - FRAME_EPSILON)) - m_rendered;
            if (to_off <= 0) {
                m_clock = m_offs.top().clock;
                continue;
            }
            count = std::min(count, to_off);
        }
        float *block = buffer + out * 2;
        m_synth->render(block, size_t(count));
        float peak = 0.0f;
        for (int64_t i = 0; i < count * 2; ++i) {
            peak = std::max(peak, std::fabs(block[i]));
        }
        const double end = double(m_rendered + count);
        m_clock += (end - m_spos) / m_samples_per_tick;
        m_spos = end;
        m_rendered += count;
        out += size_t(count);
        if (m_offs.empty() && peak < SILENCE && m_synth->active_voices() == 0) {
            m_ended = true;
        }
    }
    return out;
}

bool SegmentPlayer::seek(int64_t sample)
{
    if (sample < m_rendered && !restart()) {
        return false;
    }
    std::vector<float> scratch(4096 * 2);
    while (m_rendered < sample && !m_ended) {
        const size_t n = size_t(std::min<int64_t>(sample - m_rendered, 4096));
        if (!render(scratch.data(), n)) {
            break;
        }
    }
    return m_rendered >= sample || m_ended;
}

} // namespace seqstream
