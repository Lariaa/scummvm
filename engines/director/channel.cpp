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

#include "common/hashmap.h"

#include "director/director.h"
#include "director/movie.h"
#include "director/score.h"
#include "director/cast.h"
#include "director/channel.h"
#include "director/picture.h"
#include "director/sprite.h"
#include "director/types.h"
#include "director/window.h"
#include "director/castmember/castmember.h"
#include "director/castmember/bitmap.h"
#include "director/castmember/digitalvideo.h"
#include "director/castmember/filmloop.h"
#include "director/castmember/movie.h"
#include "director/castmember/richtext.h"
#include "director/castmember/text.h"
#include "director/lingo/xtras-cast/textxtra.h"

#include "graphics/macgui/mactext.h"
#include "graphics/macgui/macbutton.h"

namespace Director {

Channel::Channel(Score *sc, Sprite *sp, int priority) {
	_score = sc;
	if (!sp)
		_sprite = nullptr;
	else
		_sprite = new Sprite(*sp);

	_widget = nullptr;
	_constraint = 0;
	_mask = nullptr;

	_priority = priority;

	_movieRate = 0.0;
	_movieTime = 0;
	_startTime = 0;
	_stopTime = 0;

	_filmLoopFrame = 0;
	_filmLoopFrameShown = false;

	_visible = true;
	_widgetDirty = true;
	_needsDraw = false;
	_hideFromStage = false;
	_lastTrail = false;

	if (sp) {
		_startFrame = sp->_spriteInfo.startFrame;
		_endFrame = sp->_spriteInfo.endFrame;
	} else {
		_startFrame = -1;
		_endFrame = -1;
	}
}

Channel::Channel(const Channel &channel) {
	*this = channel;
}

Channel& Channel::operator=(const Channel &channel) {
	_score = channel._score;
	_sprite = channel._sprite ? new Sprite(*channel._sprite) : nullptr;

	_widget = nullptr;
	_constraint = channel._constraint;
	_mask = nullptr;

	_priority = channel._priority;

	_movieRate = channel._movieRate;
	_movieTime = channel._movieTime;
	_startTime = channel._startTime;
	_stopTime = channel._stopTime;

	_filmLoopFrame = channel._filmLoopFrame;
	_filmLoopFrameShown = channel._filmLoopFrameShown;

	_visible = channel._visible;
	_widgetDirty = channel._widgetDirty;
	_hideFromStage = channel._hideFromStage;

	_startFrame = channel._startFrame;
	_endFrame = channel._endFrame;

	return *this;
}


Channel::~Channel() {
	// A digital video cast member can outlive this channel.
	if (_score && _sprite && _sprite->_cast && _sprite->_cast->_type == kCastDigitalVideo) {
		DigitalVideoCastMember *video = (DigitalVideoCastMember *)_sprite->_cast;
		if (video->_channel == this) {
			video->setChannel(nullptr);
		}
	}

	if (_widget) {
		delete _widget;
	}

	if (_mask)
		delete _mask;
	if (_sprite)
		delete _sprite;
}

DirectorPlotData Channel::getPlotData() {
	int blend = (_sprite->_thickness & kTHasBlend) || _sprite->_ink == kInkTypeBlend ? _sprite->_blendAmount : 0;
	DirectorPlotData pd(g_director, _sprite->_spriteType, _sprite->_ink, blend, _sprite->getBackColor(), _sprite->getForeColor());
	pd.colorWhite = g_director->getColorWhite();
	pd.colorBlack = g_director->getColorBlack();
	pd.dst = nullptr;

	pd.srf = getSurface();
	if (_sprite->_spriteType == kBitmapSprite &&
		_sprite->_cast && _sprite->_cast->_type == kCastBitmap &&
		((BitmapCastMember *)_sprite->_cast)->_bitsPerPixel == 1) {
		// Add override flag for 1-bit images
		pd.oneBitImage = true;
	}

	// A 32-bit bitmap that keeps useAlpha off wants its alpha plane ignored, so
	// the blitter has to be kept off the fast path that honours it. Decide that
	// here, where the cast member is in hand: in the blitter the only thing
	// visible is that the surface has alpha bits, and a text widget's surface
	// has those too -- there alpha zero means "no glyph", which must keep being
	// skipped. Judging by the surface alone painted Loewenzahn 7's high score
	// board as a black block.
	if (_sprite->_cast && _sprite->_cast->_type == kCastBitmap) {
		BitmapCastMember *bitmap = (BitmapCastMember *)_sprite->_cast;
		pd.ignoreSrcAlpha = bitmap->_bitsPerPixel == 32 && !bitmap->_useAlpha;
	}
	// Videos are rendered as an overlay, ink doesn't affect them.
	if (_sprite->_cast && _sprite->_cast->_type == kCastDigitalVideo) {
		pd.ink = kInkTypeCopy;
	}

	// Background transparency is an exact match against the sprite's back
	// colour (graphics.cpp: `*dst = (src == p->backColor) ? *dst : src`), and
	// that colour was resolved from its palette index once, in
	// Frame::readSprite(). Where the two no longer agree, nothing is
	// transparent and the sprite paints as a solid block over everything below
	// it. TKKG 7's photofit screen parks a 640x480 background-transparent
	// overlay on channel 40, above the canvas in channel 2 and its element
	// slots in 10-39, and the canvas shows as an empty flat rectangle.
	//
	// Sample a grid rather than the corners: the corners of a full-screen
	// overlay are as likely to carry its own decoration as its background, so
	// they say nothing about how much of it is actually let through. The
	// fraction does.
	if (pd.srf && _sprite->_ink == kInkTypeBackgndTrans && debugChannelSet(2, kDebugImages)) {
		const Graphics::Surface &s = *pd.srf;
		if (s.w > 0 && s.h > 0) {
			// Counting the matches alone says a sprite lets nothing through, but
			// not why. The commonest sampled colour and the surface format
			// separate the two ways that happens: a back colour that names the
			// wrong colour, and a comparison whose two sides are not even in the
			// same representation. Loewenzahn 5 paints white blocks over its
			// wagon doors while Loewenzahn 7 paints black ones around its keys,
			// so one wrong constant cannot explain both.
			const int kSteps = 32;
			uint32 back = _sprite->getBackColor();
			int clear = 0, total = 0;
			Common::HashMap<uint32, int> histogram;

			for (int gy = 0; gy < kSteps; gy++) {
				for (int gx = 0; gx < kSteps; gx++) {
					uint32 px = s.getPixel(gx * (s.w - 1) / (kSteps - 1), gy * (s.h - 1) / (kSteps - 1));
					histogram[px]++;
					if (px == back)
						clear++;
					total++;
				}
			}

			uint32 commonest = 0;
			int commonestCount = 0;
			for (auto &it : histogram) {
				if (it._value > commonestCount) {
					commonestCount = it._value;
					commonest = it._key;
				}
			}

			// The commonest colour above is read off the widget surface, i.e.
			// after the cast member has been converted into screen format. That
			// leaves one question open: whether the artwork's background really
			// is that colour, or only becomes it on the way. So sample the
			// member's own picture too, and resolve the raw index through the
			// palette the picture carries. Three values on one line then settle
			// it -- raw index and its own RGB, the converted colour, and the
			// back colour the comparison is made against.
			Common::String source;
			if (_sprite->_cast && _sprite->_cast->_type == kCastBitmap) {
				Picture *pic = ((BitmapCastMember *)_sprite->_cast)->_picture;
				if (pic && pic->_surface.getPixels() && pic->_surface.w > 0 && pic->_surface.h > 0) {
					const Graphics::Surface &ps = pic->_surface;
					Common::HashMap<uint32, int> rawHist;
					for (int gy = 0; gy < kSteps; gy++)
						for (int gx = 0; gx < kSteps; gx++)
							rawHist[ps.getPixel(gx * (ps.w - 1) / (kSteps - 1), gy * (ps.h - 1) / (kSteps - 1))]++;

					uint32 rawCommonest = 0;
					int rawCount = 0;
					for (auto &it : rawHist) {
						if (it._value > rawCount) {
							rawCount = it._value;
							rawCommonest = it._key;
						}
					}

					source = Common::String::format("; source %s commonest 0x%08x (%d)",
							ps.format.toString().c_str(), rawCommonest, rawCount);

					// Only an indexed picture has a palette to resolve through.
					if (ps.format.isCLUT8() && rawCommonest < (uint32)pic->getPaletteCount()) {
						const byte *p = pic->_palette + rawCommonest * 3;
						source += Common::String::format(" = RGB(%d, %d, %d) in its own palette", p[0], p[1], p[2]);
					}
				}
			}

			debugC(2, kDebugImages, "Channel::getPlotData(): BackgndTrans %s on channel %d, %dx%d %s: backColor 0x%08x, %d of %d sampled pixels transparent; commonest 0x%08x (%d of %d), %d distinct%s",
					_sprite->_castId.asString().c_str(), _sprite->_spriteInfo.channelNum,
					s.w, s.h, s.format.toString().c_str(), back, clear, total,
					commonest, commonestCount, total, (int)histogram.size(), source.c_str());
		}
	}

	if (!pd.srf && _sprite->_spriteType != kBitmapSprite) {
		// Shapes come colourized from macDrawPixel
		pd.ms = _sprite->getShape();
		pd.applyColor = false;
	// Disable custom fgColor/bgColor blits for videos
	} else if (_sprite->_cast && _sprite->_cast->_type == kCastDigitalVideo) {
		pd.applyColor = false;
	} else {
		pd.setApplyColor();

		// A sprite's fore/back colours only recolour 1-bit artwork; Director
		// ignores them for a colour bitmap. Colourising one here writes just the
		// pixels that happen to be pure black or pure white and leaves every
		// other pixel untouched -- 82% of TKKG 8's inventory bar, which then
		// showed up as nothing but its own outline over the scene.
		//
		// It bites whenever a sprite never received colours from score data: a
		// fresh Sprite defaults to foreColor *white* (deliberately, for Meet
		// MediaBand's white hotspot shapes), and that alone makes setApplyColor()
		// say yes. Channels that only Lingo ever fills keep that default.
		if (pd.applyColor && _sprite->_cast && _sprite->_cast->_type == kCastBitmap
				&& ((BitmapCastMember *)_sprite->_cast)->_bitsPerPixel != 1)
			pd.applyColor = false;
	}

	pd.srfMask = nullptr;

	// A Text Xtra member builds the same MacText widget a text member does, but
	// it has to report kCastXtra: the engine casts every kCastText member to
	// TextCastMember. Without a mask its widget is blitted whole, background and
	// all -- TKKG 9's credits came out as a black block over the backdrop. The
	// channel is already holding the widget, so no lookup is needed.
	// Test the type first: this runs on every blit, and only Xtra members can
	// be a Text Xtra.
	bool isTextXtra = _sprite->_cast && _sprite->_cast->_type == kCastXtra
		&& dynamic_cast<TextXtraCastMember *>(_sprite->_cast) && _widget;

	if (isTextXtra) {
		// Always the glyphs, whatever the ink asks for. The widget's background
		// is ours rather than the author's -- the Paige style runs that carry
		// the real font and colours are not parsed yet, so
		// TextXtraCastMember::createWidget() paints white on black -- and a
		// character box mask drags that invented black onto the stage: TKKG 9's
		// credits kept a black bar behind every line. Until the authored
		// colours are actually read, only the letters may be drawn.
		pd.srfMask = ((Graphics::MacText *)_widget)->getGlyphMask();
		pd.glyphMask = true;
	} else if (_sprite->_cast && _sprite->_cast->_type == kCastText) {
		// kInkTypeCopy -- no mask, default rendering

		if (_sprite->_ink == kInkTypeMatte || _sprite->_ink == kInkTypeNotCopy
			|| _sprite->_ink == kInkTypeNotTrans || _sprite->_ink == kInkTypeNotReverse
			|| _sprite->_ink == kInkTypeNotGhost || _sprite->_ink == kInkTypeAdd
			|| _sprite->_ink == kInkTypeAddPin || _sprite->_ink == kInkTypeSub
			|| _sprite->_ink == kInkTypeSubPin || _sprite->_ink == kInkTypeLight
			|| _sprite->_ink == kInkTypeBlend) {
			Graphics::MacText *widget = ((TextCastMember *)_sprite->_cast)->getWidget();
			if (widget)
				pd.srfMask = widget->getCharBoxMask();
		} else if (_sprite->_ink == kInkTypeTransparent || _sprite->_ink == kInkTypeBackgndTrans
				|| _sprite->_ink == kInkTypeReverse || _sprite->_ink == kInkTypeGhost
				|| _sprite->_ink == kInkTypeMask || _sprite->_ink == kInkTypeDark) {
			Graphics::MacText *widget = ((TextCastMember *)_sprite->_cast)->getWidget();
			if (widget) {
				pd.srfMask = widget->getGlyphMask();
				pd.glyphMask = true;
			}
		}
	}

	// A RichText member renders its own background, in the *member's* bgColor.
	// Background-transparent ink masks out a real colour, and the sprite's backColor
	// need not be the colour the member actually painted: TKKG6's credits are white
	// text on a black member background while the sprite's backColor is white, so
	// keying the sprite's colour knocked out the glyphs instead of the background and
	// left nothing but their anti-aliased outlines. Key what the member painted.
	if (_sprite->_cast && _sprite->_cast->_type == kCastRichText
			&& _sprite->_ink == kInkTypeBackgndTrans) {
		pd.backColor = ((RichTextCastMember *)_sprite->_cast)->getBackgroundColor();
	}

	return pd;
}

Graphics::ManagedSurface *Channel::getSurface() {
	if (_widget) {
		return _widget->getSurface();
	} else {
		return nullptr;
	}
}

const Graphics::Surface *Channel::getMask(bool forceMatte) {
	const Graphics::Surface *mask = getUnrotatedMask(forceMatte);
	return _sprite->isRotated() ? rotateMask(mask) : mask;
}

const Graphics::Surface *Channel::rotateMask(const Graphics::Surface *source) {
	const bool isBitmap = _sprite->_cast->_type == kCastBitmap;
	const uint32 version = isBitmap ? ((BitmapCastMember *)_sprite->_cast)->_matteVersion : 0;
	const Common::Rect upright = _sprite->getUnrotatedBbox();
	const Common::Rect bbox = getBbox();
	const bool flipH = _sprite->isFlippedH();
	const bool flipV = _sprite->isFlippedV();

	// The mask of the mask ink is made anew every time
	bool keep = !_mask || source != &_mask->rawSurface();
	if (keep && _rotatedMask && _rotatedMask->source == source && _rotatedMask->castId == _sprite->_castId
			&& _rotatedMask->version == version && _rotatedMask->angle == _sprite->_angleRot
			&& _rotatedMask->upright == upright && _rotatedMask->flipH == flipH && _rotatedMask->flipV == flipV)
		return &_rotatedMask->surface.rawSurface();

	_rotatedMask = Common::SharedPtr<RotatedMask>(new RotatedMask());
	_rotatedMask->surface.create(bbox.width(), bbox.height(), Graphics::PixelFormat::createFormatCLUT8());
	_rotatedMask->source = keep ? source : nullptr;
	_rotatedMask->castId = keep ? _sprite->_castId : CastMemberID();
	_rotatedMask->version = version;
	_rotatedMask->angle = _sprite->_angleRot;
	_rotatedMask->upright = upright;
	_rotatedMask->flipH = flipH;
	_rotatedMask->flipV = flipV;
	_sprite->rotateSurface(source, *_rotatedMask->surface.surfacePtr());
	return &_rotatedMask->surface.rawSurface();
}

const Graphics::Surface *Channel::getUnrotatedMask(bool forceMatte) {
	if (!_sprite->_cast || _sprite->_spriteType == kTextSprite)
		return nullptr;

	bool needsMatte = _sprite->_ink == kInkTypeMatte ||
		_sprite->_ink == kInkTypeNotCopy ||
		_sprite->_ink == kInkTypeNotTrans ||
		_sprite->_ink == kInkTypeNotReverse ||
		_sprite->_ink == kInkTypeNotGhost ||
		_sprite->_ink == kInkTypeBlend ||
		_sprite->_ink == kInkTypeAddPin ||
		_sprite->_ink == kInkTypeAdd ||
		_sprite->_ink == kInkTypeSubPin ||
		_sprite->_ink == kInkTypeLight ||
		_sprite->_ink == kInkTypeSub ||
		_sprite->_ink == kInkTypeDark ||
		(((_sprite->_thickness & kTHasBlend) || _sprite->_ink == kInkTypeBlend) && _sprite->_blendAmount > 0);

	if (!_sprite->isQDShape() && _sprite->_ink == kInkTypeCopy && _sprite->_thickness & kTHasBlend)
		needsMatte = true;

	// A member that asks for its alpha gets it, whatever the ink says. The
	// property is about the member, not about how it is composed: it "specifies
	// whether an image's alpha channel information is used when the image is
	// drawn on the Stage ... used when the useAlpha property is TRUE, and it is
	// ignored when the value is FALSE (the default)" (Director 8 Demystified,
	// Lingo Lexicon). Copy ink is not in the list above, so the alpha plane was
	// never looked at: TKKG 14's login screen draws member 21 "login0003" that
	// way, updateFlags 0x98, and its whole 480x200 rectangle went down opaque.
	//
	// 32 bit only. Below that there is no alpha plane and createMatte() would
	// fall through to a flood fill, which under copy ink is a guess, not a
	// mechanism.
	if (!_sprite->isQDShape() && _sprite->_cast->_type == kCastBitmap) {
		BitmapCastMember *bitmap = (BitmapCastMember *)_sprite->_cast;
		if (bitmap->_bitsPerPixel == 32 && bitmap->_useAlpha)
			needsMatte = true;
	}

	// Mask ink names its own mask -- the member right after this one -- so it must
	// not be diverted into the matte path. The blend clause above did exactly
	// that: TKKG 8's harbour fog (member 213 "Magla7", ink 9) carries blend 102
	// and thickness 0x91, so needsMatte came out true, "Magla mask" was never
	// looked up, and a flood-fill matte ate a swathe of the haze instead. The
	// blend itself is applied by the blitter and does not depend on which of the
	// two we hand back. forceMatte still wins, since its callers want a matte.
	if (_sprite->_ink == kInkTypeMask)
		needsMatte = false;

	Common::Rect bbox(_sprite->getUnrotatedBbox());

	if (needsMatte || forceMatte) {
		// Mattes are only supported in bitmaps for now. Shapes don't need mattes,
		// as they already have all non-enclosed white pixels transparent.
		// Matte on text has a trivial enough effect to not worry about implementing.
		if (_sprite->_cast->_type == kCastBitmap) {
			BitmapCastMember *bitmap = ((BitmapCastMember *)_sprite->_cast);
			// 1-bit images only require a matte for the matte ink type
			if (bitmap->_bitsPerPixel == 1 && _sprite->_ink != kInkTypeMatte) {
				// 1-bit images will not blend with kInkTypeCopy, whereas 8-bit images will.
				if (_sprite->_ink == kInkTypeCopy) {
                    _sprite->_blendAmount = 0;
                }
				return nullptr;
			}
			// Same orientation the picture is drawn in, or the mask cuts away the
			// mirror image of the background.
			return bitmap->getMatte(bbox, _sprite->isFlippedH(), _sprite->isFlippedV());
		} else {
			return nullptr;
		}
	} else if (_sprite->_ink == kInkTypeBackgndTrans && _sprite->_cast->_type == kCastBitmap &&
			((BitmapCastMember *)_sprite->_cast)->_bitsPerPixel == 32) {
		// Background Transparent on a 32-bit source does two things in Director,
		// measured in Director MX with a 32-bit probe: the alpha channel is
		// composited *and* the sprite's background colour is keyed out. ScummVM
		// only ever did the second, because this ink is not in the needsMatte
		// list above, so the blitter fell through to `src == backColor` and the
		// alpha plane was never looked at.
		//
		// That is what leaves the black boxes around Loewenzahn 8's treasure
		// chests. Its artwork is 32-bit (5510 of 5758 bitmaps) with the
		// background already marked clear by alpha (0x00f0f0f0 in the probe
		// data), and 31042 of its sprites use this ink. The colour key cannot
		// help there: the score stores background colour *index 0* for 30834 of
		// them, which transformColor() turns into white, while the opaque
		// artwork behind it is 240-grey, black or wood brown.
		//
		// Only 32-bit sources: at 1 and 8 bits there is no alpha plane, and a
		// flood-fill matte would be a guess where the colour key is the real
		// mechanism. The key itself is kept -- see the srfMask branch of
		// kInkTypeBackgndTrans in graphics.cpp.
		return ((BitmapCastMember *)_sprite->_cast)->getMatte(bbox, _sprite->isFlippedH(), _sprite->isFlippedV());
	} else if (_sprite->_ink == kInkTypeMask) {
		// castLib -1 reaches this lookup and matches no cast, so no mask is found
		// and the sprite is drawn opaque. Fall back to the cast the sprite's own
		// member came from, the way filmloop.cpp resolves it for its cells.
		int maskCastLib = _sprite->_castId.castLib;
		if (maskCastLib == -1 && _sprite->_cast->getCast())
			maskCastLib = _sprite->_cast->getCast()->_castLibID;

		CastMemberID maskID(_sprite->_castId.member + 1, maskCastLib);
		CastMember *member = g_director->getCurrentMovie()->getCastMember(maskID);

		if (member) {
			if (member->_type != kCastBitmap) {
				warning("Channel::getMask(): Requested cast mask %s, but type is %s, not bitmap", maskID.asString().c_str(), castType2str(member->_type));
				return nullptr;
			}
			BitmapCastMember *bitmap = (BitmapCastMember *)member;

			// Director takes 1-bit, greyscale and 32-bit masks (Director 7
			// Demystified, Mask ink). A 16-bit neighbour is just the next
			// picture: Steinzeit's cook (131Koch m31) sits in front of another
			// frame of its animation and is meant to be drawn whole.
			if (bitmap->_bitsPerPixel == 16) {
				debugC(4, kDebugImages, "Channel::getMask(): %s is a 16-bit picture, not a mask; drawing %s unmasked",
						maskID.asString().c_str(), _sprite->_castId.asString().c_str());
				return nullptr;
			}

			if (_mask) {
				delete _mask;
				_mask = nullptr;
			}
			if (bitmap->_picture) {
				// reposition channel bounding box, so origin is at registration offset
				Common::Point originPos = getPosition();
				bbox.translate(-originPos.x, -originPos.y);
				// create new mask surface, with the exact dimensions of the channel.
				_mask = new Graphics::ManagedSurface(bbox.width(), bbox.height());
				// The sprite draws its picture stretched to the sprite's size, so the
				// mask has to follow by the same factor. TKKG 9's hotel stool
				// (member 37 "HG84_Stuhl Kopie", 136x94, with an equally sized and
				// equally registered mask) is placed at 125x86; copying the mask 1:1
				// left it about 8% too large for the shrunk silhouette, so a band of
				// the picture's white paper showed all around the stool.
				//
				// getBbox(w, h) also scales the registration offset, so the mask
				// lands where the picture does.
				//
				// Only for a matching pair, though: where the mask already has a
				// different native size than the picture it belongs to, the author
				// meant something we cannot infer -- TKKG 8's harbour fog pairs a
				// 640x440 mask with a 640x451 picture, TKKG 9's "P-07a" a 207x150
				// mask with a 158x70 one. Those keep the placement they had.
				const Graphics::Surface *maskSurface = &bitmap->_picture->_surface;
				Graphics::Surface *scaledMask = nullptr;
				Graphics::Surface *flattenedMask = nullptr;

				// The docs call for a 1-bit mask, but deeper ones ship and Director
				// takes them. TKKG 9 stores every mask as an 8bpp greyscale twin of
				// its image, 0 where the image is background and 255 where it is
				// not, plus a handful of antialiased values along the edge; those
				// go to the blitter as they are, since it walks the mask one byte
				// per pixel.
				//
				// Anything wider has to be reduced first, and used to be turned
				// away instead. Loewenzahn 4 draws its "Bauwagen" home button in
				// every single movie as member "BW0" with mask "BW0.m", both 32bpp:
				// the mask holds 3199 black and 928 white pixels, and not one of
				// the white ones sits over the caravan, so it is a plain stencil
				// that merely happens to be stored in a 32-bit image. Take the
				// luminance and invert it -- a Director mask is drawn in QuickDraw
				// terms, where the black pixels are the ones that get painted,
				// which is also what the 1bpp branch of BITDDecoder produces:
				// set bit (black) -> 0xff. Antialiased edges survive as
				// intermediate values, which inkBlitSurface() already reads as
				// partial coverage.
				if (maskSurface->format.bytesPerPixel != 1) {
					flattenedMask = new Graphics::Surface();
					flattenedMask->create(maskSurface->w, maskSurface->h, Graphics::PixelFormat::createFormatCLUT8());

					for (int y = 0; y < maskSurface->h; y++) {
						byte *dst = (byte *)flattenedMask->getBasePtr(0, y);

						for (int x = 0; x < maskSurface->w; x++) {
							byte a, r, g, b;
							maskSurface->format.colorToARGB(maskSurface->getPixel(x, y), a, r, g, b);
							*dst++ = 255 - ((r * 30 + g * 59 + b * 11) / 100);
						}
					}
					debugC(4, kDebugImages, "Channel::getMask(): flattened %dbpp cast mask %s to a %dx%d stencil",
							bitmap->_bitsPerPixel, maskID.asString().c_str(), flattenedMask->w, flattenedMask->h);
					maskSurface = flattenedMask;
				}

				bool matchingPair = _sprite->_cast
					&& _sprite->_cast->_initialRect.width() == bitmap->_initialRect.width()
					&& _sprite->_cast->_initialRect.height() == bitmap->_initialRect.height();

				Common::Rect destRect = matchingPair
					? bitmap->getBbox(_sprite->_width, _sprite->_height)
					: bitmap->getBbox();

				if (matchingPair && (destRect.width() != maskSurface->w || destRect.height() != maskSurface->h)) {
					// Nearest neighbour: a mask is not interpolated, and Surface::scale()
					// keeps the 8-bit format the blitter walks one byte at a time.
					scaledMask = maskSurface->scale(destRect.width(), destRect.height(), false);
					maskSurface = scaledMask;
				}
				// get position of channel's registration offset (origin at top left)
				Common::Point channelRegOffset(-bbox.left, -bbox.top);
				// move destination rect to sit at the channel's registration offset
				destRect.translate(channelRegOffset.x, channelRegOffset.y);
				Common::Point destOrigin(destRect.left, destRect.top);
				// clip the destination rect so it is contained within the mask bounds
				destRect.clip(_mask->getBounds());
				// make a copy of the destination rect with the origin at the top left of the mask bitmap
				Common::Rect srcRect = destRect;
				srcRect.translate(-destOrigin.x, -destOrigin.y);
				if (debugChannelSet(8, kDebugImages))
					debugC(8, kDebugImages, "Channel::getMask(): cast mask %s, orig %dx%d, scaled %dx%d, dest %dx%d, crop %d,%d %dx%d",  maskID.asString().c_str(), bitmap->_picture->_surface.w, bitmap->_picture->_surface.h, maskSurface->w, maskSurface->h, bbox.width(), bbox.height(), destRect.left, destRect.top, destRect.width(), destRect.height());
				// The two are aligned by their registration points, and nothing
				// keeps an author from giving the mask one that puts it clear of
				// the picture: Loewenzahn 4's EVO.DIR pairs "schlange" 123x254
				// registered at -241,70 with a mask of the same name 117x253
				// registered at 59,126, which lands the whole mask 300 pixels
				// left of the sprite. The clip above then leaves an empty rect
				// and copyRectToSurface() asserts on width > 0. Draw such a
				// sprite unmasked rather than blanking it -- a mask sharing no
				// pixel with its picture is not one the author can have meant.
				bool disjoint = destRect.isEmpty();
				if (disjoint) {
					warning("Channel::getMask(): cast mask %s does not meet the %dx%d sprite it belongs to, ignoring",
							maskID.asString().c_str(), bbox.width(), bbox.height());
				} else {
					_mask->copyRectToSurface(*maskSurface, destRect.left, destRect.top, srcRect);
				}

				if (scaledMask) {
					scaledMask->free();
					delete scaledMask;
				}
				if (flattenedMask) {
					flattenedMask->free();
					delete flattenedMask;
				}
				return disjoint ? nullptr : &_mask->rawSurface();
			} else {
				warning("Channel::getMask(): Requested cast mask %s, but no picture found", maskID.asString().c_str());
				return nullptr;
			}
		} else if (_sprite->_cast->_type == kCastBitmap &&
				((BitmapCastMember *)_sprite->_cast)->_bitsPerPixel == 32) {
			// A 32-bit bitmap carries the artist's own alpha channel, and that is
			// composited whatever the ink says. Returning nullptr here drew
			// TKKG 13 and 14's 800x213 login strip -- resolution.cxt member 6
			// "login0005", Mask ink, and member 7 simply does not exist -- as a
			// solid rectangle, although a third of its pixels are marked fully
			// clear in the alpha plane, with soft edges in between.
			//
			// Fall back to the matte, which createMatte() takes from the alpha
			// channel for a 32-bit source. A bitmap without an alpha channel is
			// left alone: there the flood fill would be a guess, and drawing it
			// opaque is what Director does with an unusable mask.
			if (debugChannelSet(4, kDebugImages))
				debugC(4, kDebugImages, "Channel::getMask(): cast mask %s not found, using the alpha channel of %s instead",
						maskID.asString().c_str(), _sprite->_castId.asString().c_str());
			return ((BitmapCastMember *)_sprite->_cast)->getMatte(bbox, _sprite->isFlippedH(), _sprite->isFlippedV());
		} else {
			warning("Channel::getMask(): Requested cast mask %s, but was not found", maskID.asString().c_str());
			return nullptr;
		}
	}

	// Whether a 32-bit member's alpha channel is composited is a property of the
	// *member*, not of the ink: "the useAlpha property specifies whether an
	// image's alpha channel information is used when the image is drawn on the
	// Stage" ("Director 8 Demystified", Lingo Lexicon). ScummVM asked the ink
	// instead, so only Matte, Background Transparent and a failed Mask lookup
	// ever looked at the alpha plane, and Copy -- the commonest ink of all --
	// drew straight over it.
	//
	// That is the black in TKKG 13 and 14's start screen. resolution.cxt frames
	// the stage with two 800x21x strips, member 5 "login0004" along the bottom
	// and member 6 "login0005" along the top, and each fades to nothing towards
	// the middle: 34% of their pixels are alpha 0, with ~740 partly transparent
	// ones along a curved edge. Under that alpha the artwork stores **pure
	// black**, all 57041 respectively 56754 pixels of it. Member 6 is placed
	// with Mask ink and is already covered above; member 5 at the bottom is
	// placed with Copy ink and painted a solid black band across the picture.
	//
	// Only where the alpha plane actually says something: createMatte() falls
	// back to the flood fill when it is constant, and that guess belongs to the
	// inks that asked for a matte, not here.
	//
	// Without useAlpha the matte can never come from the alpha plane, so don't
	// ask for one: that ran the flood fill for every such member only to throw
	// the result away.
	if (_sprite->_cast->_type == kCastBitmap
			&& ((BitmapCastMember *)_sprite->_cast)->_bitsPerPixel == 32
			&& ((BitmapCastMember *)_sprite->_cast)->_useAlpha) {
		BitmapCastMember *bitmap = (BitmapCastMember *)_sprite->_cast;
		const Graphics::Surface *matte = bitmap->getMatte(bbox, _sprite->isFlippedH(), _sprite->isFlippedV());

		if (bitmap->_matteFromAlpha) {
			if (debugChannelSet(4, kDebugImages))
				debugC(4, kDebugImages, "Channel::getMask(): compositing the alpha channel of %s under ink %d",
						_sprite->_castId.asString().c_str(), _sprite->_ink);
			return matte;
		}
	}

	return nullptr;
}

// TODO: eliminate this function when we got the correct method to deal with sprite size
// since we didn't handle sprites very well for text cast members. thus we don't replace our text castmembers when only size changes
// for explicitly changing, we have isModified to check
bool hasTextCastMember(Sprite *sprite) {
	if (sprite && sprite->_cast)
		return sprite->_cast->_type == kCastText || sprite->_cast->_type == kCastButton;
	return false;
}

// Half turns are covered by the flips
static bool turnsDiffer(Sprite *a, Sprite *b) {
	return a->_angleRot != b->_angleRot && (a->isRotated() || b->isRotated());
}

bool Channel::isDirty(Sprite *nextSprite) {
	// When a sprite is puppeted setTheSprite ensures that the dirty flag here is
	// set. Otherwise, we need to rerender when the position, bounding box, or
	// cast of the sprite changes.
	if (!nextSprite)
		return false;

	bool isDirtyFlag = _widgetDirty ||
		(_sprite->_cast && _sprite->_cast->isModified());

	if (_sprite && !_sprite->_puppet && !_sprite->_autoPuppet) {
		// When puppet is set, the overall dirty flag should be set when sprite is
		// modified.
		isDirtyFlag |= _sprite->_castId != nextSprite->_castId ||
			_sprite->_ink != nextSprite->_ink || _sprite->_backColor != nextSprite->_backColor ||
			_sprite->_foreColor != nextSprite->_foreColor ||
			_sprite->_editable != nextSprite->_editable ||
			_sprite->_blendAmount != nextSprite->_blendAmount ||
			(_sprite->_thickness & kTThickness) != (nextSprite->_thickness & kTThickness) ||
			// The line above masks the flip bits out on purpose, so ask for the
			// flips separately -- a sprite that only turns around still has to be
			// redrawn, and since D7 the flip can come from the angle fields.
			_sprite->isFlippedH() != nextSprite->isFlippedH() ||
			_sprite->isFlippedV() != nextSprite->isFlippedV() ||
			turnsDiffer(_sprite, nextSprite);
		if (!_sprite->_moveable)
			isDirtyFlag |= _sprite->getPosition() != nextSprite->getPosition();
		if (isStretched() && !hasTextCastMember(_sprite))
			isDirtyFlag |= _sprite->_width != nextSprite->_width || _sprite->_height != nextSprite->_height;
	}

	return isDirtyFlag;
}

Common::Rect Channel::getRollOverBbox() {
	// In D4 and below, the rollOver command will check against whatever the last
	// contents of the sprite were, regardless of whether the score has zeroed it out.
	if (g_director->getVersion() < 500 && _sprite->_castId.member == 0) {
		return _rollOverBbox;
	}
	return getBbox();
}

bool Channel::isStretched() {
	return _sprite->_stretch;
}

bool Channel::isEmpty() {
	return (_sprite->_spriteType == kInactiveSprite);
}

bool Channel::isActiveText() {
	if (_sprite->_spriteType != kTextSprite)
		return false;

	if (_widget && _widget->hasAllFocus())
		return true;

	return false;
}

CollisionTest Channel::isMouseIn(const Common::Point &pos) {
	if (!_visible)
		return kCollisionNo;

	const Common::Rect bbox = getBbox();

	if (_sprite->isRotated()) {
		if (!bbox.contains(pos))
			return kCollisionNo;
		const Graphics::Surface *mask = getCollisionMask(_sprite->_ink == kInkTypeMatte);
		return mask->getPixel(pos.x - bbox.left, pos.y - bbox.top) ? kCollisionYes : kCollisionNo;
	}

	if (_sprite->_cast) {
		return _sprite->_cast->isWithin(bbox, pos, _sprite->_ink, _sprite->isFlippedH(), _sprite->isFlippedV());
	}

	// Nothing to show, nothing to hit. A sprite whose member is 0 draws nothing
	// in Director and takes no click either; here its rectangle went on
	// swallowing them. TKKG 10 parks a warning overlay over its login screen and
	// blanks it with `sprite(...).member = 0` once the name is free again -- the
	// sprite stays, and 24 of the 30 guard checks in one session were that
	// invisible overlay refusing the click meant for the OK button beneath it.
	//
	// Shapes are drawn from the score and never have a member, so they keep
	// their rectangle: Loewenzahn's quit bar is clicked through one.
	if (!_sprite->isQDShape())
		return kCollisionNo;

	if (!bbox.contains(pos))
		return kCollisionNo;

	return kCollisionYes;
}

const Graphics::Surface *Channel::getCollisionMask(bool outline) {
	const Graphics::Surface *matte = nullptr;
	if (outline && _sprite->_cast && _sprite->_cast->_type == kCastBitmap)
		matte = ((BitmapCastMember *)_sprite->_cast)->getMatte(_sprite->getUnrotatedBbox(), _sprite->isFlippedH(), _sprite->isFlippedV());

	return _sprite->isRotated() ? rotateMask(matte) : matte;
}

// Whether two areas of the stage share a pixel. Without a mask all of the
// rectangle counts.
static bool masksIntersect(const Common::Rect &a, const Graphics::Surface *maskA, const Common::Rect &b, const Graphics::Surface *maskB) {
	Common::Rect both = a.findIntersectingRect(b);
	if (both.isEmpty())
		return false;

	for (int y = both.top; y < both.bottom; y++) {
		const byte *pa = maskA ? (const byte *)maskA->getBasePtr(both.left - a.left, y - a.top) : nullptr;
		const byte *pb = maskB ? (const byte *)maskB->getBasePtr(both.left - b.left, y - b.top) : nullptr;

		for (int x = 0; x < both.width(); x++)
			if ((!pa || pa[x]) && (!pb || pb[x]))
				return true;
	}

	return false;
}

bool Channel::isMatteIntersect(Channel *channel) {
	const Graphics::Surface *myMatte = getCollisionMask(true);
	const Graphics::Surface *yourMatte = channel->getCollisionMask(true);

	return myMatte && yourMatte && masksIntersect(getBbox(), myMatte, channel->getBbox(), yourMatte);
}

bool Channel::isMatteBoxIntersect(Channel *channel) {
	const Graphics::Surface *myMatte = getCollisionMask(true);

	return myMatte && masksIntersect(getBbox(), myMatte, channel->getBbox(), channel->getCollisionMask(false));
}

// "Compares the position of two sprites to determine whether the quad of
// sprite1 touches (intersects) the quad of sprite2" -- so a turned sprite does
// not count with the whole rectangle around it
bool Channel::isBoxIntersect(Channel *channel) {
	if (!_sprite->isRotated() && !channel->_sprite->isRotated())
		return getBbox().intersects(channel->getBbox());

	return masksIntersect(getBbox(), getCollisionMask(false), channel->getBbox(), channel->getCollisionMask(false));
}

// this contains channel. i.e. myBox contain yourBox
bool Channel::isMatteWithin(Channel *channel) {
	Common::Rect myBbox = getBbox();
	Common::Rect yourBbox = channel->getBbox();

	if (!myBbox.contains(yourBbox))
		return false;

	const Graphics::Surface *myMatte = getCollisionMask(true);
	const Graphics::Surface *yourMatte = channel->getCollisionMask(true);
	if (!myMatte || !yourMatte)
		return false;

	for (int i = yourBbox.top; i < yourBbox.bottom; i++) {
		const byte *my = (const byte *)myMatte->getBasePtr(yourBbox.left - myBbox.left, i - myBbox.top);
		const byte *your = (const byte *)yourMatte->getBasePtr(0, i - yourBbox.top);

		for (int j = yourBbox.left; j < yourBbox.right; j++, my++, your++)
			if (!*my && *your)
				return false;
	}

	return true;
}

bool Channel::isActiveVideo() {
	if (_sprite && (!_sprite->_cast || _sprite->_cast->_type != kCastDigitalVideo))
		return false;

	return true;
}

void Channel::updateVideoTime() {
	if (isActiveVideo())
		_movieTime = ((DigitalVideoCastMember *)_sprite->_cast)->getMovieCurrentTime();
}

bool Channel::isVideoDirectToStage() {
	if (!_sprite->_cast || _sprite->_cast->_type != kCastDigitalVideo)
		return false;

	return ((DigitalVideoCastMember *)_sprite->_cast)->_directToStage;
}

void Channel::setCast(CastMemberID memberID) {
	// release previous widget
	if (_sprite->_cast)
		_sprite->_cast->releaseWidget();

	bool hasChanged = _sprite->_castId != memberID;

	// Replace the cast member in the sprite.
	// Only change the dimensions if the "stretch" flag is set,
	// indicating that the sprite has already been warped away from cast
	// dimensions. In puppet mode Lingo can first change the
	// dimensions of the sprite, -then- change the cast ID, and expect
	// those custom dimensions to stick around.
	_sprite->setCast(memberID, !_sprite->_stretch);

	// Duplicate of the special cases in setClean.
	// Maybe it makes sense to force setClean to use setCast instead?
	if (hasChanged && _sprite->_cast) {
		if (_sprite->_cast->_type == kCastDigitalVideo) {
			DigitalVideoCastMember *dv = (DigitalVideoCastMember *)_sprite->_cast;
			if (dv->loadVideoFromCast()) {
				_movieTime = 0;
				dv->setChannel(this);
				dv->startVideo();
			}
		} else if (_sprite->_cast->_type == kCastFilmLoop ||
					_sprite->_cast->_type == kCastMovie) {
			// Brand new film loop, back to its first cell -- which is index 0,
			// the same value the constructor starts on. The counter indexes
			// Score::_scoreCache directly, and that array holds score frame 1
			// at [0]: loadFrames() counts from 1 and pushes as it goes, so
			// there is no dummy entry in front.
			//
			// Starting at 1 skipped the first cell of every loop, and for a
			// loop that does not repeat it skipped it for good --
			// incrementFilmLoops() only advances while _filmLoopFrame is below
			// the last index, so it never came back round. A loop of exactly
			// one cell was then asked for a frame it does not have and drew
			// nothing at all: "Film loop frame 1 requested, only 1 available",
			// 46 times in one TKKG 14 session, which is a figure standing
			// there without the head its one-cell loop holds.
			_filmLoopFrame = 0;
			_filmLoopFrameShown = false;
		}
	}

	replaceWidget();

	// Based on Director in a Nutshell, page 15
	_sprite->setAutoPuppet(kAPCast, true);
	setNeedsDraw();
}

void Channel::setClean(Sprite *nextSprite, bool partial) {
	if (!nextSprite)
		return;

	CastMemberID previousCastId(0, 0);
	bool replace = isDirty(nextSprite);

	// for dirty situation that we need to replace widget.
	// if cast are modified, then we need to replace it
	// if cast size are changed, and we may need to replace it, because we may having the scaled bitmap castmember
	// other situation, e.g. position changing, we will let channel to handle it. So we don't have to replace widget
	bool dimsChanged = !hasTextCastMember(_sprite) && (_sprite->_width != nextSprite->_width || _sprite->_height != nextSprite->_height);

	// if spriteType is changing, then we may need to re-create the widget since spriteType will guide when we creating widget
	bool spriteTypeChanged = _sprite->_spriteType != nextSprite->_spriteType;

	// A turned picture is drawn into the widget, whose size depends on the angle
	const int32 previousAngle = _sprite->_angleRot;
	const bool wasRotated = _sprite->isRotated();

	if (nextSprite) {
		// for the non-puppet QDShape, since we won't use isDirty to check whether the QDShape is changed.
		// so we may always keep the sprite info because we need it to draw QDShape.
		if (_sprite->_puppet || _sprite->_autoPuppet || (!nextSprite->isQDShape() && partial)) {
			// Updating scripts, etc. does not require a full re-render
			_sprite->_scriptId = nextSprite->_scriptId;
			updateScriptData(nextSprite);

			// When Lingo overrides only a sprite's cast member (`set the member of
			// sprite`) on a sprite the score is still animating, the member is
			// auto-puppeted but the position should keep following the score --
			// otherwise the swapped-in member is stranded at the previous member's
			// stale loc. We re-sync the position from the score only in exactly
			// that case: the member was puppeted to something different than the
			// score expects, the loc itself wasn't puppeted, and the score
			// actually specified a position this frame (kSCBStartPoint). This
			// deliberately leaves alone sprites whose member matches the score
			// (their own loc is authoritative) and never touches anything but the
			// position.
			//
			// The `!_puppet` is load-bearing and measured: a channel that Lingo
			// puppeted with puppetSprite ignores the score completely. Measured in
			// Director MX by puppeting empty channels and then walking the playhead
			// into the frame that places them -- the score's position, its ink and
			// even its cast member all stayed out. Only the auto-puppet case below,
			// where Lingo wrote a member without puppeting the channel, follows the
			// score, and only its position.
			if (!_sprite->_puppet && _sprite->getAutoPuppet(kAPCast) &&
					_sprite->_castId != nextSprite->_castId &&
					!_sprite->getAutoPuppet(kAPLoc) && !_sprite->getAutoPuppet(kAPLocH) &&
					!_sprite->getAutoPuppet(kAPLocV) && !_sprite->getAutoPuppet(kAPBbox) &&
					!_sprite->getAutoPuppet(kAPRect) &&
					(nextSprite->_copyBackMask & kSCBStartPoint) &&
					_sprite->_startPoint != nextSprite->_startPoint) {
				// Only adopt the score position if it actually places the sprite on
				// the stage. A cleared/transitioning score track reports a (0,0)
				// loc which, for a centre-registered sprite, would shove it mostly
				// off the top-left -- never an intended placement (e.g. the
				// full-screen backgrounds during a scene change). The genuine cases
				// (the localised logo) land on-screen.
				Common::Point regOff = _sprite->_cast ?
					_sprite->_cast->getRegistrationOffset(_sprite->_width, _sprite->_height) :
					Common::Point(0, 0);
				int newLeft = nextSprite->_startPoint.x - regOff.x;
				int newTop = nextSprite->_startPoint.y - regOff.y;
				if (newLeft > -_sprite->_width / 2 && newTop > -_sprite->_height / 2) {
					_sprite->_startPoint = nextSprite->_startPoint;
					setDirty();
				}
			}
		} else {
			previousCastId = _sprite->_castId;
			replaceSprite(nextSprite);
		}
	}

	// FIXME: organize the logic here.
	// for the dirty puppet sprites, we will always replaceWidget since previousCastId is 0, but we shouldn't replace the widget of there are only position changing
	// e.g. we won't want a puppet editable text sprite changing because that will cause the loss of text.
	if (replace) {
		bool turned = _sprite->_angleRot != previousAngle && (wasRotated || _sprite->isRotated());
		replaceWidget(previousCastId, dimsChanged || spriteTypeChanged || turned);
	}

	updateTextCast();
	updateGlobalAttr();

	// reset the stop time when we are not playing video
	if (_stopTime && (!_sprite->_cast || (_sprite->_cast && _sprite->_cast->_type != kCastDigitalVideo)))
		_stopTime = 0;

	_widgetDirty = false;
}

void Channel::setStretch(bool enabled) {
	if (!enabled) {
		// when the stretch flag is manually disabled,
		// revert whatever dimensions the sprite has to
		// the default in the cast
		setDirty();

		if (_sprite->_cast) {
			Common::Rect bbox = _sprite->_cast->getBbox();
			_sprite->setWidth(bbox.width());
			_sprite->setHeight(bbox.height());
		}
	}
	_sprite->_stretch = enabled;
}

// this is used to for setting and updating text castmember
// e.g. set editable, update dims for auto expanding
void Channel::updateTextCast() {
	if (!_sprite->_cast || _sprite->_cast->_type != kCastText)
		return;

	setEditable(_sprite->getEditable());

	if (_widget) {
		Graphics::MacText *textWidget = (Graphics::MacText *)_widget;
		// if we got auto expand text, then we update dims to sprite
		if (!textWidget->getFixDims() && (_sprite->_width != _widget->_dims.width() || _sprite->_height != _widget->_dims.height())) {
			_sprite->_width = _widget->_dims.width();
			_sprite->_height = _widget->_dims.height();
			setDirty();
		}
	}
}

bool Channel::getEditable() {
	if (_sprite->_cast && _sprite->_cast->_type == kCastText) {
		if (_widget && (Graphics::MacText *)_widget->isEditable()) {
			return true;
		}
	}
	return false;
}

void Channel::setEditable(bool editable) {
	if (_sprite->_cast && _sprite->_cast->_type == kCastText) {
		// if the sprite is editable, then we refresh the selEnd and setStart
		if (_widget) {
			((Graphics::MacText *)_widget)->setEditable(editable);
			// we only set the first editable text member in score active
			if (editable) {
				Graphics::MacWidget *activewidget = g_director->_wm->getActiveWidget();
				if (activewidget == nullptr || !activewidget->isEditable())
					g_director->_wm->setActiveWidget(_widget);
			}
		}
	}
}

// we may optimize this by only update those attributes when we are changing them
// but not to pass them to widgets every time
void Channel::updateGlobalAttr() {
	if (!_sprite->_cast)
		return;

	// update text info, including selEnd and selStart
	if (_sprite->_cast->_type == kCastText && _sprite->_editable && _widget)
		((Graphics::MacText *)_widget)->setSelRange(g_director->getCurrentMovie()->_selStart, g_director->getCurrentMovie()->_selEnd);

	// update button info, including checkBoxType
	if ((_sprite->_cast->_type == kCastButton || isButtonSprite(_sprite->_spriteType)) && _widget) {
		((Graphics::MacButton *)_widget)->setCheckBoxType(g_director->getCurrentMovie()->_checkBoxType);
		((Graphics::MacButton *)_widget)->setCheckBoxAccess(g_director->getCurrentMovie()->_checkBoxAccess);
	}
}

// Score behaviors and the sprite lifetime are scripting data, not rendering data.
// They have to be carried over from the score even when the sprite is puppeted,
// otherwise puppetSprite() would silently detach a sprite's behaviors. Director
// keeps them attached.
void Channel::updateScriptData(Sprite *nextSprite) {
	// Both the behavior list and the sprite lifetime are D6+ data
	if (g_director->getVersion() < 600)
		return;

	_sprite->_behaviors = nextSprite->_behaviors;
	_sprite->_spriteInfo = nextSprite->_spriteInfo;

	_startFrame = _sprite->_spriteInfo.startFrame;
	_endFrame = _sprite->_spriteInfo.endFrame;
}

void Channel::replaceSprite(Sprite *nextSprite) {
	if (!nextSprite)
		return;

	bool hasWidget = _sprite->_cast && _widget;
	// release the widget, because we may having the new one
	if (_sprite->_cast && !canKeepWidget(_sprite, nextSprite)) {
		_sprite->_cast->releaseWidget();
		hasWidget = false;
	}
	int16 width = _sprite->_width;
	int16 height = _sprite->_height;

	if (!(_sprite->_puppet || _sprite->getAutoPuppet(kAPCast)) && (_sprite->_castId != nextSprite->_castId)) {
		// if there's a video in the old sprite that's different, stop it before we continue
		if (_sprite->_cast && _sprite->_cast->_type == kCastDigitalVideo) {
			((DigitalVideoCastMember *)_sprite->_cast)->stopVideo();
			((DigitalVideoCastMember *)_sprite->_cast)->seekMovie(0);
			((DigitalVideoCastMember *)_sprite->_cast)->setChannel(nullptr);
		}
		// if there's a video in the new sprite that's different, start it before we continue
		if (nextSprite->_cast && nextSprite->_cast->_type == kCastDigitalVideo) {
			if (((DigitalVideoCastMember *)nextSprite->_cast)->loadVideoFromCast()) {
				_movieTime = 0;
				_movieRate = 1.0;
				((DigitalVideoCastMember *)nextSprite->_cast)->setChannel(this);
				_startTime = 0;

				_stopTime = ((DigitalVideoCastMember *)nextSprite->_cast)->getMovieTotalTime();
				((DigitalVideoCastMember *)nextSprite->_cast)->rewindVideo();
				((DigitalVideoCastMember *)nextSprite->_cast)->startVideo();
			}
		}
		// if there's a brand new film loop in the new sprite, reset the frame counter
		if (nextSprite->_cast && nextSprite->_cast->_type == kCastFilmLoop) {
			_filmLoopFrame = 0;
			_filmLoopFrameShown = false;
		}
	}

	_sprite->replaceFrom(nextSprite);

	// TODO: auto expand text size is meaning less for us, not all text
	// since we are using initialRect for the text cast member now, then the sprite size is meaning less for us.
	// thus, we keep the _sprite size here
	if (hasTextCastMember(_sprite) && hasWidget) {
		_sprite->_width = width;
		_sprite->_height = height;
	}

	updateScriptData(nextSprite);
}

void Channel::setDirty() {
	_widgetDirty = true;
	// _widgetDirty alone is only read by isDirty(), and that runs in
	// Score::updateSprites() -- which updateStage() skips. TKKG 14's map ramps
	// `sprite(n).blend` and calls updateStage() each step, so the darkening
	// reached the screen only where some other sprite forced a repaint.
	_needsDraw = true;
}

void Channel::setPosition(int x, int y, bool force) {
	Common::Point newPos(x, y);
	if (_constraint > 0 && _score && _constraint <= _score->_channels.size()) {
		Common::Rect constraintBbox = _score->_channels[_constraint]->getRollOverBbox();
		debugC(3, kDebugEvents, "Channel::setPosition(): constraint channel %d, member %s, sprite %dx%d at %d,%d, bbox %d,%d..%d,%d",
				_constraint, _score->_channels[_constraint]->_sprite->_castId.asString().c_str(),
				_score->_channels[_constraint]->_sprite->_width, _score->_channels[_constraint]->_sprite->_height,
				_score->_channels[_constraint]->getPosition().x, _score->_channels[_constraint]->getPosition().y,
				constraintBbox.left, constraintBbox.top, constraintBbox.right, constraintBbox.bottom);
		newPos.x = MIN(constraintBbox.right, MAX(constraintBbox.left, newPos.x));
		newPos.y = MIN(constraintBbox.bottom, MAX(constraintBbox.top, newPos.y));
	}
	_sprite->setPosition(newPos.x, newPos.y);
	// Update the dimensons on the widget
	if (_widget) {
		Common::Rect dims = _widget->getDimensions();
		dims.translate(newPos.x - dims.left, newPos.y - dims.top);
		_widget->setDimensions(dims);
	}
}

// here is the place for deciding whether the widget can be keep or not
// here's the definition, we first need to have widgets to keep, and the cast is not modified(modified means we need to re-create the widget)
// and the castId should be same while castId should not be zero
bool Channel::canKeepWidget(CastMemberID castId) {
	if (_widget && _sprite && _sprite->_cast && !_sprite->_cast->isModified() && castId.member && castId == _sprite->_castId) {
		return true;
	}
	return false;
}

bool Channel::canKeepWidget(Sprite *currentSprite, Sprite *nextSprite) {
	if (_widget && currentSprite && currentSprite->_cast && nextSprite && nextSprite->_cast && !currentSprite->_cast->isModified() && currentSprite->_castId == nextSprite->_castId && currentSprite->_castId.member) {
		// The widget holds already flipped pixels, so the same cast member drawn
		// the other way round needs a new one.
		if (currentSprite->isFlippedH() != nextSprite->isFlippedH() ||
				currentSprite->isFlippedV() != nextSprite->isFlippedV() ||
				turnsDiffer(currentSprite, nextSprite))
			return false;
		return true;
	}
	return false;
}

// currently, when we are setting hilite, we delete the widget and the re-create it
// so we may optimize this if this operation takes much time
void Channel::replaceWidget(CastMemberID previousCastId, bool force) {
	// An embedded movie is composited via getSubChannels(); its own channels
	// must not create widgets, or the shared window would draw them at the
	// embedded movie's native position.
	if (_score && _score->getMovie() && _score->getMovie()->_isEmbedded) {
		if (_widget) {
			delete _widget;
			_widget = nullptr;
		}
		return;
	}

	// if the castmember is the same, and we are not modifying anything which cannot be handle by channel. Then we don't replace the widget
	if (!force && canKeepWidget(previousCastId)) {
		debug(5, "Channel::replaceWidget(): skip deleting %s", _sprite->_castId.asString().c_str());
		return;
	}

	if (_widget) {
		delete _widget;
		_widget = nullptr;
	}

	if (_sprite && _sprite->_cast) {
		// use sprite type to guide us how to draw the cast
		// if the type don't match, then we will set it as transparent. i.e. don't create widget
		if (!_sprite->checkSpriteType())
			return;

		if (_sprite->_cast->needsReload()) {
			_sprite->_cast->load();
		}
		// always use the unstretched dims.
		// because only the stretched sprite will have different channel size and sprite size
		// we need the original image to scale the sprite.
		// for the scaled bitmap castmember, it has scaled dims on sprite size, so we don't have to worry about it.
		Common::Rect bbox(getBbox(true));
		_sprite->_cast->setModified(false);

		_widget = _sprite->_cast->createWidget(bbox, this, _sprite->_spriteType);
		if (_widget) {
			_widget->_priority = _priority;
			_widget->draw();

			// Only auto-expanding text (and buttons) size the sprite from the widget:
			// fixed text would re-add its shadow chrome each rebuild and creep larger.
			if (_sprite->_cast->_type == kCastButton ||
					(_sprite->_cast->_type == kCastText && !((Graphics::MacText *)_widget)->getFixDims())) {
				_sprite->_width = _widget->_dims.width();
				_sprite->_height = _widget->_dims.height();
			}
		}
	}
}

bool Channel::updateWidget() {
	if (_sprite->_cast && (_sprite->_cast->_type == kCastDigitalVideo) && _sprite->_cast->isModified()) {
		replaceWidget();
		return true;
	}

	if (_sprite->_cast && (_sprite->_cast->_type == kCastText) && _sprite->_editable) {
		if (_widget && _widget->_active) {
			// small hack: update the castID/scriptID used for keyDown events.
			// typing happens at the WM level, and this is one of the few places we can intercept it
			Movie *movie = g_director->getCurrentMovie();
			movie->_currentKeyDownCastID = _sprite->_castId;
			movie->_currentKeyDownSpriteScriptID = _sprite->_scriptId;
			movie->_currentKeyDownSpriteImmediate = _sprite->_immediate;
		}
	}

	if (_widget && _widget->needsRedraw()) {
		if (_sprite->_cast) {
			_sprite->_cast->updateFromWidget(_widget, _sprite->_editable);

		}
		_widget->draw();
		return true;
	}
	return false;
}

bool Channel::isTrail() {
	return _sprite->_trails || (_sprite->_cast &&
			(_sprite->_cast->_type == kCastDigitalVideo) &&
			(((DigitalVideoCastMember *)_sprite->_cast)->_directToStage));
}

int Channel::getMouseChar(int x, int y) {
	if (_sprite->_spriteType != kTextSprite)
		return -1;

	if (!_widget) {
		warning("Channel::getMouseChar getting mouse char on a non-existing widget");
		return -1;
	}

	return ((Graphics::MacText *)_widget)->getMouseChar(x, y);
}

int Channel::getMouseWord(int x, int y) {
	if (_sprite->_spriteType != kTextSprite)
		return -1;

	if (!_widget) {
		warning("Channel::getMouseWord getting mouse word on a non-existing widget");
		return -1;
	}

	return ((Graphics::MacText *)_widget)->getMouseWord(x, y);
}

int Channel::getMouseItem(int x, int y) {
	if (_sprite->_spriteType != kTextSprite)
		return -1;

	if (!_widget) {
		warning("Channel::getMouseItem getting mouse item on a non-existing widget");
		return -1;
	}

	return ((Graphics::MacText *)_widget)->getMouseItem(x, y);
}

int Channel::getMouseLine(int x, int y) {
	if (_sprite->_spriteType != kTextSprite)
		return -1;

	if (!_widget) {
		warning("Channel::getMouseLine getting mouse line on a non-existing widget");
		return -1;
	}

	return ((Graphics::MacText *)_widget)->getMouseLine(x, y);
}

bool Channel::hasSubChannels() {
	if ((_sprite->_cast) && (_sprite->_cast->_type == kCastFilmLoop || _sprite->_cast->_type == kCastMovie)) {
		return true;
	}
	return false;
}

Common::Array<Channel> *Channel::getSubChannels() {
	if (_sprite->_cast) {
		Common::Rect bbox = getBbox();
		// Film loop placement diagnostics (--debugflags=images --debuglevel=3):
		// the score sprite's width/height drive the bbox passed to getSubChannels;
		// if they differ from the film loop's natural size the figure is scaled.
		if (debugChannelSet(3, kDebugImages))
			debugC(3, kDebugImages, "Channel::getSubChannels(): filmloop cast %s, sprW/H %dx%d, bbox %dx%d@%d,%d, loopFrame %d, ink %d, stretch %d",
				_sprite->_castId.asString().c_str(), _sprite->_width, _sprite->_height,
				bbox.width(), bbox.height(), bbox.left, bbox.top,
				_filmLoopFrame, _sprite->_ink, _sprite->_stretch);
		if (_sprite->_cast->_type == kCastFilmLoop)
			return ((FilmLoopCastMember *)_sprite->_cast)->getSubChannels(bbox, _filmLoopFrame, _sprite->_ink, _sprite->getForeColor(), _sprite->getBackColor());
		else if (_sprite->_cast->_type == kCastMovie)
			return ((MovieCastMember *)_sprite->_cast)->getSubChannels(bbox, _filmLoopFrame, _sprite->_ink, _sprite->getForeColor(), _sprite->getBackColor());
	}
	warning("Channel doesn't have any sub-channels");
	return nullptr;
}

CastMemberID Channel::getSubChannelSound1() {
	if (_sprite->_cast) {
		if (_sprite->_cast->_type == kCastFilmLoop)
			return ((FilmLoopCastMember *)_sprite->_cast)->getSubChannelSound1(_filmLoopFrame);
		else if (_sprite->_cast->_type == kCastMovie)
			return ((MovieCastMember *)_sprite->_cast)->getSubChannelSound2(_filmLoopFrame);
	}
	warning("Channel doesn't have any sub-channels");
	return CastMemberID();
}

CastMemberID Channel::getSubChannelSound2() {
	if (_sprite->_cast) {
		if (_sprite->_cast->_type == kCastFilmLoop)
			return ((FilmLoopCastMember *)_sprite->_cast)->getSubChannelSound1(_filmLoopFrame);
		else if (_sprite->_cast->_type == kCastMovie)
			return ((MovieCastMember *)_sprite->_cast)->getSubChannelSound2(_filmLoopFrame);
	}
	warning("Channel doesn't have any sub-channels");
	return CastMemberID();
}

Common::String Channel::formatInfo() {
	return Common::String::format("[sprite: %s], visible: %d, constraint: %d, movieRate: %f, movieTime: %d (%f), filmLoopFrame: %d, startTime: %d, stopTime: %d",
		_sprite->formatInfo().c_str(), _visible,
		_constraint, _movieRate, _movieTime, (float)(_movieTime/60.0f), _filmLoopFrame, _startTime, _stopTime);
}

} // End of namespace Director
