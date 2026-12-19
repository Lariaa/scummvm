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

#include "director/director.h"
#include "director/debugger.h"
#include "director/lingo/lingo.h"
#include "director/lingo/lingo-builtins.h"
#include "director/lingo/lingo-code.h"
#include "director/lingo/lingo-object.h"
#include "director/cast.h"
#include "director/castmember/castmember.h"
#include "director/channel.h"
#include "director/frame.h"
#include "director/movie.h"
#include "director/score.h"
#include "director/sprite.h"
#include "director/castmember/movie.h"
#include "director/types.h"
#include "director/window.h"

namespace Director {

struct EventHandlerType {
	LEvent handler;
	const char *name;
} static const eventHandlerDescs[] = {
	{ kEventPrepareMovie,		"prepareMovie" },		//					D6
	{ kEventStartMovie,			"startMovie" },			//		D3
	{ kEventStepMovie,			"stepMovie" },			//		D3
	{ kEventStopMovie,			"stopMovie" },			//		D3

	{ kEventBeginSprite,		"beginSprite" },		//					D6
	{ kEventEndSprite,			"endSprite" },			//					D6

	{ kEventEnterFrame,			"enterFrame" },			//			D4
	{ kEventPrepareFrame,		"prepareFrame" },		//					D6
	{ kEventIdle,				"idle" },				//		D3
	{ kEventStepFrame,			"stepFrame"},			//				D5
	{ kEventExitFrame,			"exitFrame" },			//			D4

	{ kEventActivateWindow,		"activateWindow" },		//				D5
	{ kEventDeactivateWindow,	"deactivateWindow" },	//				D5
	{ kEventMoveWindow,			"moveWindow" },			//				D5
	{ kEventResizeWindow,		"resizeWindow" },		//				D5
	{ kEventOpenWindow,			"openWindow" },			//				D5
	{ kEventCloseWindow,		"closeWindow" },		//				D5
	{ kEventZoomWindow,			"zoomWindow" },			//				D5

	{ kEventKeyUp,				"keyUp" },				//			D4
	{ kEventKeyDown,			"keyDown" },			// D2 w		D4 (as when from D2)
	{ kEventMouseUp,			"mouseUp" },			// D2 w	D3
	{ kEventMouseDown,			"mouseDown" },			// D2 w	D3
	{ kEventRightMouseDown,		"rightMouseDown" },		//				D5
	{ kEventRightMouseUp,		"rightMouseUp" },		//				D5
	{ kEventMouseEnter,			"mouseEnter" },			//					D6, present in D5
	{ kEventMouseLeave,			"mouseLeave" },			//					D6, present in D5
	{ kEventMouseUpOutSide,		"mouseUpOutSide" },		// 					D6
	{ kEventMouseWithin,		"mouseWithin" },		//					D6, present in D5

	{ kEventTimeout,			"timeout" },			// D2 as when
	{ kEventCuePassed,			"cuePassed" },			//					D6

	{ kEventStartUp,			"startUp" },

	{ kEventGetBehaviorDescription,	"getBehaviorDescription" }, //			D6
	{ kEventGetPropertyDescriptionList,	"getPropertyDescriptionList" }, //	D6
	{ kEventRunPropertyDialog,	"runPropertyDialog" },	 //					D6

	{ kEventGeneric,			"scummvm_generic" },

	{ kEventNone, nullptr }
};

void Lingo::initEventHandlerTypes() {
	for (const EventHandlerType *t = &eventHandlerDescs[0]; t->handler != kEventNone; ++t) {
		_eventHandlerTypeIds[t->name] = t->handler;
		_eventHandlerTypes[t->handler] = t->name;
	}
	_eventHandlerTypes[kEventNone] = 0;
}

ScriptType Lingo::event2script(LEvent ev) {
	if (_vm->getVersion() < 400) {
		switch (ev) {
		//case kEventStartMovie: // We are precompiling it now
		//	return kMovieScript;
		case kEventExitFrame:
			return kScoreScript;
		default:
			return kNoneScript;
		}
	}

	return kNoneScript;
}

void Movie::setPrimaryEventHandler(LEvent event, const Common::String &code) {
	debugC(3, kDebugLingoExec, "setting primary event handler (%s)", _lingo->_eventHandlerTypes[event]);
	LingoArchive *mainArchive = getMainLingoArch();
	mainArchive->primaryEventHandlers[event] = code;
	mainArchive->replaceCode(code, kEventScript, event);
}

// The first movie script in this cast that handles the event. scriptContexts
// is an unordered hash map, so take the lowest member ID to get the cast
// window order Director searches in. This runs for every idle event, so
// no sorting.
static bool firstMovieScriptFor(LingoArchive *archive, LEvent event, int32 &scriptId) {
	bool found = false;
	for (auto &it : archive->scriptContexts[kMovieScript]) {
		if ((!found || it._key < scriptId) && it._value->_eventHandlers.contains(event)) {
			scriptId = it._key;
			found = true;
		}
	}
	return found;
}

void Movie::resolveScriptEvent(LingoEvent &event) {
	// Resolve the script details of an event.
	// This must be done at execution time, as it relies on
	// e.g. the current frame, the current arrangement of sprites...
	uint16 spriteId = 0;
	if (event.mousePos != Common::Point(-1, -1)) {
		// Fetch the sprite underneath the mouse cursor.

		// D3 doesn't have both mouse up and down.
		// But we still want to know if the mouse is down for press effects.
		// Since we don't have mouse up and down before D3, then we use ActiveSprite
		if (g_director->getVersion() < 400)
			spriteId = _score->getActiveSpriteIDFromPos(event.mousePos);
		else
			spriteId = spriteUnderMouse(event.event, event.mousePos);

		debugC(3, kDebugEvents, "Movie::resolveScriptEvent(%s): id: %d sourceType: %s, handlerType: %s, pos: [%d, %d], spriteId: %d",
			leventType2str(event.event), event.eventId, scriptType2str(event.scriptType),
			eventHandlerSourceType2str(event.eventHandlerSourceType), event.mousePos.x, event.mousePos.y, spriteId);

		if (event.event == kEventMouseDown || event.event == kEventRightMouseDown) {
			_lastClickedSpriteId = spriteId; // the clickOn
		} else 	if (event.event == kEventMouseUp || event.event == kEventRightMouseUp) {
			// Do not override when clicked on Score
			if (spriteId)
				_lastClickedSpriteId = spriteId;
		}

	}
	// Very occasionally, we want to specify an event with a channel ID
	// rather than infer it from the position. Allow it to override.
	if (event.channelId == 0) {
		event.channelId = spriteId;
	}

	// mouseDown/mouseUp events will have one of each of the source types queued.
	// run these steps at the very beginning (i.e. before the first source type).
	if (event.eventHandlerSourceType == kPrimaryHandler) {
		if ((event.event == kEventMouseDown) || (event.event == kEventRightMouseDown)) {
			if (!event.channelId && _isBeepOn) {
				g_lingo->func_beep(1);
			}

			if (event.channelId > 0) {
				if (_score->_channels[event.channelId]->_sprite->shouldHilite()) {
					_currentHiliteChannelId = event.channelId;
					g_director->_wm->_hilitingWidget = true;
					g_director->getCurrentWindow()->setDirty(true);
					_score->_channels[_currentHiliteChannelId]->setDirty();
				}

				CastMember *cast = getCastMember(_score->_channels[event.channelId]->_sprite->_castId);
				if (cast && cast->_type == kCastButton)
					_mouseDownWasInButton = true;

				debugC(3, kDebugEvents, "Movie::processEvent(mouseDown): channel %d, member %s, moveable %d, constraint %d",
						event.channelId, _score->_channels[event.channelId]->_sprite->_castId.asString().c_str(),
						_score->_channels[event.channelId]->_sprite->_moveable,
						_score->_channels[event.channelId]->_constraint);

				if (_score->_channels[event.channelId]->_sprite->_moveable) {
					_draggingSpriteOffset = _score->_channels[event.channelId]->getPosition() - event.mousePos;
					_currentDraggedChannel = _score->_channels[event.channelId];
				}

				// In the case of clicking the mouse, it is possible for a mouseDown action to
				// change the cast member underneath. on mouseUp should always load the cast
				// script for the original cast member, not the new one.
				_currentMouseDownCastID = _score->_channels[event.channelId]->_sprite->_castId;
				_currentMouseDownSpriteScriptID = _score->_channels[event.channelId]->_sprite->_scriptId;
				_currentMouseDownSpriteImmediate = _score->_channels[event.channelId]->_sprite->_immediate;
			} else {
				_currentHiliteChannelId = 0;
				_mouseDownWasInButton = false;
				_draggingSpriteOffset = Common::Point(0, 0);
				_currentDraggedChannel = nullptr;
				_currentMouseDownCastID = CastMemberID();
				_currentMouseDownSpriteScriptID = CastMemberID();
				_currentMouseDownSpriteImmediate = false;
			}

		} else if ((event.event == kEventMouseUp) || (event.event == kEventRightMouseUp)) {
			if (_currentHiliteChannelId && _score->_channels[_currentHiliteChannelId]) {
				g_director->getCurrentWindow()->setDirty(true);
				_score->_channels[_currentHiliteChannelId]->setDirty();
			}
			g_director->_wm->_hilitingWidget = false;

			_currentDraggedChannel = nullptr;

			// If this is a button cast member, and the last mouse down event was in a button
			// (any button), flip this button's hilite flag.
			// Now you might think, "Wait, we don't flip this flag in the mouseDown event.
			// And why any button??? This doesn't make any sense."
			// No, it doesn't make sense, but it's what Director does.
			if (_mouseDownWasInButton && event.channelId) {
				CastMember *cast = getCastMember(_score->_channels[event.channelId]->_sprite->_castId);
				if (cast && cast->_type == kCastButton)
					cast->_hilite = !cast->_hilite;
			}
			_currentHiliteChannelId = 0;
			_mouseDownWasInButton = false;
			g_director->loadSlowdownCooloff();
		}
	}

	switch (event.eventHandlerSourceType) {
	case kPrimaryHandler:
		// Run the primary event handler.
		// Note that this isn't a "real" cast member ID, it's just the enum
		// of the type of event, so it can be crammed into the script context
		// index. kEventScript is a script type reserved for the primary event
		// handlers (e.g. the mouseDownScript, the mouseUpScript), so there will
		// be no collision with script cast members like ScoreScripts.
		{
			CastMemberID scriptId(event.event, DEFAULT_CAST_LIB);
			if (getScriptContext(kEventScript, scriptId)) {
				event.event = kEventGeneric;
				event.scriptType = kEventScript;
				event.scriptId = scriptId;
			}
		}
		break;
	/* When the mouseDown or mouseUp occurs over a sprite, the message
	 * goes first to the sprite script, then to the script of the cast
	 * member, to the frame script and finally to the movie scripts.
	 *
	 * When the mouseDown or mouseUp doesn't occur over a sprite, the
	 * message goes to the frame script and then to the movie script.
	 *
	 * When more than one movie script [...]
	 * [D4 docs] */
	case kSpriteHandler:
		{
			if (!event.channelId)
				return;

			CastMemberID scriptId;
			bool immediate = false;
			Common::String initializerParams;
			// Before D4, mouseUp goes to the mouseDown sprite; from D4 on it goes
			// to the sprite under the mouse at release (see T_EVNT21 in D4-unit).
			if (((event.event == kEventMouseUp) || (event.event == kEventRightMouseUp)) && _vm->getVersion() < 400) {
				scriptId = _currentMouseDownSpriteScriptID;
				immediate = _currentMouseDownSpriteImmediate;
			} else if (((event.event == kEventKeyDown) || (event.event == kEventKeyUp)) && _vm->getVersion() < 400) {
				scriptId = _currentKeyDownSpriteScriptID;
				immediate = _currentKeyDownSpriteImmediate;
			} else {
				// clickOn must reflect the release sprite so drop-target scripts
				// can identify the channel
				if ((event.event == kEventMouseUp || event.event == kEventRightMouseUp) && event.channelId)
					_lastClickedSpriteId = event.channelId;

				Frame *currentFrame = _score->_currentFrame;
				assert(currentFrame != nullptr);
				Sprite *sprite = _score->getSpriteById(event.channelId);
				if (!sprite)
					return;

				if (_vm->getVersion() >= 600) {
					if (event.behaviorIndex >= 0) {
						if (event.behaviorIndex >= (int)sprite->_behaviors.size()) {
							warning("Movie::resolveScriptEvent: invalid behavior index %d, ignoring", event.behaviorIndex);
						} else {
							scriptId = sprite->_behaviors[event.behaviorIndex].memberID;
							initializerParams = sprite->_behaviors[event.behaviorIndex].initializerParams;
						}
					} else {
						return;
					}
				} else {
					if (!sprite->_scriptId.member) {
						return;
					}

					scriptId = sprite->_scriptId;
				}

				immediate = sprite->_immediate;
			}

			if (_vm->getVersion() >= 600) {
				AbstractObject *scriptInstance = nullptr;
				if (event.behaviorIndex >= 0 && event.behaviorIndex < (int)_score->_channels[event.channelId]->_scriptInstanceList.size())
					scriptInstance = _score->_channels[event.channelId]->_scriptInstanceList[event.behaviorIndex].u.obj;
				else
					warning("resolveScriptEvent: behaviorIndex %d out of range", event.behaviorIndex);

				const char *evName = _lingo->_eventHandlerTypes[event.event];
				bool hasHandler = evName && scriptInstance && scriptInstance->getMethod(evName).type != VOIDSYM;

				// Only resolve this behavior if it actually defines a handler for the
				// event. Otherwise leave the event as kNoneScript so processEvents()
				// skips it without touching _passEvent. A handler-less behavior run
				// as a no-op would still consume the pass-through (passByDefault),
				// swallowing the subsequent movie/cast handlers and editable-text
				// widget input (e.g. a CurH cursor behavior on an editable name field
				// has no keyDown handler but, being the last behavior, swallowed every
				// keystroke). Mirrors the kCastHandler and kFrameHandler branches,
				// which both gate on handler existence.
				if (hasHandler) {
					event.scriptType = kScoreScript;
					event.scriptId = scriptId;
					event.scriptInstance = scriptInstance;
				}
				return;
			}

			// Sprite (score) script
			ScriptContext *script = getScriptContext(kScoreScript, scriptId);
			if (script) {
				if (script->_eventHandlers.contains(event.event)) {
					// D4-style event handler
					event.scriptType = kScoreScript;
					event.scriptId = scriptId;
				} else if (script->_eventHandlers.contains(kEventGeneric)) {
					// D3-style sprite script, not contained in a handler
					// If sprite is immediate, its script is run on mouseDown, otherwise on mouseUp
					if ((event.event == kEventMouseDown && immediate) || (event.event == kEventMouseUp && !immediate)) {
						event.event = kEventGeneric;
						event.scriptType = kScoreScript;
						event.scriptId = scriptId;
					}
					return; // FIXME: Do not execute the cast script if there is a D3-style sprite script
				}
			}
		}
		break;
	case kCastHandler:
		{
			// Cast script
			// A strange quirk; if we're in a mouseDown event, Director will test
			// at runtime to find out whatever is under the mouse and use that.
			// If we're in a mouseUp event, Director will use whatever was
			// discovered -at the very beginning- of the mouseDown event chain.
			// This means e.g. the cast member can be swapped out from underneath in
			// the mouseDown sprite script and the event passed down, which
			// will mean the old cast member cast script does not get a mouseDown
			// call, but it -does- get a mouseUp call.
			// A bit unhinged, but we have a test that proves Director does this,
			// so we have to do it too.
			//
			// mouseEnter and mouseLeave events should also defer to the value of channelId.
			CastMemberID targetCast = _currentMouseDownCastID;
			if ((event.event == kEventKeyUp) || (event.event == kEventKeyDown))
				targetCast = _currentKeyDownCastID;
			// The frame events are broadcast per sprite (see queueEvent()), so
			// they name their channel as well. So does mouseWithin, which
			// otherwise ran the script of the last member clicked.
			if ((event.event == kEventMouseDown) || (event.event == kEventRightMouseDown) ||
				(event.event == kEventMouseEnter) || (event.event == kEventMouseLeave) ||
				(event.event == kEventMouseWithin) ||
				(event.event == kEventEnterFrame) || (event.event == kEventExitFrame)) {
				if (!event.channelId)
					return;
				Sprite *sprite = _score->getSpriteById(event.channelId);
				if (!sprite)
					return;
				targetCast = sprite->_castId;
			}

			ScriptContext *script = getScriptContext(kCastScript, targetCast);
			if (script && script->_eventHandlers.contains(event.event)) {
				event.scriptType = kCastScript;
				event.scriptId = targetCast;
			}
		}
		break;
	case kFrameHandler:
		{
			/* [in D4] the enterFrame, exitFrame, idle and timeout messages
			 * are sent to a frame script and then a movie script.	If the
			 * current frame has no frame script when the event occurs, the
			 * message goes to movie scripts.
			 * [p.81 of D4 docs]
			 */

			if (_score->_currentFrame == nullptr)
				return;

			if (_vm->getVersion() >= 600) {
				if (_score->_scriptChannelScriptInstance.type == OBJECT &&
						_score->_scriptChannelScriptInstance.u.obj->getMethod(_lingo->_eventHandlerTypes[event.event]).type != VOIDSYM) {
					event.scriptType = kScoreScript;
					event.scriptId = CastMemberID(); // No ID for the script channel script
					event.scriptInstance = _score->_scriptChannelScriptInstance.u.obj;
				}
				return;
			}

			// Pre D6
			CastMemberID scriptId = _score->_currentFrame->_mainChannels.actionId;
			if (!scriptId.member)
				return;

			ScriptContext *script = getScriptContext(kScoreScript, scriptId);
			if (!script)
				return;

			if (script->_eventHandlers.contains(event.event)) {
				event.scriptType = kScoreScript;
				event.scriptId = scriptId;
				return;
			}

			// Scopeless statements (ie one lined lingo commands) are executed at exitFrame
			// A score script can have both scopeless and scoped lingo. (eg. porting from D3.1 to D4)
			// In the event of both being specified in the ScoreScript, the scopeless handler is ignored.

			if (event.event == kEventExitFrame && script->_eventHandlers.contains(kEventGeneric) &&
				!(script->_eventHandlers.contains(kEventExitFrame) || script->_eventHandlers.contains(kEventEnterFrame))) {
				event.event = kEventGeneric;
				event.scriptType = kScoreScript;
				event.scriptId = scriptId;
			}
		}
		break;
	case kMovieHandler:
		{
			/* If more than one movie script handles the same message, Lingo
			 * searches the movie scripts according to their order in the cast
			 * window [p.81 of D4 docs]
			 */

			// FIXME: shared cast movie scripts could come before main movie ones
			// Movie scripts are fixed, so it's fine to look them up in advance.

			// _casts is an unordered hash map as well: the lowest cast lib
			// with a match wins.
			bool found = false;
			int bestCastLib = 0;
			int32 bestScriptId = 0;
			for (auto &it : _casts) {
				if (found && it._key > bestCastLib)
					continue;
				int32 scriptId;
				if (firstMovieScriptFor(it._value->_lingoArchive, event.event, scriptId)) {
					bestCastLib = it._key;
					bestScriptId = scriptId;
					found = true;
				}
			}
			if (found) {
				event.scriptType = kMovieScript;
				event.scriptId = CastMemberID(bestScriptId, bestCastLib);
				return;
			}

			LingoArchive *sharedArchive = getSharedLingoArch();
			int32 scriptId;
			if (sharedArchive && firstMovieScriptFor(sharedArchive, event.event, scriptId)) {
				event.scriptType = kMovieScript;
				event.scriptId = CastMemberID(scriptId, DEFAULT_CAST_LIB);
				return;
			}
		}
		break;
	default:
		break;
	}
}

// Which sprite does this message belong to? A click stops at the topmost
// sprite that handles clicks and runs past the ones that only roll over --
// measured in Director MX, see Sprite::scriptHandlesClick(). Every other
// mouse message still goes to the topmost sprite that takes mouse messages of
// any kind, or the rollover sprite the click just passed would stop getting
// its own events.
uint16 Movie::spriteUnderMouse(LEvent event, Common::Point pos) {
	switch (event) {
	case kEventMouseDown:
	case kEventMouseUp:
	case kEventRightMouseDown:
	case kEventRightMouseUp:
		return _score->getClickSpriteIDFromPos(pos);
	default:
		return _score->getMouseSpriteIDFromPos(pos);
	}
}

void Movie::queueEvent(Common::Queue<LingoEvent> &queue, LEvent event, int targetId, Common::Point pos) {
	if (_nextEventId < 0)
		_nextEventId = 0;
	_nextEventId++;
	int eventId = _nextEventId;

	int oldQueueSize = queue.size();

	uint16 channelId = 0;
	uint16 pointedSpriteId = 0;

	// In D6+ there are multiple behavors per sprite, find the sprite.
	// prepareFrame is broadcast per channel, so for it targetId 0 means
	// "no sprite" rather than "whatever is under the mouse".
	if (g_director->getVersion() >= 600) {
		if (targetId != 0) {
			pointedSpriteId = targetId;
		} else if (event != kEventPrepareFrame) {
			pointedSpriteId = spriteUnderMouse(event, pos);
		}
	}

	/* When an event occurs the message [...] is first sent to a
	 * primary event handler: [... if exists it is executed] and the
	 * event is passed on to other objects unless you explicitly stop
	 * the message by including the dontPassEvent command in the script
	 * [D4 docs page 77]
	 */
	/* N.B.: No primary event handlers for events other than
	 * keyup, keydown, mouseup, mousedown, timeout
	 * [see: www.columbia.edu/itc/visualarts/r4110/s2001/handouts
	 * /03_03_Event_Hierarchy.pdf]
	 */
	switch (event) {
	case kEventMouseDown:
	case kEventMouseUp:
	case kEventRightMouseDown:
	case kEventRightMouseUp:
	case kEventKeyUp:
	case kEventKeyDown:
	case kEventTimeout:
		{
			// Queue a call to the the primary event handler.
			// As per above, by default this will pass through to any subsequent handlers,
			// unless the script calls "dontPassEvent".
			queue.push(LingoEvent(event, eventId, kPrimaryHandler, true, pos));

			// Key up and key down events can be sent to the channel with an active widget
			if ((event == kEventKeyUp) || (event == kEventKeyDown)) {
				channelId = targetId;
			}
		}
		break;
	case kEventMenuCallback:
		{
			CastMemberID scriptID = CastMemberID(targetId, DEFAULT_CAST_LIB);
			if (getScriptContext(kEventScript, scriptID)) {
				queue.push(LingoEvent(kEventGeneric, eventId, kEventScript, true, scriptID, pos));
			}
		}
		break;
	// For mouseEnter/mouseLeave events, we want to specify exactly what sprite channel to resolve to.
	case kEventMouseEnter:
	case kEventMouseLeave:
	case kEventPrepareFrame:
	case kEventBeginSprite:
	case kEventEndSprite:
	case kEventMouseUpOutSide:	// D6+
	case kEventMouseWithin:		// D6+
		if (targetId != 0) {
			channelId = targetId;
		}
		break;
	default:
		break;
	}

	if (_vm->getVersion() < 400) {
		// In D2-3, specific objects handle each event, with no passing
		switch(event) {
		case kEventMouseUp:
			if (_vm->getVersion() >= 300) {
				uint16 spriteId = _score->getMouseSpriteIDFromPos(pos);
				Sprite *sprite = _score->getSpriteById(spriteId);
				if (sprite && sprite->_immediate)
					break;
			}
			// fall through
		case kEventMouseDown:
			if (_vm->getVersion() >= 300) {
				uint16 spriteId = _score->getMouseSpriteIDFromPos(pos);
				Sprite *sprite = _score->getSpriteById(spriteId);
				if (sprite && sprite->_immediate) {
					queue.push(LingoEvent(kEventMouseDown, eventId, kSpriteHandler, false, pos));
					queue.push(LingoEvent(kEventMouseDown, eventId, kCastHandler, false, pos));
					_nextEventId++;
					int mouseUpEventId = _nextEventId;
					queue.push(LingoEvent(kEventMouseUp, mouseUpEventId, kSpriteHandler, false, pos));
					queue.push(LingoEvent(kEventMouseUp, mouseUpEventId, kCastHandler, false, pos));
					break;
				}
			}
			queue.push(LingoEvent(event, eventId, kSpriteHandler, false, pos));
			queue.push(LingoEvent(event, eventId, kCastHandler, false, pos));
			break;

		case kEventExitFrame:
			queue.push(LingoEvent(event, eventId, kFrameHandler, false, pos));
			break;

		case kEventIdle:
		case kEventStartUp:
		case kEventStartMovie:
		case kEventStepMovie:
		case kEventStopMovie:
			queue.push(LingoEvent(event, eventId, kMovieHandler, false, pos));
			break;

		// no-op; only handled by the primary event handler above
		// empty case avoids them generating logs from the default
		// unhandled event case below.
		case kEventKeyUp:
		case kEventKeyDown:
		case kEventTimeout:
		case kEventMenuCallback:
			break;

		default:
			warning("registerEvent: Unhandled event %s", _lingo->_eventHandlerTypes[event]);
		}
	} else {
		/* In D4+, queue any objects that responds to this event, in order of precedence.
		 *   (Sprite -> Cast Member -> Frame -> Movie)
		 * Once one of these objects handles the event, any event handlers queued
		 * for the same event will be ignored unless the pass command was called.
		 */

		uint16 spriteId = spriteUnderMouse(event, pos);
		Sprite *sprite = _score->getSpriteById(spriteId);

		switch (event) {
		case kEventKeyUp:
		case kEventKeyDown:
		case kEventMouseUp:
			if (sprite && sprite->_immediate) {
				break;
			}
			// fall through
		case kEventMouseDown:
			if (sprite && sprite->_immediate) {
				queue.push(LingoEvent(kEventMouseDown, eventId, kSpriteHandler, false, pos, spriteId));
				queue.push(LingoEvent(kEventMouseDown, eventId, kCastHandler, false, pos, spriteId));
				_nextEventId++;
				int mouseUpEventId = _nextEventId;
				queue.push(LingoEvent(kEventMouseUp, mouseUpEventId, kSpriteHandler, false, pos, spriteId));
				queue.push(LingoEvent(kEventMouseUp, mouseUpEventId, kCastHandler, false, pos, spriteId));
				break;
			}
			// fall through
		case kEventRightMouseUp:
		case kEventRightMouseDown:
		case kEventBeginSprite:
		case kEventEndSprite:
		case kEventMouseEnter:
		case kEventMouseLeave:
		case kEventPrepareFrame:	// D6+
		case kEventMouseUpOutSide:	// D6+
		case kEventMouseWithin:		// D6+
			if (_vm->getVersion() >= 600) {
				if (pointedSpriteId != 0) {
					Channel *channel = _score->getChannelById(pointedSpriteId);

					// Generate event for each behavior, and pass through for all but the last one.
					// This is to allow multiple behaviors on a single sprite to each have a
					// chance to handle the event.
					for (uint i = 0; i < channel->_scriptInstanceList.size(); i++) {
						bool passThrough = (i != channel->_scriptInstanceList.size() - 1);
						queue.push(LingoEvent(event, eventId, kSpriteHandler, passThrough, pos, pointedSpriteId, i));
					}

					if (event == kEventBeginSprite || event == kEventEndSprite || event == kEventMouseUpOutSide
							|| event == kEventPrepareFrame) {
						// These events do not go any further than the sprite behaviors
						break;
					}
				} else {
					// We have no sprite under the mouse, no SpriteHandler to queue.
				}
			} else {
				queue.push(LingoEvent(event, eventId, kSpriteHandler, false, pos, channelId));
			}
			queue.push(LingoEvent(event, eventId, kCastHandler, false, pos, channelId));
			// fall through

		case kEventEnterFrame:
		case kEventExitFrame:
			// In D6+, the enterFrame and exitFrame messages are sent to the
			// behaviors of every sprite in the frame (in channel order) before
			// reaching the frame and movie scripts. ScummVM previously only
			// dispatched these to the frame script, so sprite behaviors that
			// implement on enterFrame / on exitFrame never ran (e.g. the car
			// steering in Loewenzahn 2's SERennen.DIR, which polls the keyboard
			// from Car1Script's exitFrame, and TKKG6's "Gehe zu Szene" behavior,
			// whose on exitFrame navigates to its whichSzene initializer param).
			//
			// Guard on the event type: the mouse cases above fall through into
			// this case, so without checking `event` a mouseUp/mouseDown would be
			// broadcast to EVERY sprite behavior on the stage. (TKKG6: clicking a
			// character on the main map then also fired the location hotspot
			// underneath it -- e.g. #ort30 -- jumping to the wrong scene, and gave
			// every hotspot a spurious rollover that corrupted the tooltips.)
			if ((event == kEventEnterFrame || event == kEventExitFrame) && _vm->getVersion() >= 600) {
				for (uint ch = 1; ch < _score->_channels.size(); ch++) {
					Channel *channel = _score->_channels[ch];
					if (!channel || !channel->_sprite)
						continue;

					// Generate an event for each behavior. Pass through by
					// default so the message continues to the remaining
					// behaviors and ultimately the frame and movie scripts,
					// unless a behavior explicitly calls dontPassEvent.
					if (!channel->_sprite->_behaviors.empty()) {
						for (uint i = 0; i < channel->_scriptInstanceList.size(); i++)
							queue.push(LingoEvent(event, eventId, kSpriteHandler, true, pos, ch, i));
					}

					// After a sprite's behaviors comes the script of the member
					// it shows: "Cast script receives events after sprite
					// scripts", and frame events reach sprites at all from D6 on
					// (Lingo in a Nutshell, Epstein, "Trapping Events with
					// Scripts" and Table 2-8). The Loewenzahn quit dialog, a
					// movie linked into a sprite, lights its two answers from
					// `on exitFrame` handlers on the hotspot members.
					ScriptContext *castScript = getScriptContext(kCastScript, channel->_sprite->_castId);
					if (castScript && castScript->_eventHandlers.contains(event))
						queue.push(LingoEvent(event, eventId, kCastHandler, true, pos, ch));
				}
			}
			// fall through

		case kEventIdle:
		case kEventTimeout:
		// A cue point belongs to a sound, not to a sprite, so there is no sprite
		// to start at: the manual's own example puts `on cuePassed` in a frame
		// behaviour, and it reaches the movie script after that.
		case kEventCuePassed:			// D6
			queue.push(LingoEvent(event, eventId, kFrameHandler, false, pos, channelId));
			// fall through

		case kEventStartUp:
		case kEventStartMovie:
		case kEventStepMovie:
		case kEventStopMovie:

		case kEventPrepareMovie:		// D6

		case kEventActivateWindow:		// D5
		case kEventDeactivateWindow:	// D5
		case kEventMoveWindow:  		// D5
		case kEventResizeWindow:  		// D5
		case kEventOpenWindow:  		// D5
		case kEventCloseWindow:  		// D5
		case kEventZoomWindow:  		// D5
			queue.push(LingoEvent(event, eventId, kMovieHandler, false, pos, channelId));
			break;

		default:
			warning("registerEvent: Unhandled event %s", _lingo->_eventHandlerTypes[event]);
		}
	}

	if (oldQueueSize == queue.size()) {
		debugC(9, kDebugEvents, "Lingo::queueEvent(%s): no event handler", _lingo->_eventHandlerTypes[event]);
	}
}

void Movie::queueInputEvent(LEvent event, int targetId, Common::Point pos) {
	queueEvent(_inputEventQueue, event, targetId, pos);
}

// Run the queued input events as one batch.
//
// Lingo::execute() pumps system events every 100 instructions, so an input
// handler that runs for a while keeps appending to _inputEventQueue while it
// runs. Handing that queue to processEvents() directly lets it feed itself:
// the drain loop never empties, so Score::step() never reaches update() and
// the frame loop stops (TKKG 5's box-pushing puzzle, media/sz140.dir, where
// every move re-evaluates a 26x20 grid).
//
// Take a snapshot instead. Whatever arrives during the batch belongs to the
// next one. processEvents() stops early when a handler freezes, so put the
// leftovers back ahead of the newcomers rather than dropping them.
void Movie::processInputEventQueue() {
	Common::Queue<LingoEvent> batch;
	while (!_inputEventQueue.empty())
		batch.push(_inputEventQueue.pop());

	_lingo->processEvents(batch, true);

	while (!_inputEventQueue.empty())
		batch.push(_inputEventQueue.pop());
	_inputEventQueue = batch;
}


bool Movie::processInputEvent(LEvent event, int targetId, Common::Point pos) {
	// Track whether a script explicitly stops the event (dontPassEvent/stopEvent)
	// during this input event, so editable text widgets can still receive a key
	// that a plain do-nothing handler merely failed to pass on.
	_lingo->_passEventExplicitlyBlocked = false;

	// Route a mouse event on a movie cast member into its linked movie so that
	// movie's own scripts (mouseUp, the clickOn) handle it.
	if (event >= kEventMouseUp && event <= kEventMouseWithin) {
		uint16 spriteId = _score->getMouseSpriteIDFromPos(pos);
		if (spriteId) {
			Channel *ch = _score->getChannelById(spriteId);
			if (ch && ch->_sprite->_cast && ch->_sprite->_cast->_type == kCastMovie)
				((MovieCastMember *)ch->_sprite->_cast)->routeInputEvent(event, pos, ch->getBbox());
		}
	}

	queueInputEvent(event, targetId, pos);
	if ((!_lingo->_state->callstack.empty()) || (_lingo->_currentInputEvent.type != VOIDSYM)) {
		// We're in the middle of executing something else, queue input event for later
		return true;
	}
	// Try and process input events now
	_vm->setCurrentWindow(this->getWindow());
	processInputEventQueue();
	return _lingo->_passEvent;
}


void Movie::processEvent(LEvent event, int targetId) {
	Common::Queue<LingoEvent> queue;
	queueEvent(queue, event, targetId);

	// Hold a reference across the dispatch: setCurrentWindow() below drops the
	// one the engine held, and the handlers we are about to run can close the
	// window we mean to go back to.
	Window *savedWindow = _vm->getCurrentWindow();
	if (savedWindow)
		savedWindow->incRefCount();
	_vm->setCurrentWindow(this->getWindow());
	_lingo->processEvents(queue, false);
	if (savedWindow) {
		_vm->setCurrentWindow(savedWindow);
		savedWindow->decRefCount();
	}
}

void Movie::broadcastEvent(LEvent event) {
	Common::Queue<LingoEvent> queue;

	for (uint i = 1; i < _score->_channels.size(); i++) {
		if (_score->_channels[i] && _score->_channels[i]->_sprite && _score->_channels[i]->_sprite->_behaviors.size()) {
			queueEvent(queue, event, i);
		}
	}

	// Each sprite is an independent recipient; the frame and movie scripts get
	// the event exactly once, after every behavior.
	queueEvent(queue, event, 0);

	// Restore the current window after dispatching, holding a reference across
	// it for the same reason as in processEvent() above.
	Window *savedWindow = _vm->getCurrentWindow();
	if (savedWindow)
		savedWindow->incRefCount();
	_vm->setCurrentWindow(this->getWindow());
	_lingo->processEvents(queue, false);
	if (savedWindow) {
		_vm->setCurrentWindow(savedWindow);
		savedWindow->decRefCount();
	}
}

void Lingo::processEvents(Common::Queue<LingoEvent> &queue, bool isInputEvent) {
	if (isInputEvent && _currentInputEvent.type != VOIDSYM) {
		// only one input event should be in flight at a time.
		return;
	}
	Movie *movie = _vm->getCurrentMovie();
	Score *sc = movie->getScore();

	bool behavioursCompleted = false;

	while (!queue.empty()) {
		LingoEvent el = queue.pop();

		if (sc->_playState == kPlayStopped && el.event != kEventStopMovie)
			continue;

		// fetch the sprite ID, script ID to call, etc if not present.
		movie->resolveScriptEvent(el);

		// if this is the first event in the handler chain,
		// ignore _passEvent for the first time
		if (el.eventHandlerSourceType == kPrimaryHandler) {
			_passEvent = true;
		}

		if (el.scriptType == kNoneScript) {
			debugC(9, kDebugEvents, "Lingo::processEvents: no matching script for event (%s, %s, %s, %d), continuing",
				_eventHandlerTypes[el.event], scriptType2str(el.scriptType), el.scriptId.asString().c_str(), el.channelId
			);
			continue;
		}

		int lastEventId = movie->_lastEventId.getValOrDefault(el.event, 0);
		if (lastEventId && lastEventId == el.eventId && !_passEvent) {
			debugC(5, kDebugEvents, "Lingo::processEvents: swallowed event (%s, %s, %s, %d) because _passEvent was false",
				_eventHandlerTypes[el.event], scriptType2str(el.scriptType), el.scriptId.asString().c_str(), el.channelId
			);
			continue;
		}

		_passEvent = el.passByDefault;

		debugC(5, kDebugEvents, "Lingo::processEvents: starting event script (%s, %s, %s, %d)",
			_eventHandlerTypes[el.event], scriptType2str(el.scriptType), el.scriptId.asString().c_str(), el.channelId
		);
		bool completed = processEvent(el.event, el.scriptType, el.scriptId, el.channelId, el.scriptInstance);
		movie->_lastEventId[el.event] = el.eventId;

		if (_vm->getVersion() >= 600) {
			// Reset it for further event processing
			g_director->getCurrentMovie()->_currentSpriteNum = 0;

			// We need to execute all behaviours before deciding if we pass
			// through or not
			if (el.scriptType == kScoreScript && el.passByDefault == true) {
				behavioursCompleted |= completed;
				completed = true;
			} else {
				completed |= behavioursCompleted;
			}
		}

		if (isInputEvent && !completed) {
			debugC(5, kDebugEvents, "Lingo::processEvents: context frozen on an input event, stopping");
			LingoState *state = g_director->getCurrentWindow()->getLastFrozenLingoState();
			if (state && !state->callstack.empty()) {
				_currentInputEvent = state->callstack.front()->sp;
			}
			break;
		}

	}
}

bool Lingo::processEvent(LEvent event, ScriptType st, CastMemberID scriptId, int channelId, AbstractObject *obj) {
	_state->currentChannelId = channelId;

	if (!_eventHandlerTypes.contains(event))
		error("processEvent: Unknown event %d", event);


	// Run only down to the depth we came in at. execute() with no target keeps going
	// until the callstack is empty, so an event raised from inside a running handler
	// used to unwind its caller too: in Löwenzahn 6 a `go` inside a sendAllSprites
	// behavior reaches killScriptInstances(), whose endSprite events drained the
	// sendAllSprites frame and left the caller popping an empty stack.
	int callerFrame = _state->callstack.size();

	if (g_director->getVersion() >= 600 && st == kScoreScript && obj) {
		if (obj->getMethod(_eventHandlerTypes[event]).type != VOIDSYM) {
			g_director->getCurrentMovie()->_currentSpriteNum = channelId;
			push(Datum(obj));
			LC::call(_eventHandlerTypes[event], 1, false);
			return execute(callerFrame);
		} else {
			return true;
		}
	}

	ScriptContext *script = g_director->getCurrentMovie()->getScriptContext(st, scriptId);
	int nargs = 0;

	if (script && script->_eventHandlers.contains(event)) {
		debugC(1, kDebugEvents, "Lingo::processEvent(%s, %s, %s): executing event handler", _eventHandlerTypes[event], scriptType2str(st), scriptId.asString().c_str());
		g_debugger->eventHook(event);

		// Normally event handlers are called with no arguments, however RolloverToolkit expects
		// the first argument to be the sprite number.
		if ((event == kEventMouseEnter && script->_eventHandlers[event].name->equalsIgnoreCase("startRollover")) ||
			(event == kEventMouseLeave && script->_eventHandlers[event].name->equalsIgnoreCase("endRollover"))) {
			push(Datum(channelId));
			nargs = 1;
		}

		// "Director automatically passes the four parameters to the handler: the
		// self-referencing me; the channel identifier, sprite channel member, or
		// sound channel symbol; the cue point number; and the cue point name"
		// (Director 8 Demystified, "The on cuePassed handler"). TKKG 11, 13 and
		// 14 drive their talking heads from it.
		if (event == kEventCuePassed) {
			push(_cuePointChannel);
			push(Datum(_cuePointNumber));
			push(Datum(_cuePointName));
			nargs = 3;
		}

		Symbol sym = script->_eventHandlers[event];

		// A cast member script owns properties, and ScriptContext::define() leaves
		// sym.target empty, so `me` was VOID for the whole handler: cb_theassign
		// dropped every property write and every later read came back VOID.
		// Loewenzahn 4's quit dialog opens each of its handlers with
		// `sn = the currentSpriteNum` and then addresses `sprite(sn + 1)`, which
		// with sn VOID is sprite 1 -- the wrong sprite, on every hover.
		//
		// One instance per member, not per sprite: the member holds the script, and
		// these handlers re-read the sprite number on entry anyway. Movie scripts
		// have no properties and must keep me VOID, so they are left alone.
		if (st == kCastScript) {
			sym.target = script;

			// `the currentSpriteNum` was only ever filled in for the D6+ behavior
			// path above, so a cast script read it as 0 and the sprite arithmetic
			// above stayed wrong even once me was bound.
			if (channelId)
				g_director->getCurrentMovie()->_currentSpriteNum = channelId;
		}

		LC::call(sym, nargs, false);
		return execute(callerFrame);
	} else {
		debugC(9, kDebugEvents, "Lingo::processEvent(%s, %s, %s): no handler", _eventHandlerTypes[event], scriptType2str(st), scriptId.asString().c_str());
	}
	return true;
}

/***********************
 * Script Instances
 ***********************/

// Run the frame behavior's own handler for beginSprite or endSprite. The event
// queue cannot address the frame script alone: in D6+ a sprite event without a
// channel goes to whatever sprite is under the mouse.
static void callFrameBehaviorEvent(Datum &instance, LEvent event) {
	if (instance.type != OBJECT)
		return;

	Symbol sym = instance.u.obj->getMethod(g_lingo->_eventHandlerTypes[event]);
	if (sym.type == VOIDSYM)
		return;

	debugC(1, kDebugLingoExec, "Score: sending %s to the frame behavior", g_lingo->_eventHandlerTypes[event]);
	g_lingo->push(instance);
	int callerFrame = g_lingo->_state->callstack.size();
	LC::call(sym, 1, false);
	g_lingo->execute(callerFrame);
}

void Score::killScriptInstances(int frameNum) {
	if (_version < kFileVer600) // No-op for early Directors
		return;

	if (frameNum < _currentFrame->_mainChannels.scriptSpriteInfo.startFrame ||
	    frameNum > _currentFrame->_mainChannels.scriptSpriteInfo.endFrame) {
		if (_scriptChannelScriptInstance.type == OBJECT) {
			// Cleared before the handler runs, so a `go` inside endSprite that
			// comes back through here finds nothing left to end.
			Datum frameInstance = _scriptChannelScriptInstance;
			_scriptChannelScriptInstance = Datum();
			bool prevDis = _disableGoPlayUpdateStage;
			_disableGoPlayUpdateStage = true;
			callFrameBehaviorEvent(frameInstance, kEventEndSprite);
			_disableGoPlayUpdateStage = prevDis;
			debugC(1, kDebugLingoExec, "Score::killScriptInstances(): Killed script instances for script channel. frame %d [%d-%d]",
				frameNum,
				_currentFrame->_mainChannels.scriptSpriteInfo.startFrame,
				_currentFrame->_mainChannels.scriptSpriteInfo.endFrame);
		}
	}

	for (int i = 0; i < (int)_channels.size(); i++) {
		Channel *channel = _channels[i];

		if (channel->_scriptInstanceList.size() == 0)
			continue;

		if (frameNum < channel->_startFrame || frameNum > channel->_endFrame) {
			bool prevDis = _disableGoPlayUpdateStage;
			_disableGoPlayUpdateStage = true;
			_movie->processEvent(kEventEndSprite, i);
			_disableGoPlayUpdateStage = prevDis;

			channel->_scriptInstanceList.clear();
			channel->_sprite->_behaviors.clear();
			// `_channels[i]` IS Lingo channel i, as createScriptInstances() above
			// already says. Printing i + 1 here named a channel one higher, so a
			// span read as 63 on the way in was reported as 64 on the way out.
			debugC(1, kDebugLingoExec, "Score::killScriptInstances(): Killed script instances for channel %d. frame %d [%d-%d]",
					i, frameNum, channel->_startFrame, channel->_endFrame);

			channel->_startFrame = channel->_endFrame = -1;
		}
	}
}

Datum Score::createScriptInstance(BehaviorElement *behavior, int spriteNum) {
	// Instantiate the behavior
	ScriptContext *scr = _movie->getScriptContext(kScoreScript, behavior->memberID);

	// Some movies have behaviors with missing scripts
	if (scr == nullptr) {
		debugC(7, kDebugLingoExec, "Score::createScriptInstance(): Missing script for behavior %s", behavior->toString().c_str());
		return Datum();
	}

	// Director makes the instance itself and then runs the behaviour's own
	// `on new`, if it has one, on it; what that handler returns does not
	// matter. Kommissar Kugelblitz's "look behavior" (1001.dir, script 50, the
	// eyes that follow the mouse) ends its `new` without `return me`, and
	// reads me.spriteNum in it to note where the eye sits. Taking the handler's
	// VOID as the instance dropped the behaviour 3200 times in one session.
	AbstractObject *target = scr->clone();
	Datum instance(target);
	if (spriteNum > 0)
		target->setProp("spriteNum", Datum(spriteNum), true);

	// Only a handler of the script's own: the builtin `new` would push
	// whatever `me` the caller has, not this instance.
	Symbol newSym = target->getMethod("new");
	if (newSym.type == HANDLER) {
		uint stackBefore = g_lingo->_state->stack.size();
		g_lingo->push(instance);
		// Drive the frame the way Lingo::executeHandler() does; a builtin
		// pushes no frame and execute() returns at once. A bare execute() would
		// run until the whole call stack is empty -- TKKG 10's "KP Checker"
		// (script 33, `on new me, ...`) aborted the movie in frame 10 that way.
		int newFrame = g_lingo->_state->callstack.size();
		LC::call(newSym, 1, true);
		g_lingo->execute(newFrame);

		// A handler that hands back an object of its own choosing gets its way
		if (g_lingo->_state->stack.size() > stackBefore) {
			Datum result = g_lingo->pop();
			if (result.type == OBJECT)
				instance = result;
		}
		while (g_lingo->_state->stack.size() > stackBefore)
			g_lingo->pop();
	}

	debugC(1, kDebugLingoExec, "   Instantiated behavior %s", behavior->toString().c_str());

	// Seed properties from the behavior's getPropertyDescriptionList #default
	// values. Director initialises behavior properties to these declared
	// defaults; the score's initializerParams (applied below) then override
	// them. Without this, a placement with empty/absent params leaves the
	// properties VOID instead of their default (e.g. #default: EMPTY -> "").
	{
		Symbol descSym = instance.u.obj->getMethod("getPropertyDescriptionList");
		if (descSym.type != VOIDSYM) {
			g_lingo->push(instance);
			int callFrame = g_lingo->_state->callstack.size();
			LC::call(descSym, 1, true);
			g_lingo->execute(callFrame);
			Datum descList = g_lingo->pop();

			if (descList.type == PARRAY) {
				for (uint k = 0; k < descList.u.parr->arr.size(); k++) {
					Datum propName = descList.u.parr->arr[k].p;
					Datum propDesc = descList.u.parr->arr[k].v;
					if (propDesc.type != PARRAY)
						continue;

					// Each property's description is itself a proplist; pull
					// out its #default entry and assign it to the instance.
					for (uint d = 0; d < propDesc.u.parr->arr.size(); d++) {
						if (propDesc.u.parr->arr[d].p.asString().equalsIgnoreCase("default")) {
							instance.u.obj->setProp(propName.asString(), propDesc.u.parr->arr[d].v);
							break;
						}
					}
				}
			}
		}
	}

	// No initializer, the defaults seeded above are all we have
	if (behavior->initializerIndex == 0)
		return instance;

	// Evaluate the params. b_value() only prepares the call; run it the way
	// executeHandler() does, bounded by the frame we are on. A bare execute()
	// runs until the whole call stack is empty, so when a behavior is
	// instantiated from inside running Lingo -- a beginSprite handler that
	// places another sprite, say -- it tears down the frames of its own caller
	// and clears the stack, taking the freshly parsed proplist with it.
	int paramFrame = g_lingo->_state->callstack.size();
	g_lingo->push(behavior->initializerParams);
	LB::b_value(1);
	g_lingo->execute(paramFrame);

	if (debugChannelSet(5, kDebugLingoExec)) {
		g_lingo->printStack("  Parsed behavior parameters: ", 0);
	}

	if (g_lingo->_state->stack.size() == 0) {
		warning("Score::createScriptInstance(): Could not evaluate initializer params '%s' for behavior %s",
			behavior->initializerParams.c_str(), behavior->toString().c_str());
		return instance;
	}

	Datum proplist = _lingo->pop();

	if (proplist.type != PARRAY) {
		warning("Score::createScriptInstance(): Could not evaluate initializer params '%s' for behavior %s",
			behavior->initializerParams.c_str(), behavior->toString().c_str());
		return instance;
	}

	debugC(2, kDebugLingoExec, "   Setting %d properties", proplist.u.parr->arr.size());

	for (uint k = 0; k < proplist.u.parr->arr.size(); k++) {
		Datum key = proplist.u.parr->arr[k].p;
		Datum val = proplist.u.parr->arr[k].v;

		instance.u.obj->setProp(key.asString(), val);
	}

	return instance;
}


void Score::createScriptInstances(int frameNum) {
	if (_version < kFileVer600) // No-op for early Directors
		return;

	if (frameNum >= _currentFrame->_mainChannels.scriptSpriteInfo.startFrame &&
	    frameNum <= _currentFrame->_mainChannels.scriptSpriteInfo.endFrame) {

		// We have no instantiated script
		if (_scriptChannelScriptInstance.type != OBJECT) {
			if (_currentFrame->_mainChannels.behaviors.size() > 0) {
				debugC(1, kDebugLingoExec, "Score::createScriptInstances(): Creating script instances for script channel, frames [%d-%d]",
					_currentFrame->_mainChannels.scriptSpriteInfo.startFrame,
					_currentFrame->_mainChannels.scriptSpriteInfo.endFrame);
				_scriptChannelScriptInstance = createScriptInstance(&_currentFrame->_mainChannels.behaviors[0]);

				// beginSprite "is also sent to the frame script if the frame script
				// span begins anew" (Director in a Nutshell, D7). Loewenzahn 7's piano
				// sets up its autoplay lists in the frame behavior's beginSprite and
				// crashed on the first exitFrame without them. Sprites entering in the
				// same frame are set up below; a sendAllSprites from the handler
				// instantiates them itself.
				bool prevDis = _disableGoPlayUpdateStage;
				_disableGoPlayUpdateStage = true;
				Datum frameInstance = _scriptChannelScriptInstance;
				callFrameBehaviorEvent(frameInstance, kEventBeginSprite);
				_disableGoPlayUpdateStage = prevDis;
			}
		}
	}

	// Director has the whole frame standing before it sends any beginSprite:
	// every sprite of the frame exists for the whole frame, so a behaviour may
	// talk to any other sprite from its own beginSprite. Creating a channel's
	// instances and immediately sending it beginSprite, channel by channel,
	// breaks that -- a handler reaching forwards finds an empty channel.
	//
	// TKKG 11's question buttons are the case. Channels 195 and 196 of sc40
	// each carry four behaviours (QuestionsScript, MemberScript, KP Checker,
	// CursorScript), and MemberScript's beginSprite asks the other button for
	// its symbol with sendSprite(196, #GetSymbol). Run channel by channel, 196
	// is still empty when 195 asks: b_sendSprite finds no instance that answers
	// and falls back on the archive-global handler, which runs KP Checker's
	// GetSymbol with no `me`. `the pSymbol` then reads VOID, SetKP enables
	// nothing, and KP Checker swallows every click on the button -- 336 times
	// in one run, and not a single question answered.
	//
	// So collect the channels that take on instances here and send beginSprite
	// to them afterwards.
	Common::Array<int> entered;

	for (int i = 0; i < (int)_channels.size(); i++) {
		Channel *channel = _channels[i];
		Sprite *sprite = channel->_sprite;

		// The frame does not belong to the range.
		// If the channel has not been set up yet (startFrame == -1), setClean() has not
		// run for this frame yet — e.g. createScriptInstances was called early to allow
		// prepareFrame to fire before rendering. Fall back to the current frame's sprite
		// info to detect new sprites entering this frame.
		if (channel->_startFrame == -1) {
			if (i < (int)_currentFrame->_sprites.size()) {
				Sprite *nextSprite = _currentFrame->_sprites[i];
				if (nextSprite && nextSprite->_spriteInfo.startFrame == frameNum) {
					// New sprite enters on this channel at this frame.
					// Use it for behavior instantiation and pre-set the channel range
					// so that subsequent calls (from updateSprites) find it correctly.
					sprite = nextSprite;
					channel->_startFrame = nextSprite->_spriteInfo.startFrame;
					channel->_endFrame   = nextSprite->_spriteInfo.endFrame;
				} else {
					continue;
				}
			} else {
				continue;
			}
		} else if (frameNum < channel->_startFrame || frameNum > channel->_endFrame) {
			continue;
		}

		// We create scriptInstance only for new sprites
		if (channel->_scriptInstanceList.size() != 0)
			continue;

		// No behaviors, nothing to do
		if (sprite->_behaviors.size() == 0)
			continue;

		// `_channels[i]` IS Lingo channel i -- Frame::_sprites is sized
		// numChannels + 1 with a dummy at index 0 -- so printing i + 1 named a
		// channel one higher than the one being set up, and every other line in
		// the log (the hit test, beginSprite's targetId, spriteNum) uses i.
		debugC(1, kDebugLingoExec, "Score::createScriptInstances(): Creating script instances for channel %d, %d behaviors, frames [%d-%d]",
			i, sprite->_behaviors.size(), channel->_startFrame, channel->_endFrame);

		for (uint j = 0; j < sprite->_behaviors.size(); j++) {
			Datum instance = createScriptInstance(&sprite->_behaviors[j], i);

			if (instance.type != OBJECT) {
				if (!instance.isVoid())
					warning("Score::createScriptInstances(): Could not instantiate behavior %s", sprite->_behaviors[j].toString().c_str());

				continue;
			}

			// Director fills in a behaviour's spriteNum when it attaches the
			// instance to a channel, and scripts routinely declare it as a
			// property of their own -- TKKG 7's canvas behaviour opens with
			// `property mMausUnten, ancestor, spriteNum`. A declared property
			// shadows the _currentSpriteNum fallback in
			// ScriptContext::getProp(), so unless it is written here
			// `the spriteNum` reads back VOID: that behaviour then asked for
			// `the rect of sprite VOID` and stored a void canvas rectangle.
			// Forced, so it lands on the instance rather than being handed to
			// an ancestor the behaviour may share with others.
			instance.u.obj->setProp("spriteNum", Datum(i), true);

			channel->_scriptInstanceList.push_back(instance);
		}

		entered.push_back(i);
	}

	// Now the frame stands, and beginSprite can reach any of it.
	for (uint e = 0; e < entered.size(); e++) {
		int i = entered[e];

		// A beginSprite handler may jump the playback head, which rebuilds the
		// channels under us. Only the ones still holding what we gave them are
		// ours to announce.
		if (i >= (int)_channels.size() || _channels[i]->_scriptInstanceList.empty())
			continue;

		bool prevDis = _disableGoPlayUpdateStage;
		_disableGoPlayUpdateStage = true;
		_movie->processEvent(kEventBeginSprite, i);
		_disableGoPlayUpdateStage = prevDis;
	}
}

} // End of namespace Director
