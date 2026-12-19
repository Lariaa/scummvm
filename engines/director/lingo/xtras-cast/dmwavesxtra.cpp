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

#include "common/memstream.h"

#include "image/bmp.h"

#include "director/director.h"
#include "director/archive.h"
#include "director/cast.h"
#include "director/castmember/xtra.h"
#include "director/picture.h"
#include "director/lingo/xtras-cast/dmwavesxtra.h"

/**************************************************
 *
 * USED IN:
 * Kommissar Kugelblitz: Vermisst am Mississippi
 *
 **************************************************/

namespace Director {

namespace DmWavesXtra {

CastMember *createCastMember(Cast *cast, uint16 castId, XtraCastMember *xtra) {
	return new DmWavesCastMember(cast, castId, *xtra);
}

} // End of namespace DmWavesXtra

// The member's own data: the registration point as the Xtra had it in memory,
// y first and little-endian, then big-endian whether it is animated, the number
// of frames and the wave property, and the owner's name.
DmWavesCastMember::DmWavesCastMember(Cast *cast, uint16 castId, XtraCastMember &source)
		: BitmapCastMember(cast, castId) {
	_loaded = false;

	const Common::Array<byte> &data = source.getXtraData();
	if (data.size() < 20) {
		warning("DmWavesCastMember: cast member %d has only %d bytes of data", castId, data.size());
		return;
	}
	_regY = (int16)READ_LE_INT32(&data[0]);
	_regX = (int16)READ_LE_INT32(&data[4]);
	_animate = READ_BE_UINT32(&data[8]) != 0;
	_frames = MAX<int>(READ_BE_INT32(&data[12]), 1);
	_wave = MAX<int>(READ_BE_INT32(&data[16]), 1);
}

DmWavesCastMember::DmWavesCastMember(Cast *cast, uint16 castId, DmWavesCastMember &source)
		: BitmapCastMember(cast, castId, source) {
	if (source._still.getPixels())
		_still.copyFrom(source._still);
	_animate = source._animate;
	_frames = source._frames;
	_wave = source._wave;
}

DmWavesCastMember::~DmWavesCastMember() {
	_still.free();
}

// The XMED child is a Windows bitmap without its file header: a BE32 of 0, a
// BE32 with the length of the info header, that header, a BE32 with the length
// of the pixels, and the pixels.
void DmWavesCastMember::load() {
	if (_loaded)
		return;
	_loaded = true;

	for (auto &it : _children) {
		if (it.tag != MKTAG('X', 'M', 'E', 'D') || !_cast->getArchive()->hasResource(it.tag, it.index))
			continue;

		Common::SeekableReadStreamEndian *r = _cast->getArchive()->getResource(it.tag, it.index);
		Common::Array<byte> data(r->size());
		r->read(data.data(), data.size());
		delete r;

		uint32 headerSize = data.size() >= 12 ? READ_BE_UINT32(&data[4]) : 0;
		if (headerSize < 40 || headerSize > 1024 || data.size() < 12 + headerSize)
			break;

		// Put the file header in front that the decoder finds the pixels with
		const uint32 pixels = 14 + headerSize;
		Common::Array<byte> bmp(pixels + data.size() - (12 + headerSize));
		memset(bmp.data(), 0, 14);
		bmp[0] = 'B';
		bmp[1] = 'M';
		WRITE_LE_UINT32(&bmp[2], bmp.size());
		WRITE_LE_UINT32(&bmp[10], pixels);
		memcpy(&bmp[14], &data[8], headerSize);
		if (bmp.size() > pixels)
			memcpy(&bmp[pixels], &data[12 + headerSize], bmp.size() - pixels);

		Common::MemoryReadStream stream(bmp.data(), bmp.size());
		Image::BitmapDecoder decoder;
		if (!decoder.loadStream(stream) || !decoder.getSurface())
			break;

		setPicture(decoder, true);
		_pitch = decoder.getSurface()->pitch;
		_bitsPerPixel = decoder.getSurface()->format.bytesPerPixel * 8;
		_initialRect = Common::Rect(decoder.getSurface()->w, decoder.getSurface()->h);
		_boundingRect = _initialRect;

		_still.free();
		_still.copyFrom(_picture->_surface);

		debugC(3, kDebugLoading, "DmWavesCastMember::load(): cast %d: %dx%d, %d bpp, registration point %d,%d, animate %d, frames %d, wave %d",
				_castId, _initialRect.width(), _initialRect.height(), _bitsPerPixel, _regX, _regY, _animate, _frames, _wave);
		return;
	}

	warning("DmWavesCastMember::load(): cannot read the picture of cast member %d", _castId);
}

void DmWavesCastMember::unload() {
	if (!_loaded)
		return;

	_still.free();
	BitmapCastMember::unload();
}

// Every line shows one a little above or below it, further away towards the
// bottom, where the water is nearer. The Xtra does this for each step of the
// Score it is told of.
bool DmWavesCastMember::step() {
	load();
	if (!_animate || !_still.getPixels() || !_picture || _picture->_surface.h != _still.h || _picture->_surface.pitch != _still.pitch)
		return false;

	const int h = _still.h;
	const int waves = h / _wave;
	const double phase = _frame * 6.283 / _frames;

	for (int y = 0; y < h; y++) {
		int offset = (int)(sin((double)((h - y) * waves) / (y + 1) + phase) * (y + 28.0) * waves / h);
		int from = CLIP<int>(y - offset, 0, h - 1);
		memcpy(_picture->_surface.getBasePtr(0, y), _still.getBasePtr(0, from), _still.pitch);
	}

	_frame = (_frame + 1) % _frames;

	// createWidget() keeps a converted copy
	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
	}
	return true;
}

bool DmWavesCastMember::hasProp(const Common::String &propName) {
	return propName.equalsIgnoreCase("animate") || propName.equalsIgnoreCase("frames")
		|| propName.equalsIgnoreCase("wave") || BitmapCastMember::hasProp(propName);
}

Datum DmWavesCastMember::getProp(const Common::String &propName) {
	if (propName.equalsIgnoreCase("animate"))
		return Datum((int)_animate);
	if (propName.equalsIgnoreCase("frames"))
		return Datum(_frames);
	if (propName.equalsIgnoreCase("wave"))
		return Datum(_wave);
	return BitmapCastMember::getProp(propName);
}

void DmWavesCastMember::setProp(const Common::String &propName, const Datum &value, bool force) {
	if (propName.equalsIgnoreCase("animate")) {
		_animate = value.asInt() != 0;
	} else if (propName.equalsIgnoreCase("frames")) {
		_frames = MAX<int>(value.asInt(), 1);
		_frame %= _frames;
	} else if (propName.equalsIgnoreCase("wave")) {
		_wave = MAX<int>(value.asInt(), 1);
	} else {
		BitmapCastMember::setProp(propName, value, force);
	}
}

} // End of namespace Director
