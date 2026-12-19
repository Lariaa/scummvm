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

#include "common/config-manager.h"
#include "common/stream.h"
#include "common/macresman.h"
#include "graphics/surface.h"
#include "graphics/macgui/macwidget.h"
#include "image/bmp.h"
#include "image/jpeg.h"
#include "image/pict.h"
#include "image/png.h"
#include "video/qt_data.h"

#include "director/director.h"
#include "director/cast.h"
#include "director/channel.h"
#include "director/images.h"
#include "director/channel.h"
#include "director/movie.h"
#include "director/picture.h"
#include "director/score.h"
#include "director/sprite.h"
#include "director/types.h"
#include "director/window.h"
#include "director/castmember/bitmap.h"
#include "director/lingo/lingo-object.h"
#include "director/lingo/lingo-the.h"

namespace Director {

// An empty bitmap; whatever is assigned next fills it in.
BitmapCastMember::BitmapCastMember(Cast *cast, uint16 castId)
		: CastMember(cast, castId) {
	_type = kCastBitmap;
	_picture = new Picture();
	_ditheredImg = nullptr;
	_matteSource = nullptr;
	_matte = nullptr;
	_noMatte = false;
	_bytes = 0;
	_pitch = 0;
	_flags2 = 0;
	_regX = _regY = 0;
	_clut = CastMemberID(0, 0);
	_ditheredTargetClut = CastMemberID(0, 0);
	_bitsPerPixel = 0;
	_external = false;
	_editVersion = 0;
	_updateFlags = 0;
	_tag = MKTAG('B', 'I', 'T', 'D');
	_version = cast ? cast->_version : 0;
	_initialRect = Common::Rect(0, 0);
	_boundingRect = Common::Rect(0, 0);
	_loaded = true;		// no resource behind it, so nothing will ever load it
}

BitmapCastMember::BitmapCastMember(Cast *cast, uint16 castId, Common::SeekableReadStreamEndian &stream, uint32 castTag, uint16 version, uint8 flags1)
		: CastMember(cast, castId, stream) {
	_type = kCastBitmap;
	_picture = new Picture();
	_ditheredImg = nullptr;
	_matteSource = nullptr;
	_matte = nullptr;
	_noMatte = false;
	_bytes = 0;
	_pitch = 0;
	_flags2 = 0;
	_regX = _regY = 0;
	_clut = CastMemberID(0, 0);
	_ditheredTargetClut = CastMemberID(0, 0);
	_bitsPerPixel = 0;
	_external = false;
	_editVersion = 0;
	_updateFlags = 0;
	_version = version;

	if (debugChannelSet(5, kDebugLoading)) {
		stream.hexdump(stream.size());
	}

	if (version < kFileVer400) {
		_flags1 = flags1;	// region: 0 - auto, 1 - matte, 2 - disabled

		_updateFlags |= (_flags1 & kFlagCenterRegPointD4) ? kFlagCenterRegPoint : 0;
		_updateFlags |= (_flags1 & kFlagMatteD4) ? kFlagMatte : 0;

		_bytes = stream.readUint16();
		// A little context about how bitmap bounding boxes are stored.
		// In the Director editor, images can be edited on a big scrolling canvas with
		// the image in the middle. _initialRect describes the location on that virtual
		// canvas, with the top-left being the start position of the image.
		// _regX and _regY is the registration offset, in canvas space.
		// This means if a bitmap cast member is placed at (64, 64) on the score, the
		// registration offset of the image is placed at (64, 64).
		// By default the registration offset is the dead centre of the image.
		// _boundingRect I think is used internally by the editor and not elsewhere.
		_initialRect = Movie::readRect(stream);
		_boundingRect = Movie::readRect(stream);
		_regY = stream.readSint16();
		_regX = stream.readSint16();

		if (_bytes & 0x8000) {
			_bitsPerPixel = stream.readUint16();
			int clutId = stream.readSint16();

			if (clutId < 0) // builtin palette (negative IDs map to system palettes)
				_clut = CastMemberID(clutId - 1, -1);
			else if (clutId > 0)
				_clut = CastMemberID(clutId, DEFAULT_CAST_LIB);
			// clutId == 0 means "use movie's current palette"; leave _clut as null CastMemberID(0,0)
		} else {
			_bitsPerPixel = 1;
			_clut = CastMemberID(kClutSystemMac, -1);
		}

		_pitch = _initialRect.width();

		if (_bitsPerPixel == 1) {
			if (_pitch % 16)
				_pitch += 16 - (_initialRect.width() % 16);
		}

		_pitch *= _bitsPerPixel;
		_pitch >>= 3;
		if (_pitch % 2)
			_pitch += 2 - (_pitch % 2);

	} else if (version >= kFileVer400 && version < kFileVer600) {
		_flags1 = flags1;

		_updateFlags |= (_flags1 & kFlagCenterRegPointD4) ? kFlagCenterRegPoint : 0;
		_updateFlags |= (_flags1 & kFlagMatteD4) ? kFlagMatte : 0;

		_pitch = stream.readUint16();
		_pitch &= 0x0fff;

		_initialRect = Movie::readRect(stream);
		_boundingRect = Movie::readRect(stream);
		_regY = stream.readUint16();
		_regX = stream.readUint16();

		_bitsPerPixel = 0;

		if (stream.pos() < stream.size()) {
			// castSize is > 22 bytes
			stream.readByte();
			_bitsPerPixel = stream.readByte();
			int clutCastLib = -1;
			if (version >= kFileVer500) {
				clutCastLib = stream.readSint16();
			}
			int clutId = stream.readSint16();

			if (clutId < 0) // builtin palette (negative IDs map to system palettes)
				_clut = CastMemberID(clutId - 1, -1);
			else if (clutId > 0) {
				if (clutCastLib <= 0) {
					// clutCastLib <= 0 means no explicit cast lib was specified:
					//   -1: ScummVM write convention for "same cast as bitmap"
					//    0: Mac Director 6 convention for "primary/default palette cast"
					// Try the bitmap's own cast first, then search all movie casts
					// for a registered palette with this member ID. This is only a
					// first guess; clutToDrawWith() settles it when the picture is
					// converted.
					_clutImplicit = true;
					clutCastLib = _cast->_castLibID;
					Movie *paletteMovie = _cast->getMovie();
					if (paletteMovie && !g_director->hasPalette(CastMemberID(clutId, clutCastLib))) {
						for (auto &castPair : *paletteMovie->getCasts()) {
							CastMemberID candidate(clutId, castPair._key);
							if (g_director->hasPalette(candidate)) {
								clutCastLib = castPair._key;
								break;
							}
						}
					}
				}
				_clut = CastMemberID(clutId, clutCastLib);
			}
			// clutId == 0 means "use movie's current palette"; leave _clut as null CastMemberID(0,0)
			if (stream.pos() < stream.size()) {
				// castSize > 26 bytes on D4, > 28 bytes on D5
				stream.readUint16();
				/* uint16 unk1 = */ stream.readUint16();
				stream.readUint16();

				stream.readUint32();
				stream.readUint32();

				_flags2 = stream.readUint16();
			}
		}

		if (_bitsPerPixel == 0)
			_bitsPerPixel = 1;

		int tail = stream.size() - stream.pos();
		if (tail > 0) {
			warning("BUILDBOT: BitmapCastMember: %d bytes left", tail);
			if (debugChannelSet(2, kDebugLoading)) {
				byte buf[256];
				tail = MIN(256, tail);
				stream.read(buf, tail);
				debug("BitmapCastMember: tail");
				Common::hexdump(buf, tail);
			}
		}
	} else if (version >= kFileVer600 && version < kFileVer1100) {
		_flags1 = flags1;
		_pitch = stream.readUint16();

		_initialRect = Movie::readRect(stream);

		if (version >= kFileVer700) {
			_alphaThreshold = stream.readByte();
			stream.readByte(); // padding
		} else {
			stream.readUint16(); // padding
		}

		_editVersion = stream.readUint16();

		_scrollPoint.y = stream.readSint16();
		_scrollPoint.x = stream.readSint16();

		_regY = stream.readUint16();
		_regX = stream.readUint16();
		// 22 bytes of mandatory header

		if (stream.pos() < stream.size()) {
			_updateFlags = stream.readByte();

			// The member says whether its alpha channel counts. Director 8
			// Demystified, under useAlpha: "alpha channel information is used
			// when the useAlpha property is TRUE, and it is ignored when the
			// value is FALSE (the default). The useAlpha property only works on
			// 32-bit images." kFlagFollowAlpha is where that switch is stored;
			// the flag was read here all along and never asked.
			//
			// Plenty of 32-bit artwork carries an alpha plane that is not a
			// silhouette. Loewenzahn 5's login screen has three such members --
			// "schneckenmaske", "zugmaske" and "augenmaske" -- whose alpha is a
			// halftone of alternating rows crossed by a diagonal. Used as a
			// matte it painted exactly that pattern into the open doors of the
			// first three wagons; the other three wagons use members whose alpha
			// is constant, fall back to the flood fill, and look right.
			//
			// Counted over whole titles, the flag and a usable alpha go
			// together: Loewenzahn 5 937 members with both against 34 with an
			// alpha but no flag, Loewenzahn 8 3572 against 33, TKKG 14 13786
			// against 54. The exceptions are named "...maske" or "..._print", or
			// hold no fully opaque pixel at all. The confirmed cases keep their
			// flag: Loewenzahn 8's "Rahmen" (the frame with the see-through
			// middle) and its treasure chest both carry it.
			_useAlpha = (_updateFlags & kFlagFollowAlpha) != 0;

			// This is color image flag
			if (_pitch & 0x8000) {
				_pitch &= 0x3fff;

				_bitsPerPixel = stream.readByte();

				int clutCastLib = -1;
				if (version >= kFileVer500) {
					clutCastLib = stream.readSint16();
				}
				int clutId = stream.readSint16();

				if (clutId < 0) // builtin palette (negative IDs map to system palettes)
					_clut = CastMemberID(clutId - 1, -1);
				else if (clutId > 0) {
					if (clutCastLib <= 0) {
						// clutCastLib <= 0 means no explicit cast lib was specified:
						//   -1: ScummVM write convention for "same cast as bitmap"
						//    0: Mac Director 6 convention for "primary/default palette cast"
						// Try the bitmap's own cast first, then search all movie casts
						// for a registered palette with this member ID. This is only a
						// first guess; clutToDrawWith() settles it when the picture is
						// converted.
						_clutImplicit = true;
						clutCastLib = _cast->_castLibID;
						Movie *paletteMovie = _cast->getMovie();
						if (paletteMovie && !g_director->hasPalette(CastMemberID(clutId, clutCastLib))) {
							for (auto &castPair : *paletteMovie->getCasts()) {
								CastMemberID candidate(clutId, castPair._key);
								if (g_director->hasPalette(candidate)) {
									clutCastLib = castPair._key;
									break;
								}
							}
						}
					}
					_clut = CastMemberID(clutId, clutCastLib);
				} else if (clutCastLib == -1) {
					// Built-in palettes count down from 0 in this field, as they do in the
					// config's default palette: -101 is System - Win, and 0 is System - Mac,
					// not "no palette". On a 16- or 32-bit display Director shows every 8-bit
					// bitmap through its own palette. Director MX shows TKKG 14's intro, whose
					// artwork all carries (-1, 0), in the Mac colours although the movie
					// default is System - Win; the outros of TKKG 6, 7 and 8 (the red TKKG
					// card, the Macromedia logo) are pictures through the Mac palette and
					// noise through the game's own.
					_clut = CastMemberID(kClutSystemMac, -1);
				}
				// clutId == 0 with any other cast lib is left null: "use movie's current palette"
			} else {
				_bitsPerPixel = 1;
			}
		} else {
			// Minimal 22-byte header — no colour info present
			if (_pitch & 0x8000)
				_pitch &= 0x3fff;
			_bitsPerPixel = 1;
		}

		int tail = stream.size() - stream.pos();
		if (tail > 0) {
			warning("BUILDBOT: BitmapCastMember: %d bytes left", tail);
			if (debugChannelSet(2, kDebugLoading)) {
				byte buf[256];
				tail = MIN(256, tail);
				stream.read(buf, tail);
				debug("BitmapCastMember: tail");
				Common::hexdump(buf, tail);
			}
		}
	} else {
		warning("STUB: BitmapCastMember::BitmapCastMember(): Bitmaps not yet supported for version v%d (%d)", humanVersion(version), version);
	}

	debugC(3, kDebugLoading, "  BitmapCastMember: %s", formatInfo().c_str());

	_tag = castTag;
}

BitmapCastMember::BitmapCastMember(Cast *cast, uint16 castId, Image::ImageDecoder *img, uint8 flags1)
	: CastMember(cast, castId) {
	_type = kCastBitmap;
	_matteSource = nullptr;
	_matte = nullptr;
	_noMatte = false;
	_bytes = 0;
	if (img != nullptr) {
		_picture = new Picture(*img);
	}
	_ditheredImg = nullptr;
	_clut = CastMemberID(0, 0);
	_ditheredTargetClut = CastMemberID(0, 0);
	_initialRect = Common::Rect(0, 0, img->getSurface()->w, img->getSurface()->h);
	_pitch = img->getSurface()->pitch;
	_bitsPerPixel = img->getSurface()->format.bytesPerPixel * 8;
	_regY = img->getSurface()->h / 2;
	_regX = img->getSurface()->w / 2;
	_flags1 = flags1;
	_flags2 = 0;
	_tag = 0;
	_external = false;
	_editVersion = 0;
	_updateFlags = 0;

	_version = g_director->getVersion();
}

BitmapCastMember::BitmapCastMember(Cast *cast, uint16 castId, BitmapCastMember &source)
	: CastMember(cast, castId) {
	_type = kCastBitmap;
	// force a load so we can copy the cast resource information
	source.load();
	_loaded = true;

	_initialRect = source._initialRect;
	_boundingRect = source._boundingRect;
	if (cast == source._cast)
		_children = source._children;

	_picture = source._picture ? new Picture(*source._picture) : nullptr;
	_ditheredImg = nullptr;
	_matteSource = nullptr;
	_matte = nullptr;

	_pitch = source._pitch;
	_regX = source._regX;
	_regY = source._regY;
	// _flags2 took the registration point instead of the flags, and _flags1 was
	// not carried over at all. Both only speak up when the cast is written back:
	// a non-zero _flags2 adds the 16-byte tail to the 'CASt' record and is
	// written into it, so a duplicate whose regY happened to be non-zero -- that
	// is, nearly every one -- grew a tail it never had, with a byte pair of its
	// own height in it. _flags1 decides the D4 flags byte and, with it, the
	// record's size.
	_flags1 = source._flags1;
	_flags2 = source._flags2;
	_bytes = source._bytes;
	_clut = source._clut;
	_clutImplicit = source._clutImplicit;
	_ditheredTargetClut = source._ditheredTargetClut;
	_editVersion = source._editVersion;
	_updateFlags = source._updateFlags;
	_scrollPoint = source._scrollPoint;

	_bitsPerPixel = source._bitsPerPixel;

	_tag = source._tag;
	_matteSource = nullptr;
	_matte = nullptr;
	_noMatte = false;
	_external = source._external;
	_alphaThreshold = source._alphaThreshold;
	_useAlpha = source._useAlpha;

	_version = source._version;

	warning("BitmapCastMember(): Duplicating source %d to target %d! This is unlikely to work properly, as the resource loader is based on the cast ID", source._castId, castId);
}

BitmapCastMember::~BitmapCastMember() {
	delete _picture;

	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
	}

	// _matte is the scaled copy handed out last, except when the drawn size
	// matched the source -- then it is the source itself, and must not be freed
	// twice.
	if (_matte && _matte != _matteSource) {
		_matte->free();
		delete _matte;
	}
	_matte = nullptr;

	if (_matteSource) {
		_matteSource->free();
		delete _matteSource;
		_matteSource = nullptr;
	}
}

// The palette a bitmap is drawn against right now: what the score says, the
// movie's default when the score says nothing, and the Mac system palette when
// neither resolves. createWidget() and isModified() must agree on this, or a
// cached conversion is compared against an id that was never used to make it.
CastMemberID BitmapCastMember::currentStagePalette() {
	Movie *movie = g_director->getCurrentMovie();
	if (!movie)
		return CastMemberID(kClutSystemMac, -1);

	CastMemberID paletteId = movie->getScore()->getCurrentPalette();
	if (paletteId.isNull())
		paletteId = movie->_defaultPalette;
	if (!g_director->getPalette(paletteId))
		paletteId = CastMemberID(kClutSystemMac, -1);

	return paletteId;
}

Graphics::MacWidget *BitmapCastMember::createWidget(Common::Rect &bbox, Channel *channel, SpriteType spriteType) {
	if (!_picture) {
		warning("BitmapCastMember::createWidget: No picture");
		return nullptr;
	}

	// skip creating widget when the bbox is not available, maybe we should create it using initialRect
	if (!bbox.width() || !bbox.height())
		return nullptr;

	// Check if we need to dither the image
	const Graphics::PixelFormat &dstFmt = g_director->_wm->_pixelformat;
	const Graphics::PixelFormat &srcFmt = _picture->_surface.format;
	int dstBpp = dstFmt.bytesPerPixel;
	int srcBpp = srcFmt.bytesPerPixel;

	const byte *pal = _picture->_palette;
	bool previouslyDithered = _ditheredImg != nullptr;

	// _ditheredImg should contain a cached copy of the bitmap after any expensive
	// colourspace transformations (e.g. palette remapping or dithering).

	if (isModified() || !previouslyDithered) {
		if (_ditheredImg) {
			_ditheredImg->free();
			delete _ditheredImg;
			_ditheredImg = nullptr;
			_ditheredTargetClut = CastMemberID(0, 0);
		}

		if (dstBpp == 1) {
			// ScummVM using 8-bit video

			if (srcBpp > 1) {

				_ditheredImg = _picture->_surface.convertTo(g_director->_wm->_pixelformat, nullptr, 0, g_director->_wm->getPalette(), g_director->_wm->getPaletteSize());

				pal = g_director->_wm->getPalette();
			} else if (srcBpp == 1) {
				_ditheredImg = getDitherImg();
			}
		} else {
			// ScummVM using RGB video
			if (srcBpp > 1 && srcFmt != dstFmt) {
				// non-indexed surface, convert to destination format.
				// it's important that we check the formats instead of the Bpp;
				// 16-bit can have 565 and 555 formatted images
				_ditheredImg = _picture->_surface.convertTo(g_director->_wm->_pixelformat, nullptr, 0, g_director->_wm->getPalette(), g_director->_wm->getPaletteSize());

			} else if (srcBpp == 1) {
				_ditheredImg = getDitherImg();
			}
		}

		Movie *movie = g_director->getCurrentMovie();
		Score *score = movie->getScore();

		if (_ditheredImg) {
			if (srcBpp > 1) {
				// Record which palette this quantisation was made for, exactly
				// as getDitherImg() does for an indexed source. Without it the
				// result is cached forever: isModified() has nothing to compare
				// against, the widget is never rebuilt, and the member keeps the
				// colours of whatever palette happened to be up the first time
				// it was drawn.
				_ditheredTargetClut = currentStagePalette();

				// A 16- or 32-bit source carries no palette, and the conversion
				// above passed none. What that costs depends entirely on the
				// stage: onto an 8-bit stage every pixel is matched against the
				// window manager's palette by nearest colour, onto a truecolour
				// stage nothing is lost and only the channel order changes.
				//
				// Say which of the two it was. The line used to claim a
				// quantisation either way, and in a truecolour title -- TKKG 13
				// and 14 are built that way -- that sent the search for a
				// colour fault off to the palette, where there was nothing to
				// find.
				//
				// Naming clutToDrawWith() here would print a palette that was
				// never consulted; the score's current palette is printed
				// instead, because when it drifts from the window manager's the
				// shift is the palette's fault rather than the conversion's.
				if (dstBpp == 1) {
					const byte *wmPal = g_director->_wm->getPalette();
					uint wmColors = g_director->_wm->getPaletteSize();
					uint32 sum = 0;
					for (uint i = 0; i < wmColors * 3; i++)
						sum = sum * 31 + wmPal[i];
					debugC(4, kDebugImages, "BitmapCastMember::createWidget(): Quantising cast %d (%d bpp, no source palette) onto the window manager's %d colours, checksum 0x%08x; the score's current palette is %s",
							_castId, srcBpp * 8, wmColors, sum, score->getCurrentPalette().asString().c_str());
				} else {
					debugC(4, kDebugImages, "BitmapCastMember::createWidget(): Reformatting cast %d (%d bpp) to the truecolour stage, no colours lost; the score's current palette is %s",
							_castId, srcBpp * 8, score->getCurrentPalette().asString().c_str());
				}
			} else {
				debugC(4, kDebugImages, "BitmapCastMember::createWidget(): Dithering cast %d from source palette %s to target palette %s", _castId, clutToDrawWith().asString().c_str(), score->getCurrentPalette().asString().c_str());
			}
		} else if (previouslyDithered) {
			debugC(4, kDebugImages, "BitmapCastMember::createWidget(): Removed dithered image for cast %d, score palette %s matches cast member", _castId, score->getCurrentPalette().asString().c_str());

		}
	}

	Graphics::MacWidget *widget = new Graphics::MacWidget(g_director->getCurrentWindow()->getMacWindow(), bbox.left, bbox.top, bbox.width(), bbox.height(), g_director->_wm, false);

	Graphics::Surface *srcSurface = _ditheredImg ? _ditheredImg : &_picture->_surface;
	if ((srcSurface->w <= 0) || (srcSurface->h <= 0)) {
		// We're copying from a zero-sized surface; fill widget with white so transparent ink works
		//
		// Say which member it was: with any ink but Background Transparent this is a
		// white rectangle on the stage, and the Loewenzahn titles show several of
		// those with nothing in the log to name them.
		debugC(2, kDebugImages, "BitmapCastMember::createWidget(): cast %d has a %dx%d surface, filling the widget white",
				_castId, srcSurface->w, srcSurface->h);
		Common::Rect dims = widget->getDimensions();
		widget->getSurface()->fillRect(Common::Rect(dims.width(), dims.height()), g_director->_wm->_colorWhite);
	} else if (channel && channel->_sprite && channel->_sprite->isRotated()) {
		// Channel::getMask() keeps the corners around the turned picture clear
		Graphics::Surface *surface = widget->getSurface()->surfacePtr();
		widget->getSurface()->fillRect(Common::Rect(surface->w, surface->h), g_director->_wm->_colorWhite);

		Common::Rect upright = channel->_sprite->getUnrotatedBbox();
		Graphics::Surface picture;
		picture.create(upright.width(), upright.height(), surface->format);
		copyStretchImg(srcSurface, &picture, _initialRect, upright, pal);

		Common::Rect whole(picture.w, picture.h);
		if (channel->_sprite->isFlippedH())
			picture.flipHorizontal(whole);
		if (channel->_sprite->isFlippedV())
			picture.flipVertical(whole);

		channel->_sprite->rotateSurface(&picture, *surface);
		picture.free();
		return widget;
	} else {
		// scale for drawing a different size sprite
		copyStretchImg(
			srcSurface,
			widget->getSurface()->surfacePtr(),
			_initialRect,
			bbox,
			pal
		);
	}

	// Sprite::isFlippedH()/isFlippedV() fold the score's flip bits together with
	// the D7 rotation and skew fields, so this stays in step with the bbox that
	// Sprite::getBbox() computed for the same sprite.
	if (channel && channel->_sprite) {
		bool flipH = channel->_sprite->isFlippedH();
		bool flipV = channel->_sprite->isFlippedV();

		if (flipH || flipV) {
			Graphics::Surface *surface = widget->getSurface()->surfacePtr();
			Common::Rect whole(surface->w, surface->h);

			if (flipH)
				surface->flipHorizontal(whole);
			if (flipV)
				surface->flipVertical(whole);
		}
	}

	return widget;
}

// Whether member id of cast is a palette. Cast::getCastMember() queues what it
// finds for loading, so look into the table directly.
static bool isPaletteMember(Cast *cast, int id) {
	if (!cast || !cast->_loadedCast || !cast->_loadedCast->contains(id))
		return false;

	CastMember *member = cast->_loadedCast->getVal(id);
	return member && member->_type == kCastPalette;
}

CastMemberID BitmapCastMember::clutToDrawWith() {
	if (!_clutImplicit || !_cast)
		return _clut;

	// A clut with cast lib 0 names its palette by member number alone. In TKKG
	// 1-9 that palette is never in the bitmap's own cast but in the shared one --
	// the "TKKG-Palette", member 42 of global.cst (1 in TKKG 1-4) -- whereas a
	// clut with cast lib -1 always points into the bitmap's own cast.
	//
	// The constructor picked a cast lib by asking g_director->hasPalette(), and
	// that table is keyed by cast lib *number* and keeps the palettes of earlier
	// movies, where the same number named another cast. TKKG 7's Sz09 has its own
	// cast at castLib 5, where member 42 is a bitmap; Intro_t had GlobalF there,
	// whose member 42 is a different palette, and in true colour the room and
	// the TV of Sz09 were converted through it. 8-bit mode never noticed, as it
	// draws the indices unconverted. So ask what the members of the drawing
	// movie's casts are: the own cast if it holds a palette under that number,
	// else the lowest cast lib that does.
	int id = _clut.member;
	if (isPaletteMember(_cast, id))
		return CastMemberID(id, _cast->_castLibID);

	Movie *movie = g_director->getCurrentMovie();
	if (!movie)
		return _clut;

	int lib = 0;
	for (auto &castPair : *movie->getCasts()) {
		if ((!lib || castPair._key < lib) && isPaletteMember(castPair._value, id))
			lib = castPair._key;
	}
	return lib ? CastMemberID(id, lib) : _clut;
}

Graphics::Surface *BitmapCastMember::getDitherImg() {
	if (!_picture->_surface.getPixels())
        return nullptr;
	Graphics::Surface *dither = nullptr;

	// Convert indexed image to indexed palette
	Movie *movie = g_director->getCurrentMovie();
	Score *score = movie->getScore();
	int targetBpp = g_director->_wm->_pixelformat.bytesPerPixel;

	// Get the current score palette. Note that this is the ID of the palette in the list, not the cast member!
	// Resolved in one place so that the id a conversion is tagged with is the
	// same one isModified() later compares against.
	CastMemberID wantedPaletteId = score->getCurrentPalette();
	if (wantedPaletteId.isNull())
		wantedPaletteId = movie->_defaultPalette;
	CastMemberID currentPaletteId = currentStagePalette();
	if (currentPaletteId != wantedPaletteId) {
		// Last resort. Whatever gets converted here may come out recoloured, so say
		// when it happens instead of doing it silently.
		warning("BitmapCastMember::getDitherImg(): cast %d has no usable target palette (%s), falling back to the Mac system palette",
				_castId, wantedPaletteId.asString().c_str());
	}
	PaletteV4 *currentPalette = g_director->getPalette(currentPaletteId);
	if (!currentPalette) {
		warning("BitmapCastMember::getDitherImg(): cast %d has no palette to convert into at all, leaving it alone", _castId);
		return nullptr;
	}
	CastMemberID castPaletteId = clutToDrawWith();
	// It is possible for Director to have saved an invalid ID in _clut;
	// if this is the case, do no dithering.
	if (castPaletteId.isNull())
		castPaletteId = currentPaletteId;

	// Check if the palette is in the middle of a color fade event
	bool isColorCycling = score->isPaletteColorCycling();

	const byte *dstPalette = targetBpp == 1 ? currentPalette->palette : nullptr;
	int dstPaletteCount = targetBpp == 1 ? currentPalette->length : 0;

	// First, check if the palettes are different
	switch (_bitsPerPixel) {
	// 1bpp - this is preconverted to 0x00 and 0xff, change nothing.
	case 1:
		break;
	// 2bpp - convert to nearest using the standard 2-bit palette.
	case 2:
		{
			const PaletteV4 &srcPal = g_director->getLoaded4Palette();
			dither = _picture->_surface.convertTo(g_director->_wm->_pixelformat, srcPal.palette, srcPal.length, dstPalette, dstPaletteCount, Graphics::kDitherNaive);
		}
		break;
	// 4bpp - if using a builtin palette, use one of the corresponding 4-bit ones.
	case 4:
		{
			const auto pals = g_director->getLoaded16Palettes();
			// in D4 you aren't allowed to use custom palettes for 4-bit images, so uh...
			// I guess default to the mac palette?
			CastMemberID palIndex = pals.contains(castPaletteId) ? castPaletteId : CastMemberID(kClutSystemMac, -1);
			const PaletteV4 &srcPal = pals.getVal(palIndex);
			dither = _picture->_surface.convertTo(g_director->_wm->_pixelformat, srcPal.palette, srcPal.length, dstPalette, dstPaletteCount, Graphics::kDitherNaive);
		}
		break;
	// 8bpp - if using a different palette, and we're not doing a color cycling operation, convert using nearest colour matching
	case 8:
		// "break" means falling back to the default of rendering the image with
		// the current 8-bit palette. The below is only about -redithering colours-;
		// i.e. redrawing the picture to use the current palette.
		// Only redither 8-bit images in 8-bit mode if we have the remap palette flag set, or it is external
		if (targetBpp == 1 && !movie->_remapPalettesWhenNeeded && !_external)
			break;
		if (targetBpp != 1 && score->_puppetPalette && !_external) {
			// we're in true colour mode, rendering a paletted image, and the puppet palette has been set
			// use the score palette
			const byte *palPtr = currentPalette->palette;
			int palCount = currentPalette->length;
			dither = _picture->_surface.convertTo(g_director->_wm->_pixelformat, palPtr, palCount, dstPalette, dstPaletteCount, Graphics::kDitherNaive);
			break;
		}
		if (_external || (targetBpp != 1) || (castPaletteId != currentPaletteId && !isColorCycling)) {
			const auto pals = g_director->getLoadedPalettes();
			CastMemberID palIndex = pals.contains(castPaletteId) ? castPaletteId : CastMemberID(kClutSystemMac, -1);

			// A _clut names a cast lib by the number it had in the movie the
			// member was authored in. Load the same external cast into a movie
			// that orders its casts differently and that number points at the
			// wrong lib -- or at none. The member id is still good, so look for
			// the palette in the bitmap's own cast before giving up: that is
			// where its siblings keep theirs.
			if (palIndex != castPaletteId && !castPaletteId.isNull() && _cast) {
				CastMemberID sameCast(castPaletteId.member, _cast->_castLibID);
				if (pals.contains(sameCast)) {
					debugC(4, kDebugImages, "BitmapCastMember::getDitherImg(): cast %d wants palette %s, which is not loaded; using %s from its own cast",
							_castId, castPaletteId.asString().c_str(), sameCast.asString().c_str());
					palIndex = sameCast;
				}
			}

			// Unlike getPalette(), this lookup says nothing when it misses -- it
			// just swaps in the Mac system palette and carries on, which recolours
			// the whole image. Name it, or a wrong-palette render is invisible in
			// a log.
			if (palIndex != castPaletteId && palIndex == CastMemberID(kClutSystemMac, -1))
				warning("BitmapCastMember::getDitherImg(): cast %d wants palette %s, which is not loaded; falling back to the Mac system palette",
						_castId, castPaletteId.asString().c_str());

			const PaletteV4 &srcPal = pals.getVal(palIndex);

			// If it is an external image, use the included palette.
			// For BMP images especially, they'll often have the right colors
			// but in the wrong palette order.
			const byte *palPtr = _external ? _picture->_palette : srcPal.palette;
			int palCount = _external ? _picture->getPaletteCount() : srcPal.length;

			// Which palette actually got used, and is it the one the member asked
			// for? The line above this one only says which ID was picked; two
			// different libraries can hold a member 42 and only one of them is a
			// palette at all. TKKG 7 rendered faces red in Sz09, where the bitmaps
			// carry clut (0, 42) -- "the default palette cast" -- castLib 5 holds a
			// bitmap at 42 and castLib 4 the real "TKKG-Palette"; this line showed
			// a stale palette under (42, 5), see clutToDrawWith().
			//
			// A checksum settles it in one run: same sum for wanted and used means
			// the mix-up is harmless and the fault lies elsewhere; different sums
			// name the wrong palette as the cause. The first entries are printed
			// too, because a palette is recognisable by them.
			if (debugChannelSet(4, kDebugImages)) {
				uint32 sum = 0;
				for (int i = 0; i < palCount * 3; i++)
					sum = sum * 31 + palPtr[i];

				Common::String head;
				for (int i = 0; i < MIN(4, palCount); i++)
					head += Common::String::format(" %d,%d,%d", palPtr[i * 3], palPtr[i * 3 + 1], palPtr[i * 3 + 2]);

				// The score's palette too, so one line carries both sides of the
				// comparison. Equal sums mean the two IDs name the same colours
				// and the conversion is a no-op worth skipping.
				uint32 curSum = 0;
				for (int i = 0; i < currentPalette->length * 3; i++)
					curSum = curSum * 31 + currentPalette->palette[i];

				debugC(4, kDebugImages, "BitmapCastMember::getDitherImg(): cast %d wanted %s (loaded: %s), used %s%s, %d entries, sum 0x%08x, first%s; score palette %s sum 0x%08x%s",
						_castId, castPaletteId.asString().c_str(),
						pals.contains(castPaletteId) ? "yes" : "NO",
						_external ? "the image's own palette" : palIndex.asString().c_str(),
						(!_external && palIndex != castPaletteId) ? " (SUBSTITUTED)" : "",
						palCount, sum, head.c_str(),
						currentPaletteId.asString().c_str(), curSum,
						(curSum == sum) ? " -- IDENTICAL" : "");
			}
			dither = _picture->_surface.convertTo(g_director->_wm->_pixelformat, palPtr, palCount, dstPalette, dstPaletteCount, Graphics::kDitherNaive);
		}
		break;
	default:
		break;
	}

	if (dither) {
		// Save the palette ID so we can check if a redraw is required
		_ditheredTargetClut = currentPaletteId;

		if (!_external && targetBpp == 1) {
			// Finally, the first and last colours in the palette are special. No matter what the palette remap
			// does, we need to scrub those to be the same.
			const Graphics::Surface *src = &_picture->_surface;
			for (int y = 0; y < src->h; y++) {
				for (int x = 0; x < src->w; x++) {
					const int test = *(const byte *)src->getBasePtr(x, y);
					if (test == 0 || test == (1 << _bitsPerPixel) - 1) {
						*(byte *)dither->getBasePtr(x, y) = test == 0 ? 0x00 : 0xff;
					}
				}
			}
		}
	}
	return dither;

}

bool BitmapCastMember::isModified() {
	if (CastMember::isModified()) {
		// Let's us use "setChanged" when changing the picture through Lingo
		return true;
	}
	// Check for palette changes.
	// If a bitmap has a custom palette assigned to it, createWidget()
	// will dither the image so that it fits within the current palette.
	// When the score palette changes, we need to flag that the widget needs
	// to be recreated.
	// A 16- or 32-bit bitmap has no palette of its own, so _clut says nothing
	// about it -- but on an 8-bit stage it is still quantised onto the stage
	// palette, and that result goes just as stale when the palette changes.
	// _ditheredTargetClut is set whenever a conversion was made, by either
	// path, so it is the thing to ask.
	if (!_clut.isNull() || !_ditheredTargetClut.isNull())
		return !_ditheredTargetClut.isNull() && _ditheredTargetClut != currentStagePalette();

	return false;
}

void BitmapCastMember::createMatte() {
	_matteVersion++;

	// Like background trans, but all white pixels NOT ENCLOSED by coloured pixels
	// are transparent
	//
	// A member is allowed to be 0x0: games park an empty placeholder bitmap in a
	// channel to blank it, and load() hands those a zero-sized surface. There is
	// nothing to flood fill, and a zero-sized matte would take getMatte() into
	// Surface::scale() with a null source. In 8-bit mode the corner search below
	// never found a colour on such an image and left _noMatte set, so this only
	// surfaced once TKKG 8 started running in true colour, where the corner search
	// is skipped: its "dummy" member crashed the golf course scene.
	if (!_picture || _picture->_surface.w <= 0 || _picture->_surface.h <= 0
			|| _initialRect.width() <= 0 || _initialRect.height() <= 0) {
		_noMatte = true;
		return;
	}

	// Which pixels are enclosed depends on the picture alone, not on the size it
	// gets drawn at, so this runs once at the image's own size. getMatte() scales
	// the result. Doing it per drawn size meant a member asked for two sizes in
	// turn -- a film loop cell and the sprite around it -- reran the flood fill on
	// every switch: TKKG 8's intro rebuilt one 654x439 bitmap's matte 2745 times,
	// alternating between 1503x1423 and 892x991, at seconds per frame.
	// A 32-bit source carries the artist's own alpha channel, and where it is
	// really used it beats the flood fill outright. The fill is seeded from the
	// edges, so it can never reach an enclosed region -- Janosch Panama's walking
	// bear kept white patches between its legs; it can only answer yes or no
	// where the artwork has a soft edge; and it hunts for paper white, which is
	// the wrong question entirely when the transparent region is stored as black.
	//
	// Measured on that bear (147x170, cast 169): the alpha plane holds 0 for
	// 17690 pixels and 255 for 4497, with a handful of 254/253 along the outline,
	// and exactly those 17690 are the 0xf0f0f0 paper. The file already says what
	// is background.
	const Graphics::Surface &src = _picture->_surface;

	debugC(1, kDebugImages, "BitmapCastMember::createMatte(): cast %d: source %dx%d %s, declared %d bpp",
			_castId, src.w, src.h, src.format.toString().c_str(), _bitsPerPixel);

	_matteFromAlpha = false;

	if (src.format.bytesPerPixel == 4 && src.format.aBits() == 8 && _useAlpha) {
		Graphics::Surface *fromAlpha = new Graphics::Surface();
		fromAlpha->create(src.w, src.h, Graphics::PixelFormat::createFormatCLUT8());

		uint8 lowest = 0xff;
		uint8 highest = 0;

		for (int y = 0; y < src.h; y++) {
			for (int x = 0; x < src.w; x++) {
				uint8 a, r, g, b;
				src.format.colorToARGB(src.getPixel(x, y), a, r, g, b);

				// Same polarity as the flood-fill result below: 0x00 is
				// background. The blitter reads a mask byte as coverage rather
				// than only testing it, so a partly transparent outline pixel
				// keeps its softness.
				fromAlpha->setPixel(x, y, a);

				lowest = MIN(lowest, a);
				highest = MAX(highest, a);
			}
		}

		// A channel that says nothing about the shape is a *constant* one, and
		// something has to be marked clear for there to be a shape at all. It
		// does not have to reach full opacity anywhere: a member can be
		// translucent everywhere it is drawn at all.
		//
		// Requiring a 0xff used to be the test, and it threw away a plane that
		// was perfectly good. TKKG 14's beach animates a figure through sixteen
		// cells (scene35.cxt members 2-17) whose alpha runs 0 to 51 -- twenty
		// per cent, never more. Those fell back to the flood fill, which cannot
		// key artwork that stores black under its clear pixels, so each cell
		// painted as an opaque black rectangle over the bay. A census of the
		// same file says the old test was both too strict and aimed at nothing:
		// 27 of 312 32-bit members never reach 0xff, and **none at all** carries
		// a constant plane; Scene01.cxt says 71 of 1339 and likewise none.
		if (lowest == 0 && highest > 0) {
			if (_matteSource) {
				// getMatte() hands out _matteSource itself when the drawn size
				// matches, so _matte may be the very same object.
				if (_matte == _matteSource)
					_matte = nullptr;
				_matteSource->free();
				delete _matteSource;
			}
			_matteSource = fromAlpha;
			_noMatte = false;
			_matteFromAlpha = true;
			debugC(1, kDebugImages, "BitmapCastMember::createMatte(): cast %d, name %s: matte taken from the alpha channel, %d..%d", _castId, _name.c_str(), lowest, highest);
			return;
		}

		debugC(1, kDebugImages, "BitmapCastMember::createMatte(): cast %d: alpha channel marks nothing clear (%d..%d); using the flood fill",
				_castId, lowest, highest);

		fromAlpha->free();
		delete fromAlpha;
	}

	Common::Rect bbox(_initialRect.width(), _initialRect.height());

	Graphics::Surface tmp;
	tmp.create(bbox.width(), bbox.height(), g_director->_pixelformat);

	copyStretchImg(&_picture->_surface, &tmp, _initialRect, bbox);

	// Here the alpha plane is not in use, but it is still in the pixels: white
	// under a clear pixel then misses whiteColor and fences the fill in. The
	// masks on Loewenzahn 5's login screen kept their rows of clear pixels as
	// white stripes in the open wagon doors.
	if (tmp.format.aBits()) {
		uint32 opaque = tmp.format.ARGBToColor(0xff, 0, 0, 0);
		for (int y = 0; y < tmp.h; y++)
			for (int x = 0; x < tmp.w; x++)
				tmp.setPixel(x, y, tmp.getPixel(x, y) | opaque);
	}

	_noMatte = true;

	// Searching white color in the corners
	uint32 whiteColor = 0;
	bool colorFound = false;
	const byte *palette = g_director->getPalette();

	if (tmp.format.isCLUT8()) {
		for (int y = 0; y < tmp.h; y++) {
			for (int x = 0; x < tmp.w; x++) {
				byte color = *(byte *)tmp.getBasePtr(x, y);

				if (palette[color * 3 + 0] == 0xff &&
						palette[color * 3 + 1] == 0xff &&
						palette[color * 3 + 2] == 0xff) {
					whiteColor = color;
					colorFound = true;
					break;
				}

				// Skip entirety of image, scan only the corners
				if (y > 0 && y < tmp.h - 1 && x == 0)
					x = tmp.w - 2;
			}
		}
	} else {
		whiteColor = tmp.format.RGBToColor(0xff, 0xff, 0xff);
		colorFound = true;

		// Truecolor used to assume pure white unconditionally, so artwork with
		// an off-white paper background had nothing to knock out and stayed
		// fully opaque -- Janosch Panama's walking bear and tiger were drawn as
		// solid boxes over the meadow that way, their corners sitting at
		// 0xf0f0f0 rather than 0xffffff.
		//
		// Only near-white counts. Keying whatever happens to sit in the corner,
		// the way the paletted branch above does, is far too eager here: TKKG 8's
		// scenery is full-bleed, and corners of 0xd0e2b6 and 0x733121 had the
		// flood fill eat a wedge out of the middle of the picture. A colour this
		// close to white is paper the artist meant to disappear; anything else is
		// the picture itself.
		if (tmp.w > 0 && tmp.h > 0) {
			uint32 corner = tmp.getPixel(0, 0);
			byte r, g, b;
			tmp.format.colorToRGB(corner, r, g, b);

			// A picture whose edges show pure white has that for its paper, and
			// the corner is just the picture. The street of Kommissar
			// Kugelblitz (3001.dxr, 800x342) has 1064 pixels of pure white along
			// its edges and one tone of its sky, 0xf7f7f7, in the corner: keyed
			// by that the white stayed as a block on the road and the sky had
			// holes.
			int corners = 0, whites = 0;
			for (int y = 0; y < tmp.h; y++) {
				for (int x = 0; x < tmp.w; x += (y > 0 && y < tmp.h - 1 && x == 0 && tmp.w > 1) ? tmp.w - 1 : 1) {
					uint32 color = tmp.getPixel(x, y);
					corners += color == corner;
					whites += color == whiteColor;
				}
			}

			if (corner != whiteColor && corners > whites && r >= 0xe0 && g >= 0xe0 && b >= 0xe0) {
				whiteColor = corner;
				debugC(1, kDebugImages, "BitmapCastMember::createMatte(): cast %d, name %s has off-white paper in the corner; using 0x%08x as background", _castId, _name.c_str(), whiteColor);
			}
		}
	}

	// Matte ink knocks out the background that is connected to the image's edges --
	// the flood fill below is seeded from every edge pixel, so whatever sits in the
	// corner is background by that definition, whatever the image's bit depth.
	// Director looks for pure white, but custom game palettes frequently lack a
	// pure-white entry, so the corner search above fails; that previously left
	// _noMatte set and rendered the whole image opaque (e.g. TKKG6's credits and
	// intro text drawn as solid black boxes). Fall back to the colour actually
	// present at the corner so the paper still becomes transparent.
	if (!colorFound && tmp.format.isCLUT8() && tmp.w > 0 && tmp.h > 0) {
		whiteColor = *(const byte *)tmp.getBasePtr(0, 0);
		colorFound = true;
		debugC(1, kDebugImages, "BitmapCastMember::createMatte(): cast %d, name %s has no pure white; using corner colour 0x%08x as background", _castId, _name.c_str(), whiteColor);
	}

	if (!colorFound) {
		debugC(1, kDebugImages, "BitmapCastMember::createMatte(): No white color for matte image cast %d, name %s", _castId, _name.c_str());
	} else {
		debugC(1, kDebugImages, "BitmapCastMember::createMatte(): Will create matte for cast %d, name %s, whiteColor: 0x%08x", _castId, _name.c_str(), whiteColor);
		if (_matteSource) {
			_matteSource->free();
			delete _matteSource;
			_matteSource = nullptr;
		}

		// Only exact matches. Measured in Director MX 8.5.1 with a 32-bit probe
		// (matte_probe.ls): a block of rgb(247, 255, 255) laid on white paper and
		// touching the member's edge stays opaque, and so does one of
		// rgb(238, 238, 238), so the ink has no tolerance at 8 or at 17. A sheet
		// dithered between white and rgb(238, 238, 238) stays opaque too -- in a
		// checkerboard no white pixel touches another white pixel edgewise, and the
		// fill cannot advance past the border.
		//
		// That last one is Janosch Panama's title sign, which an earlier rule here
		// snapped onto the background to clear. Leaving it opaque is what Director
		// does, so the rule went.

		Graphics::FloodFill matteFill(&tmp, whiteColor, 0, true);

		for (int yy = 0; yy < tmp.h; yy++) {
			matteFill.addSeed(0, yy);
			matteFill.addSeed(tmp.w - 1, yy);
		}

		for (int xx = 0; xx < tmp.w; xx++) {
			matteFill.addSeed(xx, 0);
			matteFill.addSeed(xx, tmp.h - 1);
		}

		matteFill.fillMask();
		Graphics::Surface *matteSurf = matteFill.getMask();
		// convert the mask to the same surface format used for 1bpp bitmaps.
		// this uses the director palette scheme, so white is 0x00 and black is 0xff.
		_matteSource = new Graphics::Surface();
		_matteSource->create(matteSurf->w, matteSurf->h, Graphics::PixelFormat::createFormatCLUT8());
		for (int y = 0; y < matteSurf->h; y++) {
			for (int x = 0; x < matteSurf->w; x++) {
				_matteSource->setPixel(x, y, matteSurf->getPixel(x, y) ? 0x00 : 0xff);
			}
		}
		_noMatte = false;
	}

	tmp.free();
}

Graphics::Surface *BitmapCastMember::getMatte(const Common::Rect &bbox, bool flipH, bool flipV) {
	// Nothing to mask off, and every path below would build a degenerate surface
	if (bbox.width() <= 0 || bbox.height() <= 0)
		return nullptr;

	// Lazy loading of mattes
	if (!_matteSource && !_noMatte) {
		createMatte();

		if (ConfMan.getBool("dump_scripts") && _matteSource) {
			Common::String prepend = _cast->getMacName();
			Common::String filename = Common::String::format("./dumps/%s-%s-%d-matte.png", encodePathForDump(prepend).c_str(), tag2str(_tag), _castId);
			Common::DumpFile bitmapFile;

			bitmapFile.open(Common::Path(filename), true);
			Image::writePNG(bitmapFile, *_matteSource, Video::quickTimeDefaultPalette256);

			bitmapFile.close();
		}
	}

	if (!_matteSource || _matteSource->w <= 0 || _matteSource->h <= 0)
		return nullptr;

	// Hand out the source itself when it is drawn at its own size and the right
	// way round, which is the common case; otherwise build a copy. Scaling a mask
	// samples one byte per target pixel, where redoing the flood fill walks the
	// whole image from every edge.
	if (!flipH && !flipV && _matteSource->w == bbox.width() && _matteSource->h == bbox.height()) {
		if (_matte && _matte != _matteSource) {
			_matte->free();
			delete _matte;
		}
		_matte = _matteSource;
		_matteFlipH = _matteFlipV = false;
		return _matte;
	}

	if (!_matte || _matte == _matteSource || _matte->w != bbox.width() || _matte->h != bbox.height()
			|| _matteFlipH != flipH || _matteFlipV != flipV) {
		if (_matte && _matte != _matteSource) {
			_matte->free();
			delete _matte;
		}
		// Deliberately not copyStretchImg(): that converts to the screen format, so
		// in true-colour mode the 8-bit mask came back 32 bits wide while the
		// blitter walks it one byte per pixel -- the captain ended up boxed in
		// striped white. Surface::scale() keeps the format, copyFrom() of a
		// same-format surface likewise.
		_matte = new Graphics::Surface();
		if (_matteSource->w == bbox.width() && _matteSource->h == bbox.height()) {
			_matte->copyFrom(*_matteSource);
		} else {
			Graphics::Surface *scaled = _matteSource->scale(bbox.width(), bbox.height(), false);
			_matte->copyFrom(*scaled);
			scaled->free();
			delete scaled;
		}

		// The sprite's own flip is applied to the picture in createWidget(), and
		// to the rect in Sprite::getBbox(). The mask has to follow, or it knocks
		// out the mirror image of the background: TKKG 8's harbour captain is
		// assembled from film-loop cells that carry a 180 degree rotation and
		// skew, and his cap and shoes came out ringed in white paper.
		if (flipH || flipV) {
			Common::Rect whole(_matte->w, _matte->h);
			if (flipH)
				_matte->flipHorizontal(whole);
			if (flipV)
				_matte->flipVertical(whole);
		}
		_matteFlipH = flipH;
		_matteFlipV = flipV;
	}

	return _matte;
}

Common::String BitmapCastMember::formatInfo() {
	if (_version < kFileVer600) {
		return Common::String::format(
			"initialRect: %dx%d@%d,%d, boundingRect: %dx%d@%d,%d, foreColor: %d, backColor: %d, regX: %d, regY: %d, pitch: %d, bitsPerPixel: %d, palette: %s",
			_initialRect.width(), _initialRect.height(),
			_initialRect.left, _initialRect.top,
			_boundingRect.width(), _boundingRect.height(),
			_boundingRect.left, _boundingRect.top,
			getForeColor(), getBackColor(),
			_regX, _regY, _pitch, _bitsPerPixel, _clut.asString().c_str()
		);
	} else {
		return Common::String::format(
			"initialRect: %dx%d@%d,%d, scrollPoint: %d,%d, alphaThreshold: %d, foreColor: %d, backColor: %d, regX: %d, regY: %d, pitch: %d, bitsPerPixel: %d, palette: %s, editVersion: %d, updateFlags: 0x%02x",
			_initialRect.width(), _initialRect.height(),
			_initialRect.left, _initialRect.top,
			_scrollPoint.x, _scrollPoint.y,
			_alphaThreshold,
			getForeColor(), getBackColor(),
			_regX, _regY, _pitch, _bitsPerPixel, _clut.asString().c_str(),
			_editVersion, _updateFlags
		);
	}
}

// A bitmap's alpha channel can live in an ALFA chunk of its own: for an image
// stored as JPEG in an ediM chunk, since JPEG cannot carry one -- the Loewenzahn
// titles do this; TKKG 6's older JPEGs have no alpha and no ALFA -- and
// occasionally beside a BITD. It is one byte per pixel with rows padded
// to an even width, packed with the same run-length scheme as BITD. Measured on
// Loewenzahn 8, whose 517x29 and 571x362 overlays unpack to exactly 518 and 572
// bytes a row, and on TKKG 14, where a 13x16 image unpacks to 14.
//
// Returns the plane at the image's own width, or nothing if this member has no
// ALFA, or one that is empty or does not unpack to a whole picture.
static Common::Array<byte> readAlfaChunk(Cast *cast, const Common::Array<Resource> &children, int w, int h) {
	Common::Array<byte> plane;
	if (w <= 0 || h <= 0)
		return plane;

	Common::SeekableReadStreamEndian *stream = nullptr;
	for (auto &child : children) {
		if (child.tag == MKTAG('A', 'L', 'F', 'A')) {
			stream = cast->getResource(child.tag, child.index);
			break;
		}
	}
	if (!stream)
		return plane;

	uint32 pitch = w + (w & 1);
	uint32 need = pitch * h;
	Common::Array<byte> packed;

	if ((uint32)stream->size() == need) {
		packed.resize(need);
		stream->read(packed.data(), need);
	} else {
		while (packed.size() < need) {
			byte data = stream->readByte();
			if (stream->eos())
				break;

			if (data & 0x80) {
				int len = ((data ^ 0xff) & 0xff) + 2;
				byte value = stream->readByte();
				for (int i = 0; i < len; i++)
					packed.push_back(value);
			} else {
				int len = data + 1;
				for (int i = 0; i < len; i++)
					packed.push_back(stream->readByte());
			}
		}
	}
	delete stream;

	if (packed.size() < need)
		return plane;

	plane.resize(w * h);
	for (int y = 0; y < h; y++)
		memcpy(&plane[y * w], &packed[y * pitch], w);

	return plane;
}

static void setAlphaPlane(Graphics::Surface &surface, const Common::Array<byte> &plane) {
	const Graphics::PixelFormat &format = surface.format;
	for (int y = 0; y < surface.h; y++) {
		for (int x = 0; x < surface.w; x++) {
			byte a, r, g, b;
			format.colorToARGB(surface.getPixel(x, y), a, r, g, b);
			surface.setPixel(x, y, format.ARGBToColor(plane[y * surface.w + x], r, g, b));
		}
	}
}

// How much of a plane is clear, and whether it outlines anything at all.
static uint alphaPlaneStats(const Common::Array<byte> &plane, bool &hasClear, bool &hasSolid) {
	uint clear = 0;
	hasClear = hasSolid = false;
	for (uint i = 0; i < plane.size(); i++) {
		if (plane[i] == 0) {
			clear++;
			hasClear = true;
		} else if (plane[i] == 0xff) {
			hasSolid = true;
		}
	}
	return clear;
}

void BitmapCastMember::load() {
	if (_loaded && !_needsReload)
		return;

	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
	}

	_needsReload = false;

	uint32 tag = _tag;
	uint16 imgId = _castId;
	uint16 realId = 0;

	Image::ImageDecoder *img = nullptr;
	Common::SeekableReadStream *pic = nullptr;

	if (_cast->_version >= kFileVer400) {
		for (auto &it : _children) {
			if (it.tag == MKTAG('B', 'I', 'T', 'D')) {
				imgId = it.index;
				tag = it.tag;

				pic = _cast->getResource(tag, imgId);
				break;
			}
		}

		// A bitmap can be stored as embedded media instead of a BITD: the
		// child is an ediM chunk holding a whole image file. Loewenzahn 6-8 keep
		// thousands of bitmaps this way. Sounds use ediM too and name their
		// format in the cast info, but for bitmaps that string is empty, so go
		// by the signature.
		//
		// An ediM is not always a JPEG, and not always the picture we want: of
		// TKKG 6's 6473 bitmaps, 76 carry one, every one of them a PICT (512
		// zero bytes, then the opcodes) -- the Macintosh half of a hybrid title.
		// All 76 have a BITD as well, so none of them ever reaches this branch,
		// and the signature test below passes them over in any case.
		if (pic == nullptr) {
			for (auto &it : _children) {
				if (it.tag != MKTAG('e', 'd', 'i', 'M'))
					continue;

				Common::SeekableReadStreamEndian *media = _cast->getResource(it.tag, it.index);
				if (!media)
					break;

				uint32 signature = media->readUint32BE();
				media->seek(0);

				if ((signature & 0xFFFFFF00) == 0xFFD8FF00) {
					Image::JPEGDecoder decoder;
					if (decoder.loadStream(*media)) {
						// JPEG cannot carry an alpha channel, so Director keeps it
						// in an ALFA chunk beside the ediM. Loewenzahn 6, 7 and 8
						// store a good part of their artwork this way -- 1390, 871
						// and 879 bitmaps -- and without it every transparent area
						// came out as a solid white, light grey or black block: the
						// frame of Loewenzahn 8's lexicon (Lexikon/auswahl.dir,
						// member 105) is 64% clear in its ALFA and was drawn as an
						// opaque grey sheet over the whole screen.
						//
						// Hold the picture in the 32-bit layout BITDDecoder
						// produces, so that the matte and the mask code take their
						// alpha branches exactly as they do for a BITD that carries
						// an alpha plane.
						const Graphics::PixelFormat format(4, 8, 8, 8, 8, 24, 16, 8, 0);
						Graphics::Surface *surface = decoder.getSurface()->convertTo(format);

						Common::Array<byte> alpha = readAlfaChunk(_cast, _children, surface->w, surface->h);
						if (!alpha.empty()) {
							setAlphaPlane(*surface, alpha);

							bool hasClear, hasSolid;
							uint clear = alphaPlaneStats(alpha, hasClear, hasSolid);
							CastMemberInfo *ci = getInfo();
							debugC(2, kDebugImages, "BitmapCastMember::load(): cast %d '%s', %dx%d JPEG, alpha from its ALFA chunk: %d%% clear",
									_castId, ci ? ci->name.c_str() : "", surface->w, surface->h, (int)(100ULL * clear / alpha.size()));
						}

						// Loading is not a runtime change, as in the BITD path below.
						bool wasChanged = _isChanged;
						delete _picture;
						_picture = new Picture();
						_picture->_surface.copyFrom(*surface);
						_bitsPerPixel = 32;
						setModified(true);
						_isChanged = wasChanged;

						surface->free();
						delete surface;
						delete media;
						_loaded = true;
						return;
					}
					warning("BitmapCastMember::load(): cannot decode the JPEG in ediM %d of cast member %d", it.index, _castId);
				} else {
					warning("BitmapCastMember::load(): unhandled ediM format 0x%08x in cast member %d", signature, _castId);
				}

				delete media;
				break;
			}
		}

		Common::String imageFilename = _cast->getLinkedPath(_castId);

		if ((pic == nullptr || pic->size() == 0)
				&& !imageFilename.empty()) {
			// image file is linked, load from the filesystem
			Common::Path location = findPath(imageFilename);
			Common::SeekableReadStream *file = Common::MacResManager::openFileOrDataFork(location);
			if (file) {
				debugC(2, kDebugLoading, "****** Loading file '%s', cast id: %d", imageFilename.c_str(), imgId);
				// Detect the filetype. Director will ignore file extensions, as do we.
				Image::ImageDecoder *decoder = nullptr;
				uint32 fileType = file->readUint32BE();
				file->seek(0);

				if ((fileType >> 16) == MKTAG16('B', 'M')) {
					// Windows Bitmap file
					decoder = new Image::BitmapDecoder();
				} else if ((fileType == 0xffd8ffe0) || (fileType == 0xffd8ffe1) || (fileType == 0xffd8ffe2)) {
					// JPEG file
					decoder = new Image::JPEGDecoder();
				} else {
					// Well... Director allowed someone to add it, so it must be a PICT. No further questions!
					decoder = new Image::PICTDecoder();
				}

				bool res = decoder->loadStream(*file);
				delete file;

				if (res) {
					setPicture(*decoder, decoder->hasPalette());
					_external = true;

					const Graphics::Surface *surf = decoder->getSurface();
					if (decoder->hasPalette()) {
						// For BMPs this sometimes gets set to 16 in the cast record,
						// we should go with what the target image has.
						_bitsPerPixel = 8;
					}

					debugC(5, kDebugImages, "BitmapCastMember::load(): Bitmap: id: %d, w: %d, h: %d, flags1: %x, flags2: %x bytes: %x, bpp: %d clut: %s", imgId, surf->w, surf->h, _flags1, _flags2, _bytes, _bitsPerPixel, _clut.asString().c_str());

					if (ConfMan.getBool("dump_scripts")) {

						Common::String prepend = _cast->getMacName();
						Common::String filename = Common::String::format("./dumps/%s-%s-%d.png", encodePathForDump(prepend).c_str(), tag2str(tag), imgId);
						Common::DumpFile bitmapFile;

						bitmapFile.open(Common::Path(filename), true);
						Image::writePNG(bitmapFile, *decoder->getSurface(), decoder->getPalette().data());

						bitmapFile.close();
					}

					delete pic;
					delete decoder;
					_loaded = true;
					return;
				} else {
					delete decoder;
					warning("BUILDBOT: BitmapCastMember::load(): wrong format for external picture '%s'", location.toString(Common::Path::kNativeSeparator).c_str());
				}
			} else {
				warning("BitmapCastMember::load(): cannot open external picture '%s'", location.toString(Common::Path::kNativeSeparator).c_str());
			}
		} else if ((!pic || (pic->size() == 0)) && (_initialRect.width() == 0) && (_initialRect.height() == 0)) {
			// If an image is 0x0, it doesn't matter if we don't have any data.
			_picture->_surface.create(0, 0, g_director->_wm->_pixelformat);
			delete pic;
			_loaded = true;
			return;
		}
	} else {
		realId = imgId + _cast->_castIDoffset;
		pic = _cast->getResource(tag, realId);
	}

	if (pic == nullptr) {
		warning("BitmapCastMember::load(): Bitmap image %d not found", imgId);
		return;
	}

	int w = _initialRect.width();
	int h = _initialRect.height();

	switch (tag) {
	case MKTAG('D', 'I', 'B', ' '):
		debugC(2, kDebugLoading, "****** Loading 'DIB ' id: %d (%d), %d bytes", imgId, realId, (int)pic->size());
		img = new DIBDecoder();
		break;

	case MKTAG('B', 'I', 'T', 'D'):
		debugC(2, kDebugLoading, "****** Loading 'BITD' id: %d (%d), %d bytes", imgId, realId, (int)pic->size());

		if (w > 0 && h > 0) {
			img = new BITDDecoder(w, h, _bitsPerPixel, _pitch, g_director->getPalette(), _cast->_version);
		} else if (pic->size() == 0) {
			// zero-length bitmap
		} else {
			warning("BitmapCastMember::load(): Bitmap image %d has invalid size", imgId);
		}

		break;

	default:
		warning("BitmapCastMember::load(): Unknown Bitmap CastMember Tag: [%d] %s", tag, tag2str(tag));
		break;
	}

	if (debugChannelSet(7, kDebugLoading)) {
		debug("BitmapCastMember::load(): Bitmap data:");
		pic->hexdump(MIN((int)pic->size(), 512));
	}

	if (!img || !img->loadStream(*pic)) {
		warning("BitmapCastMember::load(): Unable to load id: %d", imgId);
		delete pic;
		delete img;
		return;
	}

	// dumpFile("LoadedBitmap", _castId, MKTAG('B', 'I', 'T', 'D'), (byte *)img->getSurface()->getPixels(), img->getSurface()->h * img->getSurface()->w);

	// setPicture() marks us dirty so the renderer refreshes, but loading
	// itself is not a runtime change: restore the change-tracking state
	bool wasChanged = _isChanged;
	setPicture(*img, true);
	_isChanged = wasChanged;

	// A BITD whose alpha plane held only zeroes has just been made opaque by
	// the decoder. Director may keep the real alpha in an ALFA chunk beside it,
	// as Loewenzahn 8 does for three text overlays in hunde_woelfe.dir (members
	// 182-184). Take it only when it outlines something: 421 other bitmaps in
	// that game carry a good alpha plane next to a constant ALFA, and those
	// must stay exactly as they are.
	if (tag == MKTAG('B', 'I', 'T', 'D') && _bitsPerPixel == 32 &&
			static_cast<BITDDecoder *>(img)->alphaWasEmpty()) {
		Common::Array<byte> alpha = readAlfaChunk(_cast, _children, _picture->_surface.w, _picture->_surface.h);
		bool hasClear = false, hasSolid = false;
		uint clear = alpha.empty() ? 0 : alphaPlaneStats(alpha, hasClear, hasSolid);
		if (!alpha.empty() && hasClear && hasSolid) {
			setAlphaPlane(_picture->_surface, alpha);
			CastMemberInfo *ci = getInfo();
			debugC(2, kDebugImages, "BitmapCastMember::load(): cast %d '%s', %dx%d, empty alpha plane, alpha from its ALFA chunk: %d%% clear",
					_castId, ci ? ci->name.c_str() : "", _picture->_surface.w, _picture->_surface.h, (int)(100ULL * clear / alpha.size()));
		}
	}

	if (ConfMan.getBool("dump_scripts")) {

		Common::String prepend = _cast->getMacName();
		Common::String filename = Common::String::format("./dumps/%s-%s-%d.png", encodePathForDump(prepend).c_str(), tag2str(tag), imgId);
		Common::DumpFile bitmapFile;

		bitmapFile.open(Common::Path(filename), true);
		Image::writePNG(bitmapFile, *img->getSurface(), img->getPalette());

		bitmapFile.close();
	}

	delete img;
	delete pic;

	debugC(5, kDebugImages, "BitmapCastMember::load(): Bitmap: id: %d, w: %d, h: %d, flags1: %x, flags2: %x updateFlags: %x bytes: %x, bpp: %d clut: %s", imgId, w, h, _flags1, _flags2, _updateFlags, _bytes, _bitsPerPixel, _clut.asString().c_str());

	_loaded = true;
}

void BitmapCastMember::unload() {
	if (!_loaded)
		return;

	delete _picture;
	_picture = new Picture();

	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
	}

	_loaded = false;
}

PictureReference *BitmapCastMember::getPicture() const {
	auto picture = new PictureReference;

	// Not sure if we can make the assumption that the owning
	// BitmapCastMember will live as long as any reference,
	// so we'll make a copy of the Picture.
	picture->_picture = new Picture(*_picture);

	return picture;
}

void BitmapCastMember::setPicture(PictureReference &picture) {
	delete _picture;
	_picture = new Picture(*picture._picture);

	// Force redither
	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
	}

	// Make sure we get redrawn
	setModified(true);
	// TODO: Should size be adjusted?
}

void BitmapCastMember::setPicture(Image::ImageDecoder &image, bool adjustSize) {
	delete _picture;
	_picture = new Picture(image);
	if (adjustSize) {
		auto surf = image.getSurface();
		_size = surf->pitch * surf->h + _picture->getPaletteSize();
	}
	// Make sure we get redrawn
	setModified(true);
}

// cropRect is in the picture's own coordinates. The registration point keeps
// pointing at the same pixel, so it moves by the cut-off corner.
void BitmapCastMember::crop(const Common::Rect &cropRect) {
	if (!_picture || _picture->_surface.w <= 0 || _picture->_surface.h <= 0) {
		warning("BitmapCastMember::crop(): cast %d has no picture to crop", _castId);
		return;
	}

	Common::Rect bounds(_picture->_surface.w, _picture->_surface.h);
	Common::Rect area(cropRect);
	area.clip(bounds);

	if (area.width() <= 0 || area.height() <= 0) {
		warning("BitmapCastMember::crop(): cast %d, crop rect %d,%d,%d,%d does not meet the %dx%d picture",
				_castId, cropRect.left, cropRect.top, cropRect.right, cropRect.bottom, bounds.width(), bounds.height());
		return;
	}

	Graphics::Surface cropped;
	cropped.create(area.width(), area.height(), _picture->_surface.format);
	cropped.copyRectToSurface(_picture->_surface, 0, 0, area);

	_picture->_surface.free();
	_picture->_surface.copyFrom(cropped);
	cropped.free();

	debugC(4, kDebugImages, "BitmapCastMember::crop(): cast %d, %dx%d %s -> %d,%d,%d,%d",
			_castId, bounds.width(), bounds.height(), _picture->_surface.format.toString().c_str(),
			area.left, area.top, area.right, area.bottom);

	_regX -= area.left;
	_regY -= area.top;
	_initialRect = Common::Rect(_picture->_surface.w, _picture->_surface.h);
	_boundingRect = _initialRect;
	_pitch = _picture->_surface.pitch;

	// Every cached derivative was built from the old, larger picture. _matte can
	// alias _matteSource, so it goes first (see the destructor).
	if (_ditheredImg) {
		_ditheredImg->free();
		delete _ditheredImg;
		_ditheredImg = nullptr;
		_ditheredTargetClut = CastMemberID(0, 0);
	}
	if (_matte && _matte != _matteSource) {
		_matte->free();
		delete _matte;
	}
	_matte = nullptr;
	if (_matteSource) {
		_matteSource->free();
		delete _matteSource;
		_matteSource = nullptr;
	}
	_noMatte = false;

	setModified(true);
}

Common::Point BitmapCastMember::getRegistrationOffset() {
	return Common::Point(_regX - _initialRect.left, _regY - _initialRect.top);
}

Common::Point BitmapCastMember::getRegistrationOffset(int16 width, int16 height) {
	Common::Point offset = getRegistrationOffset();
	return Common::Point(offset.x * width / MAX((int16)1, _initialRect.width()), offset.y * height / MAX((int16)1, _initialRect.height()));
}


CollisionTest BitmapCastMember::isWithin(const Common::Rect &bbox, const Common::Point &pos, InkType ink, bool flipH, bool flipV) {
	if (!bbox.contains(pos))
		return kCollisionNo;

	if (ink == kInkTypeMatte) {
		Graphics::Surface *matte = getMatte(bbox, flipH, flipV);
		return (matte ? *(byte *)(matte->getBasePtr(pos.x - bbox.left, pos.y - bbox.top)) : true) ? kCollisionYes : kCollisionNo;
	}
	return kCollisionYes;
}

bool BitmapCastMember::hasField(int field) {
	switch (field) {
	case kTheAlphaThreshold:
	case kTheDepth:
	case kTheImage:
	case kTheRegPoint:
	case kThePalette:
	case kThePaletteRef:
	case kThePicture:
	case kTheUseAlpha:
		return true;
	default:
		break;
	}
	return CastMember::hasField(field);
}

Datum BitmapCastMember::getField(int field) {
	Datum d;

	switch (field) {
	case kTheAlphaThreshold:
		d = (int)_alphaThreshold;
		break;
	case kTheUseAlpha:
		d = _useAlpha ? 1 : 0;
		break;
	case kTheDepth:
		d = _bitsPerPixel;
		break;
	case kTheRegPoint:
		d.type = POINT;
		d.u.farr = new FArray;
		d.u.farr->arr.push_back(_regX);
		d.u.farr->arr.push_back(_regY);
		break;
	case kTheImage: {
			// The member's picture as an image object, converted to the screen
			// format once so that copying it against the stage costs nothing per
			// pixel. Director hands out a live handle here; this is a copy, which
			// covers what the games do with it -- reading a member as a source for
			// copyPixels, and assigning a whole image back (see setField).
			Graphics::ManagedSurface *surface = new Graphics::ManagedSurface();
			if (_picture && _picture->_surface.w > 0 && _picture->_surface.h > 0) {
				Graphics::Surface *conv = _picture->_surface.convertTo(g_director->_wm->_pixelformat,
						_picture->_palette, _picture->getPaletteCount(),
						g_director->_wm->getPalette(), g_director->_wm->getPaletteSize());
				if (conv) {
					surface->copyFrom(*conv);
					conv->free();
					delete conv;
				}
			}
			ImageObject *image = new ImageObject(surface, true);
			image->_member = CastMemberID(_castId, _cast ? _cast->_castLibID : DEFAULT_CAST_LIB);
			image->_alphaThreshold = _alphaThreshold;
			image->_useAlpha = _useAlpha;
			return Datum(image);
		}
	case kThePalette:
		// D5 and below return an integer for this field
		if (_clut.castLib > 0) {
			d = Datum(_clut.toMultiplex());
		} else {
			d = Datum(_clut.member);
		}
		break;
	case kThePaletteRef:
		if (_clut.castLib > 0) {
			d = _clut;
		} else if (_clut.castLib == -1) {
			switch (_clut.member) {
			case kClutSystemMac:
				d = Datum("systemMac");
				d.type = SYMBOL;
				break;
			case kClutSystemWin:
				d = Datum("systemWinDir4");
				d.type = SYMBOL;
				break;
			case kClutSystemWinD5:
				d = Datum("systemWin");
				d.type = SYMBOL;
				break;
			case kClutGrayscale:
				d = Datum("grayscale");
				d.type = SYMBOL;
				break;
			case kClutMetallic:
				d = Datum("metallic");
				d.type = SYMBOL;
				break;
			case kClutNTSC:
				d = Datum("NTSC");
				d.type = SYMBOL;
				break;
			case kClutPastels:
				d = Datum("pastels");
				d.type = SYMBOL;
				break;
			case kClutRainbow:
				d = Datum("rainbow");
				d.type = SYMBOL;
				break;
			case kClutVivid:
				d = Datum("vivid");
				d.type = SYMBOL;
				break;
			default:
				break;
			}
		}
		break;
	case kThePicture:
		d.type = PICTUREREF;
		d.u.picture = getPicture();
		break;
	default:
		d = CastMember::getField(field);
	}

	return d;
}

void BitmapCastMember::setField(int field, const Datum &d) {
	switch (field) {
	case kTheDepth:
		warning("BitmapCastMember::setField(): Attempt to set read-only field %s of cast %d", g_lingo->field2str(field), _castId);
		return;
	case kTheAlphaThreshold:
		_alphaThreshold = (byte)CLIP<int>(d.asInt(), 0, 255);
		return;
	case kTheUseAlpha: {
		bool useAlpha = d.asInt() != 0;
		if (useAlpha != _useAlpha) {
			_useAlpha = useAlpha;
			// The cached matte was built the other way round; _matte can alias
			// _matteSource, so it goes first (see the destructor).
			if (_matte && _matte != _matteSource) {
				_matte->free();
				delete _matte;
			}
			_matte = nullptr;
			if (_matteSource) {
				_matteSource->free();
				delete _matteSource;
				_matteSource = nullptr;
			}
			_noMatte = false;
			_modified = true;
		}
		return;
	}
	case kTheRegPoint:
		if (d.type == POINT || (d.type == ARRAY && d.u.farr->arr.size() >= 2)) {
			Score *score = g_director->getCurrentMovie()->getScore();
			score->invalidateRectsForMember(this);
			_regX = d.u.farr->arr[0].asInt();
			_regY = d.u.farr->arr[1].asInt();
			_modified = true;
		} else {
			warning("BitmapCastMember::setField(): Wrong Datum type %d for kTheRegPoint", d.type);
		}
		return;
	case kTheImage:
		// Replacing the member's picture with an image object. TKKG 13 and 14 grab
		// the stage that way -- member("stageBitmap").image = (the stage).image --
		// and then show the member. The pixels arrive in the screen's format, so
		// the member becomes a picture of that depth.
		if (d.type == OBJECT && d.u.obj && d.u.obj->getObjType() == kImageObj) {
			ImageObject *image = static_cast<ImageObject *>(d.u.obj);
			if (image->_surface && image->_surface->w > 0 && image->_surface->h > 0) {
				Score *score = g_director->getCurrentMovie()->getScore();
				if (score)
					score->invalidateRectsForMember(this);

				delete _picture;
				_picture = new Picture();
				_picture->_surface.copyFrom(image->_surface->rawSurface());
				if (_picture->_surface.format.bytesPerPixel == 1)
					_picture->copyPalette(g_director->getPalette(), g_director->getPaletteColorCount());

				// Both caches describe the old picture
				if (_ditheredImg) {
					_ditheredImg->free();
					delete _ditheredImg;
					_ditheredImg = nullptr;
					_ditheredTargetClut = CastMemberID(0, 0);
				}
				if (_matte && _matte != _matteSource) {
					_matte->free();
					delete _matte;
				}
				_matte = nullptr;
				if (_matteSource) {
					_matteSource->free();
					delete _matteSource;
					_matteSource = nullptr;
				}
				_noMatte = false;

				_bitsPerPixel = _picture->_surface.format.bytesPerPixel * 8;
				_pitch = _picture->_surface.pitch;
				_initialRect = Common::Rect(_picture->_surface.w, _picture->_surface.h);
				_boundingRect = _initialRect;
				// A new picture brings its own middle. 'stageBitmap' is a 2x2
				// placeholder registered at 1,1, and keeping that offset drew the
				// 800x600 grab from the stage centre instead of over the stage.
				_regX = (_picture->_surface.w + 1) / 2;
				_regY = (_picture->_surface.h + 1) / 2;
				// An 8-bit grab holds indices into the palette that was on screen.
				_clut = (_bitsPerPixel == 8) ? g_director->_lastPalette : CastMemberID(0, 0);
				_clutImplicit = false;
				setModified(true);
			}
		} else {
			warning("BitmapCastMember::setField(): the image needs an image object, got %s", d.type2str());
		}
		return;
	case kThePalette:
		{
			CastMemberID newClut;
			if (d.isCastRef()) {
				newClut = *d.u.cast;
			} else {
				int id = d.asInt();
				if (id > 0) {
					// For palette IDs, D5 and above use multiples of 0x20000 to denote
					// the castLib in the integer representation
					newClut = CastMemberID().fromMultiplex(id);
				} else if (id < 0) {
					// Negative integer refers to one of the builtin palettes
					newClut = CastMemberID(id, -1);
				} else {
					// 0 indicates a fallback to the default palette settings
					newClut = CastMemberID(0, 0);
				}
			}
			if (newClut != _clut) {
				_clut = newClut;
				_clutImplicit = false;
				_modified = true;
			}
			return;
		}
	case kThePaletteRef:
		{
			CastMemberID newClut = _clut;
			if (d.isCastRef()) {
				newClut = *d.u.cast;
			} else if (d.type == SYMBOL) {
				Common::String name = *d.u.s;
				if (name.equalsIgnoreCase("systemMac")) {
					newClut = CastMemberID(kClutSystemMac, -1);
				} else if (name.equalsIgnoreCase("systemWinDir4")) {
					newClut = CastMemberID(kClutSystemWin, -1);
				} else if (name.equalsIgnoreCase("systemWin")) {
					newClut = CastMemberID(kClutSystemWinD5, -1);
				} else if (name.equalsIgnoreCase("grayscale")) {
					newClut = CastMemberID(kClutGrayscale, -1);
				} else if (name.equalsIgnoreCase("metallic")) {
					newClut = CastMemberID(kClutMetallic, -1);
				} else if (name.equalsIgnoreCase("NTSC")) {
					newClut = CastMemberID(kClutNTSC, -1);
				} else if (name.equalsIgnoreCase("pastels")) {
					newClut = CastMemberID(kClutPastels, -1);
				} else if (name.equalsIgnoreCase("rainbow")) {
					newClut = CastMemberID(kClutRainbow, -1);
				} else if (name.equalsIgnoreCase("vivid")) {
					newClut = CastMemberID(kClutVivid, -1);
				}
			}
			if (newClut != _clut) {
				_clut = newClut;
				_clutImplicit = false;
				_modified = true;
			}
		}
		return;
	case kThePicture:
		if (d.type == PICTUREREF && d.u.picture != nullptr) {
			debugC(4, kDebugImages, "BitmapCastMember::setField(): cast %d takes a %dx%d %s picture, was %dx%d %d bpp",
					_castId, d.u.picture->_picture->_surface.w, d.u.picture->_picture->_surface.h,
					d.u.picture->_picture->_surface.format.toString().c_str(),
					_initialRect.width(), _initialRect.height(), _bitsPerPixel);
			setPicture(*d.u.picture);
			// This is a random PICT from somewhere,
			// set the external flag so we remap the palette.
			_external = true;
			// Recenter the registration point on the new image, rounded to nearest.
			_initialRect = Common::Rect(_picture->_surface.w, _picture->_surface.h);
			_regX = (_picture->_surface.w + 1) / 2;
			_regY = (_picture->_surface.h + 1) / 2;

			// The castId is unchanged, so resize the sprites showing this cast.
			Movie *movie = g_director->getCurrentMovie();
			Score *score = movie ? movie->getScore() : nullptr;
			if (score) {
				for (uint i = 0; i < score->_channels.size(); i++) {
					Channel *ch = score->_channels[i];
					if (ch && ch->_sprite && ch->_sprite->_cast == this && !ch->_sprite->_stretch) {
						ch->_sprite->_width = _initialRect.width();
						ch->_sprite->_height = _initialRect.height();
						ch->setDirty();
					}
				}
			}
		} else {
			warning("BitmapCastMember::setField(): Wrong Datum type %d for kThePicture (or nullptr)", d.type);
		}
		return;
	default:
		break;
	}

	CastMember::setField(field, d);
}

uint32 BitmapCastMember::getCastDataSize() {
	// Must mirror writeCastData() exactly so the 'CASt' resource size is correct.
	// Base fields: _pitch (2) + _initialRect (8) + _boundingRect (8)
	//            + _regY (2) + _regX (2) = 22 bytes.
	uint32 dataSize = 22;

	if (_bitsPerPixel != 0) {
		// skipped byte (1) + _bitsPerPixel (1) + _clut.member (2)
		dataSize += 4;
		// _clut.castLib is only written from D5 on.
		if (_cast->_version >= kFileVer500)
			dataSize += 2;
		if (_flags2 != 0)
			dataSize += 16;
	}

	// In D4 the cast type byte, and (unless 0xFF) the flags byte, are counted in
	// the cast-data size in the header; writeCAStResource() emits them and trims
	// them off before calling writeCastData(). From D5 on they are separate
	// header fields and not part of the cast data (see CastMember::writeCAStResource).
	if (_cast->_version >= kFileVer400 && _cast->_version < kFileVer500) {
		dataSize += 1;					// cast type byte
		if (_flags1 != 0xFF)
			dataSize += 1;				// flags byte
	}

	return dataSize;
}

bool BitmapCastMember::canWriteCastData() {
	// writeCastData() only knows the D4/D5 layout
	return _cast->_version >= kFileVer400 && _cast->_version < kFileVer600;
}

void BitmapCastMember::writeCastData(Common::SeekableWriteStream *writeStream) {
	writeStream->writeUint16BE(_pitch);

	Movie::writeRect(writeStream, _initialRect);
	Movie::writeRect(writeStream, _boundingRect);

	writeStream->writeUint16BE(_regY);
	writeStream->writeUint16BE(_regX);

	if (_bitsPerPixel != 0) {
		writeStream->writeByte(0);		// Skip one byte (not stored)
		writeStream->writeByte(_bitsPerPixel);

		if (_cast->_version >= kFileVer500) {
			if (_clut.castLib == _cast->_castLibID) {
				writeStream->writeSint16BE(-1);
			} else {
				writeStream->writeSint16BE(_clut.castLib);
			}
		}

		if (_clut.member > 0) {
			writeStream->writeSint16BE(_clut.member);
		} else {	// builtin palette
			writeStream->writeSint16BE(_clut.member + 1);
		}

		if (_flags2 != 0) {
			// Skipping 14 bytes because they are not stored in ScummVM Director
			// May need to save in the future, see BitCastMember::BitCastMember constructor
			writeStream->writeUint64BE(0);
			writeStream->writeUint32BE(0);
			writeStream->writeUint16BE(0);
			writeStream->writeUint16BE(_flags2);
		}
	}
	// Ignoring the tail during loading as well as saving
}

uint32 BitmapCastMember::writeBITDResource(Common::SeekableWriteStream *writeStream, uint32 offset) {
	// Load it before writing
	if (!_loaded) {
		load();
	}

	writeStream->seek(offset);

	writeStream->writeUint32LE(MKTAG('B', 'I', 'T', 'D'));
	writeStream->writeUint32LE(getBITDResourceSize());

	if (_external) {
		warning("BitmapCastMember::writeBITDResource: the bitmap is external, ignoring for now");
		return 8;		// 8 for the tag and size
	}

	// No compression for now
	Graphics::Surface pixels;
	Graphics::PixelFormat format;
	format.bytesPerPixel = 1;
	pixels.create(_pitch, _picture->_surface.h, format);

	debugC(5, kDebugSaving, "BitmapCastMember::writeBITDResource: Saving 'BITD' Resource: bitsPerPixel: %d, castId: %d", _bitsPerPixel, _castId);
	for (int y = 0; y < _picture->_surface.h; y++) {
		byte *ptr = (byte *)pixels.getBasePtr(0, y);

		for (int x = 0; x < _picture->_surface.w;) {
			uint32 color = 0;

			switch (_bitsPerPixel) {
			case 1:
				for (int c = 0; c < 8 && x < _picture->_surface.w; c++, x++) {
					color += (*((byte *)_picture->_surface.getBasePtr(x, y))) & (1 << (7 - c));
				}
				*ptr = color; ptr++;
				break;

			case 2:
				for (int c = 0; c < 4 && x < _picture->_surface.w; c++, x++) {
					color += (*((byte *)_picture->_surface.getBasePtr(x, y)) & 0x3) << (2 * (3 - c));
				}
				*ptr = color; ptr++;
				break;

			case 4:
				for (int c = 0; c < 2 && x < _picture->_surface.w; c++, x++) {
					color += (*((byte *)_picture->_surface.getBasePtr(x, y)) & 0xF) << (4 * (1 - c));
				}
				*ptr = color; ptr++;
				break;

			case 8:
				*ptr = *((byte *)_picture->_surface.getBasePtr(x, y));
				ptr++; x++;
				break;

			case 16:
				color = *((uint16 *)_picture->_surface.getBasePtr(x, y));
				*ptr = color >> 8; ptr++;
				*ptr = color & 0xFF; ptr++;
				x++;
				break;

			case 32:
				color = *((uint32 *)_picture->_surface.getBasePtr(x, y));
				ptr++;		// Ignore the Alpha value
				*ptr = (color >> 16) & 0xFF; ptr++;
				*ptr = (color >> 8) & 0xFF; ptr++;
				*ptr = color & 0xFF; ptr++;
				x++;
				break;

			default:
				x++;
				break;
			}
		}
	}

	writeStream->write(pixels.getPixels(), _picture->_surface.h * _pitch);

	if (debugChannelSet(7, kDebugSaving)) {
		dumpFile("BitmapData", _castId, MKTAG('B', 'I', 'T', 'D'), (byte *)pixels.getPixels(), _picture->_surface.h * _pitch);
	}
	pixels.free();
	return 0;
}

uint32 BitmapCastMember::getBITDResourceSize() {
	if (_external) {
		return 0;
	}

	// No compression for now
	return _pitch * _picture->_surface.h;
}

} // End of namespace Director
