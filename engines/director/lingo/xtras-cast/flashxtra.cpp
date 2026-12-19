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

#include "common/compression/deflate.h"
#include "common/endian.h"
#include "common/file.h"
#include "common/memstream.h"
#include "common/system.h"

#include "audio/audiostream.h"
#include "audio/decoders/mp3.h"
#include "audio/decoders/raw.h"

#include "graphics/macgui/macwidget.h"
#include "graphics/macgui/macwindowmanager.h"

#include "image/jpeg.h"

#include "director/director.h"
#include "director/cast.h"
#include "director/channel.h"
#include "director/movie.h"
#include "director/sprite.h"
#include "director/util.h"
#include "director/window.h"
#include "director/castmember/xtra.h"
#include "director/lingo/lingo.h"
#include "director/lingo/lingo-builtins.h"
#include "director/lingo/lingo-code.h"
#include "director/lingo/lingo-the.h"
#include "director/lingo/xtras-cast/flashxtra.h"

namespace Director {

namespace {

class FlashCodecs : public SWFCodecs {
public:
	bool decodeJPEG(const byte *src, uint32 srcLen, SWFImage &out) override {
		Common::MemoryReadStream stream(src, srcLen);
		Image::JPEGDecoder decoder;
		const Graphics::PixelFormat format(4, 8, 8, 8, 8, 16, 8, 0, 24);
		decoder.setOutputPixelFormat(format);
		if (!decoder.loadStream(stream))
			return false;

		const Graphics::Surface *decoded = decoder.getSurface();
		Graphics::Surface *converted = decoded->convertTo(format);
		out.w = converted->w;
		out.h = converted->h;
		out.pixels.resize(out.w * out.h);
		for (int y = 0; y < out.h; y++)
			memcpy(&out.pixels[y * out.w], converted->getBasePtr(0, y), out.w * 4);
		converted->free();
		delete converted;
		return true;
	}

	bool inflate(byte *dst, uint32 dstLen, const byte *src, uint32 srcLen) override {
		return Common::inflateZlib(dst, dstLen, src, srcLen);
	}

	void trace(const Common::String &text) override {
		debugC(2, kDebugXObj, "Flash: %s", text.c_str());
	}

	uint32 getMillis() override {
		return g_system->getMillis();
	}

	bool readFile(const Common::String &name, Common::Array<byte> &data) override {
		Common::Path path = findPath(name);
		Common::File f;
		if (path.empty() || !f.open(path))
			return false;
		data.resize(f.size());
		return f.read(data.data(), data.size()) == data.size();
	}

	uint randomNumber(uint max) override {
		return (uint)g_director->_rnd.getRandom((int32)MAX<uint>(max, 1));
	}
};

FlashCodecs g_flashCodecs;

} // End of anonymous namespace

namespace FlashXtra {

CastMember *createCastMember(Cast *cast, uint16 castId, XtraCastMember *xtra) {
	const Common::Array<byte> &data = xtra->getXtraData();

	// 'FLSH', length, version; the registration point and the rectangle
	// follow at the same offsets in all versions seen (22, 23 and 26)
	if (data.size() < 0x3c || READ_BE_UINT32(data.data()) != MKTAG('F', 'L', 'S', 'H')) {
		warning("FlashXtra::createCastMember(): cast %d has %d bytes of unknown data", castId, data.size());
		return nullptr;
	}

	return new FlashXtraCastMember(cast, castId, *xtra, false);
}

CastMember *createVectorShape(Cast *cast, uint16 castId, XtraCastMember *xtra) {
	const Common::Array<byte> &data = xtra->getXtraData();

	// Seen in versions 21, 22 and 23; the fields sit elsewhere than in "flash"
	if (data.size() < 0x2c || READ_BE_UINT32(data.data()) != MKTAG('F', 'L', 'S', 'H')) {
		warning("FlashXtra::createVectorShape(): cast %d has %d bytes of unknown data", castId, data.size());
		return nullptr;
	}

	return new FlashXtraCastMember(cast, castId, *xtra, true);
}

} // End of namespace FlashXtra

FlashXtraCastMember::FlashXtraCastMember(Cast *cast, uint16 castId, XtraCastMember &source, bool vectorShape)
		: CastMember(cast, castId), _vectorShape(vectorShape) {
	_type = kCastXtra;

	// The registration point, y first, then the rectangle as t, l, b, r
	const byte *data = source.getXtraData().data() + (vectorShape ? 0x14 : 0x24);
	_regPoint.y = (int32)READ_BE_UINT32(data);
	_regPoint.x = (int32)READ_BE_UINT32(data + 4);
	_initialRect.top = (int32)READ_BE_UINT32(data + 8);
	_initialRect.left = (int32)READ_BE_UINT32(data + 12);
	_initialRect.bottom = (int32)READ_BE_UINT32(data + 16);
	_initialRect.right = (int32)READ_BE_UINT32(data + 20);

	// The field before them is "centerRegPoint". With it set the point stored
	// here can be stale: many members still carry the middle of 320 x 240.
	if (READ_BE_UINT32(data - 4))
		_regPoint = Common::Point(_initialRect.width() / 2, _initialRect.height() / 2);
}

FlashXtraCastMember::FlashXtraCastMember(Cast *cast, uint16 castId, FlashXtraCastMember &source)
		: CastMember(cast, castId) {
	_type = kCastXtra;
	_vectorShape = source._vectorShape;
	_initialRect = source._initialRect;
	_regPoint = source._regPoint;
	if (cast == source._cast)
		_children = source._children;
}

void FlashXtraCastMember::load() {
	if (_loaded)
		return;

	_loaded = true;

	for (auto &it : _children) {
		if (it.tag != MKTAG('X', 'M', 'E', 'D'))
			continue;

		if (!_cast->getArchive()->hasResource(it.tag, it.index)) {
			warning("FlashXtraCastMember::load(): XMED %d not found", it.index);
			return;
		}

		Common::SeekableReadStreamEndian *r = _cast->getArchive()->getResource(it.tag, it.index);
		Common::Array<byte> buf(r->size());
		r->read(buf.data(), buf.size());
		delete r;

		// Total length, 1, SWF length, then the SWF
		if (buf.size() < 12 + 21 || READ_BE_UINT32(buf.data() + 8) != buf.size() - 12) {
			warning("FlashXtraCastMember::load(): cast %d: unexpected XMED of %d bytes", _castId, buf.size());
			return;
		}

		loadSWF(buf.data() + 12, buf.size() - 12);
		return;
	}

	// A linked member names its SWF instead of carrying it. The folder is the
	// author's, so the bare name has to do as well: Kommissar Kugelblitz's
	// navigation bar is assets/navigation.swf on a drive D:.
	Common::String linked = _cast->getLinkedPath(_castId);
	if (!linked.empty()) {
		Common::Array<byte> buf;
		if (g_flashCodecs.readFile(linked, buf) || g_flashCodecs.readFile(lastPathComponent(linked, g_director->_dirSeparator), buf))
			loadSWF(buf.data(), buf.size());
		else
			warning("FlashXtraCastMember::load(): cast %d: linked file %s not found", _castId, linked.c_str());
		return;
	}

	warning("FlashXtraCastMember::load(): cast %d has no XMED", _castId);
}

void FlashXtraCastMember::loadSWF(const byte *swf, uint32 size) {
	if (size < 21 || memcmp(swf, "FWS", 3)) {
		warning("FlashXtraCastMember::loadSWF(): cast %d: not an uncompressed SWF", _castId);
		return;
	}

	// The stage rectangle is bit packed, five bits of field width first
	uint32 pos = 8 + (5 + 4 * (swf[8] >> 3) + 7) / 8;
	if (pos + 4 > size) {
		warning("FlashXtraCastMember::loadSWF(): cast %d: truncated SWF header", _castId);
		return;
	}

	_swfVersion = swf[3];
	_frameRate = READ_LE_UINT16(swf + pos);
	_frameCount = READ_LE_UINT16(swf + pos + 2);
	_swfSize = size;
	_movie.reset(new SWFMovie(&g_flashCodecs));
	if (!_movie->load(swf, size)) {
		warning("FlashXtraCastMember::loadSWF(): cast %d: cannot read the SWF", _castId);
		_movie.reset();
	}

	debugC(3, kDebugLoading, "FlashXtraCastMember::loadSWF(): cast %d: %s", _castId, formatInfo().c_str());
}

void FlashXtraCastMember::unload() {
	_movie.reset();
	_still = SWFImage();
	_loaded = false;
}

FlashSpriteState *FlashXtraCastMember::getState(Channel *channel) {
	load();
	if (!_movie || !channel || !channel->_sprite)
		return nullptr;

	if (!channel->_flash || channel->_flash->owner != channel->_sprite->_castId) {
		channel->_flash.reset(new FlashSpriteState());
		FlashSpriteState *state = channel->_flash.get();
		state->owner = channel->_sprite->_castId;
		state->movie = _movie;
		state->player.reset(new SWFPlayer(_movie.get(), &g_flashCodecs));
		state->player->wallQuirk = g_director->_flashWallQuirk;
		state->time = g_system->getMillis();
	}

	return channel->_flash.get();
}

FlashSpriteState *FlashXtraCastMember::getStartedState(Channel *channel) {
	FlashSpriteState *state = getState(channel);
	if (state && !state->started) {
		state->started = true;
		state->time = g_system->getMillis();
		state->player->start();
		playSounds(*state);
	}
	return state;
}

void FlashXtraCastMember::update(Channel *channel) {
	FlashSpriteState *state = getStartedState(channel);
	if (!state || !_frameRate)
		return;

	uint32 now = g_system->getMillis();
	// _frameRate is in 8.8 fixed point
	uint32 steps = (uint32)((uint64)(now - state->time) * _frameRate / 256000);
	if (steps > 100) {
		// After a long pause go on from here instead of racing to catch up
		steps = 1;
		state->time = now;
	} else {
		state->time += (uint32)((uint64)steps * 256000 / _frameRate);
	}

	for (uint32 i = 0; i < steps; i++)
		state->player->step();

	state->statsSteps += steps;
	state->statsStepTime += g_system->getMillis() - now;
	if (now - state->statsSince >= 1000) {
		if (state->statsSince)
			debugC(2, kDebugEvents, "FlashXtraCastMember::update(): cast %d: %d of %d frames played in %d ms, %d drawn in %d ms, over %d ms%s",
					_castId, state->statsSteps, _frameRate / 256, state->statsStepTime, state->statsDraws, state->statsDrawTime,
					now - state->statsSince, state->isStatic ? ", static" : "");
		state->statsSince = now;
		state->statsSteps = state->statsDraws = 0;
		state->statsStepTime = state->statsDrawTime = 0;
	}

	playSounds(*state);
}

bool FlashXtraCastMember::needsRedraw(Channel *channel) {
	FlashSpriteState *state = getState(channel);
	if (!state || !state->started)
		return false;

	// Thievius Raccoonus sets its game intro to static when the minigame starts
	// on top of it. The intro's clips never rest, and drawing it again for
	// every one of their frames left the game a few pictures a second.
	if (state->isStatic && state->signature)
		return false;

	if (g_system->getMillis() < state->redrawAfter)
		return false;

	return state->player->getSignature() != state->signature;
}

// Where in the sprite a point of the stage lies, from 0 to 1
static bool toMovie(Channel *channel, const Common::Point &pos, float &u, float &v) {
	Common::Rect bbox = channel->_sprite->getUnrotatedBbox();
	if (bbox.width() <= 0 || bbox.height() <= 0)
		return false;

	double x = pos.x;
	double y = pos.y;
	if (channel->_sprite->isRotated())
		channel->_sprite->rotatePoint(x, y, true);
	u = (float)((x - bbox.left) / bbox.width());
	v = (float)((y - bbox.top) / bbox.height());
	return true;
}

void FlashXtraCastMember::mouseButton(Channel *channel, const Common::Point &pos, bool release) {
	FlashSpriteState *state = getStartedState(channel);
	if (!state)
		return;

	float u, v;
	if (!toMovie(channel, pos, u, v))
		return;

	Common::Rect bbox = channel->getBbox();
	debugC(3, kDebugEvents, "FlashXtraCastMember::mouseButton(): cast %d, %s at %d,%d",
			_castId, release ? "release" : "press", pos.x - bbox.left, pos.y - bbox.top);

	state->player->click(u, v, release);
	playSounds(*state);
}

// Which of the sprite's behaviours has a handler of this name, or -1
static int findBehaviour(Channel *channel, const Common::String &handler) {
	for (uint i = 0; i < channel->_scriptInstanceList.size(); i++) {
		Datum instance = channel->_scriptInstanceList[i];
		if (instance.type == OBJECT && instance.u.obj->getMethod(handler).type != VOIDSYM)
			return i;
	}
	return -1;
}

static void runLingo(const Common::String &code) {
	int frame = g_lingo->_state->callstack.size();
	g_lingo->push(Datum(code));
	LB::b_do(1);
	g_lingo->execute(frame);
}

// What the movie sends with getURL goes to Lingo the way the Flash Asset Xtra
// passes it on: "lingo:" text is run, "event:" calls a handler of the sprite,
// "FSCommand:" reaches on FSCommand, and anything else on getURL.
void FlashXtraCastMember::mouseMove(Channel *channel, const Common::Point &pos) {
	FlashSpriteState *state = channel->_flash.get();
	float u, v;
	if (!state || !toMovie(channel, pos, u, v))
		return;
	state->player->mouseMove(u, v);
	playSounds(*state);
}

// Flash names keys as Windows does
static int flashKeyCode(const Common::KeyState &key) {
	static const struct { Common::KeyCode key; int code; } keys[] = {
		{ Common::KEYCODE_BACKSPACE, 8 }, { Common::KEYCODE_TAB, 9 }, { Common::KEYCODE_RETURN, 13 },
		{ Common::KEYCODE_KP_ENTER, 13 }, { Common::KEYCODE_LSHIFT, 16 }, { Common::KEYCODE_RSHIFT, 16 },
		{ Common::KEYCODE_LCTRL, 17 }, { Common::KEYCODE_RCTRL, 17 }, { Common::KEYCODE_LALT, 18 },
		{ Common::KEYCODE_RALT, 18 }, { Common::KEYCODE_CAPSLOCK, 20 }, { Common::KEYCODE_ESCAPE, 27 },
		{ Common::KEYCODE_SPACE, 32 }, { Common::KEYCODE_PAGEUP, 33 }, { Common::KEYCODE_PAGEDOWN, 34 },
		{ Common::KEYCODE_END, 35 }, { Common::KEYCODE_HOME, 36 }, { Common::KEYCODE_LEFT, 37 },
		{ Common::KEYCODE_UP, 38 }, { Common::KEYCODE_RIGHT, 39 }, { Common::KEYCODE_DOWN, 40 },
		{ Common::KEYCODE_INSERT, 45 }, { Common::KEYCODE_DELETE, 46 }, { Common::KEYCODE_INVALID, 0 } };
	for (int i = 0; keys[i].code; i++)
		if (key.keycode == keys[i].key)
			return keys[i].code;
	if (key.keycode >= Common::KEYCODE_a && key.keycode <= Common::KEYCODE_z)
		return 'A' + (key.keycode - Common::KEYCODE_a);
	if (key.keycode >= Common::KEYCODE_0 && key.keycode <= Common::KEYCODE_9)
		return '0' + (key.keycode - Common::KEYCODE_0);
	if (key.keycode >= Common::KEYCODE_F1 && key.keycode <= Common::KEYCODE_F12)
		return 112 + (key.keycode - Common::KEYCODE_F1);
	return 0;
}

void FlashXtraCastMember::keyEvent(Channel *channel, const Common::KeyState &key, bool down) {
	FlashSpriteState *state = channel->_flash.get();
	int code = flashKeyCode(key);
	debugC(3, kDebugEvents, "FlashXtraCastMember::keyEvent(): cast %d, ScummVM key %d -> Flash key %d, %s",
			_castId, key.keycode, code, down ? "down" : "up");
	if (!state || !code)
		return;
	state->player->key(code, key.ascii, down);
	playSounds(*state);
}

void FlashXtraCastMember::deliverUrls(Channel *channel, int spriteId) {
	// A handler may send the movie to a frame that has more to say, so there is
	// no telling how many there are; but it must not go on for ever
	for (int i = 0; i < 100; i++) {
		if (!channel->_flash || channel->_flash->player->events.urls.empty())
			return;
		// Lingo parked in the middle of a handler has to finish first
		if (g_lingo->_freezeState || g_lingo->_freezePlay)
			return;

		deliverUrl(channel, spriteId);

		// The handler may have put another member into the sprite
		if (!channel->_sprite || channel->_sprite->_cast != this)
			return;
	}
}

void FlashXtraCastMember::deliverUrl(Channel *channel, int spriteId) {
	if (!channel->_flash || channel->_flash->player->events.urls.empty())
		return;

	SWFEvents &events = channel->_flash->player->events;
	Common::String url = events.urls.remove_at(0);
	Common::String target = events.targets.empty() ? Common::String() : events.targets.remove_at(0);
	debugC(3, kDebugEvents, "FlashXtraCastMember::deliverUrl(): sprite %d: '%s' '%s'", spriteId, url.c_str(), target.c_str());

	Datum sprite(spriteId);
	sprite.type = SPRITEREF;

	if (url.hasPrefixIgnoreCase("lingo:")) {
		runLingo(url.substr(6));
		return;
	}

	if (url.hasPrefixIgnoreCase("event:")) {
		Common::String call = url.substr(6);
		call.trim();
		size_t paren = call.findFirstOf('(');
		Common::String handler = call.substr(0, paren);
		handler.trim();
		Common::String args;
		if (paren != Common::String::npos) {
			args = call.substr(paren + 1);
			size_t close = args.findLastOf(')');
			if (close != Common::String::npos)
				args = args.substr(0, close);
			args.trim();
		}
		// The handler is called directly. Written out as a Lingo line,
		// `caseaction(sprite(120), "key")` does not compile here, and none of
		// the buttons in the suitcase bar of Kommissar Kugelblitz did anything.
		Datum list;
		if (!args.empty()) {
			int frame = g_lingo->_state->callstack.size();
			g_lingo->push(Datum("[" + args + "]"));
			LB::b_value(1);
			g_lingo->execute(frame);
			list = g_lingo->pop();
			if (list.type != ARRAY) {
				warning("FlashXtraCastMember::deliverUrl(): cannot read the arguments of '%s'", url.c_str());
				return;
			}
		}

		// Every behaviour that has the handler gets it with its own "me"; if
		// there is none, a movie script gets the sprite. The list is copied, as
		// the handler may change the sprite.
		Common::Array<Datum> receivers;
		for (uint i = 0; i < channel->_scriptInstanceList.size(); i++) {
			const Datum &instance = channel->_scriptInstanceList[i];
			if (instance.type == OBJECT && instance.u.obj->getMethod(handler).type != VOIDSYM)
				receivers.push_back(instance);
		}
		bool behaviours = !receivers.empty();
		if (!behaviours)
			receivers.push_back(sprite);

		for (uint r = 0; r < receivers.size(); r++) {
			Symbol sym = behaviours ? receivers[r].u.obj->getMethod(handler) : g_lingo->getHandler(handler);
			if (sym.type == VOIDSYM) {
				debugC(2, kDebugEvents, "FlashXtraCastMember::deliverUrl(): no handler %s", handler.c_str());
				return;
			}

			int frame = g_lingo->_state->callstack.size();
			int nargs = 1;
			g_lingo->push(receivers[r]);
			if (list.type == ARRAY) {
				for (uint i = 0; i < list.u.farr->arr.size(); i++, nargs++)
					g_lingo->push(list.u.farr->arr[i]);
			}
			// "the currentSpriteNum" is this sprite meanwhile, as in sendSprite
			Movie *movie = g_director->getCurrentMovie();
			uint savedSpriteNum = movie->_currentSpriteNum;
			movie->_currentSpriteNum = spriteId;
			LC::call(sym, nargs, false);
			g_lingo->execute(frame);
			movie->_currentSpriteNum = savedSpriteNum;
		}
		return;
	}

	Common::String handler = "GetUrl";
	Common::Array<Datum> args;
	if (url.hasPrefixIgnoreCase("FSCommand:")) {
		handler = "FSCommand";
		args.push_back(Datum(url.substr(10)));
		args.push_back(Datum(target));
	} else {
		args.push_back(Datum(url));
	}

	// The sprite's behaviours come first, then the movie scripts
	bool behaviour = findBehaviour(channel, handler) >= 0;
	if (!behaviour && g_lingo->getHandler(handler).type == VOIDSYM)
		return;

	if (behaviour)
		g_lingo->push(sprite);
	for (uint i = 0; i < args.size(); i++)
		g_lingo->push(args[i]);
	g_lingo->executeHandler(handler, args.size() + (behaviour ? 1 : 0));
}

// A Flash value for Lingo
static Datum toDatum(const ASValue &v) {
	switch (v.type) {
	case ASValue::kBool:
		return Datum((int)v.num);
	case ASValue::kNumber:
		if (v.num == floor(v.num) && fabs(v.num) < 2e9)
			return Datum((int)v.num);
		return Datum(v.num);
	case ASValue::kString:
	case ASValue::kObject:
		return Datum(v.toString());
	default:
		return Datum();
	}
}

static ASValue fromDatum(const Datum &d) {
	switch (d.type) {
	case INT:
		return ASValue::number(d.u.i);
	case FLOAT:
		return ASValue::number(d.u.f);
	case VOID:
		return ASValue();
	default:
		return ASValue::string(d.asString());
	}
}

bool FlashXtraCastMember::callSprite(Channel *channel, const Common::String &name, int nargs, bool allowRetVal) {
	static const struct {
		const char *name;
		int minArgs, maxArgs;	// without the sprite
	} methods[] = {
		{ "goToFrame", 1, 1 }, { "play", 0, 0 }, { "stop", 0, 0 }, { "hold", 0, 0 }, { "rewind", 0, 0 },
		{ "findLabel", 1, 1 }, { "getVariable", 1, 2 }, { "setVariable", 2, 2 },
		{ "getFlashProperty", 2, 2 }, { "setFlashProperty", 3, 3 }, { nullptr, 0, 0 }
	};

	int m = 0;
	while (methods[m].name && !name.equalsIgnoreCase(methods[m].name))
		m++;
	if (_vectorShape || !methods[m].name || nargs < methods[m].minArgs + 1 || nargs > methods[m].maxArgs + 1)
		return false;

	Common::Array<Datum> args;
	args.resize(nargs - 1);
	for (int i = nargs - 2; i >= 0; i--)
		args[i] = g_lingo->pop();
	g_lingo->pop();		// the sprite
	Datum first = args.size() > 0 ? args[0] : Datum();
	Datum second = args.size() > 1 ? args[1] : Datum();

	// Variables may be set before the movie runs; everything else moves it
	bool variables = name.equalsIgnoreCase("getVariable") || name.equalsIgnoreCase("setVariable");
	Datum result;
	FlashSpriteState *state = variables ? getState(channel) : getStartedState(channel);
	if (state) {
		SWFPlayer *player = state->player.get();
		if (name.equalsIgnoreCase("goToFrame")) {
			uint frame = 0;
			if (first.type == STRING)
				frame = _movie->findLabel(first.asString());
			else if (first.type != VOID)
				frame = MAX(first.asInt(), 1);
			if (frame) {
				// A movie at rest stays at rest, like in the original Xtra
				if (g_director->_flashGotoPlaysQuirk)
					player->setPlaying(true);
				player->gotoFrame(frame);
			}
		} else if (name.equalsIgnoreCase("play")) {
			player->setPlaying(true);
		} else if (name.equalsIgnoreCase("stop") || name.equalsIgnoreCase("hold")) {
			player->setPlaying(false);
		} else if (name.equalsIgnoreCase("rewind")) {
			player->gotoFrame(1);
		} else if (name.equalsIgnoreCase("findLabel")) {
			result = Datum((int)_movie->findLabel(first.asString()));
		} else if (name.equalsIgnoreCase("getVariable")) {
			result = Datum(player->getVariable(first.asString()));
		} else if (name.equalsIgnoreCase("setVariable")) {
			player->setVariable(first.asString(), second.asString());
		} else if (name.equalsIgnoreCase("getFlashProperty")) {
			result = toDatum(player->getFlashProperty(first.asString(), second.asString()));
		} else {
			player->setFlashProperty(first.asString(), second.asString(), fromDatum(args[2]));
		}
		playSounds(*state);
	}

	if (allowRetVal)
		g_lingo->push(result);

	return true;
}

bool FlashXtraCastMember::getSpriteProp(Channel *channel, const Common::String &propName, Datum &result) {
	bool frame = propName.equalsIgnoreCase("frame");
	bool playing = propName.equalsIgnoreCase("playing");
	bool isStatic = propName.equalsIgnoreCase("static");
	if (_vectorShape || (!frame && !playing && !isStatic))
		return false;

	FlashSpriteState *state = getState(channel);
	if (!state)
		return false;

	if (isStatic)
		result = Datum((int)state->isStatic);
	else
		result = Datum((int)(frame ? state->player->getFrame() : state->player->isPlaying()));
	return true;
}

bool FlashXtraCastMember::setSpriteProp(Channel *channel, const Common::String &propName, const Datum &value) {
	if (_vectorShape || !propName.equalsIgnoreCase("static"))
		return false;

	FlashSpriteState *state = getState(channel);
	if (!state)
		return false;

	state->isStatic = value.asInt() != 0;
	return true;
}

FlashSpriteState::~FlashSpriteState() {
	for (uint i = 0; i < playingSounds.size(); i++)
		g_system->getMixer()->stopHandle(playingSounds[i].handle);
}

void FlashXtraCastMember::startSound(FlashSpriteState &state, const SWFSound &sound, uint16 id, uint loops) {
	// The stream owns a copy: the movie may be unloaded while it plays
	byte *copy = (byte *)malloc(sound.data.size());
	memcpy(copy, sound.data.data(), sound.data.size());
	Common::SeekableReadStream *data = new Common::MemoryReadStream(copy, sound.data.size(), DisposeAfterUse::YES);

	Audio::SeekableAudioStream *stream = nullptr;
	if (!sound.mp3) {
		byte flags = sound.is16 ? Audio::FLAG_16BITS | Audio::FLAG_LITTLE_ENDIAN : Audio::FLAG_UNSIGNED;
		if (sound.stereo)
			flags |= Audio::FLAG_STEREO;
		stream = Audio::makeRawStream(data, sound.rate, flags);
	} else {
#ifdef USE_MAD
		stream = Audio::makeMP3Stream(data, DisposeAfterUse::YES);
#else
		delete data;
#endif
	}
	if (!stream)
		return;

	FlashSpriteState::Playing playing;
	playing.sound = id;
	g_system->getMixer()->playStream(Audio::Mixer::kSFXSoundType, &playing.handle,
			loops > 1 ? Audio::makeLoopingAudioStream(stream, loops) : (Audio::AudioStream *)stream);
	state.playingSounds.push_back(playing);
}

void FlashXtraCastMember::playSounds(FlashSpriteState &state) {
	Audio::Mixer *mixer = g_system->getMixer();

	SWFPlayer &player = *state.player;
	if (player.streamStarted) {
		player.streamStarted = false;
		uint start;
		const SWFSound *stream = _movie->getStream(start);
		if (stream)
			startSound(state, *stream, 0, 1);
	}

	for (uint i = 0; i < state.playingSounds.size(); ) {
		// The stream runs only as long as the movie does
		if (!player.isPlaying() && !state.playingSounds[i].sound)
			mixer->stopHandle(state.playingSounds[i].handle);
		if (!mixer->isSoundHandleActive(state.playingSounds[i].handle))
			state.playingSounds.remove_at(i);
		else
			i++;
	}

	for (uint i = 0; i < player.events.sounds.size(); i++) {
		const SWFCue &cue = player.events.sounds[i];
		const SWFSound *sound = _movie->getSound(cue.sound);
		bool running = false;
		for (uint j = 0; j < state.playingSounds.size(); j++) {
			if (state.playingSounds[j].sound != cue.sound)
				continue;
			running = true;
			if (cue.stop)
				mixer->stopHandle(state.playingSounds[j].handle);
		}
		if (sound && !cue.stop && !(cue.noMultiple && running))
			startSound(state, *sound, cue.sound, cue.loops);
	}
	player.events.sounds.clear();
}

Graphics::MacWidget *FlashXtraCastMember::createWidget(Common::Rect &bbox, Channel *channel, SpriteType spriteType) {
	// The widget is built while the frame is set up, before beginSprite has run.
	// Starting the movie here would run its first frame before the behaviours can
	// hand it variables: the Thievius Raccoonus minigames read `thelevel`, set in
	// beginSprite, in their first frame, and without it stay on the instructions.
	// The first update() starts the movie and asks for the widget again.
	FlashSpriteState *state = getState(channel);

	if (!state || !state->started || bbox.width() <= 0 || bbox.height() <= 0)
		return nullptr;

	state->signature = state->player->getSignature();

	const bool rotated = channel->_sprite->isRotated();
	const Common::Rect upright = rotated ? channel->_sprite->getUnrotatedBbox() : bbox;

	if (_still.w != upright.width() || _still.h != upright.height() || _stillSignature != state->signature) {
		uint32 start = g_system->getMillis();
		state->player->render(upright.width(), upright.height(), _still);
		_stillSignature = state->signature;
		// Leave the engine at least as much time as drawing took
		uint32 end = g_system->getMillis();
		state->redrawAfter = end + (end - start);
		state->statsDraws++;
		state->statsDrawTime += end - start;
		debugC(5, kDebugImages, "FlashXtraCastMember::createWidget(): cast %d, frame %d, %dx%d, %d ms",
				_castId, state->player->getFrame(), upright.width(), upright.height(), end - start);
	}

	Graphics::Surface source;
	source.init(_still.w, _still.h, _still.w * 4, _still.pixels.data(),
			Graphics::PixelFormat(4, 8, 8, 8, 8, 16, 8, 0, 24));

	Graphics::MacWidget *widget = new Graphics::MacWidget(g_director->getCurrentWindow()->getMacWindow(),
			bbox.left, bbox.top, bbox.width(), bbox.height(), g_director->_wm, false);

	Graphics::Surface *converted = source.convertTo(g_director->_wm->_pixelformat, nullptr, 0,
			g_director->_wm->getPalette(), g_director->_wm->getPaletteSize());
	if (rotated) {
		// Channel::getMask() keeps the corners around the turned picture clear
		Graphics::Surface *surface = widget->getSurface()->surfacePtr();
		widget->getSurface()->fillRect(Common::Rect(surface->w, surface->h), g_director->_wm->_colorWhite);
		channel->_sprite->rotateSurface(converted, *surface);
	} else {
		widget->getSurface()->blitFrom(*converted);
	}
	converted->free();
	delete converted;

	return widget;
}

Common::Point FlashXtraCastMember::getRegistrationOffset(int16 currentWidth, int16 currentHeight) {
	if (_initialRect.width() <= 0 || _initialRect.height() <= 0)
		return _regPoint;

	return Common::Point(_regPoint.x * currentWidth / _initialRect.width(),
			_regPoint.y * currentHeight / _initialRect.height());
}

bool FlashXtraCastMember::hasProp(const Common::String &propName) {
	if (propName.equalsIgnoreCase("frameCount") || propName.equalsIgnoreCase("percentStreamed"))
		return true;
	return CastMember::hasProp(propName);
}

Datum FlashXtraCastMember::getProp(const Common::String &propName) {
	if (propName.equalsIgnoreCase("frameCount")) {
		load();
		return Datum((int)_frameCount);
	}
	// All of it is in the cast, so scripts waiting for it may go on
	if (propName.equalsIgnoreCase("percentStreamed"))
		return Datum(100);
	return CastMember::getProp(propName);
}

bool FlashXtraCastMember::hasField(int field) {
	switch (field) {
	case kTheFrameRate:
	case kTheRegPoint:
		return true;
	default:
		break;
	}
	return CastMember::hasField(field);
}

Datum FlashXtraCastMember::getField(int field) {
	Datum d;

	switch (field) {
	case kTheFrameRate:
		load();
		d = _frameRate >> 8;
		break;
	case kTheRegPoint:
		d.type = POINT;
		d.u.farr = new FArray;
		d.u.farr->arr.push_back((int)_regPoint.x);
		d.u.farr->arr.push_back((int)_regPoint.y);
		break;
	case kTheType:
		d = Common::String(_vectorShape ? "vectorShape" : "flash");
		d.type = SYMBOL;
		break;
	default:
		d = CastMember::getField(field);
		break;
	}

	return d;
}

Common::String FlashXtraCastMember::formatInfo() {
	return Common::String::format("%s: %dx%d, reg %d,%d, SWF %d, %d fps, %d frames, %d bytes",
			_vectorShape ? "vectorShape" : "flash",
			_initialRect.width(), _initialRect.height(), _regPoint.x, _regPoint.y,
			_swfVersion, _frameRate >> 8, _frameCount, _swfSize);
}

} // End of namespace Director
