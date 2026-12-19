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

#ifndef DIRECTOR_LINGO_XTRAS_CAST_FLASHXTRA_H
#define DIRECTOR_LINGO_XTRAS_CAST_FLASHXTRA_H

#include "common/hash-str.h"
#include "common/keyboard.h"
#include "common/ptr.h"

#include "audio/mixer.h"

#include "director/castmember/castmember.h"
#include "director/lingo/xtras-cast/swfplayer.h"

namespace Director {

class XtraCastMember;

namespace FlashXtra {

CastMember *createCastMember(Cast *cast, uint16 castId, XtraCastMember *xtra);
CastMember *createVectorShape(Cast *cast, uint16 castId, XtraCastMember *xtra);

} // End of namespace FlashXtra

// Where a sprite showing a Flash member is in its movie
struct FlashSpriteState {
	CastMemberID owner;
	Common::SharedPtr<SWFMovie> movie;		// kept alive for the player
	Common::ScopedPtr<SWFPlayer> player;
	uint32 time = 0;		// when the last frame was due
	uint32 signature = 0;	// of the picture on the Stage
	uint32 redrawAfter = 0;
	// The movie enters its first frame when it first plays, so that Lingo's
	// beginSprite can set variables its first frame reads
	bool started = false;
	// `the static of sprite`: the picture stays as it is while the movie runs
	bool isStatic = false;

	// How the movie keeps up, for the debug output: since when, the frames
	// played and drawn, and the milliseconds both took
	uint32 statsSince = 0;
	uint statsSteps = 0, statsDraws = 0;
	uint32 statsStepTime = 0, statsDrawTime = 0;

	struct Playing {
		uint16 sound;		// 0 for the stream
		Audio::SoundHandle handle;
	};
	Common::Array<Playing> playingSounds;

	~FlashSpriteState();		// stops them
};

// "Flash Asset" Xtra cast member. The movie itself is an SWF in the member's
// 'XMED' child. SWFPlayer plays it, ActionScript included, and the member
// passes on Lingo's commands, the mouse and what the movie sends back.
//
// The same Xtra's "vectorShape" member keeps the shape as an SWF too, so this
// class shows it as well. Its Lingo properties are not there.
class FlashXtraCastMember : public CastMember {
public:
	FlashXtraCastMember(Cast *cast, uint16 castId, XtraCastMember &source, bool vectorShape);
	FlashXtraCastMember(Cast *cast, uint16 castId, FlashXtraCastMember &source);

	CastMember *duplicate(Cast *cast, uint16 castId) override { return (CastMember *)(new FlashXtraCastMember(cast, castId, *this)); }

	void load() override;
	void unload() override;

	Graphics::MacWidget *createWidget(Common::Rect &bbox, Channel *channel, SpriteType spriteType) override;

	// Let the movie of a sprite run
	void update(Channel *channel);
	// Whether the picture on the Stage is out of date
	bool needsRedraw(Channel *channel);
	// A command or function called on a sprite, the sprite being the first of
	// the nargs arguments on the stack. False if it is not one of Flash's.
	bool callSprite(Channel *channel, const Common::String &name, int nargs, bool allowRetVal);
	bool getSpriteProp(Channel *channel, const Common::String &propName, Datum &result);
	bool setSpriteProp(Channel *channel, const Common::String &propName, const Datum &value);
	// The mouse button went down or up over the sprite, or moved
	void mouseButton(Channel *channel, const Common::Point &pos, bool release);
	void mouseMove(Channel *channel, const Common::Point &pos);
	// A key went down or up, as ScummVM names it
	void keyEvent(Channel *channel, const Common::KeyState &key, bool down);
	// Hand the waiting getURL addresses to Lingo
	void deliverUrls(Channel *channel, int spriteId);

	Common::Point getRegistrationOffset() override { return _regPoint; }
	Common::Point getRegistrationOffset(int16 currentWidth, int16 currentHeight) override;

	bool hasProp(const Common::String &propName) override;
	Datum getProp(const Common::String &propName) override;
	bool hasField(int field) override;
	Datum getField(int field) override;

	Common::String formatInfo() override;

	Common::Point _regPoint;
	bool _vectorShape = false;

	// Size of the whole SWF file
	uint32 _swfSize = 0;
	Common::SharedPtr<SWFMovie> _movie;
	// The last drawn picture and what it shows
	SWFImage _still;
	uint32 _stillSignature = 0;
	byte _swfVersion = 0;
	// Frames per second in 8.8 fixed point
	uint16 _frameRate = 0;
	uint16 _frameCount = 0;

private:
	void loadSWF(const byte *swf, uint32 size);
	void deliverUrl(Channel *channel, int spriteId);
	FlashSpriteState *getState(Channel *channel);
	FlashSpriteState *getStartedState(Channel *channel);
	void playSounds(FlashSpriteState &state);
	void startSound(FlashSpriteState &state, const SWFSound &sound, uint16 id, uint loops);
};

} // End of namespace Director

#endif
