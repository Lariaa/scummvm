/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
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
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#ifndef DIRECTOR_LINGO_XTRAS_CAST_DMWAVESXTRA_H
#define DIRECTOR_LINGO_XTRAS_CAST_DMWAVESXTRA_H

#include "graphics/surface.h"

#include "director/castmember/bitmap.h"

namespace Director {

class XtraCastMember;

namespace DmWavesXtra {

CastMember *createCastMember(Cast *cast, uint16 castId, XtraCastMember *xtra);

} // End of namespace DmWavesXtra

// "Waves effect" of the DM Xtreme Pack: a picture with waves running over it.
// The formula, the data format and the properties are those of DMWaves.x32, as
// shipped with Kommissar Kugelblitz.
class DmWavesCastMember : public BitmapCastMember {
public:
	DmWavesCastMember(Cast *cast, uint16 castId, XtraCastMember &source);
	DmWavesCastMember(Cast *cast, uint16 castId, DmWavesCastMember &source);
	~DmWavesCastMember();

	CastMember *duplicate(Cast *cast, uint16 castId) override { return (CastMember *)(new DmWavesCastMember(cast, castId, *this)); }

	void load() override;
	void unload() override;

	bool hasProp(const Common::String &propName) override;
	Datum getProp(const Common::String &propName) override;
	void setProp(const Common::String &propName, const Datum &value, bool force = false) override;

	// Draw the next picture of the waves. Returns whether there is a new one.
	bool step();

private:
	Graphics::Surface _still;	// the picture without waves
	int _frame = 0;

	// Lingo's properties of the member
	bool _animate = true;
	int _frames = 12;			// pictures until the waves repeat
	int _wave = 14;				// the larger, the flatter and wider the waves
};

} // End of namespace Director

#endif
