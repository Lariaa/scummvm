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

#include "common/algorithm.h"
#include "common/endian.h"
#include "common/util.h"

#include "director/lingo/xtras-cast/swf.h"

namespace Director {

namespace {

// Bit fields are read high bit first, whole numbers little endian
class Reader {
public:
	Reader(const byte *p, uint32 len) : _p(p), _len(len) {}

	uint32 ub(int n) {
		uint32 v = 0;
		while (n--) {
			if (!_left) {
				_cur = _pos < _len ? _p[_pos] : 0;
				_pos++;
				_left = 8;
			}
			v = (v << 1) | ((_cur >> --_left) & 1);
		}
		return v;
	}
	int32 sb(int n) {
		if (!n)
			return 0;
		return (int32)(ub(n) << (32 - n)) >> (32 - n);
	}
	void align() { _left = 0; }
	byte u8() {
		align();
		byte v = _pos < _len ? _p[_pos] : 0;
		_pos++;
		return v;
	}
	uint16 u16() {
		uint16 v = u8();
		return v | (u8() << 8);
	}
	uint32 u32() {
		uint32 v = u16();
		return v | ((uint32)u16() << 16);
	}
	bool eof() const { return _pos >= _len; }
	uint32 pos() const { return _pos; }
	void seek(uint32 pos) {
		_pos = pos;
		_left = 0;
	}

	uint32 rgb() {
		uint32 r = u8();
		uint32 g = u8();
		uint32 b = u8();
		return 0xff000000 | (r << 16) | (g << 8) | b;
	}
	uint32 rgba() {
		uint32 v = rgb() & 0xffffff;
		return v | ((uint32)u8() << 24);
	}

	void rect(float &xmin, float &xmax, float &ymin, float &ymax) {
		align();
		int n = ub(5);
		xmin = sb(n);
		xmax = sb(n);
		ymin = sb(n);
		ymax = sb(n);
		align();
	}

	Director::SWFMatrix matrix() {
		Director::SWFMatrix m;
		align();
		if (ub(1)) {
			int n = ub(5);
			m.a = sb(n) / 65536.0f;
			m.d = sb(n) / 65536.0f;
		}
		if (ub(1)) {
			int n = ub(5);
			m.b = sb(n) / 65536.0f;
			m.c = sb(n) / 65536.0f;
		}
		int n = ub(5);
		m.tx = sb(n);
		m.ty = sb(n);
		align();
		return m;
	}

	Director::SWFColorTransform cxform(bool alpha) {
		Director::SWFColorTransform c;
		align();
		bool hasAdd = ub(1);
		bool hasMul = ub(1);
		int n = ub(4);
		int channels = alpha ? 4 : 3;
		if (hasMul)
			for (int i = 0; i < channels; i++)
				c.mul[i] = sb(n) / 256.0f;
		if (hasAdd)
			for (int i = 0; i < channels; i++)
				c.add[i] = sb(n);
		align();
		return c;
	}

private:
	const byte *_p;
	uint32 _len;
	uint32 _pos = 0;
	byte _cur = 0;
	int _left = 0;
};

// Read the header of the tag at pos and step over the tag
bool nextTag(const byte *data, uint32 end, uint32 &pos, int &code, uint32 &body, uint32 &len) {
	if (pos + 2 > end)
		return false;
	uint16 h = READ_LE_UINT16(data + pos);
	pos += 2;
	code = h >> 6;
	len = h & 63;
	if (len == 63) {
		if (pos + 4 > end)
			return false;
		len = READ_LE_UINT32(data + pos);
		pos += 4;
	}
	if (len > end - pos)
		return false;
	body = pos;
	pos += len;
	return code != 0;
}

int clampByte(float v) {
	return v <= 0 ? 0 : (v >= 255 ? 255 : (int)(v + 0.5f));
}

} // End of anonymous namespace

SWFMatrix SWFMatrix::operator*(const SWFMatrix &o) const {
	SWFMatrix r;
	r.a = a * o.a + c * o.b;
	r.b = b * o.a + d * o.b;
	r.c = a * o.c + c * o.d;
	r.d = b * o.c + d * o.d;
	r.tx = a * o.tx + c * o.ty + tx;
	r.ty = b * o.tx + d * o.ty + ty;
	return r;
}

bool SWFMatrix::invert(SWFMatrix &out) const {
	float det = a * d - b * c;
	if (det == 0)
		return false;
	out.a = d / det;
	out.b = -b / det;
	out.c = -c / det;
	out.d = a / det;
	out.tx = -(out.a * tx + out.c * ty);
	out.ty = -(out.b * tx + out.d * ty);
	return true;
}

SWFColorTransform SWFColorTransform::operator*(const SWFColorTransform &o) const {
	SWFColorTransform r;
	for (int i = 0; i < 4; i++) {
		r.mul[i] = mul[i] * o.mul[i];
		r.add[i] = mul[i] * o.add[i] + add[i];
	}
	return r;
}

uint32 SWFColorTransform::apply(uint32 v) const {
	int r = clampByte(((v >> 16) & 0xff) * mul[0] + add[0]);
	int g = clampByte(((v >> 8) & 0xff) * mul[1] + add[1]);
	int b = clampByte((v & 0xff) * mul[2] + add[2]);
	int a = clampByte((v >> 24) * mul[3] + add[3]);
	return ((uint32)a << 24) | (r << 16) | (g << 8) | b;
}

SWFMovie::Character &SWFMovie::define(uint16 id, CharType type) {
	if (_index[id] < 0) {
		_index[id] = _chars.size();
		_chars.push_back(Character());
	}
	Character &ch = _chars[_index[id]];
	ch.type = type;
	return ch;
}

const SWFMovie::Character *SWFMovie::find(uint16 id) const {
	return _index[id] < 0 ? nullptr : &_chars[_index[id]];
}

bool SWFMovie::load(const byte *data, uint32 size) {
	if (size < 21 || data[0] != 'F' || data[1] != 'W' || data[2] != 'S')
		return false;

	_data = Common::Array<byte>(data, size);
	_cursors.clear();
	_version = data[3];
	_index.resize(0x10000);
	for (uint i = 0; i < _index.size(); i++)
		_index[i] = -1;
	_chars.clear();
	_cues.clear();
	_editTexts.clear();
	_exports.clear();

	Reader r(_data.data() + 8, size - 8);
	float xmin, xmax, ymin, ymax;
	r.rect(xmin, xmax, ymin, ymax);
	_stageW = xmax - xmin;
	_stageH = ymax - ymin;
	r.u16();	// frame rate
	r.u16();	// frame count
	_tagsStart = 8 + r.pos();

	if (_stageW <= 0 || _stageH <= 0 || _tagsStart > size)
		return false;

	parseDictionary();

	// createEmptyMovieClip() needs a clip with nothing in it; no movie gives
	// a character the id 0
	if (_index[0] < 0) {
		Character &empty = define(0, kSprite);
		empty.tagsStart = empty.tagsEnd = 0;
		empty.frames = 1;
	}

	_actions.clear();
	_labels.clear();
	parseStream();
	_frameCount = scanTimeline(_tagsStart, size, _actions, _labels);

	return true;
}

uint SWFMovie::scanTimeline(uint32 pos, uint32 end, Common::Array<ActionBlock> &actions, Common::Array<Label> &labels) {
	int code;
	uint32 body, len;
	uint frame = 1;

	while (nextTag(_data.data(), end, pos, code, body, len)) {
		const byte *p = _data.data() + body;

		if (code == 1) {		// ShowFrame
			frame++;
		} else if (code == 43) {	// FrameLabel
			Label l;
			for (uint32 i = 0; i < len && p[i]; i++)
				l.name += (char)p[i];
			l.frame = frame;
			labels.push_back(l);
		} else if (code == 15 && len >= 3) {	// StartSound
			SWFCue cue;
			cue.sound = READ_LE_UINT16(p);
			uint32 at = 2;
			if (parseSoundInfo(p, len, at, cue)) {
				ActionBlock block;
				block.frame = frame;
				block.cue = _cues.size();
				_cues.push_back(cue);
				actions.push_back(block);
			}
		} else if (code == 12 && len) {		// DoAction
			ActionBlock block;
			block.frame = frame;
			block.offset = body;
			block.length = len;
			actions.push_back(block);
		}
	}

	return MAX<uint>(frame - 1, 1);
}

uint SWFMovie::findLabel(const Common::String &name) const {
	for (uint i = 0; i < _labels.size(); i++)
		if (_labels[i].name.equalsIgnoreCase(name))
			return _labels[i].frame;
	return 0;
}

Common::String SWFMovie::childPath(const Common::String &parent, const Placement &pl) {
	return Common::String::format("%s/%u.%u", parent.c_str(), pl.pathDepth >= 0 ? (uint)pl.pathDepth : (uint)pl.depth, pl.since);
}

void SWFMovie::listFor(const Character *ch, uint frame, const Common::String &path, Common::Array<Placement> &list) const {
	list.clear();
	if (ch)
		buildDisplayList(ch->tagsStart, ch->tagsEnd, frame, list);
	else
		buildDisplayList(_tagsStart, _data.size(), frame, list);

	if (!_clips)
		return;
	Common::Array<Placement> extra;
	_clips->extraChildren(path, extra);
	for (uint e = 0; e < extra.size(); e++) {
		uint i = 0;
		while (i < list.size() && list[i].depth < extra[e].depth)
			i++;
		if (i < list.size() && list[i].depth == extra[e].depth)
			list[i] = extra[e];
		else
			list.insert_at(i, extra[e]);
	}
}

bool SWFMovie::effective(const Placement &pl, const Common::String &path, Placement &out) const {
	out = pl;
	bool visible = true;
	if (_clips)
		_clips->clipOverride(path, out.matrix, out.cxform, visible);
	return visible;
}

bool SWFMovie::characterBounds(const Character &ch, const Common::String &path, const SWFMatrix &matrix, float box[4], int depth) const {
	bool found = false;
	auto merge = [&](float x, float y) {
		if (!found) {
			box[0] = box[2] = x;
			box[1] = box[3] = y;
			found = true;
			return;
		}
		box[0] = MIN(box[0], x);
		box[1] = MIN(box[1], y);
		box[2] = MAX(box[2], x);
		box[3] = MAX(box[3], y);
	};
	auto add = [&](float x, float y) {
		float tx, ty;
		matrix.apply(x, y, tx, ty);
		merge(tx, ty);
	};

	if (ch.type == kSprite || ch.type == kButton) {
		if (depth > 16)
			return false;
		Common::Array<Placement> list;
		if (ch.type == kSprite)
			listFor(&ch, clipFrame(path), path, list);
		else
			list = ch.states;
		for (uint i = 0; i < list.size(); i++) {
			const Character *inner = find(list[i].id);
			Common::String innerPath = childPath(path, list[i]);
			Placement pl;
			if (!inner || !effective(list[i], innerPath, pl))
				continue;
			float b[4];
			if (characterBounds(*inner, innerPath, matrix * pl.matrix, b, depth + 1)) {
				merge(b[0], b[1]);
				merge(b[2], b[3]);
			}
		}
		return found;
	}

	if (!ch.hasBounds)
		return false;
	add(ch.bounds[0], ch.bounds[1]);
	add(ch.bounds[2], ch.bounds[1]);
	add(ch.bounds[0], ch.bounds[3]);
	add(ch.bounds[2], ch.bounds[3]);
	return true;
}

uint SWFMovie::clipFrame(const Common::String &path) const {
	uint frame = _clips ? _clips->clipFrame(path) : 0;
	return frame ? frame : 1;
}

bool SWFMovie::hits(const Common::Array<Placement> &list, float x, float y, const Common::String &path, int depth) const {
	for (uint i = 0; i < list.size(); i++) {
		const Character *ch = find(list[i].id);
		Placement pl;
		SWFMatrix inverse;
		if (!ch || !effective(list[i], childPath(path, list[i]), pl) || !pl.matrix.invert(inverse))
			continue;

		float lx, ly;
		inverse.apply(x, y, lx, ly);

		if (ch->type == kSprite && depth < 16) {
			Common::String inner = childPath(path, list[i]);
			Common::Array<Placement> innerList;
			listFor(ch, clipFrame(inner), inner, innerList);
			if (hits(innerList, lx, ly, inner, depth + 1))
				return true;
			continue;
		}

		for (uint g = 0; g < ch->groups.size(); g++) {
			const StyleGroup &group = ch->groups[g];
			for (uint f = 1; f <= group.fills.size(); f++) {
				// Count the edges of this fill crossing a ray to the right
				bool inside = false;
				for (uint e = 0; e < group.edges.size(); e++) {
					const Edge &edge = group.edges[e];
					if ((edge.fill0 == f) == (edge.fill1 == f))
						continue;

					int steps = edge.curve ? 8 : 1;
					float px = edge.x0, py = edge.y0;
					for (int s = 1; s <= steps; s++) {
						float k = (float)s / steps, j = 1 - k;
						float qx = edge.curve ? j * j * edge.x0 + 2 * j * k * edge.cx + k * k * edge.x1 : edge.x1;
						float qy = edge.curve ? j * j * edge.y0 + 2 * j * k * edge.cy + k * k * edge.y1 : edge.y1;
						if ((py > ly) != (qy > ly) && lx < px + (ly - py) * (qx - px) / (qy - py))
							inside = !inside;
						px = qx;
						py = qy;
					}
				}
				if (inside)
					return true;
			}
		}
	}

	return false;
}

void SWFMovie::searchButton(const Common::Array<Placement> &list, float x, float y, const Common::String &path,
		int depth, int &found, Common::String &foundPath) const {
	// Later entries lie on top, so the last hit wins
	for (uint i = 0; i < list.size(); i++) {
		Common::String inner = childPath(path, list[i]);
		Placement pl;
		const Character *ch = find(list[i].id);
		SWFMatrix inverse;
		if (!ch || !effective(list[i], inner, pl) || !pl.matrix.invert(inverse))
			continue;

		float lx, ly;
		inverse.apply(x, y, lx, ly);

		if (ch->type == kButton) {
			if (hits(ch->hitArea, lx, ly, inner, depth)) {
				found = pl.id;
				foundPath = path;
			}
		} else if (ch->type == kSprite && depth < 16) {
			Common::Array<Placement> innerList;
			listFor(ch, clipFrame(inner), inner, innerList);
			searchButton(innerList, lx, ly, inner, depth + 1, found, foundPath);
		}
	}
}

int SWFMovie::findButton(uint frame, const SWFClipFrames *clips, float u, float v, Common::String &path) {
	ClipsScope scope(*this, clips);
	Common::Array<Placement> list;
	listFor(nullptr, MAX<uint>(frame, 1), Common::String(), list);

	int found = -1;
	searchButton(list, u * _stageW, v * _stageH, Common::String(), 0, found, path);
	return found;
}

void SWFMovie::parseDictionary() {
	uint32 pos = _tagsStart;
	int code;
	uint32 body, len;

	uint fields = 0;
	for (uint32 scan = _tagsStart; nextTag(_data.data(), _data.size(), scan, code, body, len); )
		if (code == 37)
			fields++;
	_editTexts.reserve(fields);

	while (nextTag(_data.data(), _data.size(), pos, code, body, len)) {
		const byte *p = _data.data() + body;

		if (len < 2)
			continue;

		switch (code) {
		case 2:		// DefineShape
			parseShape(p, len, 1);
			break;
		case 22:	// DefineShape2
			parseShape(p, len, 2);
			break;
		case 32:	// DefineShape3
			parseShape(p, len, 3);
			break;
		case 6:		// DefineBits
		case 21:	// DefineBitsJPEG2
		case 35:	// DefineBitsJPEG3
			parseBitmap(code, p, len);
			break;
		case 8:		// JPEGTables
			_jpegTables = Common::Array<byte>(p, len);
			break;
		case 9:		// SetBackgroundColor
			if (len >= 3)
				_background = 0xff000000 | (p[0] << 16) | (p[1] << 8) | p[2];
			break;
		case 10:	// DefineFont
		case 48:	// DefineFont2
			parseFont(code, p, len);
			break;
		case 11:	// DefineText
		case 33:	// DefineText2
			parseText(code, p, len);
			break;
		case 7:		// DefineButton
		case 34:	// DefineButton2
			parseButton(code, p, len);
			break;
		case 20:	// DefineBitsLossless
		case 36:	// DefineBitsLossless2
			parseLossless(code, p, len);
			break;
		case 14:	// DefineSound
			parseSound(p, len);
			break;
		case 17:	// DefineButtonSound
			parseButtonSound(p, len);
			break;
		case 37:	// DefineEditText
			parseEditText(p, len);
			break;
		case 46:	// DefineMorphShape
			parseMorphShape(p, len);
			break;
		case 56: {	// ExportAssets
			Reader r(p, len);
			uint count = r.u16();
			for (uint i = 0; i < count && !r.eof(); i++) {
				uint16 id = r.u16();
				Common::String name;
				for (char c = r.u8(); c && !r.eof(); c = r.u8())
					name += c;
				_exports[name] = id;
			}
			break;
		}
		case 39:	// DefineSprite
			if (len >= 4) {
				Character &ch = define(READ_LE_UINT16(p), kSprite);
				ch.tagsStart = body + 4;
				ch.tagsEnd = body + len;
				ch.actions.clear();
				ch.labels.clear();
				ch.frames = scanTimeline(ch.tagsStart, ch.tagsEnd, ch.actions, ch.labels);
			}
			break;
		default:
			break;
		}
	}
}

void SWFMovie::parseShape(const byte *p, uint32 len, int version) {
	Reader r(p, len);
	Character &ch = define(r.u16(), kShape);
	ch.groups.clear();

	r.rect(ch.bounds[0], ch.bounds[2], ch.bounds[1], ch.bounds[3]);
	ch.hasBounds = true;

	auto readStyles = [&](StyleGroup &g) {
		uint count = r.u8();
		if (count == 0xff)
			count = r.u16();

		for (uint i = 0; i < count && !r.eof(); i++) {
			FillStyle f;
			f.type = r.u8();
			if (f.type == 0x00) {
				f.color = version >= 3 ? r.rgba() : r.rgb();
			} else if (f.type == 0x10 || f.type == 0x12) {
				f.matrix = r.matrix();
				uint n = r.u8() & 15;
				for (uint j = 0; j < n; j++) {
					f.ratios.push_back(r.u8());
					f.colors.push_back(version >= 3 ? r.rgba() : r.rgb());
				}
			} else if (f.type >= 0x40 && f.type <= 0x43) {
				f.bitmap = r.u16();
				f.matrix = r.matrix();
			}
			g.fills.push_back(f);
		}

		count = r.u8();
		if (count == 0xff)
			count = r.u16();

		for (uint i = 0; i < count && !r.eof(); i++) {
			LineStyle l;
			l.width = r.u16();
			l.color = version >= 3 ? r.rgba() : r.rgb();
			g.lines.push_back(l);
		}
	};

	ch.groups.push_back(StyleGroup());
	readStyles(ch.groups.back());

	r.align();
	int fillBits = r.ub(4);
	int lineBits = r.ub(4);
	float x = 0, y = 0;
	uint fill0 = 0, fill1 = 0, line = 0;

	while (!r.eof()) {
		if (!r.ub(1)) {
			uint flags = r.ub(5);
			if (!flags)
				break;
			if (flags & 1) {
				int n = r.ub(5);
				x = r.sb(n);
				y = r.sb(n);
			}
			if (flags & 2)
				fill0 = r.ub(fillBits);
			if (flags & 4)
				fill1 = r.ub(fillBits);
			if (flags & 8)
				line = r.ub(lineBits);
			if (flags & 16) {
				ch.groups.push_back(StyleGroup());
				readStyles(ch.groups.back());
				r.align();
				fillBits = r.ub(4);
				lineBits = r.ub(4);
				fill0 = fill1 = line = 0;
			}
			continue;
		}

		Edge e;
		e.x0 = x;
		e.y0 = y;
		e.curve = !r.ub(1);
		int n = r.ub(4) + 2;
		if (e.curve) {
			e.cx = x + r.sb(n);
			e.cy = y + r.sb(n);
			x = e.cx + r.sb(n);
			y = e.cy + r.sb(n);
		} else {
			if (r.ub(1)) {
				x += r.sb(n);
				y += r.sb(n);
			} else if (r.ub(1)) {
				y += r.sb(n);
			} else {
				x += r.sb(n);
			}
			e.cx = e.cy = 0;
		}
		e.x1 = x;
		e.y1 = y;
		e.fill0 = fill0;
		e.fill1 = fill1;
		e.line = line;
		ch.groups.back().edges.push_back(e);
	}
}

void SWFMovie::parseBitmap(int tag, const byte *p, uint32 len) {
	uint16 id = READ_LE_UINT16(p);
	const byte *src = p + 2;
	uint32 srcLen = len - 2;
	const byte *alpha = nullptr;
	uint32 alphaLen = 0;

	if (tag == 35) {
		if (srcLen < 4)
			return;
		uint32 offset = READ_LE_UINT32(src);
		src += 4;
		srcLen -= 4;
		if (offset > srcLen)
			return;
		alpha = src + offset;
		alphaLen = srcLen - offset;
		srcLen = offset;
	}

	Common::Array<byte> jpeg;
	if (tag == 6)
		jpeg = _jpegTables;
	for (uint32 i = 0; i < srcLen; i++)
		jpeg.push_back(src[i]);

	// Drop end-of-image/start-of-image pairs: they separate the tables from
	// the picture, and Flash also wrote a stray pair in front of some files
	Common::Array<byte> clean;
	for (uint32 i = 0; i < jpeg.size(); i++) {
		if (i + 3 < jpeg.size() && jpeg[i] == 0xff && jpeg[i + 1] == 0xd9
				&& jpeg[i + 2] == 0xff && jpeg[i + 3] == 0xd8) {
			i += 3;
			continue;
		}
		clean.push_back(jpeg[i]);
	}
	if (clean.size() >= 4 && clean[0] == 0xff && clean[1] == 0xd8 && clean[2] == 0xff && clean[3] == 0xd8) {
		clean.remove_at(0);
		clean.remove_at(0);
	}

	SWFImage image;
	if (clean.empty() || !_codecs->decodeJPEG(clean.data(), clean.size(), image))
		return;

	if (alpha && alphaLen) {
		Common::Array<byte> a;
		a.resize(image.w * image.h);
		if (!a.empty() && _codecs->inflate(a.data(), a.size(), alpha, alphaLen)) {
			// The color channels come premultiplied
			for (uint i = 0; i < a.size(); i++) {
				uint32 v = image.pixels[i];
				uint32 al = a[i];
				uint32 r = al ? MIN<uint32>(255, ((v >> 16) & 0xff) * 255 / al) : 0;
				uint32 g = al ? MIN<uint32>(255, ((v >> 8) & 0xff) * 255 / al) : 0;
				uint32 b = al ? MIN<uint32>(255, (v & 0xff) * 255 / al) : 0;
				image.pixels[i] = (al << 24) | (r << 16) | (g << 8) | b;
			}
		}
	}

	define(id, kBitmap).image = image;
}

void SWFMovie::parseLossless(int tag, const byte *p, uint32 len) {
	if (len < 8)
		return;

	uint16 id = READ_LE_UINT16(p);
	byte format = p[2];
	SWFImage image;
	image.w = READ_LE_UINT16(p + 3);
	image.h = READ_LE_UINT16(p + 5);
	bool alpha = tag == 36;
	uint32 pos = 7;
	uint colors = 0;

	if (format == 3)
		colors = p[pos++] + 1;

	int bytes = format == 3 ? 1 : (format == 4 ? 2 : 4);
	uint32 pitch = (image.w * bytes + 3) & ~3;
	uint32 tableSize = colors * (alpha ? 4 : 3);
	Common::Array<byte> raw;
	raw.resize(tableSize + pitch * image.h);
	if (raw.empty() || !_codecs->inflate(raw.data(), raw.size(), p + pos, len - pos))
		return;

	image.pixels.resize(image.w * image.h);
	for (int y = 0; y < image.h; y++) {
		const byte *row = raw.data() + tableSize + y * pitch;
		for (int x = 0; x < image.w; x++) {
			uint32 a = 255, r = 0, g = 0, b = 0;
			if (format == 3) {
				if (row[x] < colors) {
					const byte *c = raw.data() + row[x] * (alpha ? 4 : 3);
					r = c[0];
					g = c[1];
					b = c[2];
					if (alpha)
						a = c[3];
				}
			} else if (format == 4) {
				uint16 v = READ_BE_UINT16(row + x * 2);
				r = ((v >> 10) & 31) * 255 / 31;
				g = ((v >> 5) & 31) * 255 / 31;
				b = (v & 31) * 255 / 31;
			} else {
				const byte *c = row + x * 4;
				if (alpha)
					a = c[0];
				r = c[1];
				g = c[2];
				b = c[3];
			}
			if (alpha && a) {
				r = MIN<uint32>(255, r * 255 / a);
				g = MIN<uint32>(255, g * 255 / a);
				b = MIN<uint32>(255, b * 255 / a);
			}
			image.pixels[y * image.w + x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	}

	define(id, kBitmap).image = image;
}

void SWFMovie::parseFont(int tag, const byte *p, uint32 len) {
	Reader r(p, len);
	Character &ch = define(r.u16(), kFont);
	ch.glyphs.clear();

	Common::Array<uint32> offsets;
	uint32 base;
	uint32 codeTable = 0;
	byte fontFlags = 0;
	ch.codes.clear();
	ch.advances.clear();

	if (tag == 10) {
		base = r.pos();
		uint32 first = r.u16();
		offsets.push_back(first);
		for (uint i = 1; i < first / 2; i++)
			offsets.push_back(r.u16());
	} else {
		byte flags = r.u8();
		r.u8();		// language
		uint nameLen = r.u8();
		r.seek(r.pos() + nameLen);
		uint count = r.u16();
		bool wide = flags & 0x08;
		base = r.pos();
		for (uint i = 0; i < count; i++)
			offsets.push_back(wide ? r.u32() : r.u16());
		if (count)
			codeTable = base + (wide ? r.u32() : r.u16());
		fontFlags = flags;
	}

	if (codeTable && codeTable < len) {
		r.seek(codeTable);
		for (uint i = 0; i < offsets.size(); i++)
			ch.codes.push_back((fontFlags & 0x04) ? r.u16() : r.u8());
		if (fontFlags & 0x80) {		// the font comes with its layout
			ch.ascent = (int16)r.u16();
			ch.descent = (int16)r.u16();
			r.u16();
			for (uint i = 0; i < offsets.size(); i++)
				ch.advances.push_back((int16)r.u16());
		}
	}

	// A glyph is a shape without styles of its own
	for (uint i = 0; i < offsets.size(); i++) {
		ch.glyphs.push_back(StyleGroup());
		StyleGroup &g = ch.glyphs.back();
		g.fills.push_back(FillStyle());

		if (base + offsets[i] >= len)
			continue;

		r.seek(base + offsets[i]);
		int fillBits = r.ub(4);
		int lineBits = r.ub(4);
		float x = 0, y = 0;
		uint fill0 = 0, fill1 = 0;

		while (!r.eof()) {
			if (!r.ub(1)) {
				uint flags = r.ub(5);
				if (!flags)
					break;
				if (flags & 1) {
					int n = r.ub(5);
					x = r.sb(n);
					y = r.sb(n);
				}
				if (flags & 2)
					fill0 = r.ub(fillBits);
				if (flags & 4)
					fill1 = r.ub(fillBits);
				if (flags & 8)
					r.ub(lineBits);
				continue;
			}

			Edge e;
			e.x0 = x;
			e.y0 = y;
			e.curve = !r.ub(1);
			int n = r.ub(4) + 2;
			if (e.curve) {
				e.cx = x + r.sb(n);
				e.cy = y + r.sb(n);
				x = e.cx + r.sb(n);
				y = e.cy + r.sb(n);
			} else {
				if (r.ub(1)) {
					x += r.sb(n);
					y += r.sb(n);
				} else if (r.ub(1)) {
					y += r.sb(n);
				} else {
					x += r.sb(n);
				}
				e.cx = e.cy = 0;
			}
			e.x1 = x;
			e.y1 = y;
			e.fill0 = fill0 ? 1 : 0;
			e.fill1 = fill1 ? 1 : 0;
			e.line = 0;
			g.edges.push_back(e);
		}
	}
}

void SWFMovie::parseText(int tag, const byte *p, uint32 len) {
	Reader r(p, len);
	Character &ch = define(r.u16(), kText);
	ch.text.clear();

	r.rect(ch.bounds[0], ch.bounds[2], ch.bounds[1], ch.bounds[3]);
	ch.hasBounds = true;
	ch.textMatrix = r.matrix();
	int glyphBits = r.u8();
	int advanceBits = r.u8();

	uint16 font = 0;
	uint32 color = 0xff000000;
	float x = 0, y = 0, height = 0;

	while (!r.eof()) {
		byte flags = r.u8();
		if (!flags)
			break;

		if (flags & 0x08)
			font = r.u16();
		if (flags & 0x04)
			color = tag == 33 ? r.rgba() : r.rgb();
		if (flags & 0x01)
			x = (int16)r.u16();
		if (flags & 0x02)
			y = (int16)r.u16();
		if (flags & 0x08)
			height = r.u16();

		uint count = r.u8();
		for (uint i = 0; i < count && !r.eof(); i++) {
			TextGlyph g;
			g.font = font;
			g.glyph = r.ub(glyphBits);
			g.x = x;
			g.y = y;
			g.height = height;
			g.color = color;
			ch.text.push_back(g);
			x += r.sb(advanceBits);
		}
		r.align();
	}
}

void SWFMovie::parseButton(int tag, const byte *p, uint32 len) {
	Reader r(p, len);
	Character &ch = define(r.u16(), kButton);
	ch.states.clear();
	ch.hitArea.clear();
	ch.onPress.clear();
	ch.onRelease.clear();

	uint32 actions = 0;
	if (tag == 34) {
		r.u8();		// track as menu
		uint32 base = r.pos();
		uint32 offset = r.u16();
		if (offset)
			actions = base + offset;
	}

	while (!r.eof()) {
		byte flags = r.u8();
		if (!flags)
			break;

		Placement pl;
		pl.id = r.u16();
		pl.depth = r.u16();
		pl.matrix = r.matrix();
		if (tag == 34)
			pl.cxform = r.cxform(true);

		// Of the pictures only the "up" state is drawn
		Common::Array<Placement> *lists[] = { &ch.states, &ch.hitArea };
		const byte bits[] = { 0x01, 0x08 };
		for (int l = 0; l < 2; l++) {
			if (!(flags & bits[l]))
				continue;
			uint i = 0;
			while (i < lists[l]->size() && (*lists[l])[i].depth < pl.depth)
				i++;
			lists[l]->insert_at(i, pl);
		}
	}

	uint32 base = p - _data.data();

	if (tag == 7) {
		// The actions of the old tag run on release
		if (r.pos() < len) {
			ActionBlock block;
			block.offset = base + r.pos();
			block.length = len - r.pos();
			ch.onRelease.push_back(block);
		}
		return;
	}

	// Each block: its size, the transitions it is for, the actions
	for (uint32 pos = actions; pos && pos + 4 <= len; ) {
		uint32 size = READ_LE_UINT16(p + pos);
		uint16 condition = READ_LE_UINT16(p + pos + 2);
		uint32 end = size ? MIN(pos + size, len) : len;
		if (end < pos + 4)
			break;
		ActionBlock block;
		block.offset = base + pos + 4;
		block.length = end - pos - 4;
		if (condition & 0x0004)		// over up to over down
			ch.onPress.push_back(block);
		if (condition & 0x0008)		// over down to over up
			ch.onRelease.push_back(block);
		if (!size)
			break;
		pos += size;
	}
}

bool SWFMovie::parseSoundInfo(const byte *p, uint32 len, uint32 &pos, SWFCue &cue) const {
	if (pos >= len)
		return false;

	byte flags = p[pos++];
	cue.stop = flags & 0x20;
	cue.noMultiple = flags & 0x10;
	if (flags & 0x01)		// in point
		pos += 4;
	if (flags & 0x02)		// out point
		pos += 4;
	if (flags & 0x04) {		// loop count
		if (pos + 2 > len)
			return false;
		cue.loops = READ_LE_UINT16(p + pos);
		pos += 2;
	}
	if (flags & 0x08) {		// envelope
		if (pos >= len)
			return false;
		pos += 1 + p[pos] * 8;
	}
	return pos <= len;
}

namespace {

// SWF's own ADPCM: 2 to 5 bits a sample, in blocks of 4096 samples that each
// start with a whole sample and a step index
void decodeADPCM(const byte *p, uint32 len, bool stereo, uint32 samples, Common::Array<byte> &out) {
	static const int16 steps[89] = {
		7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
		50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
		253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
		1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
		3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
		11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
		32767 };
	static const int8 changes[4][16] = {
		{ -1, 2 },
		{ -1, -1, 2, 4 },
		{ -1, -1, -1, -1, 2, 4, 6, 8 },
		{ -1, -1, -1, -1, -1, -1, -1, -1, 1, 2, 4, 6, 8, 10, 13, 16 } };

	Reader r(p, len);
	int bits = r.ub(2) + 2;
	int channels = stereo ? 2 : 1;
	int value[2] = { 0, 0 };
	int index[2] = { 0, 0 };

	// The compression is at most 8:1, so a longer count is nonsense
	samples = MIN<uint32>(samples, len * 8);

	for (uint32 s = 0; s < samples && !r.eof(); s++) {
		for (int c = 0; c < channels; c++) {
			if (s % 4096 == 0) {
				value[c] = r.sb(16);
				index[c] = MIN<int>(r.ub(6), 88);
			} else {
				int code = r.ub(bits);
				int step = steps[index[c]];
				int sign = 1 << (bits - 1);
				int diff = 0;
				for (int k = sign >> 1; k; k >>= 1) {
					if (code & k)
						diff += step;
					step >>= 1;
				}
				diff += step;
				value[c] = CLIP(value[c] + ((code & sign) ? -diff : diff), -32768, 32767);
				index[c] = CLIP<int>(index[c] + changes[bits - 2][code & (sign - 1)], 0, 88);
			}
			out.push_back(value[c] & 0xff);
			out.push_back((value[c] >> 8) & 0xff);
		}
	}
}

} // End of anonymous namespace

void SWFMovie::parseSound(const byte *p, uint32 len) {
	if (len < 7)
		return;

	Character &ch = define(READ_LE_UINT16(p), kSound);
	SWFSound &sound = ch.sound;
	byte format = p[2] >> 4;
	sound.rate = 5512 << ((p[2] >> 2) & 3);
	sound.is16 = p[2] & 2;
	sound.stereo = p[2] & 1;
	sound.data.clear();

	uint32 samples = READ_LE_UINT32(p + 3);
	const byte *src = p + 7;
	uint32 size = len - 7;

	switch (format) {
	case 0:		// PCM in the byte order of the machine that made it
	case 3:		// PCM, little endian
		sound.data = Common::Array<byte>(src, size);
		break;
	case 1:
		sound.is16 = true;
		decodeADPCM(src, size, sound.stereo, samples, sound.data);
		break;
	case 2:
		sound.mp3 = true;
		if (size > 2)		// the samples to skip come first
			sound.data = Common::Array<byte>(src + 2, size - 2);
		break;
	default:
		break;
	}
}

void SWFMovie::parseStream() {
	_stream = SWFSound();
	_streamStart = 0;

	uint32 pos = _tagsStart;
	int code;
	uint32 body, len;
	uint frame = 1;
	bool mp3 = false;

	// Only MP3 streams occur; players also write a head without any blocks
	while (nextTag(_data.data(), _data.size(), pos, code, body, len)) {
		const byte *p = _data.data() + body;
		if (code == 1) {
			frame++;
		} else if ((code == 18 || code == 45) && len >= 2) {
			mp3 = (p[1] >> 4) == 2;
			_stream.rate = 5512 << ((p[1] >> 2) & 3);
			_stream.stereo = p[1] & 1;
		} else if (code == 19 && mp3 && len > 4) {
			// Sample count and seek position, then whole MP3 frames
			if (!_streamStart)
				_streamStart = frame;
			for (uint32 i = 4; i < len; i++)
				_stream.data.push_back(p[i]);
		}
	}
	_stream.mp3 = true;
}

const SWFSound *SWFMovie::getStream(uint &startFrame) const {
	startFrame = _streamStart;
	return _stream.data.empty() ? nullptr : &_stream;
}

const SWFSound *SWFMovie::getSound(uint16 id) const {
	const Character *ch = find(id);
	return ch && ch->type == kSound && !ch->sound.data.empty() ? &ch->sound : nullptr;
}

void SWFMovie::parseButtonSound(const byte *p, uint32 len) {
	uint16 id = READ_LE_UINT16(p);
	if (_index[id] < 0 || _chars[_index[id]].type != kButton)
		return;
	Character &ch = _chars[_index[id]];

	// Sounds for: pointer leaves, pointer enters, press, release
	uint32 pos = 2;
	for (int i = 0; i < 4 && pos + 2 <= len; i++) {
		SWFCue cue;
		cue.sound = READ_LE_UINT16(p + pos);
		pos += 2;
		if (!cue.sound)
			continue;
		if (!parseSoundInfo(p, len, pos, cue))
			break;
		if (i < 2)
			continue;

		ActionBlock block;
		block.cue = _cues.size();
		_cues.push_back(cue);
		(i == 2 ? ch.onPress : ch.onRelease).push_back(block);
	}
}

void SWFMovie::parseMorphShape(const byte *p, uint32 len) {
	Reader r(p, len);
	Character &ch = define(r.u16(), kMorph);
	ch.groups.clear();
	ch.groups.push_back(StyleGroup());
	ch.morphEnd = StyleGroup();
	StyleGroup &start = ch.groups.back();
	StyleGroup &end = ch.morphEnd;

	float unused;
	r.rect(ch.bounds[0], ch.bounds[2], ch.bounds[1], ch.bounds[3]);
	ch.hasBounds = true;
	r.rect(unused, unused, unused, unused);
	uint32 offset = r.u32();
	uint32 endEdges = r.pos() + offset;

	// Every style is there twice, for the start and for the end
	uint count = r.u8();
	if (count == 0xff)
		count = r.u16();
	for (uint i = 0; i < count && !r.eof(); i++) {
		FillStyle a, b;
		a.type = b.type = r.u8();
		if (a.type == 0x00) {
			a.color = r.rgba();
			b.color = r.rgba();
		} else if (a.type == 0x10 || a.type == 0x12) {
			a.matrix = r.matrix();
			b.matrix = r.matrix();
			uint n = r.u8() & 15;
			for (uint j = 0; j < n; j++) {
				a.ratios.push_back(r.u8());
				a.colors.push_back(r.rgba());
				b.ratios.push_back(r.u8());
				b.colors.push_back(r.rgba());
			}
		} else if (a.type >= 0x40 && a.type <= 0x43) {
			a.bitmap = b.bitmap = r.u16();
			a.matrix = r.matrix();
			b.matrix = r.matrix();
		}
		start.fills.push_back(a);
		end.fills.push_back(b);
	}
	count = r.u8();
	if (count == 0xff)
		count = r.u16();
	for (uint i = 0; i < count && !r.eof(); i++) {
		LineStyle a, b;
		a.width = r.u16();
		b.width = r.u16();
		a.color = r.rgba();
		b.color = r.rgba();
		start.lines.push_back(a);
		end.lines.push_back(b);
	}

	// The two edge lists run in step; only the first names styles
	for (int pass = 0; pass < 2; pass++) {
		Common::Array<Edge> &edges = pass ? end.edges : start.edges;
		if (pass)
			r.seek(endEdges);
		r.align();
		int fillBits = r.ub(4);
		int lineBits = r.ub(4);
		float x = 0, y = 0;
		uint fill0 = 0, fill1 = 0, line = 0;

		while (!r.eof()) {
			if (!r.ub(1)) {
				uint flags = r.ub(5);
				if (!flags)
					break;
				if (flags & 1) {
					int n = r.ub(5);
					x = r.sb(n);
					y = r.sb(n);
				}
				if (flags & 2)
					fill0 = r.ub(fillBits);
				if (flags & 4)
					fill1 = r.ub(fillBits);
				if (flags & 8)
					line = r.ub(lineBits);
				continue;
			}

			Edge e;
			e.x0 = x;
			e.y0 = y;
			e.curve = true;
			bool straight = r.ub(1);
			int n = r.ub(4) + 2;
			if (!straight) {
				e.cx = x + r.sb(n);
				e.cy = y + r.sb(n);
				x = e.cx + r.sb(n);
				y = e.cy + r.sb(n);
			} else {
				if (r.ub(1)) {
					x += r.sb(n);
					y += r.sb(n);
				} else if (r.ub(1)) {
					y += r.sb(n);
				} else {
					x += r.sb(n);
				}
				// A line bends into a curve with its control halfway
				e.cx = (e.x0 + x) / 2;
				e.cy = (e.y0 + y) / 2;
			}
			e.x1 = x;
			e.y1 = y;
			e.fill0 = fill0;
			e.fill1 = fill1;
			e.line = line;
			edges.push_back(e);
		}
	}
}

SWFMovie::StyleGroup SWFMovie::morph(const Character &ch, uint16 ratio) const {
	if (ch.groups.empty())
		return StyleGroup();

	StyleGroup group = ch.groups[0];
	const StyleGroup &end = ch.morphEnd;
	float t = ratio / 65535.0f;

	auto mix = [t](float a, float b) { return a + (b - a) * t; };
	auto mixColor = [t](uint32 a, uint32 b) {
		uint32 result = 0;
		for (int shift = 0; shift < 32; shift += 8) {
			int c0 = (a >> shift) & 0xff;
			int c1 = (b >> shift) & 0xff;
			result |= (uint32)(c0 + (int)((c1 - c0) * t)) << shift;
		}
		return result;
	};

	for (uint i = 0; i < group.edges.size() && i < end.edges.size(); i++) {
		Edge &e = group.edges[i];
		const Edge &f = end.edges[i];
		e.x0 = mix(e.x0, f.x0);
		e.y0 = mix(e.y0, f.y0);
		e.cx = mix(e.cx, f.cx);
		e.cy = mix(e.cy, f.cy);
		e.x1 = mix(e.x1, f.x1);
		e.y1 = mix(e.y1, f.y1);
	}
	for (uint i = 0; i < group.fills.size() && i < end.fills.size(); i++) {
		FillStyle &a = group.fills[i];
		const FillStyle &b = end.fills[i];
		a.color = mixColor(a.color, b.color);
		a.matrix.a = mix(a.matrix.a, b.matrix.a);
		a.matrix.b = mix(a.matrix.b, b.matrix.b);
		a.matrix.c = mix(a.matrix.c, b.matrix.c);
		a.matrix.d = mix(a.matrix.d, b.matrix.d);
		a.matrix.tx = mix(a.matrix.tx, b.matrix.tx);
		a.matrix.ty = mix(a.matrix.ty, b.matrix.ty);
		for (uint j = 0; j < a.colors.size() && j < b.colors.size(); j++) {
			a.ratios[j] = (byte)mix(a.ratios[j], b.ratios[j]);
			a.colors[j] = mixColor(a.colors[j], b.colors[j]);
		}
	}
	for (uint i = 0; i < group.lines.size() && i < end.lines.size(); i++) {
		group.lines[i].width = (uint16)mix(group.lines[i].width, end.lines[i].width);
		group.lines[i].color = mixColor(group.lines[i].color, end.lines[i].color);
	}
	return group;
}

// A text field keeps what it needs to lay out its text again: scripts may set
// the variable it shows
void SWFMovie::parseEditText(const byte *p, uint32 len) {
	Reader r(p, len);
	uint16 id = r.u16();
	EditText edit;
	r.rect(edit.xmin, edit.xmax, edit.ymin, edit.ymax);
	byte flags = r.u8();
	byte flags2 = r.u8();

	if (flags & 0x01) {
		edit.font = r.u16();
		edit.height = r.u16();
	}
	if (flags & 0x04)
		edit.color = r.rgba();
	if (flags & 0x02)
		r.u16();		// maximum length

	if (flags2 & 0x20) {
		edit.align = r.u8();
		edit.leftMargin = r.u16();
		edit.rightMargin = r.u16();
		r.u16();		// indent
		edit.leading = (int16)r.u16();
	}
	for (char c = r.u8(); c && !r.eof(); c = r.u8())
		edit.variable += c;

	edit.wrap = flags & 0x40;
	edit.html = flags2 & 0x02;

	Common::String text;
	if (flags & 0x80)
		for (char c = r.u8(); c && !r.eof(); c = r.u8())
			text += c;

	// The array must not move once characters point into it, so it is sized
	// in parseDictionary() before any field is read
	_editTexts.push_back(edit);

	Character &ch = define(id, kText);
	ch.text.clear();
	ch.textMatrix = SWFMatrix();
	ch.edit = &_editTexts.back();
	ch.bounds[0] = edit.xmin;
	ch.bounds[1] = edit.ymin;
	ch.bounds[2] = edit.xmax;
	ch.bounds[3] = edit.ymax;
	ch.hasBounds = true;
	layoutText(edit, text, ch.text);
}

namespace {

// Text arrives as UTF-8 from Flash 6 on and as Windows-1252 before, and
// files read by scripts are mostly the latter whatever the version
Common::Array<uint32> decodeText(const Common::String &s, int version) {
	static const uint16 cp1252[32] = {
		0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
		0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178 };

	Common::Array<uint32> out;
	bool utf8 = version >= 6;
	for (uint i = 0; utf8 && i < s.size(); i++) {
		byte c = s[i];
		int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
		if (extra < 0 || i + extra >= s.size() + (extra ? 0 : 1)) {
			utf8 = false;
			break;
		}
		for (int k = 1; k <= extra; k++)
			if (((byte)s[i + k] >> 6) != 2)
				utf8 = false;
		i += extra;
	}

	for (uint i = 0; i < s.size(); i++) {
		byte c = s[i];
		if (utf8 && c >= 0x80) {
			int extra = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : 3;
			uint32 cp = c & (0x3f >> extra);
			for (int k = 1; k <= extra; k++)
				cp = (cp << 6) | ((byte)s[i + k] & 0x3f);
			out.push_back(cp);
			i += extra;
		} else if (c >= 0x80 && c < 0xa0) {
			out.push_back(cp1252[c - 0x80]);
		} else {
			out.push_back(c);
		}
	}
	return out;
}

// The text a field shows of HTML: line breaks for paragraphs and <br>, the
// usual entities, no tags
Common::String stripHTML(const Common::String &s) {
	Common::String out;
	for (uint i = 0; i < s.size(); i++) {
		if (s[i] == '<') {
			uint end = i;
			while (end < s.size() && s[end] != '>')
				end++;
			Common::String tag = s.substr(i + 1, end - i - 1);
			tag.toLowercase();
			if (tag == "/p" || tag == "br" || tag == "br/" || tag == "br /")
				out += '\r';
			i = end;
		} else if (s[i] == '&') {
			static const struct { const char *name; char c; } entities[] = {
				{ "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }, { "&nbsp;", ' ' }, { nullptr, 0 } };
			int e = 0;
			while (entities[e].name && !s.substr(i).hasPrefix(entities[e].name))
				e++;
			if (entities[e].name) {
				out += entities[e].c;
				i += strlen(entities[e].name) - 1;
			} else {
				out += '&';
			}
		} else {
			out += s[i];
		}
	}
	return out;
}

} // End of anonymous namespace

void SWFMovie::layoutText(const EditText &edit, const Common::String &source, Common::Array<TextGlyph> &glyphs) const {
	glyphs.clear();

	const Character *font = find(edit.font);
	if (!font || font->type != kFont || font->codes.empty())
		return;

	Common::Array<uint32> text = decodeText(edit.html ? stripHTML(source) : source, _version);
	float height = edit.height;
	float scale = height / 1024.0f;
	auto glyphOf = [font](uint32 c) {
		for (uint i = 0; i < font->codes.size(); i++)
			if (font->codes[i] == c)
				return (int)i;
		return -1;
	};
	auto widthOf = [&](uint32 c) {
		int g = glyphOf(c);
		return g >= 0 && (uint)g < font->advances.size() ? font->advances[g] * scale : height / 2;
	};
	auto isBreak = [](uint32 c) { return c == '\r' || c == '\n'; };

	// The field keeps a gutter of 2 pixels all round
	float left = edit.xmin + 40 + edit.leftMargin;
	float room = edit.xmax - 40 - edit.rightMargin - left;
	float y = edit.ymin + 40 + font->ascent * scale;

	// Flash clips a field to its bounds: a line that does not fit is not shown
	float bottom = edit.ymax - 40;
	uint start = 0;
	while (start < text.size() && y + font->descent * scale <= bottom) {
		uint end = start, lastSpace = 0;
		float width = 0;
		while (end < text.size() && !isBreak(text[end])) {
			if (text[end] == ' ')
				lastSpace = end;
			if (edit.wrap && width + widthOf(text[end]) > room && lastSpace > start) {
				end = lastSpace;
				break;
			}
			width += widthOf(text[end]);
			end++;
		}

		width = 0;
		for (uint i = start; i < end; i++)
			width += widthOf(text[i]);
		float x = left + (edit.align == 1 ? room - width : (edit.align == 2 ? (room - width) / 2 : 0));

		for (uint i = start; i < end; i++) {
			int g = glyphOf(text[i]);
			if (g >= 0) {
				TextGlyph glyph;
				glyph.font = edit.font;
				glyph.glyph = g;
				glyph.x = x;
				glyph.y = y;
				glyph.height = height;
				glyph.color = edit.color;
				glyphs.push_back(glyph);
			}
			x += widthOf(text[i]);
		}

		y += (font->ascent + font->descent) * scale + edit.leading;
		// "\r\n" is one break
		if (end + 1 < text.size() && text[end] == '\r' && text[end + 1] == '\n')
			end++;
		start = end + 1;
	}
}

void SWFMovie::buildDisplayList(uint32 pos, uint32 end, uint frame, Common::Array<Placement> &list) const {
	// Every step asks again for the display list of every timeline, and
	// building one means reading the tags from its start. For a long movie
	// held on a late frame that is most of the file, every step: Thievius
	// Raccoonus keeps its 153-frame game intro on stage under the minigame,
	// and walking it up to frame 116 again and again made the game crawl.
	// Each timeline keeps where it got to, and goes on from there while the
	// frames asked for only move forwards.
	DisplayCursor &cursor = _cursors[pos];
	if (!cursor.valid || cursor.end != end || frame < cursor.frame) {
		cursor.valid = true;
		cursor.end = end;
		cursor.pos = pos;
		cursor.current = 1;
		cursor.list.clear();
	}
	cursor.frame = frame;
	advanceDisplayList(cursor.pos, end, cursor.current, frame, cursor.list);
	list = cursor.list;
}

void SWFMovie::advanceDisplayList(uint32 &pos, uint32 end, uint &current, uint frame, Common::Array<Placement> &list) const {
	int code;
	uint32 body, len;

	while (current <= frame && nextTag(_data.data(), end, pos, code, body, len)) {
		if (code == 1) {	// ShowFrame
			current++;
			continue;
		}

		// PlaceObject, RemoveObject, PlaceObject2, RemoveObject2
		if (code != 4 && code != 5 && code != 26 && code != 28)
			continue;

		Reader r(_data.data() + body, len);
		byte flags = 0;
		uint16 id = 0, depth;

		if (code == 26) {
			flags = r.u8();
			depth = r.u16();
		} else {
			if (code != 28)
				id = r.u16();
			depth = r.u16();
		}

		uint i = 0;
		while (i < list.size() && list[i].depth < depth)
			i++;
		bool present = i < list.size() && list[i].depth == depth;

		if (code == 5 || code == 28) {
			if (present)
				list.remove_at(i);
			continue;
		}

		Placement pl;
		// A move keeps everything the tag does not name
		if (present && code == 26 && (flags & 1))
			pl = list[i];
		pl.depth = depth;

		if (code == 4) {
			pl.since = current;
			pl.id = id;
			pl.matrix = r.matrix();
			if (!r.eof())
				pl.cxform = r.cxform(false);
		} else {
			if (flags & 0x02) {
				pl.id = r.u16();
				pl.since = current;
			} else if (!present)
				continue;
			if (flags & 0x04)
				pl.matrix = r.matrix();
			if (flags & 0x08)
				pl.cxform = r.cxform(true);
			if (flags & 0x10)
				pl.ratio = r.u16();
			if (flags & 0x20) {
				pl.name.clear();
				for (char c = r.u8(); c && !r.eof(); c = r.u8())
					pl.name += c;
			}
			if (flags & 0x40)
				pl.clipDepth = r.u16();
			if ((flags & 0x80) && r.pos() < len) {
				pl.clipActions = body + r.pos();
				pl.clipActionsLength = len - r.pos();
			}
		}

		if (present)
			list[i] = pl;
		else
			list.insert_at(i, pl);
	}
}

uint32 SWFMovie::hashList(const Common::Array<Placement> &list, const Common::String &path, uint32 hash, int depth) const {
	auto add = [&](const void *data, uint size) {
		for (uint i = 0; i < size; i++)
			hash = (hash ^ ((const byte *)data)[i]) * 16777619;
	};

	for (uint i = 0; i < list.size(); i++) {
		Common::String inner = childPath(path, list[i]);
		Placement pl;
		bool visible = effective(list[i], inner, pl);
		add(&visible, sizeof(visible));
		add(&pl.depth, sizeof(pl.depth));
		add(&pl.id, sizeof(pl.id));
		add(&pl.clipDepth, sizeof(pl.clipDepth));
		add(&pl.ratio, sizeof(pl.ratio));
		add(&pl.matrix, sizeof(pl.matrix));
		add(&pl.cxform, sizeof(pl.cxform));

		const Character *ch = find(pl.id);
		if (ch && ch->type == kSprite && depth < 16) {
			uint frame = clipFrame(inner);
			add(&frame, sizeof(frame));
			Common::Array<Placement> innerList;
			listFor(ch, frame, inner, innerList);
			hash = hashList(innerList, inner, hash, depth + 1);
		}
		Common::String text;
		if (ch && ch->edit && !ch->edit->variable.empty() && _clips && _clips->fieldText(path, ch->edit->variable, text))
			add(text.c_str(), text.size());
	}

	return hash;
}

uint32 SWFMovie::getSignature(uint frame, const SWFClipFrames *clips) {
	ClipsScope scope(*this, clips);
	Common::Array<Placement> list;
	listFor(nullptr, MAX<uint>(frame, 1), Common::String(), list);
	uint32 hash = hashList(list, Common::String(), 2166136261u, 0);
	return hash;
}

void SWFMovie::render(uint frame, const SWFClipFrames *clips, int w, int h, SWFImage &out) {
	out.w = MAX(w, 0);
	out.h = MAX(h, 0);
	out.pixels.clear();
	out.pixels.resize(out.w * out.h);
	for (uint i = 0; i < out.pixels.size(); i++)
		out.pixels[i] = _background;

	if (out.pixels.empty() || _data.empty())
		return;

	ClipsScope scope(*this, clips);
	Common::Array<Placement> list;
	listFor(nullptr, MAX<uint>(frame, 1), Common::String(), list);

	SWFMatrix view;
	view.a = out.w / _stageW;
	view.d = out.h / _stageH;

	Target target = { &out, nullptr, nullptr };
	drawList(list, view, SWFColorTransform(), target, Common::String(), 0);
}

void SWFMovie::drawList(const Common::Array<Placement> &list, const SWFMatrix &matrix,
		const SWFColorTransform &cxform, const Target &target, const Common::String &path, int depth) {
	struct Clip {
		uint16 until;
		Mask mask;
	};
	Common::Array<Clip> clips;

	for (uint i = 0; i < list.size(); i++) {
		while (!clips.empty() && list[i].depth > clips.back().until)
			clips.pop_back();

		Common::String inner = childPath(path, list[i]);
		Placement pl;
		if (!effective(list[i], inner, pl))
			continue;

		const Character *ch = find(pl.id);
		const Mask *active = clips.empty() ? target.mask : &clips.back().mask;

		if (pl.clipDepth) {
			Clip clip;
			clip.until = pl.clipDepth;
			clip.mask.resize(target.canvas->w * target.canvas->h);
			for (uint j = 0; j < clip.mask.size(); j++)
				clip.mask[j] = 0;
			if (ch) {
				Target shape = { target.canvas, nullptr, &clip.mask };
				drawCharacter(*ch, matrix * pl.matrix, cxform * pl.cxform, shape, inner, pl.ratio, depth);
			}
			if (active)
				for (uint j = 0; j < clip.mask.size(); j++)
					clip.mask[j] *= (*active)[j];
			clips.push_back(clip);
			continue;
		}

		if (ch) {
			Target innerTarget = { target.canvas, active, target.coverage };
			drawCharacter(*ch, matrix * pl.matrix, cxform * pl.cxform, innerTarget, inner, pl.ratio, depth);
		}
	}
}

void SWFMovie::drawCharacter(const Character &ch, const SWFMatrix &matrix,
		const SWFColorTransform &cxform, const Target &target, const Common::String &path, uint16 ratio, int depth) {
	// A broken file could make a sprite contain itself
	if (depth > 16)
		return;

	switch (ch.type) {
	case kShape:
		for (uint i = 0; i < ch.groups.size(); i++)
			drawShape(ch.groups[i], nullptr, matrix, cxform, target);
		break;
	case kMorph:
		drawShape(morph(ch, ratio), nullptr, matrix, cxform, target);
		break;
	case kSprite: {
		Common::Array<Placement> list;
		listFor(&ch, clipFrame(path), path, list);
		drawList(list, matrix, cxform, target, path, depth + 1);
		break;
	}
	case kButton:
		drawList(ch.states, matrix, cxform, target, path, depth + 1);
		break;
	case kText: {
		// A field showing a variable is laid out with its current value
		const Common::Array<TextGlyph> *glyphs = &ch.text;
		Common::Array<TextGlyph> laidOut;
		Common::String text;
		int slash = path.findLastOf('/');
		Common::String owner = slash > 0 ? path.substr(0, slash) : Common::String();
		if (ch.edit && !ch.edit->variable.empty() && _clips && _clips->fieldText(owner, ch.edit->variable, text)) {
			layoutText(*ch.edit, text, laidOut);
			glyphs = &laidOut;
		}
		for (uint i = 0; i < glyphs->size(); i++) {
			const TextGlyph &g = (*glyphs)[i];
			const Character *font = find(g.font);
			if (!font || font->type != kFont || g.glyph >= font->glyphs.size())
				continue;
			// Glyphs are drawn on a square of 1024 units
			SWFMatrix m;
			m.a = m.d = g.height / 1024.0f;
			m.tx = g.x;
			m.ty = g.y;
			drawShape(font->glyphs[g.glyph], &g.color, matrix * ch.textMatrix * m, cxform, target);
		}
		break;
	}
	default:
		break;
	}
}

void SWFMovie::drawShape(const StyleGroup &group, const uint32 *glyphColor, const SWFMatrix &matrix,
		const SWFColorTransform &cxform, const Target &target) {
	auto flatten = [&](const Edge &e, Path &path) {
		Point p0, c, p1;
		matrix.apply(e.x0, e.y0, p0.x, p0.y);
		matrix.apply(e.x1, e.y1, p1.x, p1.y);
		path.push_back(p0);
		if (e.curve) {
			matrix.apply(e.cx, e.cy, c.x, c.y);
			float span = fabsf(c.x - p0.x) + fabsf(c.y - p0.y) + fabsf(p1.x - c.x) + fabsf(p1.y - c.y);
			int steps = CLIP((int)(span / 6) + 2, 2, 32);
			for (int i = 1; i < steps; i++) {
				float t = (float)i / steps;
				float u = 1 - t;
				Point q;
				q.x = u * u * p0.x + 2 * u * t * c.x + t * t * p1.x;
				q.y = u * u * p0.y + 2 * u * t * c.y + t * t * p1.y;
				path.push_back(q);
			}
		}
		path.push_back(p1);
	};

	// The edges naming a style close around its area, in any order, so
	// even-odd filling of the loose set needs no paths to be joined
	Common::Array<Common::Array<uint32> > byFill;
	byFill.resize(group.fills.size() + 1);
	for (uint i = 0; i < group.edges.size(); i++) {
		const Edge &e = group.edges[i];
		if (e.fill0 == e.fill1)
			continue;
		if (e.fill0 && e.fill0 < byFill.size())
			byFill[e.fill0].push_back(i);
		if (e.fill1 && e.fill1 < byFill.size())
			byFill[e.fill1].push_back(i);
	}

	for (uint f = 1; f <= group.fills.size(); f++) {
		if (byFill[f].empty())
			continue;

		Common::Array<Path> paths;
		paths.resize(byFill[f].size());
		for (uint i = 0; i < byFill[f].size(); i++)
			flatten(group.edges[byFill[f][i]], paths[i]);

		const FillStyle &style = group.fills[f - 1];
		Paint paint;
		paint.color = glyphColor ? *glyphColor : style.color;
		paint.cxform = cxform;

		if (!glyphColor && style.type != 0) {
			if (!(matrix * style.matrix).invert(paint.inverse))
				continue;
			if (style.type >= 0x40) {
				const Character *bitmap = find(style.bitmap);
				if (!bitmap || bitmap->type != kBitmap || bitmap->image.pixels.empty())
					continue;
				paint.image = &bitmap->image;
			} else if (style.colors.empty()) {
				continue;
			}
			paint.style = &style;
		}

		rasterize(paths, false, paint, target);
	}

	float scale = sqrtf(fabsf(matrix.a * matrix.d - matrix.b * matrix.c));

	for (uint l = 1; l <= group.lines.size(); l++) {
		const LineStyle &style = group.lines[l - 1];
		// Hairlines stay one pixel wide
		float half = MAX(style.width * scale, 1.0f) / 2;

		Common::Array<Path> paths;
		for (uint i = 0; i < group.edges.size(); i++) {
			if (group.edges[i].line != l)
				continue;

			Path path;
			flatten(group.edges[i], path);
			for (uint j = 0; j + 1 < path.size(); j++) {
				const Point &a = path[j], &b = path[j + 1];
				float dx = b.x - a.x, dy = b.y - a.y;
				float length = sqrtf(dx * dx + dy * dy);
				if (length == 0)
					continue;
				// A segment with square caps; all of them wind the same way
				dx *= half / length;
				dy *= half / length;
				const Point corners[5] = {
					{ a.x - dx - dy, a.y - dy + dx }, { b.x + dx - dy, b.y + dy + dx },
					{ b.x + dx + dy, b.y + dy - dx }, { a.x - dx + dy, a.y - dy - dx },
					{ a.x - dx - dy, a.y - dy + dx }
				};
				paths.push_back(Path());
				for (int k = 0; k < 5; k++)
					paths.back().push_back(corners[k]);
			}
		}
		if (paths.empty())
			continue;

		Paint paint;
		paint.color = style.color;
		paint.cxform = cxform;
		rasterize(paths, true, paint, target);
	}
}

void SWFMovie::rasterize(const Common::Array<Path> &paths, bool nonZero, const Paint &paint, const Target &target) {
	const int kSamples = 4;

	struct Line {
		float x0, y0, y1, slope;
		int dir;
		bool operator<(const Line &o) const { return y0 < o.y0; }
	};
	struct Crossing {
		float x;
		int dir;
		bool operator<(const Crossing &o) const { return x < o.x; }
	};

	SWFImage &canvas = *target.canvas;
	Common::Array<Line> lines;
	float minX = canvas.w, maxX = 0, minY = canvas.h, maxY = 0;

	for (uint i = 0; i < paths.size(); i++) {
		for (uint j = 0; j + 1 < paths[i].size(); j++) {
			Point a = paths[i][j], b = paths[i][j + 1];
			minX = MIN(minX, MIN(a.x, b.x));
			maxX = MAX(maxX, MAX(a.x, b.x));
			minY = MIN(minY, MIN(a.y, b.y));
			maxY = MAX(maxY, MAX(a.y, b.y));
			if (a.y == b.y)
				continue;
			Line l;
			l.dir = a.y < b.y ? 1 : -1;
			if (a.y > b.y)
				SWAP(a, b);
			l.x0 = a.x;
			l.y0 = a.y;
			l.y1 = b.y;
			l.slope = (b.x - a.x) / (b.y - a.y);
			lines.push_back(l);
		}
	}

	int left = (int)CLIP<float>(floorf(minX), 0, canvas.w);
	int right = (int)CLIP<float>(ceilf(maxX), 0, canvas.w);
	int top = (int)CLIP<float>(floorf(minY), 0, canvas.h);
	int bottom = (int)CLIP<float>(ceilf(maxY), 0, canvas.h);
	if (left >= right || top >= bottom || lines.empty())
		return;

	Common::Array<float> cover;
	cover.resize(right - left + 1);
	Common::Array<Crossing> crossings;

	// Only the lines reaching into a row are looked at
	Common::sort(lines.begin(), lines.end());
	Common::Array<uint32> active;
	uint next = 0;

	for (int y = top; y < bottom; y++) {
		while (next < lines.size() && lines[next].y0 < y + 1)
			active.push_back(next++);
		uint kept = 0;
		for (uint i = 0; i < active.size(); i++)
			if (lines[active[i]].y1 > y)
				active[kept++] = active[i];
		active.resize(kept);

		for (uint i = 0; i < cover.size(); i++)
			cover[i] = 0;

		for (int s = 0; s < kSamples; s++) {
			float sy = y + (s + 0.5f) / kSamples;
			crossings.clear();
			for (uint i = 0; i < active.size(); i++) {
				const Line &l = lines[active[i]];
				if (sy < l.y0 || sy >= l.y1)
					continue;
				Crossing c;
				c.x = l.x0 + (sy - l.y0) * l.slope;
				c.dir = l.dir;
				crossings.push_back(c);
			}
			Common::sort(crossings.begin(), crossings.end());

			int winding = 0;
			for (uint i = 0; i + 1 < crossings.size(); i++) {
				winding += nonZero ? crossings[i].dir : 1;
				if (nonZero ? !winding : !(winding & 1))
					continue;

				float a = CLIP<float>(crossings[i].x, left, right) - left;
				float b = CLIP<float>(crossings[i + 1].x, left, right) - left;
				int ia = (int)a, ib = (int)b;
				const float weight = 1.0f / kSamples;
				if (ia == ib) {
					cover[ia] += (b - a) * weight;
					continue;
				}
				cover[ia] += (ia + 1 - a) * weight;
				for (int x = ia + 1; x < ib; x++)
					cover[x] += weight;
				cover[ib] += (b - ib) * weight;
			}
		}

		for (int x = left; x < right; x++) {
			float alpha = MIN(cover[x - left], 1.0f);
			if (alpha <= 0)
				continue;

			int offset = y * canvas.w + x;
			if (target.coverage) {
				(*target.coverage)[offset] = MIN((*target.coverage)[offset] + alpha, 1.0f);
				continue;
			}
			if (target.mask)
				alpha *= (*target.mask)[offset];

			uint32 color = paint.color;
			const FillStyle *style = paint.style;
			if (style) {
				float u, v;
				paint.inverse.apply(x + 0.5f, y + 0.5f, u, v);
				if (paint.image) {
					const SWFImage &img = *paint.image;
					int ix = (int)floorf(u), iy = (int)floorf(v);
					if (style->type & 1) {
						// clipped bitmap fill
						ix = CLIP(ix, 0, img.w - 1);
						iy = CLIP(iy, 0, img.h - 1);
					} else {
						ix = ((ix % img.w) + img.w) % img.w;
						iy = ((iy % img.h) + img.h) % img.h;
					}
					color = img.pixels[iy * img.w + ix];
				} else {
					// Gradients are defined on a square of +-16384
					float t = style->type == 0x10 ? (u + 16384) / 32768 : sqrtf(u * u + v * v) / 16384;
					int ratio = (int)CLIP<float>(t * 255, 0, 255);
					uint k = 0;
					while (k < style->ratios.size() && style->ratios[k] < ratio)
						k++;
					if (k == 0) {
						color = style->colors[0];
					} else if (k == style->ratios.size()) {
						color = style->colors.back();
					} else {
						int span = style->ratios[k] - style->ratios[k - 1];
						int part = ratio - style->ratios[k - 1];
						color = 0;
						for (int shift = 0; shift < 32; shift += 8) {
							int c0 = (style->colors[k - 1] >> shift) & 0xff;
							int c1 = (style->colors[k] >> shift) & 0xff;
							color |= (uint32)(c0 + (c1 - c0) * part / MAX(span, 1)) << shift;
						}
					}
				}
			}
			color = paint.cxform.apply(color);

			uint32 a = (uint32)((color >> 24) * alpha + 0.5f);
			if (!a)
				continue;
			uint32 dst = canvas.pixels[offset];
			uint32 result = 0xff000000;
			for (int shift = 0; shift < 24; shift += 8) {
				uint32 src = (color >> shift) & 0xff;
				uint32 old = (dst >> shift) & 0xff;
				result |= ((src * a + old * (255 - a) + 127) / 255) << shift;
			}
			canvas.pixels[offset] = result;
		}
	}
}

} // End of namespace Director
