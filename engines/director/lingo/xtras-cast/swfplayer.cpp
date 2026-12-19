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

#include "common/endian.h"
#include "common/util.h"

#include "director/lingo/xtras-cast/swfplayer.h"

namespace Director {

namespace {

// Each script may run this many instructions in one go; a loop that never
// ends is cut off there
const int kBudget = 500000;
const int kMaxCallDepth = 64;
// Clips added by scripts are told apart from the timeline's by their frame
const uint kDynamicSince = 0x100000;

bool isNaN(double d) {
	return d != d;
}

double parseNumber(const Common::String &s, bool &ok) {
	Common::String t = s;
	t.trim();
	ok = false;
	if (t.empty())
		return 0;

	const char *p = t.c_str();
	bool negative = false;
	if (*p == '-' || *p == '+') {
		negative = *p == '-';
		p++;
	}

	double value = 0;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		p += 2;
		if (!*p)
			return 0;
		for (; *p; p++) {
			int digit = Common::isDigit(*p) ? *p - '0' : (Common::isXDigit(*p) ? (*p | 0x20) - 'a' + 10 : -1);
			if (digit < 0)
				return 0;
			value = value * 16 + digit;
		}
	} else {
		bool digits = false;
		for (; Common::isDigit(*p); p++, digits = true)
			value = value * 10 + (*p - '0');
		if (*p == '.') {
			double scale = 0.1;
			for (p++; Common::isDigit(*p); p++, digits = true, scale /= 10)
				value += (*p - '0') * scale;
		}
		if (digits && (*p == 'e' || *p == 'E')) {
			p++;
			bool negExp = *p == '-';
			if (*p == '-' || *p == '+')
				p++;
			int exp = 0;
			for (; Common::isDigit(*p); p++)
				exp = MIN(exp * 10 + (*p - '0'), 400);
			value *= pow(10.0, negExp ? -exp : exp);
		}
		if (!digits || *p)
			return 0;
	}

	ok = true;
	return negative ? -value : value;
}

Common::String formatNumber(double d) {
	if (isNaN(d))
		return "NaN";
	if (d > 1e300)
		return "Infinity";
	if (d < -1e300)
		return "-Infinity";
	if (d == floor(d) && fabs(d) < 1e15)
		return Common::String::format("%lld", (long long)d);
	return Common::String::format("%.15g", d);
}

int32 toInt32(double d) {
	if (isNaN(d) || d > 1e300 || d < -1e300)
		return 0;
	double m = fmod(trunc(d), 4294967296.0);
	if (m < 0)
		m += 4294967296.0;
	return (int32)(uint32)m;
}

int hexDigit(char c) {
	return Common::isDigit(c) ? c - '0' : (c | 0x20) - 'a' + 10;
}

Common::String unescape(const Common::String &s) {
	Common::String out;
	for (uint i = 0; i < s.size(); i++) {
		if (s[i] == '%' && i + 2 < s.size() && Common::isXDigit(s[i + 1]) && Common::isXDigit(s[i + 2])) {
			out += (char)(hexDigit(s[i + 1]) * 16 + hexDigit(s[i + 2]));
			i += 2;
		} else if (s[i] == '+') {
			out += ' ';
		} else {
			out += s[i];
		}
	}
	return out;
}

Common::String escape(const Common::String &s) {
	Common::String out;
	for (uint i = 0; i < s.size(); i++) {
		byte c = s[i];
		if (c < 0x80 && Common::isAlnum(c))
			out += c;
		else
			out += Common::String::format("%%%02X", c);
	}
	return out;
}

uint arrayLength(const ASObjectPtr &a) {
	return (uint)MAX(0.0, a->get("length").toNumber());
}

Common::String indexName(uint i) {
	return Common::String::format("%u", i);
}

// The parts of a clip's path: "/1.1/62.15" is "1.1" and "62.15"
Common::Array<Common::String> splitPath(const Common::String &path) {
	Common::Array<Common::String> parts;
	uint i = 0;
	while (i < path.size()) {
		uint j = i + 1;
		while (j < path.size() && path[j] != '/')
			j++;
		parts.push_back(path.substr(i + 1, j - i - 1));
		i = j;
	}
	return parts;
}

Common::String parentPath(const Common::String &path) {
	size_t slash = path.findLastOf('/');
	return slash == Common::String::npos || slash == 0 ? Common::String() : path.substr(0, slash);
}

// Director names the properties getFlashProperty() reaches without the
// underscore, and some of them differently
Common::String flashPropertyName(const Common::String &property) {
	static const struct { const char *lingo, *flash; } names[] = {
		{ "posX", "_x" }, { "posY", "_y" }, { "scaleX", "_xscale" }, { "scaleY", "_yscale" },
		{ "currentFrame", "_currentframe" }, { "totalFrames", "_totalframes" },
		{ "framesLoaded", "_framesloaded" }, { "dropTarget", "_droptarget" },
		{ "spriteSoundBufferTime", "_soundbuftime" }, { nullptr, nullptr } };
	Common::String p = property;
	if (p.hasPrefix("#"))
		p = p.substr(1);
	for (int i = 0; names[i].lingo; i++)
		if (p.equalsIgnoreCase(names[i].lingo))
			return names[i].flash;
	return p.hasPrefix("_") ? p : "_" + p;
}

} // End of anonymous namespace

// ---------------------------------------------------------------- values

ASValue ASValue::null() {
	ASValue v;
	v.type = kNull;
	return v;
}

ASValue ASValue::boolean(bool b) {
	ASValue v;
	v.type = kBool;
	v.num = b ? 1 : 0;
	return v;
}

ASValue ASValue::number(double n) {
	ASValue v;
	v.type = kNumber;
	v.num = n;
	return v;
}

ASValue ASValue::string(const Common::String &s) {
	ASValue v;
	v.type = kString;
	v.str = s;
	return v;
}

ASValue ASValue::object(const ASObjectPtr &o) {
	ASValue v;
	if (!o)
		return null();
	v.type = kObject;
	v.obj = o;
	return v;
}

bool ASValue::isFunction() const {
	return type == kObject && (obj->kind == ASObject::kFunction || (obj->kind == ASObject::kNative && !obj->native.empty()));
}

bool ASValue::toBool(int version) const {
	switch (type) {
	case kBool:
	case kNumber:
		return num != 0 && !isNaN(num);
	case kString:
		// Flash 7 made every non-empty string true; before, it was a number
		if (version >= 7)
			return !str.empty();
		return toNumber() != 0 && !isNaN(toNumber());
	case kObject:
		return true;
	default:
		return false;
	}
}

double ASValue::toNumber() const {
	switch (type) {
	case kBool:
	case kNumber:
		return num;
	case kString: {
		bool ok;
		double d = parseNumber(str, ok);
		return ok ? d : NAN;
	}
	case kObject:
		return NAN;
	default:
		return 0;
	}
}

Common::String ASValue::toString() const {
	switch (type) {
	case kNull:
		return "null";
	case kBool:
		return num ? "true" : "false";
	case kNumber:
		return formatNumber(num);
	case kString:
		return str;
	case kObject:
		if (obj->kind == ASObject::kClip)
			return "_level0" + obj->path;
		if (obj->kind == ASObject::kArray) {
			Common::String s;
			uint n = arrayLength(obj);
			for (uint i = 0; i < n; i++) {
				if (i)
					s += ",";
				s += obj->get(indexName(i)).toString();
			}
			return s;
		}
		if (obj->kind == ASObject::kFunction || obj->kind == ASObject::kNative)
			return "[type Function]";
		return "[object Object]";
	default:
		return "";
	}
}

ASValue ASObject::get(const Common::String &name) const {
	return props.getValOrDefault(name);
}

void ASObject::set(const Common::String &name, const ASValue &value) {
	if (!props.contains(name))
		keys.push_back(name);
	props[name] = value;

	// Writing past the end of an array makes it longer
	if (kind == kArray && !name.empty() && Common::isDigit(name[0])) {
		uint index = atoi(name.c_str());
		if (index + 1 > (uint)MAX(0.0, get("length").toNumber()))
			props["length"] = ASValue::number(index + 1);
	}
}

void ASObject::remove(const Common::String &name) {
	props.erase(name);
	for (uint i = 0; i < keys.size(); i++) {
		if (keys[i].equalsIgnoreCase(name)) {
			keys.remove_at(i);
			break;
		}
	}
}

// ---------------------------------------------------------------- set up

SWFPlayer::SWFPlayer(SWFMovie *movie, SWFCodecs *host) : _movie(movie), _host(host) {
	_startTime = host->getMillis();
	memset(_keys, 0, sizeof(_keys));

	_global = newObject(ASObject::kPlain, nullptr);
	_math = newObject(ASObject::kMath, nullptr);

	_keyObject = newObject(ASObject::kNative, nullptr);
	static const struct { const char *name; int code; } keys[] = {
		{ "BACKSPACE", 8 }, { "TAB", 9 }, { "ENTER", 13 }, { "SHIFT", 16 }, { "CONTROL", 17 }, { "CAPSLOCK", 20 },
		{ "ESCAPE", 27 }, { "SPACE", 32 }, { "PGUP", 33 }, { "PGDN", 34 }, { "END", 35 }, { "HOME", 36 },
		{ "LEFT", 37 }, { "UP", 38 }, { "RIGHT", 39 }, { "DOWN", 40 }, { "INSERT", 45 }, { "DELETEKEY", 46 },
		{ nullptr, 0 } };
	for (int i = 0; keys[i].name; i++)
		_keyObject->set(keys[i].name, ASValue::number(keys[i].code));

	_mouseObject = newObject(ASObject::kNative, nullptr);
	_stage = newObject(ASObject::kPlain, nullptr);
	_stage->set("width", ASValue::number(movie->_stageW / 20));
	_stage->set("height", ASValue::number(movie->_stageH / 20));
	_stage->set("scaleMode", ASValue::string("showAll"));

	Clip root;
	root.vars = newObject(ASObject::kClip, "MovieClip");
	_clips[""] = root;
}

int SWFPlayer::version() const {
	return _movie->_version;
}

ASObjectPtr SWFPlayer::native(const Common::String &name) {
	if (_natives.contains(name))
		return _natives[name];
	ASObjectPtr n(new ASObject());
	n->kind = ASObject::kNative;
	n->native = name;
	ASObjectPtr proto(new ASObject());
	proto->set("constructor", ASValue::object(n));
	n->set("prototype", ASValue::object(proto));
	_natives[name] = n;
	return n;
}

ASObjectPtr SWFPlayer::newObject(ASObject::Kind kind, const char *cls) {
	ASObjectPtr o(new ASObject());
	o->kind = kind;
	if (cls)
		o->proto = native(cls)->get("prototype").obj;
	return o;
}

ASObjectPtr SWFPlayer::newArray(const Common::Array<ASValue> &values) {
	ASObjectPtr a = newObject(ASObject::kArray, "Array");
	a->set("length", ASValue::number(0));
	for (uint i = 0; i < values.size(); i++)
		a->set(indexName(i), values[i]);
	return a;
}

SWFPlayer::Context SWFPlayer::topContext(const Common::String &path) {
	Context ctx;
	ctx.target = path;
	ctx.thisObj = clipObject(path);
	ctx.registers.resize(4);
	return ctx;
}

// ---------------------------------------------------------------- timelines

const SWFMovie::Character *SWFPlayer::character(const Common::String &path) const {
	const Clip *c = clip(path);
	if (path.empty() || !c)
		return nullptr;
	const SWFMovie::Character *ch = _movie->find(c->id);
	return ch && ch->type == SWFMovie::kSprite ? ch : nullptr;
}

uint SWFPlayer::frameCount(const Common::String &path) const {
	if (path.empty())
		return _movie->_frameCount;
	const SWFMovie::Character *ch = character(path);
	return ch ? MAX<uint>(ch->frames, 1) : 1;
}

uint SWFPlayer::findLabel(const Common::String &path, const Common::String &label) const {
	const SWFMovie::Character *ch = character(path);
	const Common::Array<SWFMovie::Label> &labels = path.empty() || !ch ? _movie->_labels : ch->labels;
	for (uint i = 0; i < labels.size(); i++)
		if (labels[i].name.equalsIgnoreCase(label))
			return labels[i].frame;
	return 0;
}

void SWFPlayer::displayList(const Common::String &path, Common::Array<SWFPlacement> &list) const {
	list.clear();
	const Clip *c = clip(path);
	if (!c)
		return;
	if (!path.empty() && !character(path))
		return;
	SWFMovie::ClipsScope scope(*_movie, this);
	_movie->listFor(character(path), c->frame, path, list);
}

SWFPlayer::Clip *SWFPlayer::clip(const Common::String &path) {
	return _clips.contains(path) ? &_clips[path] : nullptr;
}

const SWFPlayer::Clip *SWFPlayer::clip(const Common::String &path) const {
	return _clips.contains(path) ? &_clips.getVal(path) : nullptr;
}

uint SWFPlayer::clipFrame(const Common::String &path) const {
	const Clip *c = clip(path);
	return c ? c->frame : 0;
}

uint SWFPlayer::getFrame() const {
	return _clips.getVal("").frame;
}

bool SWFPlayer::isPlaying() const {
	return _clips.getVal("").playing;
}

void SWFPlayer::setPlaying(bool playing) {
	_clips[""].playing = playing;
}

void SWFPlayer::gotoClip(const Common::String &path, uint frame, bool play) {
	Clip *c = clip(path);
	if (!c)
		return;
	c->frame = CLIP<uint>(frame, 1, frameCount(path));
	c->playing = play;
	Pending p = { path, c->frame, 0 };
	_queue.push_back(p);
}

// Bring the clips in line with the display lists: clips that came are
// created and enter their first frame, clips that went are forgotten, and with
// advance the ones that play move on a frame
void SWFPlayer::sync(const Common::String &path, bool advance, int depth) {
	if (depth > 16)
		return;

	Common::Array<SWFPlacement> list;
	displayList(path, list);

	for (uint i = 0; i < list.size(); i++) {
		const SWFMovie::Character *ch = _movie->find(list[i].id);
		if (!ch || ch->type != SWFMovie::kSprite)
			continue;

		Common::String child = SWFMovie::childPath(path, list[i]);
		Clip *c = clip(child);
		if (c && c->id != list[i].id)
			c = nullptr;

		if (!c) {
			Clip fresh;
			fresh.id = list[i].id;
			fresh.vars = newObject(ASObject::kClip, "MovieClip");
			fresh.vars->path = child;
			_clips[child] = fresh;
			c = &_clips[child];
			Pending frame = { child, 1, 0 };
			Pending load = { child, 0, kEventLoad };
			_queue.push_back(frame);
			_queue.push_back(load);
		} else if (advance && !c->seen && c->playing && ch->frames > 1) {
			c->frame = c->frame >= ch->frames ? 1 : c->frame + 1;
			Pending p = { child, c->frame, 0 };
			_queue.push_back(p);
		}
		c->seen = true;
		c->base = list[i].matrix;
		c->baseCxform = list[i].cxform;
		if (!list[i].name.empty() || list[i].since < kDynamicSince)
			c->name = list[i].name;
		c->clipActions = list[i].clipActions;
		c->clipActionsLength = list[i].clipActionsLength;
		_order.push_back(child);

		sync(child, advance, depth + 1);
	}
}

void SWFPlayer::settle(bool advance) {
	for (auto &it : _clips)
		it._value.seen = it._key.empty();
	_order.clear();

	sync("", advance, 0);

	Common::Array<Common::String> gone;
	for (auto &it : _clips)
		if (!it._value.seen)
			gone.push_back(it._key);
	for (uint i = 0; i < gone.size(); i++) {
		_clips.erase(gone[i]);
		_dynamic.erase(gone[i]);
	}
}

void SWFPlayer::runBlocks(const Common::Array<SWFMovie::ActionBlock> &blocks, uint frame, const Common::String &path) {
	for (uint i = 0; i < blocks.size(); i++) {
		const SWFMovie::ActionBlock &b = blocks[i];
		if (frame && b.frame != frame)
			continue;
		if (b.cue >= 0) {
			events.sounds.push_back(_movie->_cues[b.cue]);
			continue;
		}
		Context ctx = topContext(path);
		run(b.offset, b.length, ctx);
	}
}

void SWFPlayer::runQueue() {
	// Scripts send the playheads elsewhere, which brings more scripts; a movie
	// whose frames keep sending each other around is cut off
	for (int rounds = 0; rounds < 16 && !_queue.empty(); rounds++) {
		Common::Array<Pending> queue = _queue;
		_queue.clear();

		for (uint i = 0; i < queue.size(); i++) {
			const Common::String &path = queue[i].path;
			if (!_clips.contains(path))
				continue;
			if (queue[i].event) {
				runClipEvent(path, queue[i].event);
				continue;
			}
			if (path.empty()) {
				uint start;
				if (_movie->getStream(start) && start == queue[i].frame)
					streamStarted = true;
				runBlocks(_movie->_actions, queue[i].frame, path);
			} else {
				const SWFMovie::Character *ch = character(path);
				if (ch)
					runBlocks(ch->actions, queue[i].frame, path);
			}
		}

		settle(false);
	}
	_queue.clear();
}

void SWFPlayer::start() {
	_budget = kBudget;
	Pending p = { "", getFrame(), 0 };
	_queue.push_back(p);
	settle(false);
	runQueue();
}

void SWFPlayer::step() {
	_budget = kBudget;

	// What was loaded is announced at the start of the next frame
	Common::Array<ASObjectPtr> loaded = _loaded;
	_loaded.clear();
	for (uint i = 0; i < loaded.size(); i++) {
		Common::Array<ASValue> args;
		args.push_back(ASValue::boolean(true));
		callHandler(loaded[i], "onLoad", args);
	}
	runTimers();

	Clip &root = _clips[""];
	if (root.playing && _movie->_frameCount > 1) {
		root.frame = root.frame >= _movie->_frameCount ? 1 : root.frame + 1;
		Pending p = { "", root.frame, 0 };
		_queue.push_back(p);
	}

	settle(true);

	// enterFrame comes before the scripts of the frames
	Common::Array<Common::String> order = _order;
	order.insert_at(0, Common::String());
	for (uint i = 0; i < order.size(); i++) {
		if (!_clips.contains(order[i]))
			continue;
		runClipEvent(order[i], kEventEnterFrame);
		callHandler(clipObject(order[i]), "onEnterFrame", Common::Array<ASValue>());
	}

	runQueue();
}

void SWFPlayer::gotoFrame(uint frame) {
	_budget = kBudget;
	gotoClip("", frame, isPlaying());
	settle(false);
	runQueue();
}

void SWFPlayer::beginInput() {
	_budget = kBudget;
}

void SWFPlayer::endInput() {
	settle(false);
	runQueue();
}

void SWFPlayer::mouseMove(float u, float v) {
	_mouseX = u * _movie->_stageW;
	_mouseY = v * _movie->_stageH;
	beginInput();
	broadcast(kEventMouseMove, "onMouseMove", _mouseListeners);
	endInput();
}

void SWFPlayer::click(float u, float v, bool release) {
	_mouseX = u * _movie->_stageW;
	_mouseY = v * _movie->_stageH;
	beginInput();

	broadcast(release ? kEventMouseUp : kEventMouseDown, release ? "onMouseUp" : "onMouseDown", _mouseListeners);

	Common::String path;
	int button = _movie->findButton(getFrame(), this, u, v, path);

	if (button >= 0) {
		if (!release) {
			_pressed = button;
			_pressedPath = path;
		} else if (button != _pressed || path != _pressedPath) {
			_pressed = -1;
			endInput();
			return;
		}
		const SWFMovie::Character *ch = _movie->find(button);
		if (ch && ch->type == SWFMovie::kButton) {
			// A button acts on the timeline it sits on
			runBlocks(release ? ch->onRelease : ch->onPress, 0, path);
		}
		if (release)
			_pressed = -1;
		endInput();
		return;
	}

	// From Flash 6 a clip with onPress or onRelease is a button too; the
	// topmost one under the mouse gets it
	const char *handler = release ? "onRelease" : "onPress";
	for (int i = _order.size() - 1; i >= 0; i--) {
		ASObjectPtr o = clipObject(_order[i]);
		if (!o || !(o->has("onPress") || o->has("onRelease")))
			continue;
		if (!hitPoint(_order[i], _mouseX, _mouseY, true))
			continue;
		if (!release)
			_pressedClip = _order[i];
		if (!release || _pressedClip == _order[i])
			callHandler(o, handler, Common::Array<ASValue>());
		break;
	}
	if (release)
		_pressedClip.clear();
	endInput();
}

void SWFPlayer::key(int code, int ascii, bool down) {
	if (code >= 0 && code < 256)
		_keys[code] = down;
	if (down) {
		_lastKey = code;
		_lastAscii = ascii;
	}
	beginInput();
	broadcast(down ? kEventKeyDown : kEventKeyUp, nullptr, Common::Array<ASObjectPtr>());
	for (uint i = 0; i < _keyListeners.size(); i++)
		callHandler(_keyListeners[i], down ? "onKeyDown" : "onKeyUp", Common::Array<ASValue>());
	endInput();
}

Common::String SWFPlayer::getVariable(const Common::String &name) {
	Context ctx = topContext("");
	ASValue v = getVar(name, ctx);
	return v.type == ASValue::kUndefined ? Common::String() : v.toString();
}

void SWFPlayer::setVariable(const Common::String &name, const Common::String &value) {
	Context ctx = topContext("");
	setVar(name, ASValue::string(value), ctx);
}

ASValue SWFPlayer::getFlashProperty(const Common::String &target, const Common::String &property) {
	Common::String path = resolveTarget(target, "");
	if (!clip(path))
		return ASValue();
	return getClipProperty(path, flashPropertyName(property));
}

void SWFPlayer::setFlashProperty(const Common::String &target, const Common::String &property, const ASValue &value) {
	Common::String path = resolveTarget(target, "");
	if (clip(path))
		setClipProperty(path, flashPropertyName(property), value);
}

uint32 SWFPlayer::getSignature() {
	return _movie->getSignature(getFrame(), this);
}

void SWFPlayer::render(int w, int h, SWFImage &out) {
	_movie->render(getFrame(), this, w, h, out);
}

// ---------------------------------------------------------------- what the movie asks of us

bool SWFPlayer::clipOverride(const Common::String &path, SWFMatrix &matrix, SWFColorTransform &cxform, bool &visible) const {
	const Clip *c = clip(path);
	if (!c)
		return false;
	visible = c->visible;
	if (c->custom) {
		float r = c->rotation * (float)M_PI / 180;
		float sx = c->xscale / 100, sy = c->yscale / 100;
		matrix.a = sx * cosf(r);
		matrix.b = sx * sinf(r);
		matrix.c = -sy * sinf(r);
		matrix.d = sy * cosf(r);
		matrix.tx = c->x * 20;
		matrix.ty = c->y * 20;
	}
	if (c->customCxform)
		cxform = c->cxform;
	return true;
}

void SWFPlayer::extraChildren(const Common::String &path, Common::Array<SWFPlacement> &list) const {
	if (_dynamic.contains(path))
		list = _dynamic.getVal(path);
}

bool SWFPlayer::fieldText(const Common::String &path, const Common::String &variable, Common::String &text) const {
	SWFPlayer *self = const_cast<SWFPlayer *>(this);
	if (!self->clip(path))
		return false;
	Context ctx = self->topContext(path);
	ASValue v = self->getVar(variable, ctx);
	if (v.type == ASValue::kUndefined)
		return false;
	text = v.toString();
	return true;
}

// ---------------------------------------------------------------- events

void SWFPlayer::runClipEvent(const Common::String &path, uint mask) {
	Clip *c = clip(path);
	if (!c || !c->clipActions || !c->clipActionsLength)
		return;

	const byte *p = _movie->_data.data() + c->clipActions;
	uint32 len = c->clipActionsLength;
	bool wide = version() >= 6;
	uint32 flagSize = wide ? 4 : 2;
	uint32 pos = 2 + flagSize;		// reserved, all the events together
	uint32 offset = c->clipActions;

	while (pos + flagSize <= len) {
		uint32 flags = wide ? READ_LE_UINT32(p + pos) : READ_LE_UINT16(p + pos);
		pos += flagSize;
		if (!flags || pos + 4 > len)
			break;
		uint32 size = READ_LE_UINT32(p + pos);
		pos += 4;
		if (size > len - pos)
			break;
		uint32 start = pos;
		if (wide && (flags & 0x20000))		// keyPress names its key first
			start++;
		if (flags & mask) {
			Context ctx = topContext(path);
			run(offset + start, size - (start - pos), ctx);
			if (!clip(path))
				return;
		}
		pos += size;
	}
}

bool SWFPlayer::callHandler(const ASObjectPtr &obj, const Common::String &name, const Common::Array<ASValue> &args) {
	if (!obj)
		return false;
	ASValue fn = lookup(obj, name);
	if (fn.type != ASValue::kObject || fn.obj->kind != ASObject::kFunction)
		return false;
	call(fn.obj, obj, args);
	return true;
}

// A mouse or key event goes to every clip that waits for it
void SWFPlayer::broadcast(uint mask, const char *handler, const Common::Array<ASObjectPtr> &listeners) {
	Common::Array<Common::String> order = _order;
	order.insert_at(0, Common::String());
	for (uint i = 0; i < order.size(); i++) {
		if (!_clips.contains(order[i]))
			continue;
		runClipEvent(order[i], mask);
		if (handler)
			callHandler(clipObject(order[i]), handler, Common::Array<ASValue>());
	}
	for (uint i = 0; handler && i < listeners.size(); i++)
		callHandler(listeners[i], handler, Common::Array<ASValue>());
}

void SWFPlayer::runTimers() {
	uint32 now = _host->getMillis();
	for (uint i = 0; i < _timers.size(); i++) {
		if ((int32)(now - _timers[i].due) < 0)
			continue;
		Timer t = _timers[i];
		_timers[i].due = now + MAX<uint32>(t.interval, 10);
		Context ctx = topContext("");
		if (t.object)
			callMethod(ASValue::object(t.object), t.method, ctx, t.args);
		else if (t.function.type == ASValue::kObject && t.function.obj->kind == ASObject::kFunction)
			call(t.function.obj, clipObject(""), t.args);
	}
}

// ---------------------------------------------------------------- geometry

bool SWFPlayer::placementOf(const Common::String &path, SWFPlacement &pl) const {
	if (path.empty())
		return false;
	Common::String parent = parentPath(path);
	Common::Array<SWFPlacement> list;
	displayList(parent, list);
	for (uint i = 0; i < list.size(); i++) {
		if (SWFMovie::childPath(parent, list[i]) != path)
			continue;
		SWFMovie::ClipsScope scope(*_movie, this);
		bool visible = _movie->effective(list[i], path, pl);
		(void)visible;
		return true;
	}
	return false;
}

SWFMatrix SWFPlayer::globalMatrix(const Common::String &path) const {
	SWFMatrix m;
	Common::Array<Common::String> parts = splitPath(path);
	Common::String current;
	for (uint i = 0; i < parts.size(); i++) {
		current += "/" + parts[i];
		SWFPlacement pl;
		if (placementOf(current, pl))
			m = m * pl.matrix;
	}
	return m;
}

// The box around a clip's contents, matrix leading from the clip to where the
// box is wanted
bool SWFPlayer::clipBounds(const Common::String &path, const SWFMatrix &matrix, float box[4]) const {
	const SWFMovie::Character *ch = path.empty() ? nullptr : character(path);
	SWFMovie::ClipsScope scope(*_movie, this);
	bool found = false;
	if (ch) {
		found = _movie->characterBounds(*ch, path, matrix, box, 0);
	} else {
		box[0] = box[1] = 0;
		matrix.apply(_movie->_stageW, _movie->_stageH, box[2], box[3]);
		matrix.apply(0, 0, box[0], box[1]);
		found = true;
	}
	return found;
}

// Whether a point on the stage, in twips, lies on a clip: on its box, or
// with shape on what it draws
bool SWFPlayer::hitPoint(const Common::String &path, float x, float y, bool shape) const {
	SWFMatrix m = globalMatrix(path);
	if (!shape) {
		float box[4];
		return clipBounds(path, m, box) && x >= box[0] && x <= box[2] && y >= box[1] && y <= box[3];
	}
	SWFMatrix inverse;
	if (!m.invert(inverse))
		return false;
	float lx, ly;
	inverse.apply(x, y, lx, ly);
	Common::Array<SWFPlacement> list;
	displayList(path, list);
	SWFMovie::ClipsScope scope(*_movie, this);
	return _movie->hits(list, lx, ly, path, 0);
}

void SWFPlayer::makeCustom(Clip &c) {
	if (c.custom)
		return;
	const SWFMatrix &m = c.base;
	c.x = m.tx / 20;
	c.y = m.ty / 20;
	c.xscale = sqrtf(m.a * m.a + m.b * m.b) * 100;
	c.yscale = sqrtf(m.c * m.c + m.d * m.d) * 100;
	c.rotation = atan2f(m.b, m.a) * 180 / (float)M_PI;
	c.custom = true;
}

ASValue SWFPlayer::getClipProperty(const Common::String &path, const Common::String &name) {
	Clip *c = clip(path);
	if (!c)
		return ASValue();

	Clip view = *c;
	makeCustom(view);

	if (name.equalsIgnoreCase("_x"))
		return ASValue::number(view.x);
	if (name.equalsIgnoreCase("_y"))
		return ASValue::number(view.y);
	if (name.equalsIgnoreCase("_xscale"))
		return ASValue::number(view.xscale);
	if (name.equalsIgnoreCase("_yscale"))
		return ASValue::number(view.yscale);
	if (name.equalsIgnoreCase("_rotation"))
		return ASValue::number(view.rotation);
	if (name.equalsIgnoreCase("_visible"))
		return ASValue::boolean(c->visible);
	if (name.equalsIgnoreCase("_alpha"))
		return ASValue::number((c->customCxform ? c->cxform : c->baseCxform).mul[3] * 100);
	if (name.equalsIgnoreCase("_currentframe"))
		return ASValue::number(c->frame);
	if (name.equalsIgnoreCase("_totalframes") || name.equalsIgnoreCase("_framesloaded"))
		return ASValue::number(frameCount(path));
	if (name.equalsIgnoreCase("_name"))
		return ASValue::string(c->name);
	if (name.equalsIgnoreCase("_target"))
		return ASValue::string(path.empty() ? "/" : path);
	if (name.equalsIgnoreCase("_width") || name.equalsIgnoreCase("_height")) {
		SWFPlacement pl;
		SWFMatrix m;
		if (placementOf(path, pl))
			m = pl.matrix;
		float box[4];
		if (!clipBounds(path, m, box))
			return ASValue::number(0);
		return ASValue::number((name.equalsIgnoreCase("_width") ? box[2] - box[0] : box[3] - box[1]) / 20);
	}
	if (name.equalsIgnoreCase("_xmouse") || name.equalsIgnoreCase("_ymouse")) {
		SWFMatrix inverse;
		float x = _mouseX, y = _mouseY;
		if (globalMatrix(path).invert(inverse))
			inverse.apply(_mouseX, _mouseY, x, y);
		return ASValue::number((name.equalsIgnoreCase("_xmouse") ? x : y) / 20);
	}
	if (name.equalsIgnoreCase("_droptarget") || name.equalsIgnoreCase("_url"))
		return ASValue::string("");
	if (name.equalsIgnoreCase("_quality"))
		return ASValue::string("HIGH");
	if (name.equalsIgnoreCase("_highquality") || name.equalsIgnoreCase("_focusrect"))
		return ASValue::number(1);
	if (name.equalsIgnoreCase("_soundbuftime"))
		return ASValue::number(5);
	return ASValue();
}

bool SWFPlayer::setClipProperty(const Common::String &path, const Common::String &name, const ASValue &value) {
	Clip *c = clip(path);
	if (!c || !name.hasPrefix("_"))
		return false;

	float v = (float)value.toNumber();
	bool number = !isNaN(v);

	if (name.equalsIgnoreCase("_visible")) {
		c->visible = value.toBool(version());
		return true;
	}
	if (name.equalsIgnoreCase("_alpha")) {
		if (number) {
			if (!c->customCxform)
				c->cxform = c->baseCxform;
			c->customCxform = true;
			c->cxform.mul[3] = v / 100;
		}
		return true;
	}
	if (name.equalsIgnoreCase("_name")) {
		c->name = value.toString();
		Common::String parent = parentPath(path);
		if (_dynamic.contains(parent)) {
			Common::Array<SWFPlacement> &list = _dynamic[parent];
			for (uint i = 0; i < list.size(); i++)
				if (SWFMovie::childPath(parent, list[i]) == path)
					list[i].name = c->name;
		}
		return true;
	}

	static const char *geometry[] = { "_x", "_y", "_xscale", "_yscale", "_rotation", "_width", "_height", nullptr };
	int g = 0;
	while (geometry[g] && !name.equalsIgnoreCase(geometry[g]))
		g++;
	if (!geometry[g])
		return name.equalsIgnoreCase("_currentframe") || name.equalsIgnoreCase("_totalframes") || name.equalsIgnoreCase("_target")
				|| name.equalsIgnoreCase("_quality") || name.equalsIgnoreCase("_highquality") || name.equalsIgnoreCase("_focusrect")
				|| name.equalsIgnoreCase("_soundbuftime");
	if (!number)
		return true;

	if (g >= 5) {
		// A new width or height is a new scale
		float current = (float)getClipProperty(path, name).toNumber();
		c = clip(path);
		makeCustom(*c);
		if (current > 0) {
			if (g == 5)
				c->xscale *= v / current;
			else
				c->yscale *= v / current;
		}
		return true;
	}

	makeCustom(*c);
	switch (g) {
	case 0: c->x = v; break;
	case 1: c->y = v; break;
	case 2: c->xscale = v; break;
	case 3: c->yscale = v; break;
	default:
		v = fmodf(v, 360);
		if (v > 180)
			v -= 360;
		else if (v < -180)
			v += 360;
		c->rotation = v;
		break;
	}
	return true;
}

// ---------------------------------------------------------------- clips made by scripts

ASObjectPtr SWFPlayer::addClip(const Common::String &parent, uint16 id, const Common::String &name, int depth,
		const SWFMatrix &matrix, const ASValue &init) {
	const SWFMovie::Character *ch = _movie->find(id);
	if (!ch || !clip(parent))
		return ASObjectPtr();

	SWFPlacement pl;
	pl.id = id;
	pl.depth = (uint16)CLIP(depth + 16384, 0, 65535);	// script depths count from -16384
	pl.matrix = matrix;
	pl.name = name;
	pl.since = kDynamicSince + _dynamicSerial++;

	Common::Array<SWFPlacement> &list = _dynamic[parent];
	for (uint i = 0; i < list.size(); i++) {
		if (list[i].depth == pl.depth) {
			list.remove_at(i);
			break;
		}
	}
	list.push_back(pl);

	Common::String path = SWFMovie::childPath(parent, pl);
	settle(false);
	ASObjectPtr o = clipObject(path);
	if (o && init.type == ASValue::kObject) {
		for (uint i = 0; i < init.obj->keys.size(); i++)
			setMember(ASValue::object(o), init.obj->keys[i], init.obj->get(init.obj->keys[i]));
	}
	return o;
}

void SWFPlayer::removeClip(const Common::String &path) {
	Common::String parent = parentPath(path);
	if (!_dynamic.contains(parent))
		return;
	Common::Array<SWFPlacement> &list = _dynamic[parent];
	for (uint i = 0; i < list.size(); i++) {
		if (SWFMovie::childPath(parent, list[i]) == path) {
			runClipEvent(path, kEventUnload);
			list.remove_at(i);
			break;
		}
	}
	settle(false);
}

// ---------------------------------------------------------------- loading

bool SWFPlayer::readFile(const Common::String &name, Common::String &text) {
	Common::Array<byte> data;
	Common::String file = name;
	size_t query = file.findFirstOf('?');
	if (query != Common::String::npos)
		file = file.substr(0, query);
	if (!_host->readFile(file, data)) {
		_host->trace(Common::String::format("cannot load \"%s\"", name.c_str()));
		return false;
	}
	text = Common::String((const char *)data.data(), data.size());
	return true;
}

void SWFPlayer::parseVariables(const ASObjectPtr &obj, const Common::String &text) {
	size_t pos = 0;
	while (pos < text.size()) {
		size_t amp = text.findFirstOf('&', pos);
		if (amp == Common::String::npos)
			amp = text.size();
		Common::String pair = text.substr(pos, amp - pos);
		size_t eq = pair.findFirstOf('=');
		if (eq != Common::String::npos) {
			Common::String key = unescape(pair.substr(0, eq));
			key.trim();
			obj->set(key, ASValue::string(unescape(pair.substr(eq + 1))));
		}
		pos = amp + 1;
	}
}

// Builds the XML object's tree out of the text: elements with their attributes,
// text, CDATA. Nodes know their children and following sibling, not their
// parent, so that the tree holds no loops.
void SWFPlayer::parseXML(const ASObjectPtr &doc, const Common::String &text) {
	bool ignoreWhite = doc->get("ignoreWhite").toBool(version());

	auto decodeEntities = [](const Common::String &s) {
		Common::String out;
		for (uint i = 0; i < s.size(); i++) {
			if (s[i] != '&') {
				out += s[i];
				continue;
			}
			size_t semi = s.findFirstOf(';', i);
			if (semi == Common::String::npos || semi - i > 8) {
				out += s[i];
				continue;
			}
			Common::String e = s.substr(i + 1, semi - i - 1);
			if (e == "amp") out += '&';
			else if (e == "lt") out += '<';
			else if (e == "gt") out += '>';
			else if (e == "quot") out += '"';
			else if (e == "apos") out += '\'';
			else if (e.hasPrefix("#x")) out += (char)strtol(e.c_str() + 2, nullptr, 16);
			else if (e.hasPrefix("#")) out += (char)atoi(e.c_str() + 1);
			else {
				out += s[i];
				continue;
			}
			i = semi;
		}
		return out;
	};

	Common::Array<ASObjectPtr> stack;
	stack.push_back(doc);
	doc->set("childNodes", ASValue::object(newArray(Common::Array<ASValue>())));

	auto append = [&](const ASObjectPtr &node) {
		ASObjectPtr parent = stack.back();
		ASObjectPtr children = parent->get("childNodes").obj;
		uint n = arrayLength(children);
		if (n) {
			ASObjectPtr last = children->get(indexName(n - 1)).obj;
			last->set("nextSibling", ASValue::object(node));
		} else {
			parent->set("firstChild", ASValue::object(node));
		}
		children->set(indexName(n), ASValue::object(node));
		parent->set("lastChild", ASValue::object(node));
	};
	auto textNode = [&](const Common::String &value) {
		ASObjectPtr node = newObject(ASObject::kPlain, "XMLNode");
		node->set("nodeType", ASValue::number(3));
		node->set("nodeName", ASValue::null());
		node->set("nodeValue", ASValue::string(value));
		node->set("childNodes", ASValue::object(newArray(Common::Array<ASValue>())));
		append(node);
	};

	uint i = 0;
	while (i < text.size()) {
		if (text[i] != '<') {
			size_t lt = text.findFirstOf('<', i);
			if (lt == Common::String::npos)
				lt = text.size();
			Common::String t = text.substr(i, lt - i);
			Common::String trimmed = t;
			trimmed.trim();
			if (!(ignoreWhite && trimmed.empty()) && stack.size() > 1)
				textNode(decodeEntities(t));
			i = lt;
			continue;
		}

		if (text.substr(i, 9) == "<![CDATA[") {
			size_t end = text.find("]]>", i);
			if (end == Common::String::npos)
				end = text.size();
			textNode(text.substr(i + 9, end - i - 9));
			i = end + 3;
			continue;
		}
		if (text.substr(i, 4) == "<!--") {
			size_t end = text.find("-->", i);
			i = end == Common::String::npos ? text.size() : end + 3;
			continue;
		}
		if (text.substr(i, 2) == "<?" || text.substr(i, 2) == "<!") {
			size_t end = text.findFirstOf('>', i);
			i = end == Common::String::npos ? text.size() : end + 1;
			continue;
		}
		if (text.substr(i, 2) == "</") {
			size_t end = text.findFirstOf('>', i);
			if (stack.size() > 1)
				stack.pop_back();
			i = end == Common::String::npos ? text.size() : end + 1;
			continue;
		}

		// An element
		uint j = i + 1;
		while (j < text.size() && !Common::isSpace(text[j]) && text[j] != '>' && text[j] != '/')
			j++;
		ASObjectPtr node = newObject(ASObject::kPlain, "XMLNode");
		node->set("nodeType", ASValue::number(1));
		node->set("nodeName", ASValue::string(text.substr(i + 1, j - i - 1)));
		node->set("nodeValue", ASValue::null());
		node->set("childNodes", ASValue::object(newArray(Common::Array<ASValue>())));
		ASObjectPtr attributes = newObject(ASObject::kPlain, "Object");
		node->set("attributes", ASValue::object(attributes));

		bool selfClosing = false;
		while (j < text.size() && text[j] != '>') {
			if (text[j] == '/') {
				selfClosing = true;
				j++;
				continue;
			}
			if (Common::isSpace(text[j])) {
				j++;
				continue;
			}
			uint k = j;
			while (k < text.size() && text[k] != '=' && text[k] != '>' && !Common::isSpace(text[k]))
				k++;
			Common::String attr = text.substr(j, k - j);
			while (k < text.size() && (Common::isSpace(text[k]) || text[k] == '='))
				k++;
			Common::String value;
			if (k < text.size() && (text[k] == '"' || text[k] == '\'')) {
				char quote = text[k];
				size_t end = text.findFirstOf(quote, k + 1);
				if (end == Common::String::npos)
					end = text.size();
				value = text.substr(k + 1, end - k - 1);
				k = end + 1;
			}
			if (!attr.empty())
				attributes->set(attr, ASValue::string(decodeEntities(value)));
			j = k;
		}

		append(node);
		if (!selfClosing)
			stack.push_back(node);
		i = j + 1;
	}

	doc->set("loaded", ASValue::boolean(true));
	doc->set("status", ASValue::number(0));
}

// ---------------------------------------------------------------- objects

ASObjectPtr SWFPlayer::clipObject(const Common::String &path) {
	Clip *c = clip(path);
	return c ? c->vars : ASObjectPtr();
}

ASObjectPtr SWFPlayer::childClip(const Common::String &path, const Common::String &name) {
	Common::Array<SWFPlacement> list;
	displayList(path, list);
	for (uint i = 0; i < list.size(); i++) {
		Common::String child = SWFMovie::childPath(path, list[i]);
		Clip *c = clip(child);
		if (c && c->name.equalsIgnoreCase(name))
			return c->vars;
	}
	return ASObjectPtr();
}

// "_root.a.b", "/a/b", "../c" or "a" seen from the clip at from
Common::String SWFPlayer::resolveTarget(const Common::String &target, const Common::String &from) {
	Common::String path = from;
	Common::String rest = target;

	if (rest.hasPrefix("_level0") || rest.hasPrefix("_root")) {
		path = "";
		rest = rest.substr(rest.hasPrefix("_root") ? 5 : 7);
	} else if (rest.hasPrefix("/")) {
		path = "";
	}

	while (!rest.empty()) {
		if (rest.hasPrefix("../")) {
			path = parentPath(path);
			rest = rest.substr(3);
			continue;
		}
		if (rest[0] == '/' || rest[0] == '.') {
			rest = rest.substr(1);
			continue;
		}
		uint end = 0;
		while (end < rest.size() && rest[end] != '/' && rest[end] != '.')
			end++;
		Common::String part = rest.substr(0, end);
		rest = rest.substr(end);

		if (part.empty() || part == "this")
			continue;
		if (part == "..") {
			path = parentPath(path);
		} else if (part.equalsIgnoreCase("_parent")) {
			path = parentPath(path);
		} else {
			ASObjectPtr child = childClip(path, part);
			if (!child)
				return Common::String("?");
			path = child->path;
		}
	}
	return path;
}

ASValue SWFPlayer::lookup(const ASObjectPtr &obj, const Common::String &name) const {
	ASObjectPtr o = obj;
	for (int depth = 0; o && depth < 32; depth++) {
		if (o->has(name))
			return o->get(name);
		o = o->proto;
	}
	return ASValue();
}

ASValue SWFPlayer::getMember(const ASValue &obj, const Common::String &name) {
	if (obj.type == ASValue::kString) {
		if (name.equalsIgnoreCase("length"))
			return ASValue::number(obj.str.size());
		return lookup(native("String")->get("prototype").obj, name);
	}
	if (obj.type != ASValue::kObject)
		return ASValue();

	const ASObjectPtr &o = obj.obj;
	if (name.equalsIgnoreCase("__proto__"))
		return ASValue::object(o->proto);

	if (o->kind == ASObject::kClip) {
		if (!clip(o->path))
			return ASValue();
		if (name.equalsIgnoreCase("_parent"))
			return o->path.empty() ? ASValue() : ASValue::object(clipObject(parentPath(o->path)));
		if (name.hasPrefix("_")) {
			ASValue v = getClipProperty(o->path, name);
			if (v.type != ASValue::kUndefined)
				return v;
		}
		if (o->has(name))
			return o->get(name);
		ASObjectPtr child = childClip(o->path, name);
		if (child)
			return ASValue::object(child);
		return lookup(o->proto, name);
	}

	if (o->kind == ASObject::kMath) {
		static const struct { const char *name; double value; } constants[] = {
			{ "PI", M_PI }, { "E", 2.718281828459045 }, { "SQRT2", 1.4142135623730951 },
			{ "SQRT1_2", 0.7071067811865476 }, { "LN2", 0.6931471805599453 }, { "LN10", 2.302585092994046 },
			{ "LOG2E", 1.4426950408889634 }, { "LOG10E", 0.4342944819032518 }, { nullptr, 0 } };
		for (int i = 0; constants[i].name; i++)
			if (name.equalsIgnoreCase(constants[i].name))
				return ASValue::number(constants[i].value);
	}

	if ((o->kind == ASObject::kFunction || o->kind == ASObject::kNative) && name.equalsIgnoreCase("prototype") && !o->has("prototype")) {
		// A function gets the object its instances inherit from when it is asked
		ASObjectPtr proto = newObject(ASObject::kPlain, "Object");
		proto->set("constructor", obj);
		o->set("prototype", ASValue::object(proto));
	}

	return lookup(o, name);
}

void SWFPlayer::setMember(const ASValue &obj, const Common::String &name, const ASValue &value) {
	if (obj.type != ASValue::kObject)
		return;
	const ASObjectPtr &o = obj.obj;
	if (name.equalsIgnoreCase("__proto__")) {
		o->proto = value.type == ASValue::kObject ? value.obj : ASObjectPtr();
		return;
	}
	if (o->kind == ASObject::kClip && setClipProperty(o->path, name, value))
		return;
	o->set(name, value);
}

ASValue SWFPlayer::getVar(const Common::String &name, Context &ctx) {
	// A path to a clip, with the variable after a colon or the last dot
	size_t colon = name.findLastOf(':');
	if (colon != Common::String::npos) {
		ASObjectPtr o = clipObject(resolveTarget(name.substr(0, colon), ctx.target));
		return o ? getMember(ASValue::object(o), name.substr(colon + 1)) : ASValue();
	}
	if (name.contains('/'))
		return ASValue::object(clipObject(resolveTarget(name, ctx.target)));
	size_t dot = name.findFirstOf('.');
	if (dot != Common::String::npos && dot > 0) {
		ASValue v = getVar(name.substr(0, dot), ctx);
		Common::String rest = name.substr(dot + 1);
		while (!rest.empty()) {
			size_t next = rest.findFirstOf('.');
			v = getMember(v, next == Common::String::npos ? rest : rest.substr(0, next));
			rest = next == Common::String::npos ? Common::String() : rest.substr(next + 1);
		}
		return v;
	}

	if (name == "this")
		return ASValue::object(ctx.thisObj ? ctx.thisObj : clipObject(ctx.target));
	if (name.equalsIgnoreCase("_root") || name.equalsIgnoreCase("_level0"))
		return ASValue::object(clipObject(""));
	if (name.equalsIgnoreCase("_parent"))
		return ctx.target.empty() ? ASValue() : ASValue::object(clipObject(parentPath(ctx.target)));
	if (name.equalsIgnoreCase("_global"))
		return ASValue::object(_global);

	for (int i = ctx.with.size() - 1; i >= 0; i--)
		if (lookup(ctx.with[i], name).type != ASValue::kUndefined)
			return getMember(ASValue::object(ctx.with[i]), name);
	if (ctx.locals && ctx.locals->has(name))
		return ctx.locals->get(name);

	ASObjectPtr timeline = clipObject(ctx.target);
	if (timeline) {
		if (timeline->has(name))
			return timeline->get(name);
		if (name.hasPrefix("_")) {
			ASValue v = getClipProperty(ctx.target, name);
			if (v.type != ASValue::kUndefined)
				return v;
		}
		ASObjectPtr child = childClip(ctx.target, name);
		if (child)
			return ASValue::object(child);
	}
	if (_global->has(name))
		return _global->get(name);

	if (name.equalsIgnoreCase("Math"))
		return ASValue::object(_math);
	if (name.equalsIgnoreCase("Key"))
		return ASValue::object(_keyObject);
	if (name.equalsIgnoreCase("Mouse"))
		return ASValue::object(_mouseObject);
	if (name.equalsIgnoreCase("Stage"))
		return ASValue::object(_stage);

	// Built-in functions and classes, so that they can be passed around and
	// their prototypes extended
	static const char *natives[] = {
		"XML", "XMLNode", "Object", "Array", "String", "Number", "Boolean", "Date", "Color", "Sound", "LoadVars",
		"Selection", "MovieClip", "TextField", "Function", "setInterval", "clearInterval", nullptr
	};
	for (int i = 0; natives[i]; i++)
		if (name.equalsIgnoreCase(natives[i]))
			return ASValue::object(native(natives[i]));
	return ASValue();
}

void SWFPlayer::setVar(const Common::String &name, const ASValue &value, Context &ctx) {
	size_t colon = name.findLastOf(':');
	if (colon != Common::String::npos) {
		ASObjectPtr o = clipObject(resolveTarget(name.substr(0, colon), ctx.target));
		if (o)
			setMember(ASValue::object(o), name.substr(colon + 1), value);
		return;
	}
	size_t dot = name.findLastOf('.');
	if (dot != Common::String::npos && dot > 0) {
		ASValue owner = getVar(name.substr(0, dot), ctx);
		setMember(owner, name.substr(dot + 1), value);
		return;
	}

	for (int i = ctx.with.size() - 1; i >= 0; i--) {
		if (ctx.with[i]->has(name)) {
			setMember(ASValue::object(ctx.with[i]), name, value);
			return;
		}
	}
	if (ctx.locals && ctx.locals->has(name)) {
		ctx.locals->set(name, value);
		return;
	}
	ASObjectPtr timeline = clipObject(ctx.target);
	if (timeline)
		setMember(ASValue::object(timeline), name, value);
}

void SWFPlayer::gotoTarget(const Common::String &path, const ASValue &frame, bool play) {
	uint f = 0;
	if (frame.type == ASValue::kString) {
		bool ok;
		double n = parseNumber(frame.str, ok);
		f = ok ? (uint)MAX(1.0, n) : findLabel(path, frame.str);
	} else {
		double n = frame.toNumber();
		f = isNaN(n) ? 0 : (uint)MAX(1.0, n);
	}
	if (f)
		gotoClip(path, f, play);
}

// ---------------------------------------------------------------- calls

ASValue SWFPlayer::call(const ASObjectPtr &fn, const ASObjectPtr &thisObj, const Common::Array<ASValue> &args) {
	if (!fn || fn->kind != ASObject::kFunction || _callDepth >= kMaxCallDepth)
		return ASValue();

	Context ctx;
	ctx.target = fn->scope;
	if (thisObj && thisObj->kind == ASObject::kClip && clip(thisObj->path))
		ctx.target = thisObj->path;
	ctx.thisObj = thisObj ? thisObj : clipObject(ctx.target);
	ctx.locals = newObject(ASObject::kPlain, nullptr);
	ctx.constants = fn->constants;
	ctx.registers.resize(MAX<int>(fn->registerCount, 4));

	if (!fn->function2) {
		for (uint i = 0; i < fn->params.size(); i++)
			ctx.locals->set(fn->params[i], i < args.size() ? args[i] : ASValue());
		ctx.locals->set("arguments", ASValue::object(newArray(args)));
	} else {
		// Registers are given out in this order to what is not suppressed
		uint reg = 1;
		uint16 f = fn->flags2;
		ASValue thisValue = ASValue::object(ctx.thisObj);
		auto put = [&](const ASValue &v) {
			if (reg < ctx.registers.size())
				ctx.registers[reg] = v;
			reg++;
		};
		if (f & 0x0001)
			put(thisValue);
		else if (!(f & 0x0002))
			ctx.locals->set("this", thisValue);
		if (f & 0x0004)
			put(ASValue::object(newArray(args)));
		else if (!(f & 0x0008))
			ctx.locals->set("arguments", ASValue::object(newArray(args)));
		if (f & 0x0010)
			put(ASValue());		// super
		if (f & 0x0040)
			put(ASValue::object(clipObject("")));
		if (f & 0x0080)
			put(ASValue::object(clipObject(parentPath(ctx.target))));
		if (f & 0x0100)
			put(ASValue::object(_global));
		for (uint i = 0; i < fn->params.size(); i++) {
			ASValue v = i < args.size() ? args[i] : ASValue();
			byte r = i < fn->paramRegisters.size() ? fn->paramRegisters[i] : 0;
			if (r && r < ctx.registers.size())
				ctx.registers[r] = v;
			else
				ctx.locals->set(fn->params[i], v);
		}
	}

	_callDepth++;
	ASValue result = run(fn->codeOffset, fn->codeLength, ctx);
	_callDepth--;
	return result;
}

ASValue SWFPlayer::construct(const Common::String &name, const Common::Array<ASValue> &args) {
	ASValue a0 = args.empty() ? ASValue() : args[0];

	if (name.equalsIgnoreCase("Array")) {
		if (args.size() == 1 && a0.type == ASValue::kNumber) {
			ASObjectPtr a = newArray(Common::Array<ASValue>());
			a->set("length", a0);
			return ASValue::object(a);
		}
		return ASValue::object(newArray(args));
	}
	if (name.equalsIgnoreCase("XML")) {
		ASObjectPtr doc = newObject(ASObject::kXML, "XML");
		doc->set("loaded", ASValue::boolean(false));
		if (a0.type == ASValue::kString)
			parseXML(doc, a0.str);
		return ASValue::object(doc);
	}
	if (name.equalsIgnoreCase("LoadVars"))
		return ASValue::object(newObject(ASObject::kLoadVars, "LoadVars"));
	if (name.equalsIgnoreCase("Sound")) {
		ASObjectPtr s = newObject(ASObject::kSound, "Sound");
		s->set("__volume", ASValue::number(100));
		return ASValue::object(s);
	}
	if (name.equalsIgnoreCase("Color")) {
		ASObjectPtr c = newObject(ASObject::kColor, "Color");
		if (a0.type == ASValue::kObject && a0.obj->kind == ASObject::kClip)
			c->path = a0.obj->path;
		else if (a0.type == ASValue::kString)
			c->path = resolveTarget(a0.str, "");
		return ASValue::object(c);
	}
	if (name.equalsIgnoreCase("String"))
		return ASValue::string(a0.toString());
	if (name.equalsIgnoreCase("Number"))
		return ASValue::number(a0.toNumber());
	if (name.equalsIgnoreCase("Boolean"))
		return ASValue::boolean(a0.toBool(version()));
	if (name.equalsIgnoreCase("Date")) {
		ASObjectPtr d = newObject(ASObject::kPlain, "Date");
		d->set("__time", ASValue::number(_host->getMillis()));
		return ASValue::object(d);
	}
	return ASValue::object(newObject(ASObject::kPlain, name.equalsIgnoreCase("Object") ? "Object" : name.c_str()));
}

ASValue SWFPlayer::callFunction(const Common::String &name, Context &ctx, const Common::Array<ASValue> &args) {
	ASValue fn = getVar(name, ctx);
	if (fn.type == ASValue::kObject && fn.obj->kind == ASObject::kFunction)
		return call(fn.obj, clipObject(ctx.target), args);

	ASValue a0 = args.empty() ? ASValue() : args[0];
	if (name.equalsIgnoreCase("unescape"))
		return ASValue::string(unescape(a0.toString()));
	if (name.equalsIgnoreCase("escape"))
		return ASValue::string(escape(a0.toString()));
	if (name.equalsIgnoreCase("Number"))
		return ASValue::number(a0.toNumber());
	if (name.equalsIgnoreCase("String"))
		return ASValue::string(a0.toString());
	if (name.equalsIgnoreCase("Boolean"))
		return ASValue::boolean(a0.toBool(version()));
	if (name.equalsIgnoreCase("int"))
		return ASValue::number(toInt32(a0.toNumber()));
	if (name.equalsIgnoreCase("isNaN"))
		return ASValue::boolean(isNaN(a0.toNumber()));
	if (name.equalsIgnoreCase("isFinite")) {
		double d = a0.toNumber();
		return ASValue::boolean(!isNaN(d) && fabs(d) < 1e300);
	}
	if (name.equalsIgnoreCase("parseFloat")) {
		Common::String s = a0.toString();
		return ASValue::number(atof(s.c_str()));
	}
	if (name.equalsIgnoreCase("parseInt")) {
		Common::String s = a0.toString();
		int radix = args.size() > 1 ? (int)args[1].toNumber() : 10;
		char *end;
		long v = strtol(s.c_str(), &end, radix ? radix : 10);
		return end == s.c_str() ? ASValue::number(NAN) : ASValue::number(v);
	}
	if (name.equalsIgnoreCase("getTimer"))
		return ASValue::number(_host->getMillis() - _startTime);
	if (name.equalsIgnoreCase("random"))
		return ASValue::number(_host->randomNumber((uint)MAX(1.0, a0.toNumber())));
	if (name.equalsIgnoreCase("trace")) {
		_host->trace(a0.toString());
		return ASValue();
	}
	if (name.equalsIgnoreCase("setInterval")) {
		Timer t;
		uint first = 1;
		if (a0.type == ASValue::kObject && a0.obj->kind != ASObject::kFunction && args.size() >= 3) {
			t.object = a0.obj;
			t.method = args[1].toString();
			first = 2;
		} else {
			t.function = a0;
		}
		t.interval = args.size() > first ? (uint32)MAX(0.0, args[first].toNumber()) : 0;
		for (uint i = first + 1; i < args.size(); i++)
			t.args.push_back(args[i]);
		t.due = _host->getMillis() + MAX<uint32>(t.interval, 10);
		t.id = _nextTimer++;
		_timers.push_back(t);
		return ASValue::number(t.id);
	}
	if (name.equalsIgnoreCase("clearInterval")) {
		int id = (int)a0.toNumber();
		for (uint i = 0; i < _timers.size(); i++) {
			if (_timers[i].id == id) {
				_timers.remove_at(i);
				break;
			}
		}
		return ASValue();
	}
	if (name.equalsIgnoreCase("Array") || name.equalsIgnoreCase("Object"))
		return construct(name, args);
	if (name.equalsIgnoreCase("getVersion"))
		return ASValue::string("WIN 6,0,21,0");
	if (name.equalsIgnoreCase("fscommand")) {
		events.urls.push_back("FSCommand:" + a0.toString());
		events.targets.push_back(args.size() > 1 ? args[1].toString() : Common::String());
		return ASValue();
	}

	_host->trace(Common::String::format("unknown function %s()", name.c_str()));
	return ASValue();
}

ASValue SWFPlayer::callClipMethod(const ASObjectPtr &o, const Common::String &name, Context &ctx, const Common::Array<ASValue> &args) {
	const Common::String path = o->path;
	Clip *c = clip(path);
	if (!c)
		return ASValue();
	ASValue a0 = args.empty() ? ASValue() : args[0];
	ASValue a1 = args.size() > 1 ? args[1] : ASValue();

	if (name.equalsIgnoreCase("play")) {
		c->playing = true;
	} else if (name.equalsIgnoreCase("stop")) {
		c->playing = false;
	} else if (name.equalsIgnoreCase("gotoAndPlay") || name.equalsIgnoreCase("gotoAndStop")) {
		gotoTarget(path, a0, name.equalsIgnoreCase("gotoAndPlay"));
	} else if (name.equalsIgnoreCase("nextFrame")) {
		gotoClip(path, c->frame + 1, false);
	} else if (name.equalsIgnoreCase("prevFrame")) {
		gotoClip(path, c->frame > 1 ? c->frame - 1 : 1, false);
	} else if (name.equalsIgnoreCase("getBytesLoaded") || name.equalsIgnoreCase("getBytesTotal")) {
		return ASValue::number(_movie->_data.size());
	} else if (name.equalsIgnoreCase("getURL")) {
		events.urls.push_back(a0.toString());
		events.targets.push_back(a1.toString());
	} else if (name.equalsIgnoreCase("attachMovie")) {
		Common::String link = a0.toString();
		if (!_movie->_exports.contains(link)) {
			_host->trace(Common::String::format("attachMovie(): no symbol \"%s\"", link.c_str()));
			return ASValue();
		}
		return ASValue::object(addClip(path, _movie->_exports[link], a1.toString(),
				args.size() > 2 ? (int)args[2].toNumber() : 0, SWFMatrix(), args.size() > 3 ? args[3] : ASValue()));
	} else if (name.equalsIgnoreCase("createEmptyMovieClip")) {
		return ASValue::object(addClip(path, 0, a0.toString(), (int)a1.toNumber(), SWFMatrix(), ASValue()));
	} else if (name.equalsIgnoreCase("duplicateMovieClip")) {
		SWFPlacement pl;
		if (path.empty() || !placementOf(path, pl))
			return ASValue();
		ASObjectPtr copy = addClip(parentPath(path), c->id, a0.toString(), (int)a1.toNumber(), pl.matrix,
				args.size() > 2 ? args[2] : ASValue());
		Clip *original = clip(path);
		Clip *made = copy ? clip(copy->path) : nullptr;
		if (original && made) {
			made->custom = original->custom;
			made->x = original->x;
			made->y = original->y;
			made->xscale = original->xscale;
			made->yscale = original->yscale;
			made->rotation = original->rotation;
		}
		return ASValue::object(copy);
	} else if (name.equalsIgnoreCase("removeMovieClip") || name.equalsIgnoreCase("unloadMovie")) {
		removeClip(path);
	} else if (name.equalsIgnoreCase("swapDepths")) {
		// Only the clips scripts made can move between depths here
		Common::String parent = parentPath(path);
		if (_dynamic.contains(parent)) {
			Common::Array<SWFPlacement> &list = _dynamic[parent];
			bool withClip = a0.type == ASValue::kObject && a0.obj->kind == ASObject::kClip;
			int self = -1, other = -1;
			for (uint i = 0; i < list.size(); i++)
				if (SWFMovie::childPath(parent, list[i]) == path)
					self = i;
			int depth = withClip ? -1 : CLIP((int)a0.toNumber() + 16384, 0, 65535);
			for (uint i = 0; i < list.size(); i++)
				if (withClip ? SWFMovie::childPath(parent, list[i]) == a0.obj->path : (int)list[i].depth == depth)
					other = i;
			if (other >= 0)
				depth = list[other].depth;
			if (self >= 0 && depth >= 0 && self != other) {
				// The path stays what it was: it is what the clip's state is
				// kept under and what scripts hold on to. With a new one the
				// chests of Thievius Raccoonus started over in the corner of the
				// Stage as soon as a crab picked one up, and drew all crabs there.
				if (other >= 0) {
					if (list[other].pathDepth < 0)
						list[other].pathDepth = list[other].depth;
					list[other].depth = list[self].depth;
				}
				if (list[self].pathDepth < 0)
					list[self].pathDepth = list[self].depth;
				list[self].depth = (uint16)depth;
			}
		}
	} else if (name.equalsIgnoreCase("getDepth")) {
		SWFPlacement pl;
		return placementOf(path, pl) ? ASValue::number((int)pl.depth - 16384) : ASValue();
	} else if (name.equalsIgnoreCase("getNextHighestDepth")) {
		Common::Array<SWFPlacement> list;
		displayList(path, list);
		int highest = -1;
		for (uint i = 0; i < list.size(); i++)
			highest = MAX(highest, (int)list[i].depth - 16384);
		return ASValue::number(MAX(highest + 1, 0));
	} else if (name.equalsIgnoreCase("hitTest")) {
		if (args.size() >= 2) {
			return ASValue::boolean(hitPoint(path, (float)a0.toNumber() * 20, (float)a1.toNumber() * 20,
					args.size() > 2 && args[2].toBool(version())));
		}
		Common::String other = a0.type == ASValue::kObject && a0.obj->kind == ASObject::kClip ? a0.obj->path : resolveTarget(a0.toString(), ctx.target);
		float b1[4], b2[4];
		if (!clip(other) || !clipBounds(path, globalMatrix(path), b1) || !clipBounds(other, globalMatrix(other), b2))
			return ASValue::boolean(false);
		return ASValue::boolean(b1[0] <= b2[2] && b2[0] <= b1[2] && b1[1] <= b2[3] && b2[1] <= b1[3]);
	} else if (name.equalsIgnoreCase("getBounds")) {
		Common::String space = a0.type == ASValue::kObject && a0.obj->kind == ASObject::kClip ? a0.obj->path : path;
		SWFMatrix toSpace;
		globalMatrix(space).invert(toSpace);
		float box[4] = { 0, 0, 0, 0 };
		clipBounds(path, toSpace * globalMatrix(path), box);
		ASObjectPtr r = newObject(ASObject::kPlain, "Object");
		r->set("xMin", ASValue::number(box[0] / 20));
		r->set("yMin", ASValue::number(box[1] / 20));
		r->set("xMax", ASValue::number(box[2] / 20));
		r->set("yMax", ASValue::number(box[3] / 20));
		return ASValue::object(r);
	} else if (name.equalsIgnoreCase("localToGlobal") || name.equalsIgnoreCase("globalToLocal")) {
		if (a0.type != ASValue::kObject)
			return ASValue();
		SWFMatrix m = globalMatrix(path);
		if (name.equalsIgnoreCase("globalToLocal") && !globalMatrix(path).invert(m))
			return ASValue();
		float x, y;
		m.apply((float)a0.obj->get("x").toNumber() * 20, (float)a0.obj->get("y").toNumber() * 20, x, y);
		a0.obj->set("x", ASValue::number(x / 20));
		a0.obj->set("y", ASValue::number(y / 20));
	} else if (name.equalsIgnoreCase("startDrag") || name.equalsIgnoreCase("stopDrag") || name.equalsIgnoreCase("setMask")
			|| name.equalsIgnoreCase("clear") || name.equalsIgnoreCase("lineStyle") || name.equalsIgnoreCase("moveTo")
			|| name.equalsIgnoreCase("lineTo") || name.equalsIgnoreCase("curveTo") || name.equalsIgnoreCase("beginFill")
			|| name.equalsIgnoreCase("endFill") || name.equalsIgnoreCase("loadMovie") || name.equalsIgnoreCase("loadVariables")) {
		// Not here: dragging, masks set by script, drawing, loading other movies
		if (name.equalsIgnoreCase("loadVariables")) {
			Common::String text;
			if (readFile(a0.toString(), text))
				parseVariables(o, text);
		}
	} else {
		_host->trace(Common::String::format("unknown movie clip method %s()", name.c_str()));
	}
	return ASValue();
}

// For Thievius Raccoonus: leftfloorCollision(body, wall) and its three sisters
// have just run. If the player is still behind the wall, put them in front of
// it, moving away from it. The crabs come and go through the walls and are
// left alone.
void SWFPlayer::liftOutOfWall(const Common::String &collision, const Common::Array<ASValue> &args) {
	if (args.size() < 2 || args[0].type != ASValue::kObject || args[1].type != ASValue::kObject)
		return;

	ASObjectPtr body = args[0].obj;
	ASValue owner = body->get("owningMC");
	const Clip *c = owner.type == ASValue::kObject ? clip(owner.obj->path) : nullptr;
	if (!c || (!c->name.equalsIgnoreCase("ship") && !c->name.equalsIgnoreCase("carSymbol")))
		return;

	bool vertical = collision.hasPrefixIgnoreCase("top") || collision.hasPrefixIgnoreCase("bottom");
	// The wall lies towards the greater coordinates
	bool far = collision.hasPrefixIgnoreCase("right") || collision.hasPrefixIgnoreCase("bottom");
	const char *posName = vertical ? "ypos" : "xpos", *momName = vertical ? "ymom" : "xmom";

	double sign = far ? 1 : -1;
	double edge = args[1].obj->get(posName).toNumber() - sign * body->get("radius").toNumber();
	if ((body->get(posName).toNumber() - edge) * sign <= 0)
		return;

	body->set(posName, ASValue::number(edge - sign * 0.01));
	body->set(momName, ASValue::number(-sign * fabs(body->get(momName).toNumber())));
}

ASValue SWFPlayer::callMethod(const ASValue &target, const Common::String &name, Context &ctx, const Common::Array<ASValue> &args) {
	ASValue a0 = args.empty() ? ASValue() : args[0];

	// The object itself is the function
	if (name.empty()) {
		if (target.type == ASValue::kObject && target.obj->kind == ASObject::kFunction)
			return call(target.obj, clipObject(ctx.target), args);
		if (target.type == ASValue::kObject && target.obj->kind == ASObject::kNative)
			return callFunction(target.obj->native, ctx, args);
		return ASValue();
	}

	if (target.type == ASValue::kString || target.type == ASValue::kNumber || target.type == ASValue::kBool) {
		ASValue user = getMember(target, name);
		if (user.type == ASValue::kObject && user.obj->kind == ASObject::kFunction)
			return call(user.obj, ASObjectPtr(), args);
	}

	if (target.type == ASValue::kString) {
		const Common::String &s = target.str;
		if (name.equalsIgnoreCase("toUpperCase") || name.equalsIgnoreCase("toLowerCase")) {
			Common::String u = s;
			if (name.equalsIgnoreCase("toUpperCase"))
				u.toUppercase();
			else
				u.toLowercase();
			return ASValue::string(u);
		}
		if (name.equalsIgnoreCase("charAt")) {
			int i = (int)a0.toNumber();
			return ASValue::string(i >= 0 && i < (int)s.size() ? Common::String(s[i]) : Common::String());
		}
		if (name.equalsIgnoreCase("charCodeAt")) {
			int i = (int)a0.toNumber();
			return i >= 0 && i < (int)s.size() ? ASValue::number((byte)s[i]) : ASValue::number(NAN);
		}
		if (name.equalsIgnoreCase("indexOf") || name.equalsIgnoreCase("lastIndexOf")) {
			Common::String needle = a0.toString();
			int found = -1;
			for (int i = 0; i + (int)needle.size() <= (int)s.size(); i++) {
				if (s.substr(i, needle.size()) == needle) {
					found = i;
					if (name.equalsIgnoreCase("indexOf") && i >= (args.size() > 1 ? (int)args[1].toNumber() : 0))
						break;
				}
			}
			return ASValue::number(found);
		}
		if (name.equalsIgnoreCase("substr") || name.equalsIgnoreCase("substring") || name.equalsIgnoreCase("slice")) {
			int len = s.size();
			int start = (int)a0.toNumber();
			int end;
			if (name.equalsIgnoreCase("substr")) {
				if (start < 0)
					start = MAX(0, len + start);
				end = args.size() > 1 ? start + (int)args[1].toNumber() : len;
			} else {
				end = args.size() > 1 ? (int)args[1].toNumber() : len;
				if (name.equalsIgnoreCase("slice")) {
					if (start < 0)
						start = MAX(0, len + start);
					if (end < 0)
						end = MAX(0, len + end);
				} else if (end < start) {
					SWAP(start, end);
				}
			}
			start = CLIP(start, 0, len);
			end = CLIP(end, start, len);
			return ASValue::string(s.substr(start, end - start));
		}
		if (name.equalsIgnoreCase("split")) {
			Common::Array<ASValue> parts;
			Common::String sep = a0.toString();
			if (sep.empty()) {
				for (uint i = 0; i < s.size(); i++)
					parts.push_back(ASValue::string(Common::String(s[i])));
			} else {
				size_t pos = 0;
				for (;;) {
					size_t next = s.find(sep, pos);
					parts.push_back(ASValue::string(s.substr(pos, next == Common::String::npos ? Common::String::npos : next - pos)));
					if (next == Common::String::npos)
						break;
					pos = next + sep.size();
				}
			}
			return ASValue::object(newArray(parts));
		}
		if (name.equalsIgnoreCase("concat")) {
			Common::String r = s;
			for (uint i = 0; i < args.size(); i++)
				r += args[i].toString();
			return ASValue::string(r);
		}
		if (name.equalsIgnoreCase("toString") || name.equalsIgnoreCase("valueOf"))
			return target;
		return ASValue();
	}

	if (target.type != ASValue::kObject) {
		if (name.equalsIgnoreCase("toString"))
			return ASValue::string(target.toString());
		return ASValue();
	}
	const ASObjectPtr &o = target.obj;

	// A function's own call() and apply()
	if (o->kind == ASObject::kFunction && (name.equalsIgnoreCase("call") || name.equalsIgnoreCase("apply"))) {
		ASObjectPtr thisObj = a0.type == ASValue::kObject ? a0.obj : ASObjectPtr();
		Common::Array<ASValue> rest;
		if (name.equalsIgnoreCase("call")) {
			for (uint i = 1; i < args.size(); i++)
				rest.push_back(args[i]);
		} else if (args.size() > 1 && args[1].type == ASValue::kObject) {
			uint n = arrayLength(args[1].obj);
			for (uint i = 0; i < n; i++)
				rest.push_back(args[1].obj->get(indexName(i)));
		}
		return call(o, thisObj, rest);
	}

	// A function stored on the object or inherited comes before any built-in
	ASValue member = o->kind == ASObject::kClip ? (o->has(name) ? o->get(name) : lookup(o->proto, name)) : lookup(o, name);
	if (member.type == ASValue::kObject && member.obj->kind == ASObject::kFunction)
		return call(member.obj, o, args);

	if (o->kind == ASObject::kClip)
		return callClipMethod(o, name, ctx, args);

	if (o->kind == ASObject::kMath) {
		double x = a0.toNumber();
		double y = args.size() > 1 ? args[1].toNumber() : 0;
		if (name.equalsIgnoreCase("floor")) return ASValue::number(floor(x));
		if (name.equalsIgnoreCase("ceil")) return ASValue::number(ceil(x));
		if (name.equalsIgnoreCase("round")) return ASValue::number(floor(x + 0.5));
		if (name.equalsIgnoreCase("abs")) return ASValue::number(fabs(x));
		if (name.equalsIgnoreCase("sqrt")) return ASValue::number(sqrt(x));
		if (name.equalsIgnoreCase("sin")) return ASValue::number(sin(x));
		if (name.equalsIgnoreCase("cos")) return ASValue::number(cos(x));
		if (name.equalsIgnoreCase("tan")) return ASValue::number(tan(x));
		if (name.equalsIgnoreCase("asin")) return ASValue::number(asin(x));
		if (name.equalsIgnoreCase("acos")) return ASValue::number(acos(x));
		if (name.equalsIgnoreCase("atan")) return ASValue::number(atan(x));
		if (name.equalsIgnoreCase("atan2")) return ASValue::number(atan2(x, y));
		if (name.equalsIgnoreCase("pow")) return ASValue::number(pow(x, y));
		if (name.equalsIgnoreCase("exp")) return ASValue::number(exp(x));
		if (name.equalsIgnoreCase("log")) return ASValue::number(log(x));
		if (name.equalsIgnoreCase("min")) return ASValue::number(MIN(x, y));
		if (name.equalsIgnoreCase("max")) return ASValue::number(MAX(x, y));
		if (name.equalsIgnoreCase("random")) return ASValue::number(_host->randomNumber(0x7fffffff) / 2147483647.0);
		return ASValue();
	}

	if (o == _keyObject) {
		if (name.equalsIgnoreCase("isDown")) {
			int code = (int)a0.toNumber();
			return ASValue::boolean(code >= 0 && code < 256 && _keys[code]);
		}
		if (name.equalsIgnoreCase("getCode"))
			return ASValue::number(_lastKey);
		if (name.equalsIgnoreCase("getAscii"))
			return ASValue::number(_lastAscii);
		if (name.equalsIgnoreCase("isToggled"))
			return ASValue::boolean(false);
		if ((name.equalsIgnoreCase("addListener") || name.equalsIgnoreCase("removeListener")) && a0.type == ASValue::kObject) {
			for (uint i = 0; i < _keyListeners.size(); i++)
				if (_keyListeners[i] == a0.obj)
					_keyListeners.remove_at(i--);
			if (name.equalsIgnoreCase("addListener"))
				_keyListeners.push_back(a0.obj);
		}
		return ASValue();
	}
	if (o == _mouseObject) {
		if ((name.equalsIgnoreCase("addListener") || name.equalsIgnoreCase("removeListener")) && a0.type == ASValue::kObject) {
			for (uint i = 0; i < _mouseListeners.size(); i++)
				if (_mouseListeners[i] == a0.obj)
					_mouseListeners.remove_at(i--);
			if (name.equalsIgnoreCase("addListener"))
				_mouseListeners.push_back(a0.obj);
		}
		// hide() and show() leave the pointer to Director
		return ASValue();
	}

	if (o->kind == ASObject::kArray) {
		uint n = arrayLength(o);
		if (name.equalsIgnoreCase("push")) {
			for (uint i = 0; i < args.size(); i++)
				o->set(indexName(n + i), args[i]);
			return ASValue::number(arrayLength(o));
		}
		if (name.equalsIgnoreCase("pop") || name.equalsIgnoreCase("shift")) {
			if (!n)
				return ASValue();
			bool first = name.equalsIgnoreCase("shift");
			ASValue v = o->get(indexName(first ? 0 : n - 1));
			if (first)
				for (uint i = 1; i < n; i++)
					o->set(indexName(i - 1), o->get(indexName(i)));
			o->remove(indexName(n - 1));
			o->set("length", ASValue::number(n - 1));
			return v;
		}
		if (name.equalsIgnoreCase("unshift")) {
			uint k = args.size();
			for (int i = n - 1; i >= 0; i--)
				o->set(indexName(i + k), o->get(indexName(i)));
			for (uint i = 0; i < k; i++)
				o->set(indexName(i), args[i]);
			return ASValue::number(arrayLength(o));
		}
		if (name.equalsIgnoreCase("splice")) {
			int start = CLIP((int)a0.toNumber(), 0, (int)n);
			int count = args.size() > 1 ? CLIP((int)args[1].toNumber(), 0, (int)n - start) : (int)n - start;
			Common::Array<ASValue> removed, keep;
			for (uint i = 0; i < n; i++) {
				if ((int)i >= start && (int)i < start + count)
					removed.push_back(o->get(indexName(i)));
				else
					keep.push_back(o->get(indexName(i)));
				if ((int)i == start + count - 1 || (count == 0 && (int)i == start - 1))
					for (uint a = 2; a < args.size(); a++)
						keep.push_back(args[a]);
			}
			if (count == 0 && start == (int)n)
				for (uint a = 2; a < args.size(); a++)
					keep.push_back(args[a]);
			for (uint i = 0; i < n; i++)
				o->remove(indexName(i));
			o->set("length", ASValue::number(0));
			for (uint i = 0; i < keep.size(); i++)
				o->set(indexName(i), keep[i]);
			return ASValue::object(newArray(removed));
		}
		if (name.equalsIgnoreCase("slice")) {
			int start = (int)a0.toNumber(), end = args.size() > 1 ? (int)args[1].toNumber() : (int)n;
			if (start < 0) start += n;
			if (end < 0) end += n;
			Common::Array<ASValue> part;
			for (int i = MAX(start, 0); i < MIN(end, (int)n); i++)
				part.push_back(o->get(indexName(i)));
			return ASValue::object(newArray(part));
		}
		if (name.equalsIgnoreCase("concat")) {
			Common::Array<ASValue> all;
			for (uint i = 0; i < n; i++)
				all.push_back(o->get(indexName(i)));
			for (uint a = 0; a < args.size(); a++) {
				if (args[a].type == ASValue::kObject && args[a].obj->kind == ASObject::kArray) {
					uint m = arrayLength(args[a].obj);
					for (uint i = 0; i < m; i++)
						all.push_back(args[a].obj->get(indexName(i)));
				} else {
					all.push_back(args[a]);
				}
			}
			return ASValue::object(newArray(all));
		}
		if (name.equalsIgnoreCase("reverse")) {
			for (uint i = 0; i < n / 2; i++) {
				ASValue t = o->get(indexName(i));
				o->set(indexName(i), o->get(indexName(n - 1 - i)));
				o->set(indexName(n - 1 - i), t);
			}
			return target;
		}
		if (name.equalsIgnoreCase("join") || name.equalsIgnoreCase("toString")) {
			Common::String sep = args.empty() || name.equalsIgnoreCase("toString") ? Common::String(",") : a0.toString();
			Common::String s;
			for (uint i = 0; i < n; i++) {
				if (i)
					s += sep;
				s += o->get(indexName(i)).toString();
			}
			return ASValue::string(s);
		}
	}

	if (o->kind == ASObject::kXML || o->kind == ASObject::kLoadVars) {
		if (name.equalsIgnoreCase("load") || name.equalsIgnoreCase("sendAndLoad")) {
			Common::String text;
			if (!readFile(a0.toString(), text))
				return ASValue::boolean(false);
			if (o->kind == ASObject::kXML) {
				o->remove("firstChild");
				parseXML(o, text);
			} else {
				parseVariables(o, text);
				o->set("loaded", ASValue::boolean(true));
			}
			_loaded.push_back(o);
			return ASValue::boolean(true);
		}
		if (name.equalsIgnoreCase("parseXML") && o->kind == ASObject::kXML) {
			o->remove("firstChild");
			parseXML(o, a0.toString());
			return ASValue();
		}
		if (name.equalsIgnoreCase("getBytesLoaded") || name.equalsIgnoreCase("getBytesTotal"))
			return ASValue::number(1);
	}

	if (o->kind == ASObject::kSound) {
		if (name.equalsIgnoreCase("attachSound")) {
			Common::String link = a0.toString();
			o->sound = _movie->_exports.contains(link) ? _movie->_exports[link] : 0;
		} else if (name.equalsIgnoreCase("start") && o->sound) {
			SWFCue cue;
			cue.sound = o->sound;
			cue.loops = (uint16)CLIP((int)(args.size() > 1 ? args[1].toNumber() : 1), 1, 65535);
			events.sounds.push_back(cue);
		} else if (name.equalsIgnoreCase("stop") && o->sound) {
			SWFCue cue;
			cue.sound = o->sound;
			cue.stop = true;
			events.sounds.push_back(cue);
		} else if (name.equalsIgnoreCase("setVolume")) {
			o->set("__volume", a0);
		} else if (name.equalsIgnoreCase("getVolume")) {
			return o->get("__volume");
		}
		return ASValue();
	}

	if (o->kind == ASObject::kColor) {
		Clip *c = clip(o->path);
		if (!c)
			return ASValue();
		if (name.equalsIgnoreCase("setRGB")) {
			uint32 rgb = (uint32)toInt32(a0.toNumber());
			c->customCxform = true;
			c->cxform = SWFColorTransform();
			c->cxform.mul[3] = c->baseCxform.mul[3];
			for (int i = 0; i < 3; i++) {
				c->cxform.mul[i] = 0;
				c->cxform.add[i] = (rgb >> (16 - 8 * i)) & 0xff;
			}
		} else if (name.equalsIgnoreCase("getRGB")) {
			const SWFColorTransform &cx = c->customCxform ? c->cxform : c->baseCxform;
			return ASValue::number(((int)cx.add[0] << 16) | ((int)cx.add[1] << 8) | (int)cx.add[2]);
		} else if (name.equalsIgnoreCase("setTransform") && a0.type == ASValue::kObject) {
			static const char *mul[] = { "ra", "ga", "ba", "aa" }, *add[] = { "rb", "gb", "bb", "ab" };
			c->customCxform = true;
			for (int i = 0; i < 4; i++) {
				if (a0.obj->has(mul[i]))
					c->cxform.mul[i] = (float)a0.obj->get(mul[i]).toNumber() / 100;
				if (a0.obj->has(add[i]))
					c->cxform.add[i] = (float)a0.obj->get(add[i]).toNumber();
			}
		}
		return ASValue();
	}

	if (name.equalsIgnoreCase("hasOwnProperty"))
		return ASValue::boolean(o->has(a0.toString()));
	if (name.equalsIgnoreCase("toString"))
		return ASValue::string(target.toString());
	if (name.equalsIgnoreCase("getTime") && o->has("__time"))
		return o->get("__time");

	return ASValue();
}

// ---------------------------------------------------------------- the interpreter

ASValue SWFPlayer::run(uint32 offset, uint32 length, Context &ctx) {
	if (offset > _movie->_data.size() || length > _movie->_data.size() - offset)
		return ASValue();
	const byte *code = _movie->_data.data() + offset;

	Common::Array<ASValue> stack;
	auto pop = [&]() {
		if (stack.empty())
			return ASValue();
		ASValue v = stack.back();
		stack.pop_back();
		return v;
	};
	auto popArgs = [&](Common::Array<ASValue> &args) {
		uint n = (uint)MAX(0.0, pop().toNumber());
		for (uint i = 0; i < n && i < 256; i++)
			args.push_back(pop());
	};
	auto looseEquals = [&](const ASValue &a, const ASValue &b) {
		bool aNone = a.type == ASValue::kUndefined || a.type == ASValue::kNull;
		bool bNone = b.type == ASValue::kUndefined || b.type == ASValue::kNull;
		if (aNone || bNone)
			return aNone && bNone;
		if (a.type == ASValue::kObject || b.type == ASValue::kObject) {
			if (a.type == b.type)
				return a.obj == b.obj;
			return a.toString() == b.toString();
		}
		if (a.type == ASValue::kString && b.type == ASValue::kString)
			return a.str == b.str;
		return a.toNumber() == b.toNumber();
	};
	auto currentTarget = [&]() {
		return ctx.thisObj && ctx.thisObj->kind == ASObject::kClip ? ctx.thisObj->path : Common::String();
	};

	uint32 pc = 0;
	while (pc < length) {
		if (--_budget <= 0) {
			_host->trace("script runs too long, cut off");
			return ASValue();
		}

		byte op = code[pc++];
		if (!op)
			break;

		uint32 size = 0;
		const byte *d = code + pc;
		if (op >= 0x80) {
			if (pc + 2 > length)
				break;
			size = READ_LE_UINT16(code + pc);
			pc += 2;
			d = code + pc;
			if (size > length - pc)
				break;
			pc += size;
		}

		switch (op) {
		case 0x04: {	// NextFrame
			Clip *c = clip(ctx.target);
			if (c)
				gotoClip(ctx.target, c->frame + 1, false);
			break;
		}
		case 0x05: {	// PreviousFrame
			Clip *c = clip(ctx.target);
			if (c)
				gotoClip(ctx.target, c->frame > 1 ? c->frame - 1 : 1, false);
			break;
		}
		case 0x06:		// Play
		case 0x07: {	// Stop
			Clip *c = clip(ctx.target);
			if (c)
				c->playing = op == 0x06;
			break;
		}
		case 0x08:		// ToggleQuality
		case 0x09:		// StopSounds
			break;
		case 0x0a: case 0x0b: case 0x0c: case 0x0d: {	// Add, Subtract, Multiply, Divide
			double b = pop().toNumber(), a = pop().toNumber();
			double r = op == 0x0a ? a + b : op == 0x0b ? a - b : op == 0x0c ? a * b : a / b;
			stack.push_back(ASValue::number(r));
			break;
		}
		case 0x0e: {	// Equals
			double b = pop().toNumber(), a = pop().toNumber();
			stack.push_back(ASValue::boolean(a == b));
			break;
		}
		case 0x0f: {	// Less
			double b = pop().toNumber(), a = pop().toNumber();
			stack.push_back(ASValue::boolean(a < b));
			break;
		}
		case 0x10: {	// And
			bool b = pop().toBool(version()), a = pop().toBool(version());
			stack.push_back(ASValue::boolean(a && b));
			break;
		}
		case 0x11: {	// Or
			bool b = pop().toBool(version()), a = pop().toBool(version());
			stack.push_back(ASValue::boolean(a || b));
			break;
		}
		case 0x12:		// Not
			stack.push_back(ASValue::boolean(!pop().toBool(version())));
			break;
		case 0x13: {	// StringEquals
			Common::String b = pop().toString(), a = pop().toString();
			stack.push_back(ASValue::boolean(a == b));
			break;
		}
		case 0x14:		// StringLength
		case 0x31:		// MBStringLength
			stack.push_back(ASValue::number(pop().toString().size()));
			break;
		case 0x15:		// StringExtract
		case 0x35: {	// MBStringExtract
			int count = (int)pop().toNumber(), index = (int)pop().toNumber();
			Common::String s = pop().toString();
			int start = CLIP(index - 1, 0, (int)s.size());
			int end = CLIP(start + MAX(count, 0), start, (int)s.size());
			stack.push_back(ASValue::string(s.substr(start, end - start)));
			break;
		}
		case 0x17:		// Pop
			pop();
			break;
		case 0x18:		// ToInteger
			stack.push_back(ASValue::number(toInt32(pop().toNumber())));
			break;
		case 0x1c: {	// GetVariable
			Common::String name = pop().toString();
			stack.push_back(getVar(name, ctx));
			break;
		}
		case 0x1d: {	// SetVariable
			ASValue v = pop();
			setVar(pop().toString(), v, ctx);
			break;
		}
		case 0x20: {	// SetTarget2
			ASValue t = pop();
			if (t.type == ASValue::kObject && t.obj->kind == ASObject::kClip)
				ctx.target = t.obj->path;
			else
				ctx.target = t.toString().empty() ? currentTarget() : resolveTarget(t.toString(), ctx.target);
			break;
		}
		case 0x21: {	// StringAdd
			Common::String b = pop().toString(), a = pop().toString();
			stack.push_back(ASValue::string(a + b));
			break;
		}
		case 0x22:		// GetProperty
		case 0x23: {	// SetProperty
			static const char *props[] = { "_x", "_y", "_xscale", "_yscale", "_currentframe", "_totalframes",
				"_alpha", "_visible", "_width", "_height", "_rotation", "_target", "_framesloaded", "_name",
				"_droptarget", "_url", "_highquality", "_focusrect", "_soundbuftime", "_quality", "_xmouse", "_ymouse" };
			ASValue value;
			if (op == 0x23)
				value = pop();
			int index = (int)pop().toNumber();
			ASValue t = pop();
			Common::String path = t.type == ASValue::kObject && t.obj->kind == ASObject::kClip ? t.obj->path
					: (t.toString().empty() ? ctx.target : resolveTarget(t.toString(), ctx.target));
			if (index >= 16384)
				index -= 16384;
			bool known = clip(path) && index >= 0 && index < ARRAYSIZE(props);
			if (op == 0x22)
				stack.push_back(known ? getClipProperty(path, props[index]) : ASValue());
			else if (known)
				setClipProperty(path, props[index], value);
			break;
		}
		case 0x24: {	// CloneSprite
			int depth = (int)pop().toNumber();
			Common::String name = pop().toString();
			ASValue source = pop();
			Common::String path = source.type == ASValue::kObject && source.obj->kind == ASObject::kClip ? source.obj->path
					: resolveTarget(source.toString(), ctx.target);
			ASObjectPtr o = clipObject(path);
			if (o && !path.empty()) {
				Common::Array<ASValue> args;
				args.push_back(ASValue::string(name));
				args.push_back(ASValue::number(depth - 16384));
				callClipMethod(o, "duplicateMovieClip", ctx, args);
			}
			break;
		}
		case 0x25: {	// RemoveSprite
			ASValue t = pop();
			removeClip(t.type == ASValue::kObject && t.obj->kind == ASObject::kClip ? t.obj->path : resolveTarget(t.toString(), ctx.target));
			break;
		}
		case 0x26:		// Trace
			_host->trace(pop().toString());
			break;
		case 0x27:		// StartDrag
			pop();
			if (pop().toBool(version())) {
				pop();
				pop();
				pop();
				pop();
			}
			pop();
			break;
		case 0x28:		// EndDrag
			break;
		case 0x29: {	// StringLess
			Common::String b = pop().toString(), a = pop().toString();
			stack.push_back(ASValue::boolean(a < b));
			break;
		}
		case 0x30:		// RandomNumber
			stack.push_back(ASValue::number(_host->randomNumber((uint)MAX(1.0, pop().toNumber()))));
			break;
		case 0x32:		// CharToAscii
		case 0x36: {	// MBCharToAscii
			Common::String s = pop().toString();
			stack.push_back(ASValue::number(s.empty() ? 0 : (byte)s[0]));
			break;
		}
		case 0x33:		// AsciiToChar
		case 0x37:		// MBAsciiToChar
			stack.push_back(ASValue::string(Common::String((char)(int)pop().toNumber())));
			break;
		case 0x34:		// GetTime
			stack.push_back(ASValue::number(_host->getMillis() - _startTime));
			break;
		case 0x3a: {	// Delete
			Common::String name = pop().toString();
			ASValue o = pop();
			if (o.type == ASValue::kObject)
				o.obj->remove(name);
			stack.push_back(ASValue::boolean(true));
			break;
		}
		case 0x3b: {	// Delete2
			Common::String name = pop().toString();
			if (ctx.locals && ctx.locals->has(name))
				ctx.locals->remove(name);
			else if (clipObject(ctx.target))
				clipObject(ctx.target)->remove(name);
			stack.push_back(ASValue::boolean(true));
			break;
		}
		case 0x3c: {	// DefineLocal
			ASValue v = pop();
			Common::String name = pop().toString();
			if (ctx.locals)
				ctx.locals->set(name, v);
			else
				setVar(name, v, ctx);
			break;
		}
		case 0x41: {	// DefineLocal2
			Common::String name = pop().toString();
			if (ctx.locals && !ctx.locals->has(name))
				ctx.locals->set(name, ASValue());
			break;
		}
		case 0x3d: {	// CallFunction
			Common::String name = pop().toString();
			Common::Array<ASValue> args;
			popArgs(args);
			stack.push_back(callFunction(name, ctx, args));
			break;
		}
		case 0x3e:		// Return
			return pop();
		case 0x3f: {	// Modulo
			double b = pop().toNumber(), a = pop().toNumber();
			stack.push_back(ASValue::number(fmod(a, b)));
			break;
		}
		case 0x40:		// NewObject
		case 0x53: {	// NewMethod
			ASValue ctor;
			Common::String name;
			if (op == 0x40) {
				name = pop().toString();
				ctor = getVar(name, ctx);
			} else {
				ASValue nameValue = pop();
				ASValue owner = pop();
				name = nameValue.type == ASValue::kUndefined ? Common::String() : nameValue.toString();
				ctor = name.empty() ? owner : getMember(owner, name);
			}
			Common::Array<ASValue> args;
			popArgs(args);
			if (ctor.type == ASValue::kObject && ctor.obj->kind == ASObject::kFunction) {
				ASObjectPtr o = newObject(ASObject::kPlain, nullptr);
				o->proto = getMember(ctor, "prototype").obj;
				o->set("__constructor__", ctor);
				ASValue r = call(ctor.obj, o, args);
				stack.push_back(r.type == ASValue::kObject ? r : ASValue::object(o));
			} else {
				if (ctor.type == ASValue::kObject && ctor.obj->kind == ASObject::kNative)
					name = ctor.obj->native;
				stack.push_back(construct(name, args));
			}
			break;
		}
		case 0x42: {	// InitArray
			Common::Array<ASValue> values;
			popArgs(values);
			stack.push_back(ASValue::object(newArray(values)));
			break;
		}
		case 0x43: {	// InitObject
			uint n = (uint)MAX(0.0, pop().toNumber());
			ASObjectPtr o = newObject(ASObject::kPlain, "Object");
			for (uint i = 0; i < n && i < 1024; i++) {
				ASValue v = pop();
				o->set(pop().toString(), v);
			}
			stack.push_back(ASValue::object(o));
			break;
		}
		case 0x44: {	// TypeOf
			ASValue v = pop();
			const char *t = "undefined";
			switch (v.type) {
			case ASValue::kNull: t = "null"; break;
			case ASValue::kBool: t = "boolean"; break;
			case ASValue::kNumber: t = "number"; break;
			case ASValue::kString: t = "string"; break;
			case ASValue::kObject:
				t = v.obj->kind == ASObject::kClip ? "movieclip" : (v.isFunction() ? "function" : "object");
				break;
			default: break;
			}
			stack.push_back(ASValue::string(t));
			break;
		}
		case 0x45: {	// TargetPath
			ASValue v = pop();
			stack.push_back(v.type == ASValue::kObject && v.obj->kind == ASObject::kClip ? ASValue::string(v.toString()) : ASValue());
			break;
		}
		case 0x46:		// Enumerate
		case 0x55: {	// Enumerate2
			ASValue v = pop();
			if (op == 0x46)
				v = getVar(v.toString(), ctx);
			stack.push_back(ASValue::null());
			if (v.type == ASValue::kObject) {
				Common::Array<Common::String> keys = v.obj->keys;
				for (uint i = 0; i < keys.size(); i++)
					if (!keys[i].hasPrefix("__") && !(v.obj->kind == ASObject::kArray && keys[i].equalsIgnoreCase("length")))
						stack.push_back(ASValue::string(keys[i]));
			}
			break;
		}
		case 0x47: {	// Add2
			ASValue b = pop(), a = pop();
			if (a.type == ASValue::kString || b.type == ASValue::kString)
				stack.push_back(ASValue::string(a.toString() + b.toString()));
			else
				stack.push_back(ASValue::number(a.toNumber() + b.toNumber()));
			break;
		}
		case 0x48:		// Less2
		case 0x67: {	// Greater
			ASValue b = pop(), a = pop();
			if (op == 0x67)
				SWAP(a, b);
			if (a.type == ASValue::kString && b.type == ASValue::kString)
				stack.push_back(ASValue::boolean(a.str < b.str));
			else
				stack.push_back(ASValue::boolean(a.toNumber() < b.toNumber()));
			break;
		}
		case 0x49: {	// Equals2
			ASValue b = pop(), a = pop();
			stack.push_back(ASValue::boolean(looseEquals(a, b)));
			break;
		}
		case 0x66: {	// StrictEquals
			ASValue b = pop(), a = pop();
			stack.push_back(ASValue::boolean(a.type == b.type && looseEquals(a, b)));
			break;
		}
		case 0x68: {	// StringGreater
			Common::String b = pop().toString(), a = pop().toString();
			stack.push_back(ASValue::boolean(a > b));
			break;
		}
		case 0x4a:		// ToNumber
			stack.push_back(ASValue::number(pop().toNumber()));
			break;
		case 0x4b:		// ToString
			stack.push_back(ASValue::string(pop().toString()));
			break;
		case 0x4c: {	// PushDuplicate
			ASValue v = pop();
			stack.push_back(v);
			stack.push_back(v);
			break;
		}
		case 0x4d: {	// StackSwap
			ASValue b = pop(), a = pop();
			stack.push_back(b);
			stack.push_back(a);
			break;
		}
		case 0x4e: {	// GetMember
			Common::String name = pop().toString();
			stack.push_back(getMember(pop(), name));
			break;
		}
		case 0x4f: {	// SetMember
			ASValue v = pop();
			Common::String name = pop().toString();
			setMember(pop(), name, v);
			break;
		}
		case 0x50:		// Increment
			stack.push_back(ASValue::number(pop().toNumber() + 1));
			break;
		case 0x51:		// Decrement
			stack.push_back(ASValue::number(pop().toNumber() - 1));
			break;
		case 0x52: {	// CallMethod
			ASValue nameValue = pop();
			ASValue target = pop();
			Common::Array<ASValue> args;
			popArgs(args);
			Common::String name = nameValue.type == ASValue::kUndefined ? Common::String() : nameValue.toString();
			stack.push_back(callMethod(target, name, ctx, args));
			if (wallQuirk && name.hasSuffixIgnoreCase("floorCollision"))
				liftOutOfWall(name, args);
			break;
		}
		case 0x54: {	// InstanceOf
			ASValue ctor = pop();
			ASValue v = pop();
			bool result = false;
			if (v.type == ASValue::kObject && ctor.type == ASValue::kObject) {
				ASObjectPtr proto = getMember(ctor, "prototype").obj;
				ASObjectPtr o = v.obj->proto;
				for (int depth = 0; o && depth < 32 && !result; depth++, o = o->proto)
					result = o == proto;
			}
			stack.push_back(ASValue::boolean(result));
			break;
		}
		case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: {	// the bit operations
			int32 b = toInt32(pop().toNumber()), a = toInt32(pop().toNumber());
			double r;
			switch (op) {
			case 0x60: r = a & b; break;
			case 0x61: r = a | b; break;
			case 0x62: r = a ^ b; break;
			case 0x63: r = (int32)((uint32)a << (b & 31)); break;
			case 0x64: r = a >> (b & 31); break;
			default: r = (uint32)a >> (b & 31); break;
			}
			stack.push_back(ASValue::number(r));
			break;
		}
		case 0x69:		// Extends
		case 0x2b:		// CastOp
		case 0x2c: {	// ImplementsOp
			ASValue a = pop(), b = pop();
			if (op == 0x69 && b.type == ASValue::kObject && a.type == ASValue::kObject) {
				ASObjectPtr proto = newObject(ASObject::kPlain, nullptr);
				proto->proto = getMember(a, "prototype").obj;
				proto->set("constructor", b);
				b.obj->set("prototype", ASValue::object(proto));
			} else if (op == 0x2b) {
				stack.push_back(a);
			}
			break;
		}
		case 0x81:		// GotoFrame
			if (size >= 2)
				gotoClip(ctx.target, READ_LE_UINT16(d) + 1, false);
			break;
		case 0x83: {	// GetURL
			Common::String url, target;
			uint32 i = 0;
			for (; i < size && d[i]; i++)
				url += (char)d[i];
			for (i++; i < size && d[i]; i++)
				target += (char)d[i];
			events.urls.push_back(url);
			events.targets.push_back(target);
			break;
		}
		case 0x87:		// StoreRegister
			if (size >= 1 && d[0] < ctx.registers.size())
				ctx.registers[d[0]] = stack.empty() ? ASValue() : stack.back();
			break;
		case 0x88: {	// ConstantPool
			ctx.constants.clear();
			uint count = size >= 2 ? READ_LE_UINT16(d) : 0;
			uint32 i = 2;
			for (uint c = 0; c < count && i < size; c++) {
				Common::String s;
				while (i < size && d[i])
					s += (char)d[i++];
				i++;
				ctx.constants.push_back(s);
			}
			break;
		}
		case 0x8a:		// WaitForFrame: everything is loaded
			break;
		case 0x8d:		// WaitForFrame2
			pop();
			break;
		case 0x8b: {	// SetTarget
			Common::String t;
			for (uint32 i = 0; i < size && d[i]; i++)
				t += (char)d[i];
			ctx.target = t.empty() ? currentTarget() : resolveTarget(t, ctx.target);
			break;
		}
		case 0x8c: {	// GoToLabel
			Common::String label;
			for (uint32 i = 0; i < size && d[i]; i++)
				label += (char)d[i];
			uint frame = findLabel(ctx.target, label);
			if (frame)
				gotoClip(ctx.target, frame, false);
			break;
		}
		case 0x94: {	// With
			uint32 bodySize = size >= 2 ? READ_LE_UINT16(d) : 0;
			ASValue o = pop();
			bodySize = MIN(bodySize, length - pc);
			if (o.type == ASValue::kObject) {
				ctx.with.push_back(o.obj);
				Common::String target = ctx.target;
				if (o.obj->kind == ASObject::kClip)
					ctx.target = o.obj->path;
				ASValue result = run(offset + pc, bodySize, ctx);
				ctx.target = target;
				ctx.with.pop_back();
				(void)result;
			}
			pc += bodySize;
			break;
		}
		case 0x96: {	// Push
			uint32 i = 0;
			while (i < size) {
				byte type = d[i++];
				switch (type) {
				case 0: {
					Common::String s;
					while (i < size && d[i])
						s += (char)d[i++];
					i++;
					stack.push_back(ASValue::string(s));
					break;
				}
				case 1: {
					uint32 bits = READ_LE_UINT32(d + i);
					float f;
					memcpy(&f, &bits, 4);
					stack.push_back(ASValue::number(f));
					i += 4;
					break;
				}
				case 2:
					stack.push_back(ASValue::null());
					break;
				case 3:
					stack.push_back(ASValue());
					break;
				case 4:
					stack.push_back(d[i] < ctx.registers.size() ? ctx.registers[d[i]] : ASValue());
					i++;
					break;
				case 5:
					stack.push_back(ASValue::boolean(d[i++] != 0));
					break;
				case 6: {
					// The two halves are swapped
					uint64 bits = ((uint64)READ_LE_UINT32(d + i) << 32) | READ_LE_UINT32(d + i + 4);
					double v;
					memcpy(&v, &bits, 8);
					stack.push_back(ASValue::number(v));
					i += 8;
					break;
				}
				case 7:
					stack.push_back(ASValue::number((int32)READ_LE_UINT32(d + i)));
					i += 4;
					break;
				case 8:
				case 9: {
					uint index = type == 8 ? d[i] : READ_LE_UINT16(d + i);
					i += type == 8 ? 1 : 2;
					stack.push_back(index < ctx.constants.size() ? ASValue::string(ctx.constants[index]) : ASValue());
					break;
				}
				default:
					i = size;
					break;
				}
			}
			break;
		}
		case 0x99:		// Jump
		case 0x9d: {	// If
			int16 jump = size >= 2 ? (int16)READ_LE_UINT16(d) : 0;
			if (op == 0x99 || pop().toBool(version())) {
				int32 to = (int32)pc + jump;
				if (to < 0 || to > (int32)length)
					return ASValue();
				pc = to;
			}
			break;
		}
		case 0x9a: {	// GetURL2
			byte flags = size >= 1 ? d[0] : 0;
			Common::String target = pop().toString();
			Common::String url = pop().toString();
			if (flags & 0x80) {
				// loadVariables: into the clip named as target
				Common::String text;
				ASObjectPtr o = clipObject(target.empty() ? ctx.target : resolveTarget(target, ctx.target));
				if (o && readFile(url, text))
					parseVariables(o, text);
			} else if (!(flags & 0x40)) {
				events.urls.push_back(url);
				events.targets.push_back(target);
			}
			break;
		}
		case 0x9b:		// DefineFunction
		case 0x8e: {	// DefineFunction2
			ASObjectPtr fn = newObject(ASObject::kFunction, "Function");
			fn->function2 = op == 0x8e;
			fn->scope = ctx.target;
			fn->constants = ctx.constants;
			uint32 i = 0;
			Common::String name;
			while (i < size && d[i])
				name += (char)d[i++];
			i++;
			uint count = i + 2 <= size ? READ_LE_UINT16(d + i) : 0;
			i += 2;
			if (fn->function2) {
				fn->registerCount = i < size ? d[i] : 0;
				fn->flags2 = i + 3 <= size ? READ_LE_UINT16(d + i + 1) : 0;
				i += 3;
			}
			for (uint p = 0; p < count && i < size; p++) {
				if (fn->function2)
					fn->paramRegisters.push_back(d[i++]);
				Common::String param;
				while (i < size && d[i])
					param += (char)d[i++];
				i++;
				fn->params.push_back(param);
			}
			uint32 bodySize = i + 2 <= size ? READ_LE_UINT16(d + i) : 0;
			bodySize = MIN(bodySize, length - pc);
			fn->codeOffset = offset + pc;
			fn->codeLength = bodySize;
			pc += bodySize;

			if (name.empty())
				stack.push_back(ASValue::object(fn));
			else if (ctx.locals)
				ctx.locals->set(name, ASValue::object(fn));
			else
				setVar(name, ASValue::object(fn), ctx);
			break;
		}
		case 0x9e: {	// Call: runs the script of a frame
			Common::String frame = pop().toString();
			Common::String path = ctx.target;
			size_t colon = frame.findLastOf(':');
			if (colon != Common::String::npos) {
				path = resolveTarget(frame.substr(0, colon), ctx.target);
				frame = frame.substr(colon + 1);
			}
			bool ok;
			double n = parseNumber(frame, ok);
			uint f = ok ? (uint)n : findLabel(path, frame);
			const SWFMovie::Character *ch = character(path);
			if (f && _callDepth < kMaxCallDepth) {
				_callDepth++;
				runBlocks(path.empty() || !ch ? _movie->_actions : ch->actions, f, path);
				_callDepth--;
			}
			break;
		}
		case 0x9f: {	// GotoFrame2
			bool play = size >= 1 && (d[0] & 1);
			uint bias = size >= 3 && (d[0] & 2) ? READ_LE_UINT16(d + 1) : 0;
			ASValue frame = pop();
			Common::String path = ctx.target;
			if (frame.type == ASValue::kString) {
				size_t colon = frame.str.findLastOf(':');
				if (colon != Common::String::npos) {
					path = resolveTarget(frame.str.substr(0, colon), ctx.target);
					frame = ASValue::string(frame.str.substr(colon + 1));
				}
			} else if (bias) {
				frame = ASValue::number(frame.toNumber() + bias);
			}
			gotoTarget(path, frame, play);
			break;
		}
		default:
			_host->trace(Common::String::format("unsupported action 0x%02x, script given up", op));
			return ASValue();
		}
	}

	return ASValue();
}

} // End of namespace Director
