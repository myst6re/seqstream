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

#include "sf2.h"

#include "riff.h"

#include <algorithm>

namespace seqstream {

namespace sf2 {

namespace {

const uint16_t SAMPLE_MONO = 1, SAMPLE_RIGHT = 2, SAMPLE_LEFT = 4, SAMPLE_LINKED = 8;
const uint16_t SAMPLE_VORBIS = 0x10, SAMPLE_ROM = 0x8000;

std::string name_of(const uint8_t *p)
{
    size_t n = 0;
    while (n < 20 && p[n]) {
        ++n;
    }
    return std::string(reinterpret_cast<const char *>(p), n);
}

// Records of a pdta chunk, without the terminal one; false when malformed
bool records(const Chunk &chunk, size_t record_size, size_t &count)
{
    if (!chunk || chunk.size % record_size != 0 || chunk.size < record_size) {
        return false;
    }
    count = chunk.size / record_size - 1;
    return true;
}

struct ZoneTables
{
    Chunk bags, generators, modulators;
    size_t bag_count = 0, generator_count = 0, modulator_count = 0;
};

void set_generator(Zone &zone, uint16_t type, int16_t amount)
{
    for (Generator &g : zone.generators) {
        if (g.type == type) {
            g.amount = amount;
            return;
        }
    }
    zone.generators.push_back({ type, amount });
}

/*
 * Zones of the bags [first, last): a first zone without target is the global one, the other ones
 * without a valid target are ignored. False when the indices are malformed.
 */
bool read_zones(const ZoneTables &t, size_t first, size_t last, uint16_t target_type,
                size_t target_count, Zone &global, std::vector<Zone> &zones)
{
    if (first > last || last > t.bag_count) {
        return false;
    }
    for (size_t b = first; b < last; ++b) {
        const uint8_t *bag = t.bags.data + b * 4;
        const size_t gen_first = rd16(bag), gen_last = rd16(bag + 4);
        const size_t mod_first = rd16(bag + 2), mod_last = rd16(bag + 6);
        if (gen_first > gen_last || gen_last > t.generator_count || mod_first > mod_last
            || mod_last > t.modulator_count) {
            return false;
        }
        Zone zone;
        bool has_target = false;
        for (size_t g = gen_first; g < gen_last && !has_target; ++g) {
            const uint8_t *gen = t.generators.data + g * 4;
            const uint16_t type = rd16(gen);
            if (type == GEN_KEY_RANGE) {
                zone.key_low = std::min<uint8_t>(gen[2], 127);
                zone.key_high = std::min<uint8_t>(gen[3], 127);
            } else if (type == GEN_VELOCITY_RANGE) {
                zone.velocity_low = std::min<uint8_t>(gen[2], 127);
                zone.velocity_high = std::min<uint8_t>(gen[3], 127);
            } else if (type == target_type) {
                zone.target = rd16(gen + 2);
                has_target = true;
            } else if (type < GEN_COUNT && type != GEN_INSTRUMENT && type != GEN_SAMPLE_ID) {
                set_generator(zone, type, rds16(gen + 2));
            }
        }
        for (size_t m = mod_first; m < mod_last; ++m) {
            const uint8_t *mod = t.modulators.data + m * 10;
            Modulator modulator;
            modulator.source = rd16(mod);
            modulator.destination = rd16(mod + 2);
            modulator.amount = rds16(mod + 4);
            modulator.amount_source = rd16(mod + 6);
            modulator.transform = rd16(mod + 8);
            // A later identical modulator replaces the first one
            auto same = std::find_if(zone.modulators.begin(), zone.modulators.end(),
                                     [&](const Modulator &o) { return o.same_as(modulator); });
            if (same != zone.modulators.end()) {
                *same = modulator;
            } else {
                zone.modulators.push_back(modulator);
            }
        }
        if (has_target) {
            if (zone.target < target_count) {
                zones.push_back(std::move(zone));
            }
        } else if (b == first) {
            global = std::move(zone);
        }
    }
    return true;
}

} // namespace

bool Font::load(const uint8_t *file, size_t size, std::string &error)
{
    const Chunk root = riff_root(file, size);
    if (!root || root.id != fourcc("sfbk")) {
        error = "not a SoundFont";
        return false;
    }
    const Chunk info = root.find(fourcc("INFO"), true);
    if (info) {
        name = info.find(fourcc("INAM")).text();
    }
    const Chunk sdta = root.find(fourcc("sdta"), true);
    const Chunk smpl = sdta ? sdta.find(fourcc("smpl")) : Chunk();
    const Chunk pdta = root.find(fourcc("pdta"), true);
    if (!smpl || !pdta) {
        error = "SoundFont without samples";
        return false;
    }
    const Chunk phdr = pdta.find(fourcc("phdr")), inst = pdta.find(fourcc("inst"));
    const Chunk shdr = pdta.find(fourcc("shdr"));
    ZoneTables pt, it;
    pt.bags = pdta.find(fourcc("pbag"));
    pt.generators = pdta.find(fourcc("pgen"));
    pt.modulators = pdta.find(fourcc("pmod"));
    it.bags = pdta.find(fourcc("ibag"));
    it.generators = pdta.find(fourcc("igen"));
    it.modulators = pdta.find(fourcc("imod"));
    size_t preset_count = 0, instrument_count = 0, sample_count = 0;
    if (!records(phdr, 38, preset_count) || !records(inst, 22, instrument_count)
        || !records(shdr, 46, sample_count) || !records(pt.bags, 4, pt.bag_count)
        || !records(pt.generators, 4, pt.generator_count)
        || !records(pt.modulators, 10, pt.modulator_count) || !records(it.bags, 4, it.bag_count)
        || !records(it.generators, 4, it.generator_count)
        || !records(it.modulators, 10, it.modulator_count)) {
        error = "malformed SoundFont: preset, instrument or sample tables";
        return false;
    }

    const size_t frames = smpl.size / 2;
    data.assign(PADDING + frames + PADDING, 0);
    for (size_t i = 0; i < frames; ++i) {
        data[PADDING + i] = rds16(smpl.data + i * 2);
    }

    samples.resize(sample_count);
    for (size_t i = 0; i < sample_count; ++i) {
        const uint8_t *h = shdr.data + i * 46;
        Sample &s = samples[i];
        s.name = name_of(h);
        s.start = rd32(h + 20);
        s.end = rd32(h + 24);
        s.loop_start = rd32(h + 28);
        s.loop_end = rd32(h + 32);
        s.rate = rd32(h + 36);
        s.pitch = h[40] <= 127 ? h[40] : 60;
        s.correction = int8_t(h[41]);
        const uint16_t type = rd16(h + 44);
        if (type & SAMPLE_VORBIS) {
            error = "compressed SoundFonts (SF3) are not supported";
            return false;
        }
        s.playable = !(type & SAMPLE_ROM)
                && (type & (SAMPLE_MONO | SAMPLE_RIGHT | SAMPLE_LEFT | SAMPLE_LINKED))
                && s.start < s.end && s.end <= frames && s.rate != 0;
    }

    instruments.resize(instrument_count);
    for (size_t i = 0; i < instrument_count; ++i) {
        const uint8_t *h = inst.data + i * 22;
        instruments[i].name = name_of(h);
        if (!read_zones(it, rd16(h + 20), rd16(h + 22 + 20), GEN_SAMPLE_ID, sample_count,
                        instruments[i].global, instruments[i].zones)) {
            error = "malformed SoundFont: instrument zones";
            return false;
        }
    }

    presets.resize(preset_count);
    for (size_t i = 0; i < preset_count; ++i) {
        const uint8_t *h = phdr.data + i * 38;
        Preset &p = presets[i];
        p.name = name_of(h);
        p.program = rd16(h + 20);
        p.bank = rd16(h + 22);
        if (!read_zones(pt, rd16(h + 24), rd16(h + 38 + 24), GEN_INSTRUMENT, instrument_count,
                        p.global, p.zones)) {
            error = "malformed SoundFont: preset zones";
            return false;
        }
        if (p.program < 128) {
            m_presets.emplace(uint32_t(p.bank) * 128 + p.program, i);
        }
    }
    return true;
}

const Preset *Font::find(unsigned bank, unsigned program) const
{
    const auto it = m_presets.find(uint32_t(bank) * 128 + program);
    return it != m_presets.end() ? &presets[it->second] : nullptr;
}

} // namespace sf2

} // namespace seqstream
