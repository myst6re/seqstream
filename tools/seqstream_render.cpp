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

// Renders a song to a 16-bit WAV file with seqstream
#include "seqstream.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

void put32(FILE *f, uint32_t v)
{
    const unsigned char b[4] = { uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24) };
    fwrite(b, 1, 4, f);
}

void put16(FILE *f, uint32_t v)
{
    const unsigned char b[2] = { uint8_t(v), uint8_t(v >> 8) };
    fwrite(b, 1, 2, f);
}

void header(FILE *f, int rate, uint32_t frames)
{
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + frames * 4);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 2);
    put32(f, uint32_t(rate));
    put32(f, uint32_t(rate) * 4);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, frames * 4);
}

} // namespace

int main(int argc, char **argv)
{
    seqstream::Config config;
    std::string song, out, bank_path, gm_path, error;
    double seconds_max = 3600.0;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (a == "-noreverb") {
            config.reverb = false;
        } else if (value != nullptr && a == "-dls") {
            bank_path = value;
            ++i;
        } else if (value != nullptr && a == "-gm") {
            gm_path = value;
            ++i;
        } else if (value != nullptr && a == "-loops") {
            config.loop_count = atoi(value);
            ++i;
        } else if (value != nullptr && a == "-fade") {
            config.fade_seconds = atof(value);
            ++i;
        } else if (value != nullptr && a == "-rate") {
            config.sample_rate = atoi(value);
            ++i;
        } else if (value != nullptr && a == "-max") {
            seconds_max = atof(value);
            ++i;
        } else if (song.empty()) {
            song = a;
        } else {
            out = a;
        }
    }
    if (song.empty() || out.empty()) {
        fprintf(stderr,
                "usage: seqstream_render [-dls BANK] [-gm BANK] [-loops N] [-fade S] [-rate HZ] "
                "[-noreverb] "
                "[-max S] SONG OUT.wav\n");
        return 2;
    }

    std::shared_ptr<const seqstream::Bank> bank, gm;
    if (!bank_path.empty()) {
        bank = seqstream::Bank::open(bank_path, &error);
        if (bank == nullptr) {
            fprintf(stderr, "bank: %s\n", error.c_str());
            return 1;
        }
    }
    if (!gm_path.empty()) {
        gm = seqstream::Bank::open(gm_path, &error);
        if (gm == nullptr) {
            fprintf(stderr, "gm: %s\n", error.c_str());
            return 1;
        }
    }
    // Named and unnamed collections: the -dls bank; missing instruments: the -gm bank
    config.default_bank = bank;
    config.resolver = [&](seqstream::Format, const std::string &name) {
        return name.empty() ? gm : bank;
    };

    std::unique_ptr<seqstream::Stream> stream = seqstream::Stream::open(song, config, &error);
    if (stream == nullptr) {
        fprintf(stderr, "%s: %s\n", song.c_str(), error.c_str());
        return 1;
    }
    const seqstream::Info &info = stream->info();
    printf("rate %d, length %lld, loop %lld-%lld, total %lld\n", info.sample_rate,
           (long long)info.length, (long long)info.loop_start, (long long)info.loop_end,
           (long long)info.total_length);

    FILE *f = fopen(out.c_str(), "wb");
    if (f == nullptr) {
        fprintf(stderr, "cannot write %s\n", out.c_str());
        return 1;
    }
    header(f, info.sample_rate, 0);
    std::vector<float> buffer(4096 * 2);
    std::vector<int16_t> pcm(4096 * 2);
    uint64_t total = 0;
    for (;;) {
        const size_t n = stream->render(buffer.data(), 4096);
        for (size_t k = 0; k < n * 2; ++k) {
            pcm[k] = int16_t(std::clamp(buffer[k] * 32768.0f, -32768.0f, 32767.0f));
        }
        fwrite(pcm.data(), sizeof(int16_t), n * 2, f);
        total += n;
        if (n < 4096 || total >= seconds_max * info.sample_rate) {
            break;
        }
    }
    fseek(f, 0, SEEK_SET);
    header(f, info.sample_rate, uint32_t(total));
    fclose(f);
    printf("%llu frames, %d loops\n", (unsigned long long)total, stream->loops_done());
    return 0;
}
