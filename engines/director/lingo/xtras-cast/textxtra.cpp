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

#include "graphics/fonts/macfont.h"
#include "graphics/macgui/macfontmanager.h"
#include "graphics/macgui/mactext.h"
#include "graphics/macgui/macwindowmanager.h"

#include "director/director.h"
#include "director/cast.h"
#include "director/channel.h"
#include "director/movie.h"
#include "director/score.h"
#include "director/sprite.h"
#include "director/util.h"
#include "director/castmember/xtra.h"
#include "director/lingo/lingo-object.h"
#include "director/lingo/lingo-the.h"
#include "director/lingo/xtras-cast/textxtra.h"
#include "director/window.h"

namespace Director {

namespace TextXtra {

static bool isHexDigit(byte c) {
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

static uint hexValue(byte c) {
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return c - 'a' + 10;
}

static bool isHexRun(const Common::Array<byte> &data, uint32 pos, uint32 digits) {
	if (pos + digits > data.size())
		return false;
	for (uint32 i = 0; i < digits; i++) {
		if (!isHexDigit(data[pos + i]))
			return false;
	}
	return true;
}

static uint32 hexField(const Common::Array<byte> &data, uint32 pos, uint32 digits) {
	uint32 value = 0;
	for (uint32 i = 0; i < digits; i++)
		value = value * 16 + hexValue(data[pos + i]);
	return value;
}

// One section of the document: its id, and where its body starts and ends.
struct Section {
	uint32 id = 0;
	uint32 count = 0;
	uint32 start = 0;
	uint32 end = 0;
};

// Walk the section chain. A section is 0x03, a 4-digit hex id, an 8-digit hex
// length and an 8-digit hex count; its body runs from +21 to +20+length, and
// the next section starts there.
static Common::Array<Section> readSections(const Common::Array<byte> &data) {
	Common::Array<Section> out;
	uint32 size = data.size();

	uint32 pos = 20;
	while (pos + 21 <= size && !(data[pos] == 0x03 && isHexRun(data, pos + 1, 20)))
		pos++;

	while (pos + 21 <= size && data[pos] == 0x03 && isHexRun(data, pos + 1, 20)) {
		Section s;
		s.id = hexField(data, pos + 1, 4);
		uint32 len = hexField(data, pos + 5, 8);
		s.count = hexField(data, pos + 13, 8);
		if (len < 1 || pos + 20 + len > size)
			break;

		s.start = pos + 21;
		s.end = pos + 20 + len;
		out.push_back(s);
		pos += 20 + len;
	}

	return out;
}

// The numbers in a section body. A value is 0x01 or 0x02 followed by hex
// digits; 0x81/0x82 repeat the one before them once or twice, and 0xc1/0xc2
// repeat it as often as the byte after them says. A blob (0x00 length ','
// bytes) counts as one value and is skipped here -- only the font table and
// the text hold those, and both are read on their own.
//
// `perSlot` is for the two sections that are not value streams at all but
// tables of two-field entries, a character offset and a record number. There
// a repeat byte stands for exactly ONE field however high its low nibble is,
// because that nibble is the field's own type marker -- the same 0x01/0x02
// the spelled-out values carry, 0x02 for the offset and 0x01 for the number.
// Over 13482 files the markers alternate 02, 01, 02, 01 in 3951 of 3951 run
// tables and 2811 of 2811 paragraph tables, and reading one value per token
// makes every one of them come out with `count` entries, ascending offsets
// and in-range record numbers. Expanding the nibble instead breaks 116 run
// tables and 31 paragraph tables, and no table in the corpus carries a
// 0xc1/0xc2, whose count is explicit and stays honoured either way.
//
// In the style records of section 0006 the nibble really is a count, which
// is why this is a flag rather than a change for everyone: the white run
// background is stored there as one 0xffff plus two repeat bytes, and only
// expanding them puts the font, the colour and the point size on the offsets
// the records are read at.
static Common::Array<int32> sectionValues(const Common::Array<byte> &data, const Section &sec, bool perSlot = false) {
	Common::Array<int32> out;
	uint32 i = sec.start;

	while (i < sec.end) {
		byte c = data[i];

		if (c == 0x01 || c == 0x02) {
			uint32 j = i + 1;
			bool negative = (j < sec.end && data[j] == '-');
			if (negative)
				j++;

			int32 value = 0;
			uint32 digits = 0;
			while (j < sec.end && isHexDigit(data[j]) && digits < 8) {
				value = value * 16 + hexValue(data[j]);
				j++;
				digits++;
			}

			out.push_back(negative ? -value : value);
			i = j;
		} else if (c == 0x81 || c == 0x82) {
			int32 last = out.empty() ? 0 : out.back();
			for (int n = perSlot ? 1 : (c & 0xf); n > 0; n--)
				out.push_back(last);
			i++;
		} else if ((c == 0xc1 || c == 0xc2) && i + 1 < sec.end) {
			int32 last = out.empty() ? 0 : out.back();
			for (int n = data[i + 1]; n > 0; n--)
				out.push_back(last);
			i += 2;
		} else if (c == 0x00) {
			uint32 j = i + 1;
			uint32 len = 0;
			uint32 digits = 0;
			while (j < sec.end && isHexDigit(data[j]) && digits < 6) {
				len = len * 16 + hexValue(data[j]);
				j++;
				digits++;
			}

			if (digits == 0 || j >= sec.end || data[j] != ',')
				break;

			out.push_back(0);
			i = j + 1 + len;
		} else {
			i++;
		}
	}

	return out;
}

// XMED payload is an ASCII-hex serialized Hermes-Paige document:
// "FFFF" header, then sections, each 0x03, a 4-digit hex id, an 8-digit hex
// length and an 8-digit hex count, then a body; the next section starts
// 20 + length bytes after the 0x03. Section 0002 holds the text, as
// 0x00 <hex length> ',' <text>.
//
// A long text is split over several 0002 sections, and the count field then
// gives the character offset the piece starts at. TKKG 14's sound play lists
// need them: sc01 holds 4410 characters in two pieces, sc31 17819 in six.
// Reading only the first piece cut the list off mid-entry, so it no longer
// parsed and the scene held on its first frame waiting for a sequence that
// never started.
bool decodeXMED(const Common::Array<byte> &data, Common::String &text) {
	uint32 size = data.size();
	if (size < 4 || memcmp(data.data(), "FFFF", 4) != 0)
		return false;

	text.clear();

	// The header fields in front of the first section vary in length, so look
	// for the first thing that is shaped like a section header.
	uint32 pos = 20;
	while (pos + 21 <= size && !(data[pos] == 0x03 && isHexRun(data, pos + 1, 20)))
		pos++;

	uint32 sections = 0;
	bool hasTextSection = false;
	while (pos + 21 <= size && data[pos] == 0x03 && isHexRun(data, pos + 1, 20)) {
		uint32 id = hexField(data, pos + 1, 4);
		uint32 sectionLen = hexField(data, pos + 5, 8);
		if (sectionLen < 1 || pos + 20 + sectionLen > size)
			break;

		sections++;
		if (id == 0x0002) {
			hasTextSection = true;
			uint32 j = pos + 21;
			if (j < size && data[j] == 0x00) {
				j++;
				uint32 len = 0;
				int digits = 0;
				while (j < size && isHexDigit(data[j]) && digits < 6) {
					len = len * 16 + hexValue(data[j]);
					j++;
					digits++;
				}
				if (digits > 0 && j < size && data[j] == ',' && j + 1 + len <= size)
					text += Common::String((const char *)&data[j + 1], len);
			}
		}

		pos += 20 + sectionLen;
	}

	if (!text.empty())
		return true;

	// No usable section chain: fall back to the first blob that reads as text.
	for (uint32 i = 0; i + 2 < size; i++) {
		if (data[i] != 0x00)
			continue;

		uint32 j = i + 1;
		uint32 len = 0;
		int digits = 0;
		while (j < size && isHexDigit(data[j]) && digits < 6) {
			len = len * 16 + hexValue(data[j]);
			j++;
			digits++;
		}

		if (digits == 0 || len == 0 || j >= size || data[j] != ',')
			continue;
		j++;

		if (j + len > size)
			continue;

		uint32 printable = 0;
		for (uint32 k = 0; k < len; k++) {
			byte c = data[j + k];
			if ((c >= 0x20 && c <= 0x7e) || c >= 0x80 || c == '\r' || c == '\n' || c == '\t')
				printable++;
		}

		if (printable * 5 < len * 4)
			continue;

		text = Common::String((const char *)&data[j], len);
		return true;
	}

	// An empty document has no 0002 section at all, but it is still a
	// document with fonts and styles: Ritter Rost 2's name field.
	if (sections > 0 && !hasTextSection) {
		text.clear();
		return true;
	}
	return false;
}

// The Pascal strings in a section body, one per blob that holds one. The font
// table keeps two blobs per font, the name in the first and an empty one after
// it, so only the ones that read as a name are taken.
static Common::Array<Common::String> sectionNames(const Common::Array<byte> &data, const Section &sec) {
	Common::Array<Common::String> out;
	uint32 i = sec.start;

	while (i < sec.end) {
		if (data[i] != 0x00) {
			i++;
			continue;
		}

		uint32 j = i + 1;
		uint32 len = 0;
		uint32 digits = 0;
		while (j < sec.end && isHexDigit(data[j]) && digits < 6) {
			len = len * 16 + hexValue(data[j]);
			j++;
			digits++;
		}

		if (digits == 0 || j >= sec.end || data[j] != ',' || j + 1 + len > sec.end)
			break;

		const byte *blob = &data[j + 1];
		if (len > 1 && blob[0] > 0 && blob[0] < len)
			out.push_back(Common::String((const char *)blob + 1, blob[0]));

		i = j + 1 + len;
	}

	return out;
}

// The styles the document was authored with. Section 0006 holds one record per
// style behind a single leading value, so the record size follows from the
// count; it is 81 in a document Director 7 wrote and 83 or 84 in the ones the
// games ship, and from 83 on every field from the colour on sits two places
// higher. Section 0004 pairs a character offset with a style number, 0008
// names the fonts, 0000 carries the member's background colour and 0007 the
// paragraph alignment. Field map and evidence: memory director-paige-style-runs.
// A style record can start before the section body does -- TKKG 10's title
// documents have no lead-in value at all, so their first record is clipped by
// one at the front and its font number is simply not there. Reading a field
// outside the section yields 0, which is what an absent field means everywhere
// else in these records.
static int32 styleValue(const Common::Array<int32> &values, int32 start, int32 offset) {
	int32 i = start + offset;
	return (i >= 0 && i < (int32)values.size()) ? values[i] : 0;
}

// Neither anchor has to find every record. A style nobody uses can carry no
// point size and a coloured background at the same time, and then nothing marks
// it -- TKKG 13's and 14's credits are full of those. What the anchors do give
// is fixed points, and the distance between two of them says how many records
// lie in between: a gap of twice the usual record length holds two.
//
// Numbering them that way is enough, because the records left unplaced are
// exactly the unused ones. Over the 632 documents that neither anchor resolves
// -- 165 in TKKG, 467 across Loewenzahn -- every style the run list names lands
// on an anchor, 632 of 632, no exception. The boundaries filled in between are
// approximate by a value or two and belong to styles nobody asks for, whereas
// before this the whole document was thrown away and its text drawn in the
// system font at 12 point.
//
// With this layer both corpora read completely: TKKG 2804 of 2804 and
// Loewenzahn 5969 of 5969, against 2292 and 5368 before any of it.
static bool placeStyleRecords(const Common::Array<int32> &values,
		const Common::Array<int32> &sizeStarts, const Common::Array<int32> &bgStarts,
		uint32 count, Common::Array<int32> &out) {
	Common::Array<int32> anchors = sizeStarts;
	for (uint32 i = 0; i < bgStarts.size(); i++) {
		bool seen = false;
		for (uint32 j = 0; j < sizeStarts.size(); j++) {
			if (sizeStarts[j] == bgStarts[i]) {
				seen = true;
				break;
			}
		}
		if (!seen)
			anchors.push_back(bgStarts[i]);
	}

	if (anchors.empty() || anchors.size() >= count)
		return false;

	Common::sort(anchors.begin(), anchors.end());

	// The usual record length is the shortest distance between two neighbours:
	// the lengths vary only in their trailing padding, so the shortest is the
	// one with none, and rounding a gap against it is what counts the records.
	int32 total = (int32)values.size();
	int32 stride = 0;
	for (uint32 i = 0; i + 1 < anchors.size(); i++) {
		int32 gap = anchors[i + 1] - anchors[i];
		if (gap >= 45 && (!stride || gap < stride))
			stride = gap;
	}
	int32 tail = total - anchors[anchors.size() - 1];
	if (tail >= 45 && (!stride || tail < stride))
		stride = tail;
	if (stride <= 0)
		return false;

	out.clear();

	int32 lead = anchors[0];
	int32 leadCount = (lead + stride / 2) / stride;
	for (int32 j = 0; j < leadCount; j++)
		out.push_back(lead * j / leadCount);

	for (uint32 i = 0; i < anchors.size(); i++) {
		out.push_back(anchors[i]);

		int32 next = (i + 1 < anchors.size()) ? anchors[i + 1] : total;
		int32 span = next - anchors[i];
		int32 inGap = (span + stride / 2) / stride;
		for (int32 j = 1; j < inGap; j++)
			out.push_back(anchors[i] + span * j / inGap);
	}

	if (out.size() != count)
		return false;

	for (uint32 i = 0; i < count; i++) {
		int32 end = (i + 1 < count) ? out[i + 1] : total;
		if (end - out[i] < 45)
			return false;
	}

	return true;
}

// Where the paragraph records start. One is 56 values long, and 5 more for each
// of its tab stops: value 30 counts them and they come right after it. Over
// 2379 documents of Kommissar Kugelblitz, Biolab and Ritter Rost 2 that comes
// out even in 2359; the others get an empty list here.
enum {
	kParagraphValues = 56,
	kParagraphLineHeight = 8,
	kParagraphTabCount = 30,
	kTabValues = 5
};

static Common::Array<uint32> placeParagraphRecords(const Common::Array<int32> &values, uint32 count) {
	Common::Array<uint32> starts;
	uint32 pos = 0;

	for (uint32 i = 0; i < count; i++) {
		if (pos + kParagraphValues > values.size())
			return Common::Array<uint32>();
		int32 tabs = values[pos + kParagraphTabCount];
		if (tabs < 0 || tabs > 32)
			return Common::Array<uint32>();
		starts.push_back(pos);
		pos += kParagraphValues + tabs * kTabValues;
	}

	return pos == values.size() ? starts : Common::Array<uint32>();
}

// The line height and the tab stops of each run of paragraphs. The keys of the
// decoder in Kommissar Kugelblitz are lettered by one text with a tab from key
// to key and lines 39 pixels apart; without either all letters stood in a heap
// in the corner of the keyboard.
static void readParagraphRuns(const Common::Array<int32> &values, const Common::Array<uint32> &starts,
		const Common::Array<int32> &runs, StyleRuns &out) {
	for (uint32 i = 0; i + 1 < runs.size(); i += 2) {
		if (runs[i] < 0 || runs[i + 1] < 0 || (uint32)runs[i + 1] >= starts.size())
			continue;

		uint32 pos = starts[runs[i + 1]];
		ParagraphRun run;
		run.offset = runs[i];
		if (values[pos + kParagraphLineHeight] > 0 && values[pos + kParagraphLineHeight] < 1000)
			run.lineHeight = values[pos + kParagraphLineHeight];

		int32 tabs = values[pos + kParagraphTabCount];
		uint32 tab = pos + kParagraphTabCount + 1;
		for (int32 t = 0; t < tabs; t++, tab += kTabValues)
			if (values[tab] != 0 && values[tab + 1] > 0)
				run.tabStops.push_back(values[tab + 1]);
		// They are stored in the order they were made
		Common::sort(run.tabStops.begin(), run.tabStops.end());
		run.defaultTab = CLIP<int32>(values[tab], 0, 1000);

		out.paragraphs.push_back(run);
	}
}

bool readXMEDStyles(const Common::Array<byte> &data, StyleRuns &out) {
	Common::Array<Section> sections = readSections(data);
	if (sections.empty())
		return false;

	Common::Array<Common::String> fonts;
	Common::Array<int32> styleValues, runValues, paraRunValues, paraValues;
	uint32 styleCount = 0, paraCount = 0;

	for (auto &sec : sections) {
		switch (sec.id) {
		case 0x0000: {
				Common::Array<int32> v = sectionValues(data, sec);
				if (v.size() > 33) {
					out.bgR = (v[31] >> 8) & 0xff;
					out.bgG = (v[32] >> 8) & 0xff;
					out.bgB = (v[33] >> 8) & 0xff;
				}
			}
			break;
		case 0x0004:
			runValues = sectionValues(data, sec, true);
			break;
		case 0x0005:
			paraRunValues = sectionValues(data, sec, true);
			break;
		case 0x0006:
			styleValues = sectionValues(data, sec);
			styleCount = sec.count;
			break;
		case 0x0007:
			paraValues = sectionValues(data, sec);
			paraCount = sec.count;
			break;
		case 0x0008:
			fonts = sectionNames(data, sec);
			break;
		default:
			break;
		}
	}

	// Alignment lives in the paragraph record that the first paragraph run
	// points at -- not in the first record, which the probe showed staying at
	// the default while the second one carried the change.
	if (paraCount && paraValues.size() >= paraCount && paraRunValues.size() >= 2) {
		uint32 index = (uint32)MAX<int32>(0, paraRunValues[1]);
		Common::Array<uint32> starts = placeParagraphRecords(paraValues, paraCount);
		if (!starts.empty()) {
			if (index < paraCount)
				out.align = paraValues[starts[index]];
			readParagraphRuns(paraValues, starts, paraRunValues, out);
		} else {
			uint32 paraSize = paraValues.size() / paraCount;
			if (paraSize && index < paraCount)
				out.align = paraValues[index * paraSize];
		}
	}

	if (!styleCount || styleValues.size() < styleCount + 1)
		return false;

	// The style records are NOT all the same length: over 525 distinct documents
	// -- 147 in seven TKKG titles, 378 across Loewenzahn, Biolab, Ritter Rost 2
	// and Steinzeit -- they run 80 to 85 values, and the length varies inside a
	// single document (TKKG 13's title card: 81, 81, 83, 83, 83, 83, 81, 81, 83,
	// 83, 83). What differs is the trailing padding. Dividing the section evenly
	// therefore locates them only where the lengths average out, 220 of the 525,
	// and lands on the wrong boundaries in six of those.
	//
	// What does mark a record is its point size, a 16.16 fixed-point number at
	// offset 21. A value that is a positive multiple of 65536 standing for a
	// sane point size is that field and almost nothing else, so each one found
	// starts a record 21 values earlier. Checked against the documents that do
	// divide evenly, where the boundaries are known: 15 of 15 reproduced exactly,
	// no record missed and none invented. The lead-in before the first record is
	// not always one value either -- Loewenzahn's abspann has records starting at
	// offset 0 -- which is the second thing the even division gets wrong.
	Common::Array<int32> starts;
	for (uint32 i = 21; i < styleValues.size(); i++) {
		int32 v = styleValues[i];
		if (v > 0 && (v % 65536) == 0 && (v >> 16) <= 400)
			starts.push_back((int32)i - 21);
	}

	// A style nobody uses can carry size 0 and then has no such field, which is
	// how TKKG 10's two title documents lose a record each. The second anchor
	// does not depend on the style being used: the run background sits at
	// offsets 15 to 17, framed by zeroes at 14 and 18 to 20. Over the 12170
	// records whose boundaries the size anchor does give, those four fields hold
	// white and zero in 100% of them, and taken as the anchor they reproduce
	// every one of those 2172 documents exactly -- 2172 identical, none
	// deviating -- while placing 467 more.
	//
	// It is a colour, though, not a constant, and requiring white is what still
	// loses 165 TKKG and 438 Loewenzahn documents: TKKG 13's and 14's credits
	// hold unused styles that carry no point size AND a coloured background
	// (0xfe00, 0x9d00, 0xfe00), so neither anchor fires on them. Relaxing the
	// test to "any non-zero triple" does not work either -- the ascent/descent/
	// leading triple at offsets 3 to 5 has the same shape, twelve values before
	// every real record, and a background channel may itself be 0 (confirmed in
	// TextXtra.x32's colour parser: a zero channel is stored as plain 0).
	Common::Array<int32> whites;
	for (int32 i = 0; i + 2 < (int32)styleValues.size(); i++) {
		if (styleValues[i] != 0xffff || styleValues[i + 1] != 0xffff || styleValues[i + 2] != 0xffff)
			continue;

		int32 start = i - 15;
		if (styleValue(styleValues, start, 14) || styleValue(styleValues, start, 18)
				|| styleValue(styleValues, start, 19) || styleValue(styleValues, start, 20))
			continue;

		whites.push_back(start);
	}

	// The even division stays as the last resort, which is what this did before
	// either anchor existed. The three together read 2657 of TKKG's 2804
	// documents and 5531 of Loewenzahn's 5969, against 2292 and 5368 without the
	// white one.
	uint32 recordSize = (styleValues.size() - 1) / styleCount;
	Common::Array<int32> placed;
	if (starts.size() != styleCount) {
		if (whites.size() == styleCount) {
			starts = whites;
		} else if (placeStyleRecords(styleValues, starts, whites, styleCount, placed)) {
			starts = placed;
		} else if (recordSize * styleCount + 1 == styleValues.size() && recordSize >= 45) {
			starts.clear();
			for (uint32 i = 0; i < styleCount; i++)
				starts.push_back(1 + (int32)(i * recordSize));
		} else {
			debugC(3, kDebugText, "readXMEDStyles(): cannot place %d style records in %d values: "
					"%d carry a point size, %d a white run background, and they do not divide "
					"evenly either (record size %d, %d left over); leaving the styles unread",
					styleCount, (int)styleValues.size(), (int)starts.size(), (int)whites.size(),
					recordSize, (int)styleValues.size() - (int)(recordSize * styleCount + 1));
			return false;
		}
	}

	Common::Array<TextStyle> styles;
	for (uint32 i = 0; i < styleCount; i++) {
		int32 start = starts[i];
		int32 avail = (i + 1 < starts.size() ? starts[i + 1] : (int32)styleValues.size()) - start;
		if (avail < 45) {
			debugC(3, kDebugText, "readXMEDStyles(): style record %d holds only %d values; "
					"leaving the styles unread", i, avail);
			return false;
		}

		// Everything up to the size reads the same whatever the record is long:
		// the white run background at offsets 15 to 17 comes out in 100% of
		// 8000-odd records at every length from 77 to 86, which is what makes
		// the font, the colour and the size safe to read at fixed offsets --
		// and what the second anchor above is built on. The fields go through
		// styleValue() because a clipped first record has none at offset 0.
		TextStyle style;

		int32 font = styleValue(styleValues, start, 0);
		style.font = (font >= 0 && (uint32)font < fonts.size()) ? fonts[font] : Common::String();
		style.size = (uint16)(styleValue(styleValues, start, 21) >> 16);
		style.r = (styleValue(styleValues, start, 11) >> 8) & 0xff;
		style.g = (styleValue(styleValues, start, 12) >> 8) & 0xff;
		style.b = (styleValue(styleValues, start, 13) >> 8) & 0xff;

		// Past the size the record does move, so the emphasis has to be located
		// rather than assumed. An 84-value record carries one value more
		// between the size and the rest, and a field that nearly every record
		// fills moves with it: it sits at offset 33 for lengths 77 to 83 (97 to
		// 100% of them, and 34 empty) and at offset 34 for length 84 (92 to 98%,
		// and 33 empty), never at both. Reading that field is also what works
		// for the last record of a section, whose length the boundaries do not
		// give. Where neither is filled the record is something else again --
		// lengths 85 and 86 fill 31 and 36 instead -- and the emphasis is left
		// off rather than taken from a guessed offset.
		//
		// The emphasis is a tri-state of 0, 1 and -1, and -1 is not "set":
		// TKKG 13's title card has two styles in the same font at the same size
		// differing in nothing but this field, one holding 1 and the other -1,
		// which only reads as a bold/not-bold pair. Taking any non-zero as set
		// turns those into bold.
		//
		// That the three offsets mean bold, italic and underline is inherited
		// and unproven. It is at least not absurd: where the offsets shift the
		// values come out a clean 0/1 with no -1 at all.
		if (avail >= 48) {
			int32 em = styleValue(styleValues, start, 33) ? 42
					: (styleValue(styleValues, start, 34) ? 43 : 0);
			if (em)
				style.slant = (styleValue(styleValues, start, em) > 0 ? Graphics::kMacFontBold : 0)
						| (styleValue(styleValues, start, em + 1) > 0 ? Graphics::kMacFontItalic : 0)
						| (styleValue(styleValues, start, em + 2) > 0 ? Graphics::kMacFontUnderline : 0);
		}

		if (!style.size)
			style.size = 12;

		styles.push_back(style);
	}

	// Section 0004 is a flat list of (character offset, style number) pairs,
	// with a last entry one past the end of the text.
	for (uint32 i = 0; i + 1 < runValues.size(); i += 2) {
		uint32 index = (uint32)runValues[i + 1];
		if (index >= styles.size()) {
			// Dropping one silently is how TKKG 10's title card lost the run
			// that sets its second line, and nothing in the log said so: the
			// member simply drew that line in the style of the one before it.
			debugC(3, kDebugText, "readXMEDStyles(): run %d starts at character %d and names style %d, "
					"but the document holds %d; leaving the run out",
					i / 2, runValues[i], index, (int)styles.size());
			continue;
		}

		StyleRun run;
		run.offset = (uint32)MAX<int32>(0, runValues[i]);
		run.style = styles[index];
		out.runs.push_back(run);
	}

	return !out.runs.empty();
}

// The document header in front of the text: "FFFF", a 16-digit hex field, then
// fields led by control bytes -- 0x01, 0x03, and a run of 0x02 ones. The second
// 0x02 field holds flags, in hex like everything else. Bit 0x100 is set when
// the text was typed on Windows: its high bytes are then Windows-1252, and
// without it they are Mac Roman, whatever the container is. Across the TKKG
// titles 104 Windows texts carry 101 and 792 Mac ones 1 or 10000001, with no
// exception either way; TKKG 7 has both kinds in one movie.
static bool readXMEDFlags(const Common::Array<byte> &data, uint32 &flags) {
	uint32 size = data.size();
	uint32 i = 20;
	if (size <= i || data[i] != 0x01)
		return false;

	while (i < size && data[i] != 0x03)
		i++;
	while (i < size && data[i] != 0x02)
		i++;
	if (i >= size)
		return false;

	// Skip the first 0x02 field, read the second one.
	i++;
	while (i < size && data[i] != 0x02)
		i++;
	if (i >= size)
		return false;
	i++;

	uint32 value = 0;
	int digits = 0;
	while (i < size && isHexDigit(data[i]) && digits < 8) {
		value = value * 16 + hexValue(data[i]);
		i++;
		digits++;
	}
	if (digits == 0 || i >= size || data[i] != 0x02)
		return false;

	flags = value;
	return true;
}

// The member's own rectangle, as Director writes a rect: top, left, bottom,
// right, at offsets 28 to 44 of the Xtra's payload.
//
// What this gets handed is `XtraCastMember::_xtraData`, which starts *after*
// the member's symbol header -- a BE32 length, the symbol itself, and a BE32
// payload length, twelve bytes in all for "text". A census taken on the whole
// 'CASt' block instead put the rectangle at 40..52 and found a four-character
// code at offset 4; in the payload the code is not there at all (it is the
// symbol, and the promotion table has already matched it), and 40 is the
// rectangle's last field. Reading it that way made every member fail the
// check, which cost TKKG 13 its title, Steinzeit its lexicon text, Loewenzahn
// 7 its high score list, and TKKG 14 a crash: `the pageHeight of member` fell
// back on the authored height, that height was 0, and the notebook divided by
// it. The two numbers the older code read -- offset 36 and offset 40 -- were
// the height and the width all along.
//
// Measured over the payloads of TKKG 13 and 14: 351 members whose symbol is
// "text", 349 with a plausible rectangle this way.
bool parseXtraData(const Common::Array<byte> &data, Common::Rect &rect) {
	if (data.size() < 44)
		return false;

	int32 top = READ_BE_INT32(&data[28]);
	int32 left = READ_BE_INT32(&data[32]);
	int32 bottom = READ_BE_INT32(&data[36]);
	int32 right = READ_BE_INT32(&data[40]);
	if (top != 0 || left != 0 || right <= 0 || bottom <= 0
			|| right > 0x4000 || bottom > 0x4000)
		return false;

	rect = Common::Rect((int16)right, (int16)bottom);
	return true;
}

CastMember *createCastMember(Cast *cast, uint16 castId, XtraCastMember *xtra) {
	return new TextXtraCastMember(cast, castId, *xtra);
}

} // End of namespace TextXtra

// Take the document at its word. It names its fonts ("Arial", "AvantGarde",
// "Cooper Black"); a name the manager holds a family for resolves to that
// family, and every other one is registered so that getFont() can substitute
// for it.
//
// This used to accept only names with a family and send the rest to the system
// font, because a Windows name resolved to an id with no glyphs behind it and
// TKKG 7's Steckbrief came out as "Schlo? Hohenblaubl?then". That is no longer
// where it ends: a substitute is drawn by code point now, so the accented
// characters survive. What the detour cost instead was the metrics. The system
// font is Chicago, a display face, and Loewenzahn 8's "Wo ist was?" sizes every
// title box to its own string in Arial: measured in Chicago, eight of its
// fourteen titles came out 5 to 16 per cent too wide and wrapped out of a box
// one line high. Liberation Sans, which getFont() substitutes, is metrically
// compatible with Arial, so the author's line breaks come back.
static int fontIdFor(const Common::String &name) {
	if (name.empty())
		return Graphics::kMacFontSystem;

	// A name the manager already knows keeps its id; an unknown one gets one.
	return g_director->_wm->_fontMan->registerFontName(name);
}

TextXtraCastMember::TextXtraCastMember(Cast *cast, uint16 castId, XtraCastMember &source)
		: CastMember(cast, castId) {
	// Not kCastText: the engine casts kCastText members to TextCastMember
	_type = kCastXtra;

	Common::Rect rect;
	if (TextXtra::parseXtraData(source.getXtraData(), rect))
		_initialRect = rect;

	// The payload opens with the authored editable flag: 54 of 9836 members
	// in the corpus set it, all of them input fields ("input", "nameInputMember",
	// "UserNameInput-Editible", Ritter Rost 2's "NamensText").
	const Common::Array<byte> &payload = source.getXtraData();
	if (payload.size() >= 4)
		_editable = READ_BE_UINT32(payload.data()) != 0;
	// ... and goes on with the box type: 0 adjusts to the text, 2 is fixed
	if (payload.size() >= 8)
		_fixedBox = READ_BE_UINT32(&payload[4]) == 2;
}

TextXtraCastMember::TextXtraCastMember(Cast *cast, uint16 castId, TextXtraCastMember &source)
		: CastMember(cast, castId) {
	_type = kCastXtra;
	_initialRect = source._initialRect;
	_boundingRect = source._boundingRect;
	_text = source._text;
	_ftext = source._ftext;
	_styles = source._styles;
	_scroll = source._scroll;
	_editable = source._editable;
	_fixedBox = source._fixedBox;
	_loaded = source._loaded;
	if (cast == source._cast)
		_children = source._children;
}

// _text carries the characters, _ftext the same characters with one of MacText's
// formatting codes in front of every style run. Whoever changes _text has to
// come through here, or the member keeps drawing the text it was authored with.
void TextXtraCastMember::buildFormattedText() {
	_ftext.clear();

	for (uint i = 0; i < _styles.runs.size(); i++) {
		uint32 from = _styles.runs[i].offset;
		if (from >= _text.size())
			break;

		uint32 to = (i + 1 < _styles.runs.size()) ? _styles.runs[i + 1].offset : _text.size();
		to = MIN<uint32>(to, _text.size());
		if (to <= from)
			continue;

		const TextXtra::TextStyle &s = _styles.runs[i].style;
		int fontId = fontIdFor(s.font);

		// The colour components are Mac RGBColor fields, 16 bit each, and the
		// parser keeps their HIGH byte: MacFontRun::setValues() computes
		// findBestColor(palinfo1 >> 8, ...). Stxt passes the file's uint16 values
		// straight through for that reason (stxt.cpp). readXMEDStyles() has
		// already reduced them to 8 bit, so shift them back up -- written as 8-bit
		// values every component came out >> 8 == 0, which is black, and every
		// styled text Xtra in every title was drawn black: TKKG 13's title card is
		// authored white, Loewenzahn 7 colours its own high score line red through
		// setChunkField(), and both came out the same black.
		_ftext += Common::String::format("\001\016%04x%02x%04x%04x%04x%04x",
				fontId, s.slant, s.size, s.r << 8, s.g << 8, s.b << 8);

		for (uint32 c = from; c < to; c++) {
			// A \001 in the text has to be doubled, or MacText reads it as the
			// start of a code of our own.
			if (_text[c] == '\001')
				_ftext += '\001';
			_ftext += _text[c];
		}

		// The resolved id and the language it is registered under decide which
		// glyph table MacText draws the run from: a font registered as Japanese
		// has no umlauts, which is how TKKG 7's Steckbrief lost them.
		debugC(4, kDebugText, "TextXtraCastMember::buildFormattedText(): run at %d: font '%s' -> id %d (language %d), %d pt, slant %d, RGB(%d, %d, %d)",
				from, s.font.c_str(), fontId,
				(int)g_director->_wm->_fontMan->getFontLanguage(fontId),
				s.size, s.slant, s.r, s.g, s.b);
	}
}

void TextXtraCastMember::load() {
	if (_loaded)
		return;

	for (auto &it : _children) {
		if (it.tag != MKTAG('X', 'M', 'E', 'D'))
			continue;

		if (!_cast->getArchive()->hasResource(it.tag, it.index)) {
			warning("TextXtraCastMember::load(): XMED %d not found", it.index);
			break;
		}
		Common::SeekableReadStreamEndian *r = _cast->getArchive()->getResource(it.tag, it.index);
		Common::Array<byte> data(r->size());
		r->read(data.data(), r->size());
		delete r;

		Common::String text;
		if (TextXtra::decodeXMED(data, text)) {
			// The bytes belong to the machine the text was typed on, not to the
			// platform we present as, and not to the container either. TKKG 9
			// is a Windows game whose movies are Mac containers; decoded with
			// getPlatformEncoding() its credits turned "Übersetzung" into
			// "†bersetzung". The file's encoding fixed that, but TKKG 7 is all
			// Windows containers and still holds Mac texts: its Steckbrief read
			// "Schlo§" and "t?tlichen". The header says which it is; without a
			// readable header, fall back to the file.
			Common::CodePage encoding = _cast->getFileEncoding();
			uint32 flags;
			if (TextXtra::readXMEDFlags(data, flags))
				encoding = getEncoding((flags & 0x100) ? Common::kPlatformWindows : Common::kPlatformMacintosh,
						g_director->getLanguage());
			_text = Common::U32String(text, encoding);
			debugC(3, kDebugText, "TextXtraCastMember::load(): XMED %d: '%s'", it.index, text.c_str());

			// Hand MacText the authored styles the way Stxt does, one
			// formatting code per run (see stxt.cpp).
			TextXtra::StyleRuns styles;
			if (TextXtra::readXMEDStyles(data, styles)) {
				_styles = styles;
				buildFormattedText();

				// Name the first run as well. The per-run line below sits on level
				// 4 and buries a screen in thousands of lines; what a round of
				// screenshots actually needs is one line saying which font and
				// which colour the document asked for.
				const TextXtra::TextStyle &f = styles.runs[0].style;
				debugC(3, kDebugText, "TextXtraCastMember::load(): %d style runs, background RGB(%d, %d, %d), align %d; first run '%s' %d pt RGB(%d, %d, %d) slant %d",
						(int)styles.runs.size(), styles.bgR, styles.bgG, styles.bgB, styles.align,
						f.font.c_str(), f.size, f.r, f.g, f.b, f.slant);
			} else {
				// Say so. A member whose styles do not read keeps no font, size
				// or colour at all, and createWidget() then draws it in the
				// system font at 12 point -- which looks like a small font
				// rather than like a document that was never parsed. TKKG 13's
				// title card is such a member (LoginLng.cxt member 14, 698x155,
				// authored in EurostileT-Medi) and spent a round being read as
				// a font problem.
				warning("TextXtraCastMember::load(): cast %d: XMED %d holds text but no readable styles; "
						"it will be drawn in the system font at 12 point", _castId, it.index);
			}
		} else {
			warning("TextXtraCastMember::load(): XMED %d not decoded", it.index);
		}
		break;
	}

	_loaded = true;
}

// A box of fixed size is as high as the member says, whatever height the score
// still has from before. The one with the letters for the decoder's keys in
// Kommissar Kugelblitz is 240 high and 201 in the score, where its last line,
// the key "neu", was cut off. Kept to text with a line height of its own, the
// only kind this is known from.
Common::Rect TextXtraCastMember::getBbox(int16 currentWidth, int16 currentHeight) {
	if (_fixedBox && currentHeight > 0 && currentHeight < _initialRect.height()) {
		load();
		for (auto &paragraph : _styles.paragraphs) {
			if (paragraph.lineHeight > 0) {
				currentHeight = _initialRect.height();
				break;
			}
		}
	}
	return CastMember::getBbox(currentWidth, currentHeight);
}

Graphics::MacWidget *TextXtraCastMember::createWidget(Common::Rect &bbox, Channel *channel, SpriteType spriteType) {
	if (!bbox.width() || !bbox.height())
		return nullptr;

	// The document says which font, size, colour and face each run carries and
	// what the member's background is; load() turned that into _ftext. Without
	// it -- a document whose styles would not read -- fall back to the plain
	// text in the system font.
	Graphics::MacFont macFont(1, 12);
	if (!_styles.runs.empty()) {
		const TextXtra::TextStyle &first = _styles.runs[0].style;
		macFont = Graphics::MacFont(fontIdFor(first.font), first.size, first.slant);
	}

	Graphics::TextAlign align = Graphics::kTextAlignLeft;
	if (_styles.align == 1)
		align = Graphics::kTextAlignCenter;
	else if (_styles.align == 2)
		align = Graphics::kTextAlignRight;

	uint32 fg = g_director->_wm->_colorBlack;
	uint32 bg = g_director->_wm->_colorWhite;
	if (!_styles.runs.empty()) {
		const TextXtra::TextStyle &first = _styles.runs[0].style;
		fg = g_director->_wm->findBestColor(first.r, first.g, first.b);
		bg = g_director->_wm->findBestColor(_styles.bgR, _styles.bgG, _styles.bgB);
	}

	// What the document asked for, against what the window manager made of it.
	// A colour that leaves readXMEDStyles() right can still arrive wrong here,
	// and without both numbers on one line there is no telling which half is at
	// fault: TKKG 13's title card is authored white and came out as a flat
	// RGB(136, 136, 136) on the stage.
	if (!_styles.runs.empty()) {
		const TextXtra::TextStyle &firstRun = _styles.runs[0].style;
		debugC(3, kDebugText, "TextXtraCastMember::createWidget(): cast %d: '%s' %d pt, fg RGB(%d, %d, %d) -> 0x%08x, bg RGB(%d, %d, %d) -> 0x%08x, maxWidth %d, bbox %dx%d",
				_castId, firstRun.font.c_str(), firstRun.size, firstRun.r, firstRun.g, firstRun.b, fg,
				_styles.bgR, _styles.bgG, _styles.bgB, bg, _initialRect.width(),
				bbox.width(), bbox.height());
	}

	Graphics::MacText *widget = new Graphics::MacText(g_director->getCurrentWindow()->getMacWindow(),
			bbox.left, bbox.top, bbox.width(), bbox.height(), g_director->_wm,
			_ftext.empty() ? _text : _ftext, &macFont,
			fg, bg, _initialRect.width(), align);

	// Line heights and tab stops go by paragraph, and a paragraph ends where
	// the text has a return
	if (!_styles.paragraphs.empty()) {
		Common::Array<Graphics::MacParagraphFormat> formats;
		uint run = 0;
		bool needed = false;
		for (uint32 i = 0; i <= _text.size(); i++) {
			if (i > 0 && _text[i - 1] != '\r' && _text[i - 1] != '\n')
				continue;
			while (run + 1 < _styles.paragraphs.size() && _styles.paragraphs[run + 1].offset <= i)
				run++;
			const TextXtra::ParagraphRun &paragraph = _styles.paragraphs[run];
			Graphics::MacParagraphFormat format;
			format.lineHeight = paragraph.lineHeight;
			format.tabStops = paragraph.tabStops;
			format.defaultTab = paragraph.defaultTab;
			needed |= format.lineHeight > 0;
			formats.push_back(format);
		}
		if (needed || _text.contains('\t')) {
			debugC(3, kDebugText, "TextXtraCastMember::createWidget(): cast %d: %d paragraphs, the first %d pixels from line to line with %d tab stops",
					_castId, (int)formats.size(), formats[0].lineHeight, (int)formats[0].tabStops.size());
			widget->setParagraphFormats(formats);
		}
	}

	// A field or a text member hands its widget an editable flag here; this
	// one never did, so every Text Xtra sprite came out read-only and a
	// keystroke had nowhere to land. Loewenzahn 7's pig race asks the player
	// for a name that way: `BehaviorScript 76 - handleinput` sits on sprite
	// 44, which shows member 75 "nameInputMember", and points
	// `the keyboardFocusSprite` at itself in beginSprite and again in every
	// prepareFrame. The five letters of a name reached the behaviour, were
	// passed on, and vanished; the high score list then showed the score with
	// an empty name.
	//
	// Three things can say the sprite is to be typed into: the score's own
	// editable flag, the member's -- authored in the payload or set from
	// Lingo, as TextCastMember::createWidget() reads it -- and the movie
	// having given this channel the keyboard focus.
	bool editable = channel->_sprite->_editable || _editable;
	Movie *movie = g_director->getCurrentMovie();
	if (!editable && movie && movie->_currentEditableTextChannel > 0) {
		Score *score = movie->getScore();
		if (score && score->getChannelById(movie->_currentEditableTextChannel) == channel)
			editable = true;
	}

	if (editable) {
		widget->setEditable(true);

		// setEditable() deliberately does not make a widget active, so the
		// same hand-off TextCastMember::createWidget() does is needed here:
		// take the focus unless another editable widget already holds it.
		Graphics::MacWidget *active = g_director->_wm->getActiveWidget();
		if (active == nullptr || !active->isEditable())
			g_director->_wm->setActiveWidget(widget);
	}

	widget->draw();
	return widget;
}

void TextXtraCastMember::updateFromWidget(Graphics::MacWidget *widget, bool spriteEditable) {
	// Typing happens at the window manager level: the widget collects the
	// keystrokes and nothing reads them back out unless the member does it
	// here. TextCastMember has done so all along; this one had no override, so
	// the letters showed on the stage and `the text of member` kept answering
	// with the authored document.
	//
	// Loewenzahn 7's pig race is where that shows: `enterHS` reads
	// `member("NameInputmember")` into `nam` and files the score under it with
	// `addProp(gGame.hs, pts, nam)`. The player's name is on the screen, and
	// the call in the log is `addProp([...], 15, "")` -- the score goes in, the
	// name is empty, and the high score list shows a number with no one next
	// to it.
	//
	// Asking the widget rather than the sprite covers both ways a Text Xtra
	// sprite becomes editable (the score's own flag and `the keyboardFocusSprite`),
	// which is the same pair createWidget() weighs up.
	if (!widget || !widget->isEditable())
		return;

	Common::U32String content = ((Graphics::MacText *)widget)->getEditedString();
	Common::U32String text;
	for (uint i = 0; i < content.size(); i++)
		text += content[i] == '\n' ? '\r' : content[i];

	if (text == _text)
		return;

	_text = text;
	// The authored runs are offsets into the text that just went away, so only
	// the first of them can still mean anything -- the same reasoning as in
	// setField(kTheText).
	if (_styles.runs.size() > 1)
		_styles.runs.resize(1);
	if (!_styles.runs.empty())
		_styles.runs[0].offset = 0;
	if (_styles.paragraphs.size() > 1)
		_styles.paragraphs.resize(1);
	buildFormattedText();
}

bool TextXtraCastMember::hasField(int field) {
	switch (field) {
	case kTheText:
	// A Text Xtra member scrolls like a field, so the scrollbar behaviours ask
	// it for its visible height and for where it is scrolled to.
	case kThePageHeight:
	case kTheScrollTop:
	// It is editable like a field too, so it also answers for its selection
	// and for the flag itself. The Spielebox's Dalli-Dalli clears the flag on
	// the member in `hideInput` (`member("inputFeld").editable = 0`, Dalli.DIR
	// castLib 3 member 29, an xtra); without the property that handler stopped
	// the movie under lingostrict, before the photo could open.
	case kTheEditable:
	case kTheSelectionField:
		return true;
	default:
		break;
	}
	return CastMember::hasField(field);
}

Datum TextXtraCastMember::getField(int field) {
	Datum d;

	switch (field) {
	case kTheCastType:
	case kTheType:
		d = Common::String("text");
		d.type = SYMBOL;
		break;
	case kTheText:
		load();
		d = _text.encode(Common::kUtf8);
		break;
	case kTheEditable:
		d = (int)_editable;
		break;
	case kTheScrollTop:
		d = _scroll;
		break;
	default:
		d = CastMember::getField(field);
		break;
	}

	return d;
}

// The text around it keeps its styles, and what is new gets the style of the
// place it is put at: that of the character it pushes along, or at the end of
// the text the one that was waiting there. Measured in Director with "Rot Blau"
// coloured red and blue over black: an X after it came out black, a Y before it
// red, and the other letters kept their colours.
void TextXtraCastMember::insertText(uint32 pos, const Common::U32String &str) {
	load();
	pos = MIN<uint32>(pos, _text.size());

	for (auto &run : _styles.runs)
		if (run.offset > pos)
			run.offset += str.size();
	for (auto &paragraph : _styles.paragraphs)
		if (paragraph.offset > pos)
			paragraph.offset += str.size();

	_text = _text.substr(0, pos) + str + _text.substr(pos);
	buildFormattedText();
	setModified(true);
}

void TextXtraCastMember::setField(int field, const Datum &d) {
	switch (field) {
	case kTheText:
		// Make sure the authored document has been read, or the styles this
		// rebuilds against are still empty.
		load();
		_text = Common::U32String(d.asString(), Common::kUtf8);
		// The authored runs are offsets into the text that just went away, so
		// only the first of them can still mean anything: a member written to
		// from Lingo draws in one format, the way a field does.
		if (_styles.runs.size() > 1)
			_styles.runs.resize(1);
		if (!_styles.runs.empty())
			_styles.runs[0].offset = 0;
		if (_styles.paragraphs.size() > 1)
			_styles.paragraphs.resize(1);
		buildFormattedText();
		setModified(true);
		return;
	case kTheEditable:
		_editable = d.asInt() != 0;
		setModified(true);
		return;
	case kTheScrollTop:
		// Only remembered and reported, as TextCastMember does it: nothing in
		// either of them moves the widget yet, that runs through scrollByLine().
		// Before this the whole property was missing, which under lingostrict
		// stopped the movie where TKKG 11, 13 and 14 reset their notebook.
		_scroll = d.asInt();
		setModified(true);
		return;
	default:
		break;
	}

	CastMember::setField(field, d);
}

// A chunk of a Text Xtra member carries the colour of the text in it, the same
// way a chunk of a field does. Loewenzahn 7's high score board is written that
// way -- member("HS_Punkte").line[a].color = rgb(200, 0, 0) picks out the row
// the player just earned -- and both HS_Punkte and HS_Namen are Xtra members,
// not fields.
//
// Only the colour, because only the colour has been asked for. Font, size and
// style would go the same way -- through the document's own style runs -- but
// nothing in the corpus writes those on an Xtra; answering "no" leaves a
// readable warning instead of a quiet wrong result.
bool TextXtraCastMember::hasChunkField(int field) {
	switch (field) {
	case kTheColor:
	case kTheForeColor:
		return true;
	default:
		break;
	}
	return false;
}

Datum TextXtraCastMember::getChunkField(int field, int start, int end) {
	Graphics::MacText *text = getShownText();

	// With no widget to ask, read the style run the chunk starts in -- that is
	// where setChunkField() put the colour, and it is what the next widget will
	// be built from.
	if (!text && !_styles.runs.empty() && start >= 0) {
		uint i = 0;
		while (i + 1 < _styles.runs.size() && _styles.runs[i + 1].offset <= (uint32)start)
			i++;

		const TextXtra::TextStyle &s = _styles.runs[i].style;
		if (field == kTheColor)
			return Datum(new ColorObject(s.r, s.g, s.b));
		return Datum((int)g_director->_wm->findBestColor(s.r, s.g, s.b));
	}

	uint32 color = text ? text->getTextColor(start, end) : getForeColor();

	switch (field) {
	case kTheColor:
		return Datum(new ColorObject((int)color));
	case kTheForeColor:
		return Datum((int)color);
	default:
		break;
	}

	return Datum();
}

// Make a style run begin exactly at `offset`, by splitting the one that covers
// it. The runs are kept in ascending order, the way the document stores them.
static void splitStyleRunAt(TextXtra::StyleRuns &styles, uint32 offset) {
	uint i = 0;
	while (i + 1 < styles.runs.size() && styles.runs[i + 1].offset <= offset)
		i++;

	// A run starts there already, or none reaches that far back to be split.
	if (styles.runs[i].offset >= offset)
		return;

	TextXtra::StyleRun tail = styles.runs[i];
	tail.offset = offset;
	styles.runs.insert_at(i + 1, tail);
}

bool TextXtraCastMember::setChunkField(int field, int start, int end, const Datum &d) {
	if (field != kTheColor && field != kTheForeColor)
		return false;

	// `the color` carries the components already; `the foreColor` is an index
	// and has to be resolved against the palette to reach the style runs.
	ColorObject *co = (field == kTheColor && d.type == OBJECT && d.u.obj->getObjType() == kColorObj)
			? (ColorObject *)d.u.obj : nullptr;
	uint32 color = co ? (uint32)co->toPaletteIndex() : (uint32)d.asInt();
	byte r, g, b;
	if (co && co->_isRGB) {
		r = co->_r;
		g = co->_g;
		b = co->_b;
	} else {
		g_director->_wm->getPaletteEntry(color, r, g, b);
	}

	// Write it into the authored style runs, not just into the widget. The
	// widget is built from _ftext, so a colour that lives only in the widget
	// is lost the next time one is made -- and there need not be a widget at
	// all: Loewenzahn 7 colours its high score board from DisplayHS while the
	// race frame is still up, so no sprite shows HS_Punkte yet.
	// A chunk the text does not have comes back as start -1 (LC::chunkRef), and
	// that is not a request to colour from the beginning.
	uint32 from = MIN<uint32>((uint32)MAX(start, 0), _text.size());
	uint32 to = MIN<uint32>((uint32)MAX(end, 0), _text.size());

	if (start >= 0 && !_styles.runs.empty() && to > from) {
		splitStyleRunAt(_styles, from);
		// Also at the end of the text: what is added there later has the style
		// from before, not the new colour
		splitStyleRunAt(_styles, to);

		for (uint i = 0; i < _styles.runs.size(); i++) {
			if (_styles.runs[i].offset < from)
				continue;
			if (_styles.runs[i].offset >= to)
				break;
			_styles.runs[i].style.r = r;
			_styles.runs[i].style.g = g;
			_styles.runs[i].style.b = b;
		}

		buildFormattedText();
		debugC(3, kDebugLingoExec, "TextXtraCastMember::setChunkField(): cast %d chars %d..%d -> RGB(%d, %d, %d), %d style runs",
				_castId, (int)from, (int)to, r, g, b, (int)_styles.runs.size());
	}

	// A widget that is already on the stage has to be told as well, or the
	// change only shows after it is rebuilt.
	Graphics::MacText *text = getShownText();
	if (text) {
		uint32 widgetColor = color;
		if (text->_wm->_pixelformat.isCLUT8())
			widgetColor = text->_wm->findBestColor(r, g, b);

		text->setTextColor(widgetColor, start, end);
	}

	setModified(true);
	return true;
}

Common::String TextXtraCastMember::formatInfo() {
	return Common::String::format("initialRect: %dx%d, text: \"%s\"",
		_initialRect.width(), _initialRect.height(), Common::toPrintable(_text.encode()).c_str());
}

} // End of namespace Director
