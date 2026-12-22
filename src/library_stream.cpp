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

#include "library_stream.h"

#include <openpsf/openpsf.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace seqstream {

namespace {

// Length when a song has no length tag, as in OpenPSF
const int DEFAULT_LENGTH_MS = 170000;
const int CHUNK = 1024; // frames decoded at once

// AKAO and PSF songs, played by Psf
class LibraryStream : public Stream
{
public:
    explicit LibraryStream(bool reverb) : m_player(reverb ? Psf::PsfDefaults : Psf::NoReverb) { }

    bool open(Format format, const std::string &path, const Config &config, std::string &error)
    {
        const bool infinite = config.loop_count < 0;
        const int fade = int(std::lround(std::clamp(config.fade_seconds, 0.0, 3600.0) * 1000.0));
        if (!m_player.open(path.c_str(), infinite, DEFAULT_LENGTH_MS, fade)) {
            error = m_player.get_last_error();
            if (error.empty()) {
                error = "cannot open " + path;
            }
            return false;
        }
        if (m_player.get_channel_count() != 2 || m_player.get_bits_per_sample() != 16) {
            error = "unexpected output format";
            return false;
        }
        const int rate = m_player.get_sample_rate();
        if (config.sample_rate != 0 && config.sample_rate != rate) {
            error = "this format plays at " + std::to_string(rate) + " Hz only";
            return false;
        }
        m_info.format = format;
        m_info.sample_rate = rate;
        m_info.channels = 2;
        m_info.length = m_player.get_sample_count();
        m_info.total_length = infinite ? -1 : m_info.length;
        m_scratch.assign(size_t(CHUNK) * 2, 0);
        return true;
    }

    const Info &info() const override { return m_info; }

    size_t render(float *buffer, size_t frames) noexcept override
    {
        size_t out = 0;
        while (out < frames) {
            const int n = m_player.decode(m_scratch.data(),
                                          int(std::min<size_t>(frames - out, size_t(CHUNK))));
            if (n <= 0) {
                break;
            }
            for (size_t i = 0; i < size_t(n) * 2; ++i) {
                buffer[out * 2 + i] = float(m_scratch[i]) * (1.0f / 32768.0f);
            }
            out += size_t(n);
            m_position += n;
        }
        return out;
    }

    bool seek(int64_t sample) noexcept override
    {
        if (sample < 0) {
            return false;
        }
        if (sample < m_position) {
            if (!m_player.rewind()) {
                return false;
            }
            m_position = 0;
        }
        while (m_position < sample) {
            const int n =
                    m_player.decode(nullptr, int(std::min<int64_t>(sample - m_position, CHUNK)));
            if (n <= 0) {
                return false;
            }
            m_position += n;
        }
        return true;
    }

    int64_t tell() const override { return m_position; }
    int loops_done() const override { return 0; }

    bool set_tempo(double ratio, int transition_ms) noexcept override
    {
        // Steps of the AKAO drivers: 1/128 faster, 1/256 slower. Psf refuses the PSF songs.
        const double value = std::round((ratio - 1.0) * (ratio < 1.0 ? 256.0 : 128.0));
        return value >= -128.0 && value <= 127.0 && m_player.set_tempo(int(value), transition_ms);
    }

    double tempo() const override
    {
        const int value = m_player.get_tempo();
        return 1.0 + value / (value < 0 ? 256.0 : 128.0);
    }

private:
    Psf m_player;
    Info m_info;
    std::vector<int16_t> m_scratch;
    int64_t m_position = 0;
};

} // namespace

std::unique_ptr<Stream> open_library_stream(Format format, const std::string &path,
                                            const Config &config, std::string &error)
{
    auto stream = std::make_unique<LibraryStream>(config.reverb);
    if (!stream->open(format, path, config, error)) {
        return nullptr;
    }
    return stream;
}

bool library_set_psf_bios(const std::string &path, std::string &error)
{
    if (!Psf::initialize_psx_core(path.c_str())) {
        error = "cannot use the HEBIOS " + path;
        return false;
    }
    return true;
}

} // namespace seqstream
