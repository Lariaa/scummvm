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

#ifndef DIRECTOR_LINGO_XTRAS_CAST_SWFPLAYER_H
#define DIRECTOR_LINGO_XTRAS_CAST_SWFPLAYER_H

#include "common/hash-str.h"
#include "common/hashmap.h"
#include "common/ptr.h"

#include "director/lingo/xtras-cast/swf.h"

namespace Director {

struct ASObject;
typedef Common::SharedPtr<ASObject> ASObjectPtr;

// A value of ActionScript 1
struct ASValue {
	enum Type { kUndefined, kNull, kBool, kNumber, kString, kObject };

	Type type = kUndefined;
	double num = 0;
	Common::String str;
	ASObjectPtr obj;

	static ASValue null();
	static ASValue boolean(bool b);
	static ASValue number(double n);
	static ASValue string(const Common::String &s);
	static ASValue object(const ASObjectPtr &o);

	bool isFunction() const;
	bool toBool(int version) const;
	double toNumber() const;
	Common::String toString() const;
};

struct ASObject {
	enum Kind { kPlain, kArray, kFunction, kClip, kXML, kMath, kNative, kSound, kColor, kLoadVars };

	Kind kind = kPlain;
	Common::Array<Common::String> keys;		// in the order they were set
	Common::HashMap<Common::String, ASValue, Common::IgnoreCase_Hash, Common::IgnoreCase_EqualTo> props;
	ASObjectPtr proto;						// __proto__

	// A function: its code in the movie's data, its parameters and the
	// timeline it was defined on
	uint32 codeOffset = 0, codeLength = 0;
	Common::Array<Common::String> params;
	Common::Array<byte> paramRegisters;		// DefineFunction2
	bool function2 = false;
	byte registerCount = 4;
	uint16 flags2 = 0;
	Common::Array<Common::String> constants;
	Common::String scope;

	// A movie clip, or the clip a Sound or Color object works on
	Common::String path;
	// A built-in function or class
	Common::String native;
	// A Sound object: the sound it was given
	uint16 sound = 0;

	ASValue get(const Common::String &name) const;
	void set(const Common::String &name, const ASValue &value);
	bool has(const Common::String &name) const { return props.contains(name); }
	void remove(const Common::String &name);
};

// Plays a SWFMovie: the playheads of the main timeline and of every movie
// clip, the variables, and the ActionScript of frames, buttons and clips. One
// per sprite showing the movie.
class SWFPlayer : public SWFClipFrames {
public:
	SWFPlayer(SWFMovie *movie, SWFCodecs *host);

	// Enter the first frame
	void start();
	// Play one frame: every timeline that plays moves on and runs its script
	void step();

	uint getFrame() const;
	bool isPlaying() const;
	void setPlaying(bool playing);
	// Move the main timeline, leaving it playing or not as it was
	void gotoFrame(uint frame);

	// The mouse, at a point given as fractions of the picture
	void click(float u, float v, bool release);
	void mouseMove(float u, float v);
	// A key, by its Flash (Windows virtual key) code
	void key(int code, int ascii, bool down);

	// Variables, as Lingo's getVariable() sees them
	Common::String getVariable(const Common::String &name);
	void setVariable(const Common::String &name, const Common::String &value);
	// Lingo's getFlashProperty() and setFlashProperty(): a property of a clip,
	// named the way Director names them (#posX, #rotation ...)
	ASValue getFlashProperty(const Common::String &target, const Common::String &property);
	void setFlashProperty(const Common::String &target, const Common::String &property, const ASValue &value);

	uint clipFrame(const Common::String &path) const override;
	bool clipOverride(const Common::String &path, SWFMatrix &matrix, SWFColorTransform &cxform, bool &visible) const override;
	void extraChildren(const Common::String &path, Common::Array<SWFPlacement> &list) const override;
	bool fieldText(const Common::String &path, const Common::String &variable, Common::String &text) const override;

	uint32 getSignature();
	void render(int w, int h, SWFImage &out);

	// What frames and buttons asked for outside the picture
	SWFEvents events;
	// Set when the main timeline enters the frame its sound stream starts in
	bool streamStarted = false;
	// Bring the player's ship or car back when a wall has let it through
	bool wallQuirk = false;

private:
	struct Clip {
		uint16 id = 0;
		uint frame = 1;
		bool playing = true;
		bool seen = false;
		ASObjectPtr vars;
		Common::String name;
		SWFMatrix base;				// where the timeline puts it
		SWFColorTransform baseCxform;
		uint32 clipActions = 0, clipActionsLength = 0;
		// What scripts set; from then on the timeline no longer moves it
		bool custom = false;
		float x = 0, y = 0, xscale = 100, yscale = 100, rotation = 0;
		bool visible = true;
		bool customCxform = false;
		SWFColorTransform cxform;
	};

	enum ClipEvent {
		kEventLoad = 0x01, kEventEnterFrame = 0x02, kEventUnload = 0x04, kEventMouseMove = 0x08,
		kEventMouseDown = 0x10, kEventMouseUp = 0x20, kEventKeyDown = 0x40, kEventKeyUp = 0x80
	};

	struct Pending {
		Common::String path;
		uint frame;			// a frame to run the script of, or 0
		uint event;			// a clip event to send, or 0
	};

	struct Timer {
		int id;
		uint32 interval, due;
		ASValue function;
		ASObjectPtr object;
		Common::String method;
		Common::Array<ASValue> args;
	};

	// Where a piece of code runs
	struct Context {
		Common::String target;		// the timeline it acts on
		ASObjectPtr thisObj;
		ASObjectPtr locals;			// of a function call
		Common::Array<ASObjectPtr> with;
		Common::Array<ASValue> registers;
		Common::Array<Common::String> constants;
	};

	SWFMovie *_movie;
	SWFCodecs *_host;
	Common::HashMap<Common::String, Clip> _clips;	// "" is the main timeline
	Common::Array<Common::String> _order;			// the clips as the display lists hold them
	Common::HashMap<Common::String, Common::Array<SWFPlacement> > _dynamic;	// by the path they were added to
	uint _dynamicSerial = 0;
	Common::Array<Pending> _queue;
	Common::Array<Timer> _timers;
	int _nextTimer = 1;
	Common::Array<ASObjectPtr> _loaded;				// loaded objects waiting to hear onLoad
	Common::Array<ASObjectPtr> _keyListeners, _mouseListeners;
	ASObjectPtr _global, _math, _keyObject, _mouseObject, _stage;
	Common::HashMap<Common::String, ASObjectPtr, Common::IgnoreCase_Hash, Common::IgnoreCase_EqualTo> _natives;
	int _budget = 0;		// instructions left before the script is given up
	int _callDepth = 0;
	uint32 _startTime = 0;
	int _pressed = -1;
	Common::String _pressedPath, _pressedClip;
	float _mouseX = 0, _mouseY = 0;		// twips on the stage
	bool _keys[256];
	int _lastKey = 0, _lastAscii = 0;

	// Timelines
	const SWFMovie::Character *character(const Common::String &path) const;
	uint frameCount(const Common::String &path) const;
	uint findLabel(const Common::String &path, const Common::String &label) const;
	void displayList(const Common::String &path, Common::Array<SWFPlacement> &list) const;
	Clip *clip(const Common::String &path);
	const Clip *clip(const Common::String &path) const;
	void gotoClip(const Common::String &path, uint frame, bool play);
	void sync(const Common::String &path, bool advance, int depth);
	void settle(bool advance);
	void runQueue();
	void runBlocks(const Common::Array<SWFMovie::ActionBlock> &blocks, uint frame, const Common::String &path);
	void beginInput();
	void endInput();

	// Events
	void runClipEvent(const Common::String &path, uint mask);
	void broadcast(uint mask, const char *handler, const Common::Array<ASObjectPtr> &listeners);
	bool callHandler(const ASObjectPtr &obj, const Common::String &name, const Common::Array<ASValue> &args);
	void runTimers();

	// Geometry
	bool placementOf(const Common::String &path, SWFPlacement &pl) const;
	SWFMatrix globalMatrix(const Common::String &path) const;
	bool clipBounds(const Common::String &path, const SWFMatrix &matrix, float box[4]) const;
	bool hitPoint(const Common::String &path, float x, float y, bool shape) const;
	ASValue getClipProperty(const Common::String &path, const Common::String &name);
	bool setClipProperty(const Common::String &path, const Common::String &name, const ASValue &value);
	void makeCustom(Clip &c);

	// Clips made by scripts
	ASObjectPtr addClip(const Common::String &parent, uint16 id, const Common::String &name, int depth,
			const SWFMatrix &matrix, const ASValue &init);
	void removeClip(const Common::String &path);

	// Loading
	bool readFile(const Common::String &name, Common::String &text);
	void parseXML(const ASObjectPtr &doc, const Common::String &text);
	void parseVariables(const ASObjectPtr &obj, const Common::String &text);

	// The interpreter
	ASValue run(uint32 offset, uint32 length, Context &ctx);
	ASValue call(const ASObjectPtr &fn, const ASObjectPtr &thisObj, const Common::Array<ASValue> &args);
	ASValue callFunction(const Common::String &name, Context &ctx, const Common::Array<ASValue> &args);
	ASValue callMethod(const ASValue &target, const Common::String &name, Context &ctx, const Common::Array<ASValue> &args);
	void liftOutOfWall(const Common::String &collision, const Common::Array<ASValue> &args);
	ASValue callClipMethod(const ASObjectPtr &o, const Common::String &name, Context &ctx, const Common::Array<ASValue> &args);
	ASValue construct(const Common::String &name, const Common::Array<ASValue> &args);
	ASValue getVar(const Common::String &name, Context &ctx);
	void setVar(const Common::String &name, const ASValue &value, Context &ctx);
	ASValue getMember(const ASValue &obj, const Common::String &name);
	void setMember(const ASValue &obj, const Common::String &name, const ASValue &value);
	ASValue lookup(const ASObjectPtr &obj, const Common::String &name) const;
	ASObjectPtr native(const Common::String &name);
	ASObjectPtr newObject(ASObject::Kind kind, const char *cls);
	ASObjectPtr newArray(const Common::Array<ASValue> &values);
	ASObjectPtr clipObject(const Common::String &path);
	ASObjectPtr childClip(const Common::String &path, const Common::String &name);
	Common::String resolveTarget(const Common::String &target, const Common::String &from);
	void gotoTarget(const Common::String &path, const ASValue &frame, bool play);
	Context topContext(const Common::String &path);
	int version() const;
};

} // End of namespace Director

#endif
