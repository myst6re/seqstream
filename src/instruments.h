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

#include "dls.h"
#include "sf2.h"

namespace seqstream {

// Instruments of a DLS collection or of a SoundFont
struct Source
{
    const dls::Collection *dls = nullptr;
    const sf2::Font *sf2 = nullptr;

    explicit operator bool() const { return dls != nullptr || sf2 != nullptr; }
    bool operator==(const Source &o) const { return dls == o.dls && sf2 == o.sf2; }
    bool operator!=(const Source &o) const { return !(*this == o); }
};

// An instrument of a source
struct Patch
{
    Source source;
    const dls::Instrument *dls = nullptr;
    const sf2::Preset *sf2 = nullptr;

    explicit operator bool() const { return dls != nullptr || sf2 != nullptr; }
    bool operator==(const Patch &o) const
    {
        return source == o.source && dls == o.dls && sf2 == o.sf2;
    }
};

/*
 * Instrument of a bank select and a program. SoundFonts: bank 128 for the drum kits, else the
 * MSB (GS variations), or the LSB without MSB (XG variations).
 */
inline Patch find_patch(const Source &source, unsigned msb, unsigned lsb, unsigned program,
                        bool drum)
{
    Patch patch;
    patch.source = source;
    if (source.dls != nullptr) {
        patch.dls = source.dls->find(msb, lsb, program, drum);
    } else if (source.sf2 != nullptr) {
        patch.sf2 = source.sf2->find(drum ? 128 : msb != 0 ? msb : lsb, program);
    }
    return patch;
}

} // namespace seqstream
