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

#include "seqstream.h"

#include "instruments.h"
#include "library_stream.h"
#include "segment.h"
#include "segment_player.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <new>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace seqstream {

namespace {

void set_error(std::string *error, const std::string &message)
{
    if (error != nullptr) {
        *error = message;
    }
}

FILE *open_file(const std::string &path)
{
#ifdef _WIN32
    wchar_t wide[MAX_PATH * 2];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, wide,
                                    MAX_PATH * 2);
    if (count > 0) {
        FILE *f = _wfopen(wide, L"rb");
        if (f != nullptr) {
            return f;
        }
    }
#endif
    return fopen(path.c_str(), "rb");
}

// Largest files accepted: an aberrant file must not exhaust the memory
const size_t BANK_SIZE_MAX = size_t(512) << 20;
const size_t SONG_SIZE_MAX = size_t(16) << 20;

bool read_file(const std::string &path, size_t size_max, std::vector<uint8_t> &data,
               std::string *error)
{
    FILE *f = open_file(path);
    if (f == nullptr) {
        set_error(error, "cannot open " + path);
        return false;
    }
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        size = ftell(f);
    }
    bool ok = size > 0 && size_t(size) <= size_max && fseek(f, 0, SEEK_SET) == 0;
    if (ok) {
        data.resize(size_t(size));
        ok = fread(data.data(), 1, data.size(), f) == data.size();
    }
    fclose(f);
    if (!ok) {
        set_error(error,
                  size > 0 && size_t(size) > size_max ? path + " is too large"
                                                      : "cannot read " + path);
        return false;
    }
    return true;
}

class DlsBank : public Bank
{
public:
    Format format() const override { return Format::Dls; }
    dls::Collection collection;
};

class Sf2Bank : public Bank
{
public:
    Format format() const override { return Format::Sf2; }
    sf2::Font font;
};

// Instruments of a DLS or SoundFont bank, empty for the other ones
Source source_of(const std::shared_ptr<const Bank> &bank)
{
    Source source;
    if (bank != nullptr && bank->format() == Format::Dls) {
        source.dls = &static_cast<const DlsBank *>(bank.get())->collection;
    } else if (bank != nullptr && bank->format() == Format::Sf2) {
        source.sf2 = &static_cast<const Sf2Bank *>(bank.get())->font;
    }
    return source;
}

class SegmentStream : public Stream
{
public:
    const Info &info() const override { return m_info; }
    size_t render(float *buffer, size_t frames) noexcept override
    {
        try {
            return m_player.render(buffer, frames);
        } catch (...) {
            return 0;
        }
    }
    bool seek(int64_t sample) noexcept override
    {
        try {
            return sample >= 0 && m_player.seek(sample);
        } catch (...) {
            return false;
        }
    }
    int64_t tell() const override { return m_player.position(); }
    int loops_done() const override { return m_player.loops_done(); }
    bool set_tempo(double ratio, int transition_ms) noexcept override
    {
        return m_player.set_tempo(ratio, transition_ms);
    }
    double tempo() const override { return m_player.tempo(); }

    bool open(Format format, std::vector<uint8_t> data, const Config &config, std::string &error)
    {
        Segment segment;
        const bool loaded = format == Format::Midi
                ? segment.load_midi(data.data(), data.size(), error)
                : segment.load(data.data(), data.size(), error);
        if (!loaded) {
            return false;
        }
        // Named collections, then the banks of the configuration (kept alive by the stream)
        std::vector<Source> references, banks;
        for (const std::string &name : segment.references) {
            std::shared_ptr<const Bank> bank =
                    config.resolver != nullptr ? config.resolver(Format::Dls, name) : nullptr;
            references.push_back(source_of(bank));
            if (references.back()) {
                m_banks.push_back(std::move(bank));
            }
        }
        for (const std::shared_ptr<const Bank> &bank : config.banks) {
            const Source source = source_of(bank);
            if (source) {
                banks.push_back(source);
                m_banks.push_back(bank);
            }
        }
        if (m_banks.empty() && !segment.bands.empty()) {
            error = "no instrument bank for the segment";
            return false;
        }

        PlayerConfig pc;
        pc.sample_rate = config.sample_rate > 0 ? config.sample_rate : 44100;
        pc.loop_count = config.loop_count;
        pc.fade_seconds = config.fade_seconds;
        pc.reverb = config.reverb;
        if (!m_player.open(std::move(segment), references, banks, pc, error)) {
            return false;
        }
        m_info.format = format;
        m_info.sample_rate = m_player.sample_rate();
        m_info.channels = 2;
        m_info.length = m_player.length();
        m_info.loop_start = m_player.loop_start();
        m_info.loop_end = m_player.loop_end();
        m_info.total_length = m_player.total_length();
        return true;
    }

private:
    std::vector<std::shared_ptr<const Bank>> m_banks; // kept alive while playing
    SegmentPlayer m_player;
    Info m_info;
};

} // namespace

Format probe(const void *header, size_t size)
{
    const uint8_t *p = static_cast<const uint8_t *>(header);
    if (p == nullptr || size < 4) {
        return Format::Unknown;
    }
    if (!memcmp(p, "MThd", 4)) {
        return Format::Midi;
    }
    if (!memcmp(p, "AKM", 4)) {
        return Format::Akao;
    }
    if (!memcmp(p, "AKI", 4)) {
        return Format::AkaoInstruments;
    }
    if (!memcmp(p, "PSF\x01", 4) || !memcmp(p, "PSF\x02", 4)) {
        return Format::Psf;
    }
    if (size >= 12 && !memcmp(p, "RIFF", 4)) {
        if (!memcmp(p + 8, "DMSG", 4)) {
            return Format::DmusSegment;
        }
        if (!memcmp(p + 8, "DLS ", 4)) {
            return Format::Dls;
        }
        if (!memcmp(p + 8, "sfbk", 4)) {
            return Format::Sf2;
        }
    }
    return Format::Unknown;
}

std::shared_ptr<const Bank> Bank::open(std::vector<uint8_t> data, std::string *error)
{
    try {
        if (data.size() > BANK_SIZE_MAX) {
            set_error(error, "bank too large");
            return nullptr;
        }
        const Format format = probe(data.data(), data.size());
        std::string message;
        if (format == Format::Dls) {
            auto bank = std::make_shared<DlsBank>();
            if (!bank->collection.load(data.data(), data.size(), message)) {
                set_error(error, message);
                return nullptr;
            }
            return bank;
        }
        if (format == Format::Sf2) {
            auto bank = std::make_shared<Sf2Bank>();
            if (!bank->font.load(data.data(), data.size(), message)) {
                set_error(error, message);
                return nullptr;
            }
            return bank;
        }
        set_error(error, "only DLS and SoundFont banks are supported");
        return nullptr;
    } catch (const std::bad_alloc &) {
        set_error(error, "out of memory");
        return nullptr;
    } catch (const std::exception &e) {
        set_error(error, e.what());
        return nullptr;
    }
}

std::shared_ptr<const Bank> Bank::open(const std::string &path, std::string *error)
{
    std::vector<uint8_t> data;
    if (!read_file(path, BANK_SIZE_MAX, data, error)) {
        return nullptr;
    }
    return open(std::move(data), error);
}

std::shared_ptr<const Bank> Bank::open_system_gm(std::string *error)
{
#ifdef _WIN32
    char path[MAX_PATH * 2] = {};
    HKEY key;
    LSTATUS statusOpen = RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\DirectMusic", 0,
                                       KEY_READ, &key);
    if (statusOpen == ERROR_SUCCESS) {
        char value[MAX_PATH * 2];
        DWORD size = sizeof(value), type = 0;
        LSTATUS statusQuery = RegQueryValueExA(key, "GMFilePath", nullptr, &type,
                                               reinterpret_cast<BYTE *>(value), &size);
        if (statusQuery == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
            value[sizeof(value) - 1] = '\0';
            ExpandEnvironmentStringsA(value, path, sizeof(path));
        }
        RegCloseKey(key);
    }
    if (path[0] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        return open(std::string(path), error);
    }
    const UINT n = GetSystemDirectoryA(path, MAX_PATH);
    if (n && n < MAX_PATH) {
        return open(std::string(path) + "\\drivers\\GM.DLS", error);
    }
    set_error(error, "GM.DLS not found");
    return nullptr;
#else
    set_error(error, "GM.DLS is only searched on Windows");
    return nullptr;
#endif
}

std::unique_ptr<Stream> Stream::open(std::vector<uint8_t> data, const Config &config,
                                     std::string *error)
{
    try {
        if (data.size() > SONG_SIZE_MAX) {
            set_error(error, "song too large");
            return nullptr;
        }
        const Format format = probe(data.data(), data.size());
        if (format == Format::Akao || format == Format::Psf) {
            set_error(error, "AKAO and PSF songs open from their path");
            return nullptr;
        }
        if (format != Format::DmusSegment && format != Format::Midi) {
            set_error(error, "not a song");
            return nullptr;
        }
        auto stream = std::make_unique<SegmentStream>();
        std::string message;
        if (!stream->open(format, std::move(data), config, message)) {
            set_error(error, message);
            return nullptr;
        }
        return stream;
    } catch (const std::bad_alloc &) {
        set_error(error, "out of memory");
        return nullptr;
    } catch (const std::exception &e) {
        set_error(error, e.what());
        return nullptr;
    }
}

std::unique_ptr<Stream> Stream::open(const std::string &path, const Config &config,
                                     std::string *error)
{
    try {
        uint8_t header[16] = {};
        size_t size = 0;
        FILE *f = open_file(path);
        if (f != nullptr) {
            size = fread(header, 1, sizeof(header), f);
            fclose(f);
        }
        const Format format = probe(header, size);
        if (format == Format::Akao || format == Format::Psf) {
            std::string message;
            std::unique_ptr<Stream> stream = open_library_stream(format, path, config, message);
            if (stream == nullptr) {
                set_error(error, message);
            }
            return stream;
        }
    } catch (const std::bad_alloc &) {
        set_error(error, "out of memory");
        return nullptr;
    }
    std::vector<uint8_t> data;
    if (!read_file(path, SONG_SIZE_MAX, data, error)) {
        return nullptr;
    }
    return open(std::move(data), config, error);
}

bool set_psf_bios(const std::string &path, std::string *error)
{
    std::string message;
    if (!library_set_psf_bios(path, message)) {
        set_error(error, message);
        return false;
    }
    return true;
}

} // namespace seqstream
