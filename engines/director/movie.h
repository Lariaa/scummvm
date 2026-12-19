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

#ifndef DIRECTOR_MOVIE_H
#define DIRECTOR_MOVIE_H

#define DEFAULT_CAST_LIB 1
#define SHARED_CAST_LIB -1337

namespace Common {
struct Event;
class ReadStreamEndian;
class SeekableReadStreamEndian;
class MemoryWriteStream;
}

namespace Director {

class Archive;
class Cast;
struct CastMemberInfo;
class CastMember;
class DirectorEngine;
class Lingo;
struct LingoArchive;
struct LingoEvent;
class ScriptContext;
class Window;
struct Symbol;

struct InfoEntry {
	uint32 len;
	byte *data;

	InfoEntry() { len = 0; data = nullptr; }

	// An empty entry carries no buffer at all, and memcpy() must not be handed a
	// null source even for a zero length -- saving a movie trips that.
	InfoEntry(const InfoEntry &old) {
		len = old.len;
		data = (byte *)malloc(len);
		if (old.data)
			memcpy(data, old.data, len);
	}

	~InfoEntry() {
		free(data);
		data = nullptr;
	}

	InfoEntry &operator=(const InfoEntry &old) {
		free(data);
		len = old.len;
		data = (byte *)malloc(len);
		if (old.data)
			memcpy(data, old.data, len);
		return *this;
	}

	Common::String readString(bool pascal = true);
	void writeString(Common::String string, bool pascal = true);
};

struct InfoEntries {
	uint32 unk1;
	uint32 unk2;
	uint32 flags;
	uint32 scriptId;
	Common::Array<InfoEntry> strings;

	InfoEntries() : unk1(0), unk2(0), flags(0), scriptId(0) {}
};

class Movie {
public:
	Movie(Window *window);
	~Movie();

	static Common::Rect readRect(Common::ReadStreamEndian &stream);
	static InfoEntries loadInfoEntries(Common::SeekableReadStreamEndian &stream, uint16 version);
	static void saveInfoEntries(Common::SeekableWriteStream *writeStream, InfoEntries info);

	static void writeRect(Common::WriteStream *writeStream, Common::Rect rect);

	void loadCastLibMapping(Common::SeekableReadStreamEndian &stream);
	bool loadArchive();
	void setArchive(Common::SharedPtr<Archive> archive);
	Common::SharedPtr<Archive> getArchive() const { return _movieArchive; };
	Common::String getMacName() const { return _macName; }
	Window *getWindow() const { return _window; }
	DirectorEngine *getVM() const { return _vm; }
	Cast *getCast() const { return _casts.getValOrDefault(DEFAULT_CAST_LIB, nullptr); }
	Cast *getCast(CastMemberID memberID);
	Cast *getCastByLibResourceID(uint32 libresourceID);
	Cast *getSharedCast() const { return _sharedCast; }
	const Common::HashMap<int, Cast *> *getCasts() const { return &_casts; }
	Score *getScore() const { return _score; }

	void clearSharedCast();
	void loadSharedCastsFrom(Common::Path &filename);
	Common::SharedPtr<Archive> loadExternalCastFrom(Common::Path &filename);
	bool loadCastLibFrom(uint16 libId, Common::Path &filename);

	CastMember *getCastMember(CastMemberID memberID);
	CastMember *createOrReplaceCastMember(CastMemberID memberID, CastMember *cast);
	bool eraseCastMember(CastMemberID memberID);
	bool duplicateCastMember(CastMemberID source, CastMemberID target);
	CastMemberID getCastMemberIDByMember(int memberID);
	int getCastLibIDByName(const Common::String &name);
	void setCastLibName(const Common::String &name, int castLib);
	CastMemberID getCastMemberIDByName(const Common::String &name);
	CastMemberID getCastMemberIDByNameAndType(const Common::String &name, int castLib, CastType type);
	CastMemberInfo *getCastMemberInfo(CastMemberID memberID);
	bool isValidCastMember(CastMemberID memberID, CastType type);
	const Stxt *getStxt(CastMemberID memberID);
	int getMaxCastID();


	LingoArchive *getMainLingoArch();
	LingoArchive *getSharedLingoArch();
	ScriptContext *getScriptContext(ScriptType type, CastMemberID id);
	Symbol getHandler(const Common::String &name, uint16 castLibHint = 0);

	// lingo/lingo-events.cpp
	bool processSysEvent(Common::Event &event);
	void broadcastEvent(LEvent event);

	// lingo/lingo-events.cpp
	void setPrimaryEventHandler(LEvent event, const Common::String &code);
	void resolveScriptEvent(LingoEvent &event);
	void processEvent(LEvent event, int targetId = 0);
	void queueInputEvent(LEvent event, int targetId = 0, Common::Point pos = Common::Point(-1, -1));
	bool processInputEvent(LEvent event, int targetId = 0, Common::Point pos = Common::Point(-1, -1));
	void processInputEventQueue();

	Common::String formatMovieInfo();

private:
	void loadFileInfo(Common::SeekableReadStreamEndian &stream);

	// Which sprite a mouse message belongs to: a click skips the sprites that
	// only roll over, every other mouse message does not.
	uint16 spriteUnderMouse(LEvent event, Common::Point pos);
	void queueEvent(Common::Queue<LingoEvent> &queue, LEvent event, int targetId = 0, Common::Point pos = Common::Point(-1, -1));
	void queueSpriteEvent(Common::Queue<LingoEvent> &queue, LEvent event, int eventId, int spriteId);

public:
	Common::SharedPtr<Archive> _movieArchive;
	uint16 _version;
	Common::Platform _platform;
	Common::Rect _movieRect;
	uint16 _lastClickedSpriteId;
	uint16 _pressedSpriteId;
	uint16 _currentHoveredSpriteId;
	uint _currentSpriteNum;
	CastMemberID _currentMouseDownCastID;
	CastMemberID _currentMouseDownSpriteScriptID;
	bool _currentMouseDownSpriteImmediate;
	CastMemberID _currentKeyDownCastID;
	CastMemberID _currentKeyDownSpriteScriptID;
	bool _currentKeyDownSpriteImmediate;
	uint16 _currentEditableTextChannel;
	uint32 _lastEventTime;
	uint32 _lastRollTime;
	uint32 _lastClickTime;
	uint32 _lastClickTime2;
	Common::Point _lastClickPos;
	Common::Point _lastMousePos;
	uint32 _lastKeyTime;
	uint32 _lastTimerReset;
	// The stage colour a movie's config asks for, under the current palette
	static uint32 configStageColor(Cast *cast);
	uint32 _stageColor;
	Cast *_sharedCast;
	bool _allowOutdatedLingo;
	bool _remapPalettesWhenNeeded;
	Common::String _createdBy;
	Common::String _changedBy;
	Common::String _origDirectory;
	CastMemberID _defaultPalette;

	bool _videoPlayback;

	int _nextEventId;
	Common::Queue<LingoEvent> _inputEventQueue;

	// D8+ timeout objects, what `the timeOutList` answers. Kept per movie so a
	// timer cannot fire into a movie that no longer holds its handler; the
	// manual does not say either way, and this is the safer reading.
	Common::Array<Datum> _timeOutList;
	// Called once per frame; fires whichever timers are due.
	void tickTimeouts();
	bool _inTimeoutTick = false;

	int _selStart;
	int _selEnd;

	int _checkBoxType;
	int _checkBoxAccess;

	uint16 _currentHiliteChannelId;
	uint16 _lastEnteredChannelId;
	void updateEnteredChannel(uint16 spriteId);

	int _lastTimeOut;
	int _timeOutLength;
	bool _timeOutKeyDown;
	bool _timeOutMouse;
	bool _timeOutPlay;

	bool _isBeepOn;
	Common::HashMap<LEvent, int> _lastEventId;

	Common::String _script;

	// A flag to disable the event processing in the Movie
	// This flag will be set when the user's interaction (mouse and key events like mouseUp, keyUp)
	// shouldn't be recorded as movie event, which may cause undesirable change in the lingo script
	bool _inGuiMessageBox = false;

	// Set for a movie loaded inside a cast member. It shares the host's
	// window but never owns the stage, so loadArchive() must not resize
	// or recolour it.
	bool _isEmbedded = false;

	// For an embedded movie, the movie that hosts it. Its scripts share the
	// host's handler scope, so getHandler() falls back to the parent.
	Movie *_parentMovie = nullptr;

	// For an embedded movie, where its stage's corner sits in the host's
	// coordinates. Its own Lingo reckons from that corner, so the mouse has
	// to be shifted by it (Window::getMousePos()).
	Common::Point _embeddedOrigin;

private:
	Window *_window;
	DirectorEngine *_vm;
	Lingo *_lingo;
	Cast *_cast;
	Common::HashMap<int, Cast *> _casts;
	Common::HashMap<Common::String, int, Common::IgnoreCase_Hash, Common::IgnoreCase_EqualTo> _castNames;
	Score *_score;

	uint32 _flags;

	Common::String _macName;

	bool _mouseDownWasInButton;
	Channel *_currentDraggedChannel;
	Common::Point _draggingSpriteOffset;
};

} // End of namespace Director

#endif
