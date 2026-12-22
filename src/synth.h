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

#include "instruments.h"
#include "reverb.h"

#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct _fluid_hashtable_t;
struct _fluid_synth_t;
struct _fluid_sfont_t;
struct _fluid_sample_t;
struct _fluid_preset_t;
struct _fluid_mod_t;

namespace seqstream {

// FluidSynth instance playing DLS instruments and SoundFont presets
class Synth
{
public:
    Synth() = default;
    ~Synth();
    Synth(const Synth &) = delete;
    Synth &operator=(const Synth &) = delete;

    bool open(int sample_rate, bool reverb, std::string &error);

    // Instruments must be added before the first program change
    int add_instrument(const Patch &patch);

    void program(int channel, int slot); // slot -1: the channel stays silent
    void note_on(int channel, int key, int velocity);
    void note_off(int channel, int key);
    void control(int channel, int number, int value);
    void pitch_bend(int channel, int value);
    void channel_pressure(int channel, int value);

    // Interleaved stereo
    void render(float *buffer, size_t frames);
    int active_voices() const;

private:
    struct Slot
    {
        Synth *owner;
        Patch patch;
        _fluid_preset_t *preset;
    };

    static _fluid_sfont_t *load_sfont(void *loader, const char *name);
    static _fluid_preset_t *get_preset(_fluid_sfont_t *sfont, int bank, int number);
    static int free_sfont(_fluid_sfont_t *sfont);
    static int preset_note_on(_fluid_preset_t *preset, _fluid_synth_t *synth, int channel, int key,
                              int velocity);

    _fluid_sample_t *sample(const dls::Collection *collection, uint32_t wave);
    _fluid_sample_t *sample(const sf2::Font *font, uint32_t index);
    void start_voice(const Slot &slot, const dls::Region &region, int channel, int key,
                     int velocity);
    void start_voices(const sf2::Font &font, const sf2::Preset &preset, int channel, int key,
                      int velocity);

    _fluid_hashtable_t *m_settings = nullptr;
    _fluid_synth_t *m_synth = nullptr;
    _fluid_sfont_t *m_sfont = nullptr;
    _fluid_mod_t *m_mod = nullptr; // scratch modulator for the voices
    int m_sfont_id = -1;
    std::deque<Slot> m_slots; // stable addresses: each preset points to its slot
    std::vector<bool> m_silent;
    bool m_reverb_on = false;
    Reverb m_reverb;
    std::map<std::pair<const dls::Collection *, uint32_t>, _fluid_sample_t *> m_samples;
    std::map<std::pair<const sf2::Font *, uint32_t>, _fluid_sample_t *> m_sf2_samples;
};

} // namespace seqstream
