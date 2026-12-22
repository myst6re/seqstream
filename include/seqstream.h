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

/*
 * seqstream: renders game music that is not stored as PCM (Standard MIDI files,
 * DirectMusic segments, AKAO sequences, PSF) to PCM.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace seqstream {

enum class Format {
    Unknown,
    // Songs
    Midi, // Standard MIDI file, type 0 or 1
    DmusSegment, // DirectMusic .sgt
    Akao, // .akaom
    Psf, // .psf, .minipsf, and .psflib as a bank
    // Banks
    Dls,
    Sf2,
    AkaoInstruments // .akaoi
};

// Format of a file from its first bytes (16 are enough)
Format probe(const void *header, size_t size);

/*
 * What a song needs besides itself: instruments (DLS, SoundFont 2), akaoi, psflib.
 * Read-only once loaded: shared by several streams and threads.
 * SoundFonts: bank 128 holds the drum kits; compressed ones (SF3) are refused, ROM samples
 * (EMU and AWE synths) are skipped.
 */
class Bank
{
public:
    virtual ~Bank() = default;
    virtual Format format() const = 0;

    static std::shared_ptr<const Bank> open(const std::string &path, std::string *error = nullptr);
    static std::shared_ptr<const Bank> open(std::vector<uint8_t> data,
                                            std::string *error = nullptr);
    // gm.dls of the Windows installation (registry, then the drivers folder); null elsewhere
    static std::shared_ptr<const Bank> open_system_gm(std::string *error = nullptr);
};

// Called when a song refers to a bank by name: the DLS collection of a segment
using BankResolver =
        std::function<std::shared_ptr<const Bank>(Format format, const std::string &name)>;

struct Config
{
    /* 0: native rate (44100), else resampled; AKAO and PSF: native only (44100, PSF2 48000) */
    int sample_rate = 0;
    /* Banks in priority order (DLS or SoundFont), for the instruments without a reference and
       those missing from their collection: the first bank that has an instrument plays it. The
       Microsoft synth of FF8 plays FF8.dls, then gm.dls */
    std::vector<std::shared_ptr<const Bank>> banks;
    BankResolver resolver;
    /* Plays of the loop before the fade out, 0: no loop, -1: forever. AKAO and PSF: the length
       of their tags, -1: forever */
    int loop_count = 2;
    // Fade out after the last loop, 0: plays on to the end instead; AKAO and PSF: without fade tag
    double fade_seconds = 10.0;
    /* Reverb of the Microsoft synth: FF8 has it (DirectMusic), FF7 does not (MIDI through
       winmm). AKAO and PSF: reverb of the SPU */
    bool reverb = true;
};

// Lengths and loop points at the tempo of the song: set_tempo() does not change them
struct Info
{
    Format format = Format::Unknown;
    int sample_rate = 0;
    int channels = 2;
    int64_t length = 0; // samples to the end of the song, -1 if unknown (PSF: from its tags)
    int64_t loop_start = -1; // samples, -1 without loop (PSF: none)
    int64_t loop_end = -1;
    /* With loop_count and fade, -1 if infinite. An end without fade is followed by the release
       of the last notes, until silence (10 s at most) */
    int64_t total_length = -1;
};

/* PS1 BIOS image of Highly Experimental (hebios.bin), needed before opening PSF files, shared
   by every stream. False when built without OpenPSF */
bool set_psf_bios(const std::string &path, std::string *error = nullptr);

// A song being played; not thread-safe, calls on one stream are serialized by the caller
class Stream
{
public:
    virtual ~Stream() = default;

    /* Null on failure, with the reason in error. AKAO and PSF songs open from their path only:
       OpenPSF reads their instruments and libraries next to them */
    static std::unique_ptr<Stream> open(const std::string &path, const Config &config,
                                        std::string *error = nullptr);
    static std::unique_ptr<Stream> open(std::vector<uint8_t> data, const Config &config,
                                        std::string *error = nullptr);

    virtual const Info &info() const = 0;
    // Interleaved float frames; returns the count written, less than frames once the end is reached
    virtual size_t render(float *buffer, size_t frames) noexcept = 0;
    // Fast-forwards from the start when going backwards: cost grows with the position
    virtual bool seek(int64_t sample) noexcept = 0;
    virtual int64_t tell() const = 0;
    virtual int loops_done() const = 0;

    /*
     * Speed of the song, the pitch does not change: 1 normal, 2 twice as fast. Reached over
     * transition_ms (0: at once), kept when seek() goes back to the start. From 1/128 to 8; AKAO:
     * from 0.5 to 1.99, rounded to the steps of the driver. False out of range and for PSF songs.
     */
    virtual bool set_tempo(double ratio, int transition_ms = 0) noexcept = 0;
    // Current value: moves during a transition, and with render() for AKAO
    virtual double tempo() const = 0;
};

} // namespace seqstream
