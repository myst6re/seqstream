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

#include "synth.h"

#include <fluidsynth.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace seqstream {

namespace {

const int CHANNELS = 16;
/* The Microsoft synth plays about 5 dB louder and clips some FF8 songs: 0.45 keeps them all
   under full scale */
const double GAIN = 0.45;
const char SFONT_NAME[] = "seqstream";
/* CC10 to FluidSynth pan (0.1 %, sin/cos law), for the pan law of the Microsoft synth: power
   gains of p / 127 on the right and (127 - p) / 127 on the left, -25 dB for 0 */
const float PAN[128] = {
    -464.2f, -443.4f, -419.8f, -401.7f, -386.3f, -372.7f, -360.4f, -349.0f, -338.3f, -328.3f,
    -318.7f, -309.6f, -300.9f, -292.5f, -284.3f, -276.4f, -268.8f, -261.3f, -254.0f, -246.9f,
    -240.0f, -233.1f, -226.4f, -219.9f, -213.4f, -207.1f, -200.8f, -194.6f, -188.5f, -182.5f,
    -176.6f, -170.7f, -164.9f, -159.1f, -153.4f, -147.8f, -142.2f, -136.7f, -131.2f, -125.7f,
    -120.3f, -114.9f, -109.6f, -104.2f, -99.0f,  -93.7f,  -88.5f,  -83.3f,  -78.1f,  -72.9f,
    -67.8f,  -62.6f,  -57.5f,  -52.4f,  -47.3f,  -42.3f,  -37.2f,  -32.2f,  -27.1f,  -22.1f,
    -17.1f,  -12.0f,  -7.0f,   -2.0f,   3.0f,    8.0f,    13.0f,   18.1f,   23.1f,   28.1f,
    33.2f,   38.2f,   43.3f,   48.3f,   53.4f,   58.5f,   63.6f,   68.8f,   73.9f,   79.1f,
    84.3f,   89.5f,   94.7f,   100.0f,  105.2f,  110.6f,  115.9f,  121.3f,  126.7f,  132.2f,
    137.7f,  143.2f,  148.8f,  154.4f,  160.1f,  165.9f,  171.7f,  177.6f,  183.5f,  189.5f,
    195.6f,  201.8f,  208.1f,  214.4f,  220.9f,  227.4f,  234.1f,  241.0f,  247.9f,  255.0f,
    262.3f,  269.8f,  277.4f,  285.3f,  293.5f,  301.9f,  310.6f,  319.7f,  329.3f,  339.3f,
    350.0f,  361.4f,  373.7f,  387.3f,  402.7f,  420.8f,  444.4f,  465.2f,
};

// DLS units: times in absolute timecents, levels in 0.1 %, all scaled by 65536
double timecents(int32_t scale)
{
    if (scale == INT32_MIN) {
        return -12000.0;
    }
    return std::max(scale / 65536.0, -12000.0);
}

double units(int32_t scale)
{
    return scale / 65536.0;
}

void set_offset(fluid_voice_t *voice, int fine_gen, int coarse_gen, long offset)
{
    fluid_voice_gen_set(voice, coarse_gen, float(offset / 32768));
    fluid_voice_gen_set(voice, fine_gen, float(offset % 32768));
}

// mod: scratch modulator of the synth, copied into the voice by FluidSynth
void add_mod(fluid_voice_t *voice, fluid_mod_t *mod, int source, int flags, int destination,
             double amount)
{
    fluid_mod_set_source1(mod, source, flags);
    fluid_mod_set_source2(mod, FLUID_MOD_NONE, 0);
    fluid_mod_set_dest(mod, destination);
    fluid_mod_set_amount(mod, amount);
    fluid_voice_add_mod(voice, mod, FLUID_VOICE_ADD);
}

void remove_default_mod(fluid_synth_t *synth, int src1, int flags1, int src2, int flags2, int dest)
{
    fluid_mod_t *mod = new_fluid_mod();
    fluid_mod_set_source1(mod, src1, flags1);
    fluid_mod_set_source2(mod, src2, flags2);
    fluid_mod_set_dest(mod, dest);
    fluid_mod_set_amount(mod, 0.0);
    fluid_synth_remove_default_mod(synth, mod);
    delete_fluid_mod(mod);
}

void apply_articulation(fluid_voice_t *voice, fluid_mod_t *mod,
                        const std::vector<dls::Connection> &art)
{
    // DLS defaults that differ from the SoundFont ones: LFO at 5 Hz
    fluid_voice_gen_set(voice, GEN_MODLFOFREQ, float(1200.0 * std::log2(5.0 / 8.176)));
    double decay_offset = 0.0;
    for (const dls::Connection &c : art) {
        const double v = units(c.scale);
        if (c.source == dls::SRC_NONE && c.control == dls::SRC_NONE) {
            switch (c.destination) {
            case dls::DST_PAN:
                fluid_voice_gen_set(voice, GEN_PAN, float(v));
                break;
            case dls::DST_LFO_FREQUENCY:
                fluid_voice_gen_set(voice, GEN_MODLFOFREQ, float(v));
                break;
            case dls::DST_LFO_STARTDELAY:
                fluid_voice_gen_set(voice, GEN_MODLFODELAY, float(timecents(c.scale)));
                break;
            case dls::DST_EG1_ATTACKTIME:
                fluid_voice_gen_set(voice, GEN_VOLENVATTACK, float(timecents(c.scale)));
                break;
            case dls::DST_EG1_DECAYTIME:
                fluid_voice_gen_set(voice, GEN_VOLENVDECAY, float(timecents(c.scale)));
                break;
            case dls::DST_EG1_RELEASETIME:
                fluid_voice_gen_set(voice, GEN_VOLENVRELEASE, float(timecents(c.scale)));
                break;
            case dls::DST_EG1_SUSTAINLEVEL:
                /* 0.1 % of a 96 dB range, in centibels of attenuation */
                fluid_voice_gen_set(voice, GEN_VOLENVSUSTAIN,
                                    float(std::clamp(1000.0 - v, 0.0, 1000.0) * 0.96));
                break;
            case dls::DST_EG2_ATTACKTIME:
                fluid_voice_gen_set(voice, GEN_MODENVATTACK, float(timecents(c.scale)));
                break;
            case dls::DST_EG2_DECAYTIME:
                fluid_voice_gen_set(voice, GEN_MODENVDECAY, float(timecents(c.scale)));
                break;
            case dls::DST_EG2_RELEASETIME:
                fluid_voice_gen_set(voice, GEN_MODENVRELEASE, float(timecents(c.scale)));
                break;
            case dls::DST_EG2_SUSTAINLEVEL:
                fluid_voice_gen_set(voice, GEN_MODENVSUSTAIN,
                                    float(std::clamp(1000.0 - v, 0.0, 1000.0)));
                break;
            default:
                break;
            }
        } else if (c.source == dls::SRC_LFO && c.destination == dls::DST_PITCH) {
            if (c.control == dls::SRC_CC1) {
                add_mod(voice, mod, 1,
                        FLUID_MOD_CC | FLUID_MOD_UNIPOLAR | FLUID_MOD_LINEAR | FLUID_MOD_POSITIVE,
                        GEN_MODLFOTOPITCH, v);
            } else if (c.control == dls::SRC_NONE) {
                fluid_voice_gen_set(voice, GEN_MODLFOTOPITCH, float(v));
            }
        } else if (c.source == dls::SRC_LFO && c.destination == dls::DST_ATTENUATION
                   && c.control == dls::SRC_NONE) {
            fluid_voice_gen_set(voice, GEN_MODLFOTOVOL, float(-v));
        } else if (c.source == dls::SRC_EG2 && c.destination == dls::DST_PITCH
                   && c.control == dls::SRC_NONE) {
            fluid_voice_gen_set(voice, GEN_MODENVTOPITCH, float(v));
        } else if (c.source == dls::SRC_KEYONVELOCITY && c.destination == dls::DST_EG1_ATTACKTIME) {
            add_mod(voice, mod, FLUID_MOD_VELOCITY,
                    FLUID_MOD_GC | FLUID_MOD_UNIPOLAR | FLUID_MOD_LINEAR | FLUID_MOD_POSITIVE,
                    GEN_VOLENVATTACK, v);
        } else if (c.source == dls::SRC_KEYNUMBER && c.destination == dls::DST_EG1_DECAYTIME) {
            /* DLS scales by key / 128, SoundFont by (60 - key) */
            fluid_voice_gen_set(voice, GEN_KEYTOVOLENVDECAY, float(-v / 128.0));
            decay_offset += v * 60.0 / 128.0;
        }
    }
    if (decay_offset != 0.0) {
        for (const dls::Connection &c : art) {
            if (c.source == dls::SRC_NONE && c.destination == dls::DST_EG1_DECAYTIME) {
                fluid_voice_gen_set(voice, GEN_VOLENVDECAY,
                                    float(timecents(c.scale) + decay_offset));
                return;
            }
        }
        fluid_voice_gen_set(voice, GEN_VOLENVDECAY, float(-12000.0 + decay_offset));
    }
}

/* Value of a SoundFont generator for FluidSynth: it plays the attenuation of the files at 0.4,
   as the EMU synths */
float sf2_gen_value(const sf2::Generator &g)
{
    return g.type == GEN_ATTENUATION ? g.amount * 0.4f : float(g.amount);
}

// SoundFont 2.04, 8.5: generators that a preset zone does not change
bool preset_additive(uint16_t type)
{
    switch (type) {
    case GEN_STARTADDROFS:
    case GEN_ENDADDROFS:
    case GEN_STARTLOOPADDROFS:
    case GEN_ENDLOOPADDROFS:
    case GEN_STARTADDRCOARSEOFS:
    case GEN_ENDADDRCOARSEOFS:
    case GEN_STARTLOOPADDRCOARSEOFS:
    case GEN_KEYNUM:
    case GEN_VELOCITY:
    case GEN_ENDLOOPADDRCOARSEOFS:
    case GEN_SAMPLEMODE:
    case GEN_EXCLUSIVECLASS:
    case GEN_OVERRIDEROOTKEY:
        return false;
    default:
        return type < sf2::GEN_COUNT;
    }
}

// Source operator of a file (SoundFont 2.04, 8.2) to FluidSynth flags, false if unsupported
bool source_flags(uint16_t source, int &index, int &flags)
{
    const unsigned type = source >> 10;
    if (type > 3) {
        return false;
    }
    index = source & 0x7f;
    flags = (source & 0x80 ? FLUID_MOD_CC : FLUID_MOD_GC)
            | (source & 0x100 ? FLUID_MOD_NEGATIVE : FLUID_MOD_POSITIVE)
            | (source & 0x200 ? FLUID_MOD_BIPOLAR : FLUID_MOD_UNIPOLAR) | int(type << 2);
    // Linked modulators are not supported
    return !(!(source & 0x80) && index == 127);
}

// FluidSynth checks the sources (invalid CC numbers among them) and ignores the bad ones
void add_sf2_mod(fluid_voice_t *voice, fluid_mod_t *mod, const sf2::Modulator &m, int mode)
{
    int index1 = 0, flags1 = 0, index2 = 0, flags2 = 0;
    if (m.transform != 0 || m.destination >= sf2::GEN_COUNT
        || !source_flags(m.source, index1, flags1)
        || !source_flags(m.amount_source, index2, flags2)) {
        return;
    }
    fluid_mod_set_source1(mod, index1, flags1);
    fluid_mod_set_source2(mod, index2, flags2);
    fluid_mod_set_dest(mod, m.destination);
    fluid_mod_set_amount(mod, m.amount);
    fluid_voice_add_mod(voice, mod, mode);
}

} // namespace

Synth::~Synth()
{
    if (m_synth != nullptr) {
        delete_fluid_synth(m_synth);
    }
    if (m_mod != nullptr) {
        delete_fluid_mod(m_mod);
    }
    if (m_settings != nullptr) {
        delete_fluid_settings(m_settings);
    }
}

bool Synth::open(int sample_rate, bool reverb, std::string &error)
{
    m_settings = new_fluid_settings();
    if (m_settings == nullptr) {
        error = "FluidSynth settings";
        return false;
    }
    fluid_settings_setnum(m_settings, "synth.sample-rate", sample_rate);
    fluid_settings_setint(m_settings, "synth.midi-channels", CHANNELS);
    // The reverb of the Microsoft synth instead, on the whole mix (CC91 ignored)
    fluid_settings_setint(m_settings, "synth.reverb.active", 0);
    fluid_settings_setint(m_settings, "synth.chorus.active", 0);
    fluid_settings_setnum(m_settings, "synth.gain", GAIN);
    m_synth = new_fluid_synth(m_settings);
    m_mod = new_fluid_mod();
    if (m_synth == nullptr || m_mod == nullptr) {
        error = "FluidSynth synth";
        return false;
    }
    // SoundFont defaults that DLS does not have: vibrato on the mod wheel, velocity to filter
    remove_default_mod(m_synth, 1,
                       FLUID_MOD_CC | FLUID_MOD_UNIPOLAR | FLUID_MOD_LINEAR | FLUID_MOD_POSITIVE,
                       FLUID_MOD_NONE, 0, GEN_VIBLFOTOPITCH);
    // Pan law of the Microsoft synth instead, see control()
    remove_default_mod(m_synth, 10,
                       FLUID_MOD_CC | FLUID_MOD_BIPOLAR | FLUID_MOD_LINEAR | FLUID_MOD_POSITIVE,
                       FLUID_MOD_NONE, 0, GEN_PAN);
    remove_default_mod(m_synth, FLUID_MOD_VELOCITY,
                       FLUID_MOD_GC | FLUID_MOD_LINEAR | FLUID_MOD_UNIPOLAR | FLUID_MOD_NEGATIVE,
                       FLUID_MOD_VELOCITY,
                       FLUID_MOD_GC | FLUID_MOD_SWITCH | FLUID_MOD_UNIPOLAR | FLUID_MOD_POSITIVE,
                       GEN_FILTERFC);
    for (int c = 0; c < CHANNELS; ++c) {
        fluid_synth_set_channel_type(m_synth, c, CHANNEL_TYPE_MELODIC);
    }
    // The Microsoft synth interpolates linearly
    fluid_synth_set_interp_method(m_synth, -1, FLUID_INTERP_LINEAR);

    fluid_sfloader_t *loader = new_fluid_sfloader(
            [](fluid_sfloader_t *l, const char *name) -> fluid_sfont_t * {
                return load_sfont(fluid_sfloader_get_data(l), name);
            },
            delete_fluid_sfloader);
    fluid_sfloader_set_data(loader, this);
    fluid_synth_add_sfloader(m_synth, loader);
    m_sfont_id = fluid_synth_sfload(m_synth, SFONT_NAME, 0);
    if (m_sfont_id < 0) {
        error = "FluidSynth instrument loader";
        return false;
    }
    m_silent.assign(CHANNELS, true);
    m_reverb_on = reverb;
    if (reverb) {
        m_reverb.open(sample_rate);
    }
    return true;
}

fluid_sfont_t *Synth::load_sfont(void *loader, const char *name)
{
    Synth *self = static_cast<Synth *>(loader);
    if (name == nullptr || std::strcmp(name, SFONT_NAME) != 0 || self->m_sfont != nullptr) {
        return nullptr;
    }
    fluid_sfont_t *sfont =
            new_fluid_sfont([](fluid_sfont_t *) -> const char * { return SFONT_NAME; }, get_preset,
                            nullptr, nullptr, free_sfont);
    if (sfont == nullptr) {
        return nullptr;
    }
    fluid_sfont_set_data(sfont, self);
    self->m_sfont = sfont;
    return sfont;
}

fluid_preset_t *Synth::get_preset(fluid_sfont_t *sfont, int bank, int number)
{
    Synth *self = static_cast<Synth *>(fluid_sfont_get_data(sfont));
    const size_t index = size_t(bank) * 128 + size_t(number);
    if (bank < 0 || number < 0 || index >= self->m_slots.size()) {
        return nullptr;
    }
    Slot &slot = self->m_slots[index];
    if (slot.preset == nullptr) {
        slot.preset = new_fluid_preset(
                sfont, [](fluid_preset_t *) -> const char * { return "dls"; },
                [](fluid_preset_t *) { return 0; }, [](fluid_preset_t *) { return 0; },
                preset_note_on, [](fluid_preset_t *) {});
        fluid_preset_set_data(slot.preset, &slot);
    }
    return slot.preset;
}

int Synth::free_sfont(fluid_sfont_t *sfont)
{
    Synth *self = static_cast<Synth *>(fluid_sfont_get_data(sfont));
    for (Slot &slot : self->m_slots) {
        if (slot.preset != nullptr) {
            delete_fluid_preset(slot.preset);
        }
        slot.preset = nullptr;
    }
    for (auto &s : self->m_samples) {
        delete_fluid_sample(s.second);
    }
    self->m_samples.clear();
    for (auto &s : self->m_sf2_samples) {
        delete_fluid_sample(s.second);
    }
    self->m_sf2_samples.clear();
    delete_fluid_sfont(sfont);
    self->m_sfont = nullptr;
    return 0;
}

int Synth::preset_note_on(fluid_preset_t *preset, fluid_synth_t *, int channel, int key,
                          int velocity)
{
    // Called by FluidSynth: no exception may go through its C code
    try {
        const Slot &slot = *static_cast<const Slot *>(fluid_preset_get_data(preset));
        if (slot.patch.sf2 != nullptr) {
            slot.owner->start_voices(*slot.patch.source.sf2, *slot.patch.sf2, channel, key,
                                     velocity);
            return FLUID_OK;
        }
        const bool velocity_ranges = slot.patch.source.dls->velocity_ranges;
        for (const dls::Region &r : slot.patch.dls->regions) {
            if (key < r.key_low || key > r.key_high) {
                continue;
            }
            if (velocity_ranges && (velocity < r.velocity_low || velocity > r.velocity_high)) {
                continue;
            }
            slot.owner->start_voice(slot, r, channel, key, velocity);
        }
        return FLUID_OK;
    } catch (...) {
        return FLUID_FAILED;
    }
}

fluid_sample_t *Synth::sample(const dls::Collection *collection, uint32_t wave)
{
    const auto key = std::make_pair(collection, wave);
    const auto it = m_samples.find(key);
    if (it != m_samples.end()) {
        return it->second;
    }
    const dls::Wave &w = collection->waves[wave];
    fluid_sample_t *s = new_fluid_sample();
    // The padded data of the bank is shared, not copied
    short *data = const_cast<short *>(w.frames_begin());
    if (fluid_sample_set_sound_data(s, data, nullptr, w.frames, w.rate, 0) != FLUID_OK
        && fluid_sample_set_sound_data(s, data, nullptr, w.frames, w.rate, 1) != FLUID_OK) {
        delete_fluid_sample(s);
        s = nullptr;
    }
    if (s != nullptr) {
        fluid_sample_set_loop(s, 0, w.frames);
        fluid_sample_set_pitch(s, 60, 0);
    }
    m_samples[key] = s;
    return s;
}

void Synth::start_voice(const Slot &slot, const dls::Region &region, int channel, int key,
                        int velocity)
{
    const dls::Collection *collection = slot.patch.source.dls;
    const dls::Wave &wave = collection->waves[region.wave];
    fluid_sample_t *s = sample(collection, region.wave);
    if (s == nullptr || !wave.frames) {
        return;
    }
    fluid_voice_t *voice = fluid_synth_alloc_voice(m_synth, s, channel, key, velocity);
    if (voice == nullptr) {
        return;
    }
    const dls::WaveSample &ws = region.sample.present ? region.sample : wave.sample;
    fluid_voice_gen_set(voice, GEN_OVERRIDEROOTKEY, ws.unity_note);
    fluid_voice_gen_set(voice, GEN_FINETUNE, ws.fine_tune);
    // A gain despite its name in dls1.h (lAttenuation): negative values lower the level
    fluid_voice_gen_set(voice, GEN_ATTENUATION, float(std::max(-ws.gain / 65536.0, 0.0)));
    fluid_voice_gen_set(voice, GEN_EXCLUSIVECLASS, region.key_group);
    const uint64_t loop_end = uint64_t(ws.loop_start) + ws.loop_length;
    if (ws.loop && ws.loop_length != 0 && loop_end <= wave.frames) {
        fluid_voice_gen_set(voice, GEN_SAMPLEMODE, 1);
        set_offset(voice, GEN_STARTLOOPADDROFS, GEN_STARTLOOPADDRCOARSEOFS, long(ws.loop_start));
        set_offset(voice, GEN_ENDLOOPADDROFS, GEN_ENDLOOPADDRCOARSEOFS,
                   long(loop_end) - long(wave.frames));
    } else {
        fluid_voice_gen_set(voice, GEN_SAMPLEMODE, 0);
    }
    static const std::vector<dls::Connection> none;
    const dls::Instrument &ins = *slot.patch.dls;
    apply_articulation(voice, m_mod,
                       region.has_articulation        ? region.articulation
                               : ins.has_articulation ? ins.articulation
                                                      : none);
    fluid_synth_start_voice(m_synth, voice);
}

fluid_sample_t *Synth::sample(const sf2::Font *font, uint32_t index)
{
    const auto key = std::make_pair(font, index);
    const auto it = m_sf2_samples.find(key);
    if (it != m_sf2_samples.end()) {
        return it->second;
    }
    const sf2::Sample &h = font->samples[index];
    fluid_sample_t *s = new_fluid_sample();
    const unsigned int frames = h.end - h.start;
    // The data of the font, padded with silence at both ends, is shared, not copied
    short *data = const_cast<short *>(font->data.data() + sf2::PADDING + h.start);
    if (fluid_sample_set_sound_data(s, data, nullptr, frames, h.rate, 0) != FLUID_OK
        && fluid_sample_set_sound_data(s, data, nullptr, frames, h.rate, 1) != FLUID_OK) {
        delete_fluid_sample(s);
        s = nullptr;
    }
    if (s != nullptr) {
        // An invalid loop of the file: the whole sample
        if (h.loop_start >= h.start && h.loop_start < h.loop_end && h.loop_end <= h.end) {
            fluid_sample_set_loop(s, h.loop_start - h.start, h.loop_end - h.start);
        } else {
            fluid_sample_set_loop(s, 0, frames);
        }
        fluid_sample_set_pitch(s, h.pitch, h.correction);
        // Level of the loop, as the SoundFont loader: voices stop below the noise floor
        fluid_voice_optimize_sample(s);
    }
    m_sf2_samples[key] = s;
    return s;
}

void Synth::start_voices(const sf2::Font &font, const sf2::Preset &preset, int channel, int key,
                         int velocity)
{
    for (const sf2::Zone &pz : preset.zones) {
        if (!pz.covers(key, velocity)) {
            continue;
        }
        const sf2::Instrument &instrument = font.instruments[pz.target];
        for (const sf2::Zone &iz : instrument.zones) {
            if (!iz.covers(key, velocity) || !font.samples[iz.target].playable) {
                continue;
            }
            fluid_sample_t *s = sample(&font, iz.target);
            if (s == nullptr) {
                continue;
            }
            fluid_voice_t *voice = fluid_synth_alloc_voice(m_synth, s, channel, key, velocity);
            if (voice == nullptr) {
                return;
            }
            // Instrument level: absolute values, the zone over the global zone
            for (const sf2::Generator &g : instrument.global.generators) {
                fluid_voice_gen_set(voice, g.type, sf2_gen_value(g));
            }
            for (const sf2::Generator &g : iz.generators) {
                fluid_voice_gen_set(voice, g.type, sf2_gen_value(g));
            }
            /* The SoundFont defaults that the synth leaves out for DLS (see open()), then the
               instrument modulators over them, then the preset ones added */
            fluid_mod_set_source1(m_mod, 1,
                                  FLUID_MOD_CC | FLUID_MOD_UNIPOLAR | FLUID_MOD_LINEAR
                                          | FLUID_MOD_POSITIVE);
            fluid_mod_set_source2(m_mod, FLUID_MOD_NONE, 0);
            fluid_mod_set_dest(m_mod, GEN_VIBLFOTOPITCH);
            fluid_mod_set_amount(m_mod, 50.0);
            fluid_voice_add_mod(voice, m_mod, FLUID_VOICE_DEFAULT);
            fluid_mod_set_source1(m_mod, FLUID_MOD_VELOCITY,
                                  FLUID_MOD_GC | FLUID_MOD_LINEAR | FLUID_MOD_UNIPOLAR
                                          | FLUID_MOD_NEGATIVE);
            fluid_mod_set_source2(m_mod, FLUID_MOD_VELOCITY,
                                  FLUID_MOD_GC | FLUID_MOD_SWITCH | FLUID_MOD_UNIPOLAR
                                          | FLUID_MOD_POSITIVE);
            fluid_mod_set_dest(m_mod, GEN_FILTERFC);
            fluid_mod_set_amount(m_mod, -2400.0);
            fluid_voice_add_mod(voice, m_mod, FLUID_VOICE_DEFAULT);
            for (const sf2::Modulator &m : instrument.global.modulators) {
                add_sf2_mod(voice, m_mod, m, FLUID_VOICE_OVERWRITE);
            }
            for (const sf2::Modulator &m : iz.modulators) {
                add_sf2_mod(voice, m_mod, m, FLUID_VOICE_OVERWRITE);
            }
            for (const sf2::Modulator &m : pz.modulators) {
                add_sf2_mod(voice, m_mod, m, FLUID_VOICE_ADD);
            }
            for (const sf2::Modulator &m : preset.global.modulators) {
                const bool overridden =
                        std::any_of(pz.modulators.begin(), pz.modulators.end(),
                                    [&](const sf2::Modulator &o) { return o.same_as(m); });
                if (!overridden) {
                    add_sf2_mod(voice, m_mod, m, FLUID_VOICE_ADD);
                }
            }
            // Preset level: added to the instrument values, the zone over the global zone
            for (const sf2::Generator &g : pz.generators) {
                if (preset_additive(g.type)) {
                    fluid_voice_gen_incr(voice, g.type, sf2_gen_value(g));
                }
            }
            for (const sf2::Generator &g : preset.global.generators) {
                const bool overridden =
                        std::any_of(pz.generators.begin(), pz.generators.end(),
                                    [&](const sf2::Generator &o) { return o.type == g.type; });
                if (!overridden && preset_additive(g.type)) {
                    fluid_voice_gen_incr(voice, g.type, sf2_gen_value(g));
                }
            }
            fluid_synth_start_voice(m_synth, voice);
        }
    }
}

int Synth::add_instrument(const Patch &patch)
{
    for (size_t i = 0; i < m_slots.size(); ++i) {
        if (m_slots[i].patch == patch) {
            return int(i);
        }
    }
    m_slots.push_back({ this, patch, nullptr });
    return int(m_slots.size() - 1);
}

void Synth::program(int channel, int slot)
{
    if (channel < 0 || channel >= CHANNELS) {
        return;
    }
    m_silent[size_t(channel)] = slot < 0;
    if (slot >= 0) {
        fluid_synth_program_select(m_synth, channel, m_sfont_id, slot / 128, slot % 128);
    }
}

void Synth::note_on(int channel, int key, int velocity)
{
    if (channel >= 0 && channel < CHANNELS && !m_silent[size_t(channel)]) {
        fluid_synth_noteon(m_synth, channel, key, velocity);
    }
}

void Synth::note_off(int channel, int key)
{
    fluid_synth_noteoff(m_synth, channel, key);
}

void Synth::control(int channel, int number, int value)
{
    if (number == 10 && channel >= 0 && channel < CHANNELS) {
        fluid_synth_set_gen(m_synth, channel, GEN_PAN, PAN[value & 0x7f]);
    }
    fluid_synth_cc(m_synth, channel, number, value);
}

void Synth::pitch_bend(int channel, int value)
{
    fluid_synth_pitch_bend(m_synth, channel, value);
}

void Synth::channel_pressure(int channel, int value)
{
    fluid_synth_channel_pressure(m_synth, channel, value);
}

int Synth::active_voices() const
{
    return fluid_synth_get_active_voice_count(m_synth);
}

void Synth::render(float *buffer, size_t frames)
{
    while (frames != 0) {
        const size_t n = std::min<size_t>(frames, 4096);
        fluid_synth_write_float(m_synth, int(n), buffer, 0, 2, buffer, 1, 2);
        if (m_reverb_on) {
            m_reverb.process(buffer, n);
        }
        buffer += n * 2;
        frames -= n;
    }
}

} // namespace seqstream
