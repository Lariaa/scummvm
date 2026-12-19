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

#ifndef DIRECTOR_LINGO_XTRAS_CAST_SWF_H
#define DIRECTOR_LINGO_XTRAS_CAST_SWF_H

#include "common/array.h"
#include "common/hash-str.h"
#include "common/hashmap.h"
#include "common/str.h"

namespace Director {

// A picture as 0xAARRGGBB words
struct SWFImage {
	int w = 0;
	int h = 0;
	Common::Array<uint32> pixels;
};

// What the player needs from its host to unpack bitmaps
class SWFCodecs {
public:
	virtual ~SWFCodecs() {}
	virtual bool decodeJPEG(const byte *src, uint32 srcLen, SWFImage &out) = 0;
	virtual bool inflate(byte *dst, uint32 dstLen, const byte *src, uint32 srcLen) = 0;
	// What the movie writes with trace()
	virtual void trace(const Common::String &text) {}
	virtual uint32 getMillis() { return 0; }
	// 0 to max - 1
	virtual uint randomNumber(uint max) { return 0; }
	// A file next to the movie, for XML.load() and loadVariables()
	virtual bool readFile(const Common::String &name, Common::Array<byte> &data) { return false; }
};

// x' = a * x + c * y + tx, y' = b * x + d * y + ty
struct SWFMatrix {
	float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;

	SWFMatrix operator*(const SWFMatrix &o) const;
	bool invert(SWFMatrix &out) const;
	void apply(float x, float y, float &ox, float &oy) const {
		ox = a * x + c * y + tx;
		oy = b * x + d * y + ty;
	}
};

// Color transform, per channel in the order r, g, b, a
struct SWFColorTransform {
	float mul[4] = { 1, 1, 1, 1 };
	float add[4] = { 0, 0, 0, 0 };

	SWFColorTransform operator*(const SWFColorTransform &o) const;
	uint32 apply(uint32 argb) const;
};

// A sound of the movie: MP3 as it came, everything else as PCM
struct SWFSound {
	bool mp3 = false;
	bool stereo = false;
	bool is16 = true;			// of PCM, little endian; else unsigned bytes
	uint rate = 0;
	Common::Array<byte> data;
};

// An order to start or stop a sound
struct SWFCue {
	uint16 sound = 0;
	bool stop = false;
	bool noMultiple = false;	// not while it is already playing
	uint16 loops = 1;
};

// What the frames and buttons entered so far want done outside the picture
struct SWFEvents {
	Common::Array<Common::String> urls;
	Common::Array<Common::String> targets;	// one for each URL
	Common::Array<SWFCue> sounds;
};

// A character standing on a timeline
struct SWFPlacement {
	uint16 depth = 0;
	// The depth the clip's path was made with, if swapDepths() has moved it
	int pathDepth = -1;
	uint16 id = 0;
	uint16 clipDepth = 0;
	SWFMatrix matrix;
	SWFColorTransform cxform;
	uint16 ratio = 0;	// of a morph shape
	uint since = 1;		// frame at which the character was put there
	Common::String name;
	uint32 clipActions = 0, clipActionsLength = 0;	// onClipEvent, into the movie's data
};

// What the player knows of the movie clips. A clip is named by its path: the
// depth and the frame it was placed in, for it and each clip above it.
class SWFClipFrames {
public:
	virtual ~SWFClipFrames() {}
	// 0 if the clip is not known
	virtual uint clipFrame(const Common::String &path) const = 0;
	// What a script made of a clip's place, colour and visibility
	virtual bool clipOverride(const Common::String &path, SWFMatrix &matrix, SWFColorTransform &cxform, bool &visible) const { return false; }
	// Clips a script added to a timeline
	virtual void extraChildren(const Common::String &path, Common::Array<SWFPlacement> &list) const {}
	// The text a field shows through its variable, seen from the clip at path
	virtual bool fieldText(const Common::String &path, const Common::String &variable, Common::String &text) const { return false; }
};

// The contents of a SWF movie and how to draw them. What plays them is
// SWFPlayer.
class SWFMovie {
	friend class SWFPlayer;

public:
	SWFMovie(SWFCodecs *codecs) : _codecs(codecs) {}

	// data is the uncompressed file, header included
	bool load(const byte *data, uint32 size);

	// Draw a frame of the main timeline, counted from 1, scaled to w x h
	void render(uint frame, const SWFClipFrames *clips, int w, int h, SWFImage &out);

	// Changes whenever render() would draw something else
	uint32 getSignature(uint frame, const SWFClipFrames *clips);

	uint getFrameCount() const { return _frameCount; }
	// Frame of a label of the main timeline, 0 if there is none
	uint findLabel(const Common::String &name) const;

	// The button at a point, given as fractions of the width and height of the
	// picture; -1 if there is none. path is set to the clip holding it.
	int findButton(uint frame, const SWFClipFrames *clips, float u, float v, Common::String &path);

	const SWFSound *getSound(uint16 id) const;
	// The sound running along the main timeline, if any, and where it starts
	const SWFSound *getStream(uint &startFrame) const;

private:
	struct FillStyle {
		byte type = 0;
		uint32 color = 0;
		SWFMatrix matrix;
		uint16 bitmap = 0;
		Common::Array<byte> ratios;
		Common::Array<uint32> colors;
	};

	struct LineStyle {
		uint16 width = 0;
		uint32 color = 0;
	};

	struct Edge {
		float x0, y0, cx, cy, x1, y1;
		bool curve;
		// 1-based indices into the style arrays, 0 for none
		uint16 fill0, fill1, line;
	};

	// The styles of a shape can be replaced half way; what follows paints on top
	struct StyleGroup {
		Common::Array<FillStyle> fills;
		Common::Array<LineStyle> lines;
		Common::Array<Edge> edges;
	};

	typedef SWFPlacement Placement;

	// The ActionScript of a frame or a button, or a sound it starts
	struct ActionBlock {
		uint frame = 0;
		uint32 offset = 0, length = 0;	// into _data
		int cue = -1;					// into _cues instead
	};

	struct Label {
		Common::String name;
		uint frame;
	};

	struct TextGlyph {
		uint16 font, glyph;
		float x, y, height;
		uint32 color;
	};

	enum CharType { kNone, kShape, kBitmap, kSprite, kFont, kText, kButton, kMorph, kSound };

	// What a text field needs to lay out text again
	struct EditText {
		uint16 font = 0;
		float height = 240;
		uint32 color = 0xff000000;
		int align = 0;
		float leftMargin = 0, rightMargin = 0, leading = 0;
		float xmin = 0, xmax = 0, ymin = 0, ymax = 0;
		bool wrap = false, html = false;
		Common::String variable;
	};

	struct Character {
		CharType type = kNone;
		float bounds[4] = { 0, 0, 0, 0 };		// xmin, ymin, xmax, ymax
		bool hasBounds = false;
		EditText *edit = nullptr;				// text field
		Common::Array<StyleGroup> groups;		// shape
		SWFImage image;							// bitmap
		uint32 tagsStart = 0, tagsEnd = 0;		// sprite
		uint frames = 1;						// sprite
		Common::Array<ActionBlock> actions;		// sprite
		Common::Array<Label> labels;			// sprite
		Common::Array<StyleGroup> glyphs;		// font
		Common::Array<uint16> codes;			// font, the character of each glyph
		Common::Array<int16> advances;			// font
		int ascent = 1024, descent = 0;			// font
		StyleGroup morphEnd;					// morph shape; groups[0] is the start
		SWFSound sound;							// sound
		SWFMatrix textMatrix;					// text
		Common::Array<TextGlyph> text;
		Common::Array<Placement> states;		// button, "up" state
		Common::Array<Placement> hitArea;		// button
		Common::Array<ActionBlock> onPress, onRelease;	// button
	};

	struct Point {
		float x, y;
	};
	typedef Common::Array<Point> Path;

	// Coverage of the pixels of a canvas, 0..1
	typedef Common::Array<float> Mask;

	struct Paint {
		const FillStyle *style = nullptr;
		uint32 color = 0;
		SWFMatrix inverse;		// canvas to gradient or bitmap space
		const SWFImage *image = nullptr;
		SWFColorTransform cxform;
	};

	// Where and how to draw
	struct Target {
		SWFImage *canvas;
		const Mask *mask;		// clips the drawing
		Mask *coverage;			// set while drawing a mask instead of the picture
	};

	SWFCodecs *_codecs;
	Common::Array<byte> _data;
	Common::Array<Character> _chars;
	Common::Array<int> _index;		// character id to _chars, -1 if unknown
	Common::Array<byte> _jpegTables;
	uint32 _tagsStart = 0;
	uint32 _background = 0xffffffff;
	float _stageW = 0, _stageH = 0;	// twips
	byte _version = 0;
	uint _frameCount = 1;
	Common::Array<ActionBlock> _actions;
	Common::Array<Label> _labels;
	Common::Array<SWFCue> _cues;
	Common::Array<EditText> _editTexts;
	Common::HashMap<Common::String, uint16, Common::IgnoreCase_Hash, Common::IgnoreCase_EqualTo> _exports;
	const SWFClipFrames *_clips = nullptr;	// during a call that walks the clips

	// Sets _clips for such a call and puts back what was there. The calls nest:
	// a text field on the way asks for a script variable, and answering that
	// may walk the clips again. Clearing _clips there left the rest of the outer
	// walk without the places scripts had put their clips.
	struct ClipsScope {
		const SWFMovie &movie;
		const SWFClipFrames *before;
		ClipsScope(const SWFMovie &m, const SWFClipFrames *clips) : movie(m), before(m._clips) { const_cast<SWFMovie &>(m)._clips = clips; }
		~ClipsScope() { const_cast<SWFMovie &>(movie)._clips = before; }
	};
	SWFSound _stream;
	uint _streamStart = 0;

	Character &define(uint16 id, CharType type);
	const Character *find(uint16 id) const;

	void parseDictionary();
	bool parseSoundInfo(const byte *p, uint32 len, uint32 &pos, SWFCue &cue) const;
	void parseSound(const byte *p, uint32 len);
	void parseButtonSound(const byte *p, uint32 len);
	void parseStream();
	void parseMorphShape(const byte *p, uint32 len);
	void parseEditText(const byte *p, uint32 len);
	StyleGroup morph(const Character &ch, uint16 ratio) const;
	static Common::String childPath(const Common::String &parent, const Placement &pl);
	// The display list of the main timeline (ch is null) or of a clip, with
	// what scripts added to it
	void listFor(const Character *ch, uint frame, const Common::String &path, Common::Array<Placement> &list) const;
	// A placement as scripts left it; false if it is hidden
	bool effective(const Placement &pl, const Common::String &path, Placement &out) const;
	void layoutText(const EditText &edit, const Common::String &text, Common::Array<TextGlyph> &glyphs) const;
	// The box around a character, in the space its matrix leads to
	bool characterBounds(const Character &ch, const Common::String &path, const SWFMatrix &matrix, float box[4], int depth) const;
	bool hits(const Common::Array<Placement> &list, float x, float y, const Common::String &path, int depth) const;
	void searchButton(const Common::Array<Placement> &list, float x, float y, const Common::String &path,
			int depth, int &found, Common::String &foundPath) const;
	uint scanTimeline(uint32 pos, uint32 end, Common::Array<ActionBlock> &actions, Common::Array<Label> &labels);
	uint clipFrame(const Common::String &path) const;
	uint32 hashList(const Common::Array<Placement> &list, const Common::String &path, uint32 hash, int depth) const;
	void parseShape(const byte *p, uint32 len, int version);
	void parseBitmap(int tag, const byte *p, uint32 len);
	void parseLossless(int tag, const byte *p, uint32 len);
	void parseFont(int tag, const byte *p, uint32 len);
	void parseText(int tag, const byte *p, uint32 len);
	void parseButton(int tag, const byte *p, uint32 len);

	void buildDisplayList(uint32 pos, uint32 end, uint frame, Common::Array<Placement> &list) const;
	void advanceDisplayList(uint32 &pos, uint32 end, uint &current, uint frame, Common::Array<Placement> &list) const;

	// How far buildDisplayList() got on each timeline, by where its tags start
	struct DisplayCursor {
		bool valid = false;
		uint32 end = 0;
		uint32 pos = 0;
		uint current = 1;
		uint frame = 0;
		Common::Array<Placement> list;
	};
	mutable Common::HashMap<uint32, DisplayCursor> _cursors;

	void drawList(const Common::Array<Placement> &list, const SWFMatrix &matrix,
			const SWFColorTransform &cxform, const Target &target, const Common::String &path, int depth);
	void drawCharacter(const Character &ch, const SWFMatrix &matrix,
			const SWFColorTransform &cxform, const Target &target, const Common::String &path, uint16 ratio, int depth);
	void drawShape(const StyleGroup &group, const uint32 *glyphColor, const SWFMatrix &matrix,
			const SWFColorTransform &cxform, const Target &target);
	void rasterize(const Common::Array<Path> &paths, bool nonZero, const Paint &paint, const Target &target);
};

} // End of namespace Director

#endif
