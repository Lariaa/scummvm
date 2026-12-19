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

#define FORBIDDEN_SYMBOL_EXCEPTION_getenv

#include "common/config-manager.h"
#include "common/file.h"
#include "common/rational.h"
#include "common/memstream.h"
#include "common/punycode.h"
#include "common/substream.h"

#include "audio/audiostream.h"

#include "graphics/macgui/mactext.h"

#ifdef USE_PNG
#include "image/png.h"
#endif

#include "director/director.h"
#include "director/debugger.h"
#include "director/cast.h"
#include "director/frame.h"
#include "director/score.h"
#include "director/movie.h"
#include "director/sound.h"
#include "director/channel.h"
#include "director/sprite.h"
#include "director/window.h"
#include "director/lingo/lingo-object.h"
#include "director/lingo/xtras-cast/dmwavesxtra.h"
#include "director/lingo/xtras-cast/flashxtra.h"
#include "director/castmember/castmember.h"
#include "director/castmember/filmloop.h"
#include "director/castmember/movie.h"
#include "director/castmember/transition.h"
#include "director/debugger/debugtools.h"

namespace Director {

#include "director/palette-fade.h"

Score::Score(Movie *movie, bool haveInteractivity) {
	_movie = movie;
	_window = movie->getWindow();
	_vm = _movie->getVM();
	_lingo = _vm->getLingo();
	_haveInteractivity = haveInteractivity;

	_soundManager = _window->getSoundManager();

	_puppetTempo = 0;
	_puppetPalette = false;
	_paletteTransitionIndex = 0;
	memset(_paletteSnapshotBuffer, 0, 768);

	_labels = nullptr;

	_currentFrameRate = 20;
	_currentDigitalVideoTimeScale = 60;
	_nextFrame = 0;
	_currentLabel = 0;
	_nextFrameTime = 0;
	_nextFrameDelay = 0;
	_lastTempo = 0;
	_waitForChannel = 0;
	_waitForChannelCue = 0;
	_waitForChannelCueStart = -1;
	_waitForVideoChannel = 0;
	_cursorDirty = false;
	_waitForClick = false;
	_waitForClickCursor = false;
	_activeFade = false;
	_exitFrameCalled = false;
	_stopPlayCalled = false;
	_playState = kPlayNotStarted;

	_numChannelsDisplayed = 0;
	_skipTransition = false;
	_skipIdle = false;

	_curFrameNumber = 1;
	_framesStream = nullptr;
	_currentFrame = nullptr;

	_disableGoPlayUpdateStage = false;
}

Score::~Score() {
	for (uint i = 0; i < _channels.size(); i++)
		delete _channels[i];

	if (_labels)
		for (auto &it : *_labels)
			delete it;

	delete _labels;

	for (auto &it : _scoreCache)
		delete it;

	if (_framesStream)
		delete _framesStream;

	if (_currentFrame) {
		delete _currentFrame;
	}
}

void Score::setPuppetTempo(int16 puppetTempo) {
	_puppetTempo = puppetTempo;
}

CastMemberID Score::getCurrentPalette() {
	return _puppetPalette ? _vm->_lastPuppetPalette : _vm->_lastPalette;
}

bool Score::processImmediateFrameScript(Common::String s, int id) {
	s.trim();

	// In D2/D3 this specifies immediately the sprite/field properties
	if (!s.compareToIgnoreCase("moveableSprite") || !s.compareToIgnoreCase("editableText")) {
		_immediateActions[id] = true;
	}

	return false;
}

bool Score::processFrozenScripts(bool recursion, int count) {
	if (!_haveInteractivity)
		return true;

	// Unfreeze any in-progress scripts and attempt to run them
	// to completion.
	bool limit = count != 0;
	uint32 remainCount = recursion ? _window->frozenLingoRecursionCount() : _window->frozenLingoStateCount();
	while (remainCount && (limit ? count > 0 : true)) {
		_window->thawLingoState();
		LingoState *state = _window->getLingoState();
		Symbol currentScript;
		if (state && !state->callstack.empty())
			currentScript = state->callstack.front()->sp;
		g_lingo->switchStateFromWindow();
		bool completed = g_lingo->execute();
		if (!completed || (recursion ? _window->frozenLingoRecursionCount() : _window->frozenLingoStateCount()) >= remainCount) {
			debugC(3, kDebugLingoExec, "Score::processFrozenScripts(): State froze again mid-thaw, interrupting");
			// Workaround for if a state gets moved to to the play state
			if (currentScript == g_lingo->_currentInputEvent && state == _window->getLingoPlayState()) {
				debugC(3, kDebugEvents, "Score::processFrozenScripts(): Input event got moved to the play state, clearing block");
				g_lingo->_currentInputEvent = Symbol();
			}

			return false;
		} else if (currentScript == g_lingo->_currentInputEvent) {
			// script that just completed was the current input event, clear the flag
			debugC(3, kDebugEvents, "Score::processFrozenScripts(): Input event completed");
			g_lingo->_currentInputEvent = Symbol();
		}
		remainCount = recursion ? _window->frozenLingoRecursionCount() : _window->frozenLingoStateCount();
		count -= 1;
	}
	return true;
}

uint16 Score::getLabel(Common::String &label) {
	if (!_labels) {
		warning("Score::getLabel: No labels set");
		return 0;
	}

	for (auto &i : *_labels) {
		if (i->name.equalsIgnoreCase(label)) {
			return i->number;
		}
	}

	return 0;
}

Common::String *Score::getLabelList() {
	Common::String *res = new Common::String;

	for (auto &i : *_labels) {
		*res += i->name;
		*res += '\r';
	}

	return res;
}

Common::String Score::getFrameLabel(uint id) {
	if (!_labels)
		return Common::String();

	for (auto &i : *_labels) {
		if (i->number == id)
			return i->name;
	}

	return Common::String();
}

void Score::setStartToLabel(Common::String &label) {
	uint16 num = getLabel(label);

	if (num == 0)
		warning("Label %s not found", label.c_str());
	else
		_nextFrame = num;
}

void Score::gotoLoop() {
	// This command has the playback head continuously return to the first marker to the left and then loop back.
	// If no marker are to the left of the playback head, the playback head continues to the right.
	if (_labels == nullptr) {
		_nextFrame = 1;
		return;
	} else {
		_nextFrame = _currentLabel;
	}

	_window->_skipFrameAdvance = true;
}

int Score::getCurrentLabelNumber() {
	if (!_labels)
		return 0;

	int frame = 0;

	for (auto &i : *_labels) {
		if (i->number <= _curFrameNumber)
			frame = i->number;
	}

	return frame;
}

void Score::gotoNext() {
	// we can just try to use the current frame and get the next label
	_nextFrame = getNextLabelNumber(_curFrameNumber);
}

void Score::gotoPrevious() {
	// we actually need the frame of the label prior to the most recent label.
	_nextFrame = getPreviousLabelNumber(getCurrentLabelNumber());
}

int Score::getNextLabelNumber(int referenceFrame) {
	if (_labels == nullptr || _labels->size() == 0)
		return 0;

	for (auto &it : *_labels) {
		if (it->number > referenceFrame) {
			return it->number;
		}
	}
	// if no markers are to the right of the playback head,
	// return the last marker
	return _labels->back()->number;
}

int Score::getPreviousLabelNumber(int referenceFrame) {
	if (_labels == nullptr || _labels->size() == 0)
		return 0;

	// One label
	if (_labels->begin() == _labels->end())
		return (*_labels->begin())->number;

	Common::SortedArray<Label *>::iterator previous = _labels->begin();
	Common::SortedArray<Label *>::iterator i;

	for (i = (previous + 1); i != _labels->end(); ++i, ++previous) {
		if ((*i)->number >= referenceFrame)
			return (*previous)->number;
	}

	return 0;
}

void Score::startPlay() {
	_playState = kPlayStarted;
	_nextFrameTime = 0;
	_nextFrameDelay = 0;

	if (!_currentFrame) {
		warning("Score::startLoop(): Movie has no frames");
		_playState = kPlayStopped;

		return;
	}

	// load first frame (either 1 or _nextFrame)
	updateCurrentFrame();

	// All frames in the same movie have the same number of channels
	if (_playState != kPlayStopped && _channels.size() == 0)
		for (uint i = 0; i < _currentFrame->_sprites.size(); i++)
			_channels.push_back(new Channel(this, _currentFrame->_sprites[i], i));

	updateSprites(kRenderForceUpdate, true);

	// Stage has been set up, run the StartMovie script
	if (_haveInteractivity && _version >= kFileVer300)
		_movie->processEvent(kEventStartMovie);
}

void Score::step() {
	if (_playState == kPlayPaused)
		return;

	if (_playState == kPlayStopped)
		return;
	bool hasJump = (_nextFrame != 0) || !_window->_nextMovie.movie.empty();

	if (_haveInteractivity && !hasJump) {
		if (!_movie->_inputEventQueue.empty() && !_window->frozenLingoStateCount()) {
			_movie->processInputEventQueue();
		}
		if (_version >= kFileVer300 && !_window->_newMovieStarted && _playState != kPlayStopped) {
			if (!_skipIdle)
				_movie->processEvent(kEventIdle);

			if (_version >= kFileVer600) {
				// What the mouse did while a handler was running
				_movie->updateEnteredChannel(_movie->_currentHoveredSpriteId);

				if (_movie->_currentHoveredSpriteId) {
					_movie->processEvent(kEventMouseWithin, _movie->_currentHoveredSpriteId);
				}

				_soundManager->processCuePoints();
			} else 	if (_version >= kFileVer500) {
				// In D5, these events are only generated if a mouse button is pressed
				bool isButtonDown = !Director::DT::isMouseInputIgnored() && (g_system->getEventManager()->getButtonState() != 0);
				if (_movie->_currentHoveredSpriteId && isButtonDown) {
					_movie->processEvent(kEventMouseWithin, _movie->_currentHoveredSpriteId);
				}
			}
		}
	}

	update();

	if (debugChannelSet(-1, kDebugFewFramesOnly) || debugChannelSet(-1, kDebugScreenshot)) {
		warning("Score::startLoop(): ran frame %0d", _vm->_framesRan);
		_vm->_framesRan++;
	}

	if (debugChannelSet(-1, kDebugFewFramesOnly) && _vm->_framesRan > kFewFamesMaxCounter) {
		warning("Score::startLoop(): exiting due to debug few frames only");
		_playState = kPlayStopped;
		return;
	}

	if (debugChannelSet(-1, kDebugScreenshot))
		screenShot();
}

void Score::stopPlay() {
	if (_stopPlayCalled)
		return;
	_stopPlayCalled = true;

	if (_haveInteractivity) {
		if (_version >= kFileVer300)
			_movie->processEvent(kEventStopMovie);

		_lingo->executePerFrameHook(-1, 0);
	}
}

void Score::setDelay(uint32 ticks) {
	// the score will continually loop at the exitFrame handler,
	// even if the handler sets a new delay value only the first one
	// will be acknowledged.
	if (!_nextFrameDelay) {
		_nextFrameDelay = g_system->getMillis() + (ticks * 1000 / 60);
		debugC(5, kDebugEvents, "Score::setDelay(): delaying %d ticks, next frame time at %d", ticks, _nextFrameDelay);
	}
}

void Score::setCurrentFrame(uint16 frameId) {
	_nextFrame = frameId;
}

// A `go` inside the current movie does not just mark where the play head goes
// next: Director reads the destination frame into the channels straight away,
// before the calling handler runs its next line. Measured in Director MX, two
// movies and five runs -- a channel that was empty the line before carries the
// destination frame's member, position and ink the line after, and the sprite
// behaviours of the spans starting there get their beginSprite in between.
//
// FFFM's text pages live on that. They call go("CdBase1"), *then*
// puppetSprite(48, 1), then set the member -- so by the time the channel is
// puppeted it already holds the score's (29,59) and Background Transparent, and
// the puppet freezes exactly that. Here the jump only set _nextFrame, so the
// puppet froze an empty channel and the page was drawn at 0,0 with Copy.
//
// This reads the frame in; the play head still advances through the normal
// cycle afterwards, so the frame's own events keep their usual order. Loading
// the same frame twice is idempotent: updateCurrentFrame() then takes its
// same-frame branch, which re-syncs the channels and is a no-op for anything
// Lingo has since puppeted.
void Score::applyNextFrameToChannels() {
	if (!_nextFrame || (uint32)_nextFrame == _curFrameNumber)
		return;
	// Past the last frame the normal cycle has its own end-of-movie handling.
	if (_window->_playbackPaused || (uint32)_nextFrame >= _numFrames)
		return;
	if (!loadFrame(_nextFrame, true))
		return;

	// Only a real delta record says anything about what the score reasserts;
	// the blanket mask of a backwards jump would release every latch.
	for (uint ch = 0; ch < _channels.size(); ch++) {
		uint32 copyBackMask = _currentFrame->_sprites[ch]->_copyBackMask;
		if (copyBackMask != static_cast<uint32>(kSCBNoMask))
			_channels[ch]->_sprite->releaseAutoPuppet(copyBackMask);
	}

	updateSprites(kRenderModeNormal, true, true);
}

bool Score::isWaitingForNextFrame() {
	bool keepWaiting = false;
	debugC(8, kDebugEvents, "Score::isWaitingForNextFrame(): nextFrameTime: %d, time: %d, sound: %d, click: %d, video: %d", _nextFrameTime, g_system->getMillis(false), _waitForChannel, _waitForClick, _waitForVideoChannel);

	bool goingTo = _nextFrame && _nextFrame != _curFrameNumber;

	if (_waitForChannel) {
		// -1: next, -2: end, 0: unset, else a specific cue point. The score
		// counts cue points the way Lingo does, from one, while the channel
		// keeps a zero-based index into the sound's cue point list.
		bool cueReached = false;
		int lastCue = _soundManager->getChannelLastCuePoint(_waitForChannel);

		// The tempo channel and the sound channel live in the same frame, and
		// the wait can be set up before the new sound starts. Starting one
		// rewinds the counter, so a lower value than we noted means we were
		// looking at the sound before it -- begin from the start instead.
		if (lastCue < _waitForChannelCueStart)
			_waitForChannelCueStart = -1;

		if (_waitForChannelCue > 0)
			cueReached = lastCue + 1 >= _waitForChannelCue;
		else if (_waitForChannelCue == -1)
			cueReached = lastCue > _waitForChannelCueStart;

		if (cueReached) {
			debugC(5, kDebugEvents, "Score::isWaitingForNextFrame(): sound channel %d reached cue point %d, going on",
					_waitForChannel, lastCue + 1);
			_waitForChannel = 0;
		} else if (_soundManager->isChannelActive(_waitForChannel) && !goingTo) {
			keepWaiting = true;
		} else {
			// The sound ended without the cue point ever arriving. Waiting for
			// the end is what -2 and 0 ask for anyway, and for the others this
			// is the only way out -- a sound whose cue points we cannot read
			// would otherwise hold the frame forever.
			_waitForChannel = 0;
		}
	} else if (_waitForClick) {
		if (!goingTo) {
			if (g_system->getMillis() >= _nextFrameTime + 1000) {
				_waitForClickCursor = !_waitForClickCursor;
				renderCursor(_movie->getWindow()->getMousePos());
				_nextFrameTime = g_system->getMillis();
			}
			keepWaiting = true;
		}
	} else if (_waitForVideoChannel) {
		Channel *movieChannel = _channels[_waitForVideoChannel];
		if (movieChannel->isActiveVideo() && movieChannel->_movieRate != 0.0 && !goingTo) {
			keepWaiting = true;
		} else {
			_waitForVideoChannel = 0;
		}
	} else if (g_system->getMillis() < _nextFrameTime) {
		keepWaiting = true;
	}

	if (!keepWaiting) {
		debugC(8, kDebugEvents, "Score::isWaitingForNextFrame(): end of wait cycle");
	}
	return keepWaiting;
}

void Score::updateCurrentFrame() {
	uint32 nextFrameNumberToLoad = _curFrameNumber;

	if (!_window->_playbackPaused) {
		if (_nextFrame) {
			// With the advent of demand loading frames and due to partial updates, we rebuild our channel data
			// when jumping.
			nextFrameNumberToLoad = _nextFrame;
		} else if (!_window->_newMovieStarted)
			nextFrameNumberToLoad = (_curFrameNumber+1);
	}

	// whether this frame is held by an explicit jump (go the frame), which
	// film loops treat differently from a natural single-frame loop
	_frameHeldByJump = (_nextFrame != 0);

	_nextFrame = 0;
	_window->_skipFrameAdvance = false;

	if (nextFrameNumberToLoad >= getFramesNum()) {
		Window *window = _vm->getCurrentWindow();
		// reached the end of the movie
		if (!window->_movieStack.empty()) {
			MovieReference ref = window->_movieStack.back();
			window->_movieStack.pop_back();
			if (!ref.movie.empty()) {
				_playState = kPlayStopped;
				window->setNextMovie(ref.movie);
				window->_nextMovie.frameI = ref.frameI;
				return;
			}
			if (window->getLingoPlayState()) {
				window->requeueLingoPlayState();
			}
			nextFrameNumberToLoad = ref.frameI;
		} else {
			// Director does not wrap. "Loop On/Off dictates whether playback
			// simply proceeds to the end of the Score and then stops or
			// continuously repeats" (Director 8 Demystified) -- and that Loop
			// switch is a Control Panel setting of the authoring session, not a
			// movie property: saving the same movie with Loop on and with Loop
			// off differs only in the config chunk's obfuscation field and its
			// checksum, so a projector has no flag to honour. Measured in
			// Director MX with a twelve-frame probe: authoring with Loop off
			// halts on frame 12, a projector built from the same movie reaches
			// frame 12 and closes itself, and the same projector with a
			// `go(the frame)` on frame 12 stays open and keeps counting.
			//
			// TKKG 11, 13 and 14 end this way and no other: their quit dialog
			// goes to the credits, which run out of frames with no `quit` and no
			// `halt` anywhere on the path, while `the exitLock` is set, so
			// Escape, Alt-F4 and the close box are all sealed. Wrapping to
			// frame 1 restarted the credits forever and the games could not be
			// left.
			// But only once a frame has actually played. A score that holds no
			// playable frame at all reaches this on its very first load --
			// `startPlay()` calls us to fetch frame 1, `_newMovieStarted` is
			// still set, and `_numFrames` is 1 because `loadFrames()` counts
			// until the first failure. Stopping there happens before the stage
			// is up and before `startMovie` runs, and `Lingo::processEvents()`
			// then drops every event but `stopMovie`, so the movie never gets
			// the one chance its script had. Loewenzahn 5's projector movie is
			// exactly that: an empty score whose `startMovie` searches the CD
			// drives and switches to the real movie; measured 03.11.2026, the
			// game quit before its first frame.
			if (!_window->_newMovieStarted && !debugChannelSet(-1, kDebugLoopScore)) {
				_playState = kPlayStopped;
				processFrozenScripts();
				return;
			}

			nextFrameNumberToLoad = 1;
		}
	}

	if (_labels != nullptr) {
		for (auto &i : *_labels) {
			if (i->number == nextFrameNumberToLoad) {
				_currentLabel = nextFrameNumberToLoad;
			}
		}
	}

	if (_curFrameNumber != nextFrameNumberToLoad) {
		// Cache the previous bounding box for the purposes of rollOver.
		// If the sprite is blank, D4 and below will use whatever the previous valid bounding
		// box was for rollOver testing.
		if (_version < kFileVer500) {
			for (uint ch = 0; ch < _channels.size(); ch++) {
				if (_channels[ch]->_sprite->_castId.member != 0) {
					_channels[ch]->_rollOverBbox = _channels[ch]->getBbox();
				}
			}
		}

		// Load the current sprite information into the _currentFrame data store.
		// This copies in the frame data and updates _curFrameNumber.
		loadFrame(nextFrameNumberToLoad, true);

		// Only a real delta record says anything about what the score reasserts.
		// loadFrame() stamps every channel with a blanket kSCBNoMask (all bits) on a
		// backwards jump, which would release every latch regardless of what the score
		// actually carries -- see the sprite-span check in updateSprites() below.
		for (uint ch = 0; ch < _channels.size(); ch++) {
			uint32 copyBackMask = _currentFrame->_sprites[ch]->_copyBackMask;
			if (copyBackMask != static_cast<uint32>(kSCBNoMask))
				_channels[ch]->_sprite->releaseAutoPuppet(copyBackMask);
		}

		// Finally, update the channels and buffer any dirty rectangles.
		// This will ignore any channel data that is overridden with the puppet flag.
		// frameChanged=true: the delta was just re-read, so a kSCBCastId here is a real
		// score sprite-span change that may reclaim a channel from a stale auto-puppet.
		updateSprites(kRenderModeNormal, true, true);
	} else if (!_window->_playbackPaused) {
		// Loading the same frame; e.g. "go to frame".
		// This is mostly a no-op, however any sprite changes for
		// non-puppet sprites will be reverted.

		// If playback has been paused on a frame, the sprites aren't cleaned.
		updateSprites(kRenderModeNormal, true);

	}
	return;
}

void Score::updateNextFrameTime() {
	byte tempo = _currentFrame->_mainChannels.tempo ? _currentFrame->_mainChannels.tempo : _currentFrame->_mainChannels.scoreCachedTempo;
	// puppetTempo is overridden by changes in score tempo
	if (_currentFrame->_mainChannels.tempo || tempo != _lastTempo) {
		_puppetTempo = 0;
	} else if (_puppetTempo) {
		tempo = _puppetTempo;
	}

	if (tempo) {
		if (_version < kFileVer600) {
			const bool waitForClickOnly = _version < kFileVer300;
			int maxDelay = 60;
			if (_version < kFileVer300) {
				maxDelay = 120;
			} else if (_version < kFileVer400) {
				// Director 3 has a slider that goes up to 120, but any value
				// beyond 95 gets converted into a video wait instruction.
				maxDelay = 95;
			}
			if (tempo >= 256 - maxDelay) {
				// Delay
				_nextFrameTime = g_system->getMillis() + (256 - tempo) * 1000;
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): setting _nextFrameTime to %d based on a delay of %d", _nextFrameTime, 256 - tempo);
			} else if (tempo <= 120) {
				// FPS
				_currentFrameRate = tempo;
				if (_vm->_fpsLimit)
					_currentFrameRate = MIN(_vm->_fpsLimit, _currentFrameRate);
				_nextFrameTime = g_system->getMillis() + 1000.0 / (float)_currentFrameRate;
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): setting _nextFrameTime to %d based on a framerate of %d", _nextFrameTime, _currentFrameRate);
			} else {
				if (tempo == 128) {
					_waitForClick = true;
					_waitForClickCursor = false;
					renderCursor(_movie->getWindow()->getMousePos());
					debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for mouse click before next frame");
				} else if (!waitForClickOnly && tempo == 135) {
					// Wait for sound channel 1
					_waitForChannel = 1;
					debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for sound channel 1 before next frame");
				} else if (!waitForClickOnly && tempo == 134) {
					// Wait for sound channel 2
					_waitForChannel = 2;
					debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for sound channel 2 before next frame");
				} else if (!waitForClickOnly && tempo >= 136 && tempo <= 135 + _numChannelsDisplayed) {
					// Wait for a digital video in a channel to finish playing
					_waitForVideoChannel = tempo - 135;
					debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for video in channel %d before next frame", _waitForVideoChannel);
				} else {
					warning("Score::updateNextFrameTime(): Unhandled tempo instruction: %d", tempo);
				}
				_nextFrameTime = g_system->getMillis();
			}
		} else { // D6+
			int16 tempoCuePoint = _currentFrame->_mainChannels.tempoCuePoint;

			if (tempo == 255) {
				// Wait for sound channel 1
				_waitForChannel = 1;
				_waitForChannelCue = tempoCuePoint; // -1: next, -2: end, else specific cue point
				_waitForChannelCueStart = _soundManager->getChannelLastCuePoint(1);
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for sound channel 1, cue point %d before next frame", _waitForChannelCue);
				_nextFrameTime = g_system->getMillis();
			} else if (tempo == 254) {
				// Wait for sound channel 2
				_waitForChannel = 2;
				_waitForChannelCue = tempoCuePoint;
				_waitForChannelCueStart = _soundManager->getChannelLastCuePoint(2);
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for sound channel 2, cue point %d before next frame", _waitForChannelCue);
				_nextFrameTime = g_system->getMillis();
			} else if (tempo == 248) {
				_waitForClick = true;
				_waitForClickCursor = false;
				renderCursor(_movie->getWindow()->getMousePos());
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for mouse click before next frame");
				_nextFrameTime = g_system->getMillis();
			} else if (tempo == 247) {
				// Delay
				_nextFrameTime = g_system->getMillis() + tempoCuePoint * 1000;
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): setting _nextFrameTime to %d based on a delay of %d", _nextFrameTime, tempoCuePoint);
			} else if (tempo == 246) {
				// FPS
				_currentFrameRate = tempoCuePoint;
				if (_vm->_fpsLimit)
					_currentFrameRate = MIN(_vm->_fpsLimit, _currentFrameRate);
				_nextFrameTime = g_system->getMillis() + 1000.0 / (float)_currentFrameRate;
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): setting _nextFrameTime to %d based on a framerate of %d", _nextFrameTime, _currentFrameRate);
			} else {
				// Wait for a digital video in a channel to finish playing
				_waitForVideoChannel = tempo;
				debugC(5, kDebugEvents, "Score::updateNextFrameTime(): waiting for video in channel %d before next frame", _waitForVideoChannel);
				_nextFrameTime = g_system->getMillis();
			}
		}
	} else {
		_nextFrameTime = g_system->getMillis() + 1000.0 / (float)_currentFrameRate;
	}
	_lastTempo = tempo;

	if (debugChannelSet(-1, kDebugSlow))
		_nextFrameTime += 1000;
}

void Score::update() {
	if (_activeFade) {
		_activeFade = _soundManager->fadeChannels();
	}

	// Process timeout events independently of the frame delay
	if (_haveInteractivity && !_window->_playbackPaused) {
		if (_vm->getMacTicks() - _movie->_lastTimeOut >= _movie->_timeOutLength) {
			_movie->processEvent(kEventTimeout);
			_movie->_lastTimeOut = _vm->getMacTicks();
		}
	}

	// D8+ timeout objects are a separate mechanism from `the timeoutLength`
	// above: each carries its own period in milliseconds, which can be shorter
	// than a frame, so they are checked here rather than once per frame.
	if (!_window->_playbackPaused)
		_movie->tickTimeouts();

	// Flash movies run at their own pace, between the frames of the Score
	if (!_window->_playbackPaused)
		updateFlashSprites();

	// Don't process frozen script if we use jump instructions
	// like "go to frame", or open a new movie.
	bool hasJump = (_nextFrame != 0) || !_window->_nextMovie.movie.empty();
	if ((g_director->getVersion() < 400) && hasJump)
		_skipIdle = true;

	if (!debugChannelSet(-1, kDebugFast)) {
		// end update cycle if we're still waiting for the next frame
		if (isWaitingForNextFrame()) {
			if (_movie->_videoPlayback) {
				updateWidgets(true);
				_window->render();
			}

			if (!hasJump) {
				processFrozenScripts();
			}
			return;
		}
	}

	// For previous frame
	if (!_window->_newMovieStarted && !_window->_playbackPaused) {
		// When Lingo::func_goto* is called, _nextFrame is set
		// and _skipFrameAdvance is set to true.
		// exitFrame is not called in this case.
		if (_haveInteractivity && !_window->_skipFrameAdvance && !_exitFrameCalled) {
			// Exit the current frame. This can include scopeless ScoreScripts.
			_movie->processEvent(kEventExitFrame);
			_exitFrameCalled = true;
			_skipIdle = false;
		}
	}

	// Check for delay
	if (g_system->getMillis() < _nextFrameDelay) {
		if (_movie->_videoPlayback) {
			updateWidgets(true);
			_window->render();
		}

		if (!hasJump || _nextFrame == _curFrameNumber) {
			processFrozenScripts();
		}

		return;
	}
	_nextFrameDelay = 0;

	// the exitFrame event handler may have stopped this movie
	if (_playState == kPlayStopped) {
		return;
	}

	// Kill behaviors if they are going to expire next frame
	if (!_window->_playbackPaused)
		killScriptInstances(_nextFrame ? _nextFrame : _curFrameNumber + 1);

	// change current frame and load frame data, if required
	updateCurrentFrame();

	// set the delay time/condition until the next frame
	updateNextFrameTime();

	debugC(1, kDebugEvents, "##############################");
	debugC(1, kDebugEvents, "###### Current frame: %d, time: %d", _curFrameNumber, g_system->getMillis(false));
	debugC(1, kDebugEvents, "##############################");
	g_debugger->frameHook();

	uint32 count = 0;

	if (_haveInteractivity) {
		// movie could have been stopped by a window switch or a debug flag
		if (_playState == kPlayStopped) {
			processFrozenScripts();
			return;
		}

		count = _window->frozenLingoStateCount();

		// Director 4 and below will allow infinite recursion via the perFrameHook.
		if (_version < kFileVer500) {
			// new frame, first call the perFrameHook (if one exists)
			if (!_window->_newMovieStarted && !_window->_playbackPaused) {
				// Call the perFrameHook as soon as a frame switch is done.
				// If there is a transition, the perFrameHook is called
				// after each transition subframe instead of here.
				if (_currentFrame->_mainChannels.transType == 0 && _currentFrame->_mainChannels.trans.isNull()) {
					_lingo->executePerFrameHook(_curFrameNumber, 0);
				}
			}
			if (_window->frozenLingoStateCount() > count)
				return;
		}

		// Check to see if we've hit the recursion limit
		if (_version >= kFileVer400 && _window->frozenLingoRecursionCount() >= 2) {
			debugC(1, kDebugEvents, "Score::update(): hitting D4 recursion depth limit, defrosting");
			processFrozenScripts(true);
			return;
		} else if (_window->frozenLingoStateCount() >= 64) {
			warning("Score::update(): Stopping runaway script recursion. By this point D3 will have run out of stack space");
			processFrozenScripts();
			return;
		}

		// Director 5 and above actually check for recursion for the perFrameHook.
		if (_version >= kFileVer500) {
			// new frame, first call the perFrameHook (if one exists)
			if (!_window->_newMovieStarted && !_window->_playbackPaused) {
				// Call the perFrameHook as soon as a frame switch is done.
				// If there is a transition, the perFrameHook is called
				// after each transition subframe instead of here.
				//
				// This also sends stepFrame message to actorList
				if (_currentFrame->_mainChannels.transType == 0 && _currentFrame->_mainChannels.trans.isNull()) {
					_lingo->executePerFrameHook(_curFrameNumber, 0);
				}
			}
			if (_window->frozenLingoStateCount() > count)
				return;
		}

		if (_version >= kFileVer600) {
			bool prevDis = _disableGoPlayUpdateStage;
			_disableGoPlayUpdateStage = true;

			// In Director 6, the event order per frame is:
			//   beginSprite → prepareFrame → (render) → enterFrame → exitFrame
			// createScriptInstances normally runs inside updateSprites (rendering),
			// which is too late for prepareFrame. We run it here first so that
			// the frame script channel instance (_scriptChannelScriptInstance) and
			// the sprite behavior _scriptInstanceList entries are populated when
			// prepareFrame fires.
			// The second call from updateSprites is harmless (guarded by _scriptInstanceList.size()).
			createScriptInstances(_curFrameNumber);

			// In D6 prepareFrame goes to every sprite behavior and then to the
			// frame and movie scripts; broadcastEvent() queues both. Many D6
			// titles (e.g. TKKG2's "SA" audio behavior) put their prepareFrame
			// handler on the frame script channel.
			_movie->broadcastEvent(kEventPrepareFrame);

			_disableGoPlayUpdateStage = prevDis;
		}
	}

	bool sound1Changed = true;
	bool sound2Changed = true;

	if (_version >= kFileVer500 && !_firstRun) {
		// We check if the sound channels have changed, and only restart
		// the sound if they have. Even if the sound was stopped
		//
		// We need to check _firstRun, because we come here with the
		// first frame already loaded.
		sound1Changed = _playedSound1 != _currentFrame->_mainChannels.sound1;
		sound2Changed = _playedSound2 != _currentFrame->_mainChannels.sound2;
	}
	_playedSound1 = _currentFrame->_mainChannels.sound1;
	_playedSound2 = _currentFrame->_mainChannels.sound2;

	_firstRun = false;

	// Force cursor update if a new movie's started.
	if (_window->_newMovieStarted)
		renderCursor(_movie->getWindow()->getMousePos(), true);

	_window->_newMovieStarted = false;

	if (!_haveInteractivity)
		return;

	// Window is drawn between the prepareFrame and enterFrame events (Lingo in a Nutshell, p.100)
	renderFrame(_curFrameNumber, kRenderModeNormal, sound1Changed, sound2Changed);

	// then call the stepMovie hook (if one exists)
	// D4 and above only call it if _allowOutdatedLingo is enabled.
	count = _window->frozenLingoStateCount();
	if (!_window->_playbackPaused && (_version < kFileVer400 || _movie->_allowOutdatedLingo)) {
		_movie->processEvent(kEventStepMovie);
	}
	// If this stepMovie call is frozen, drop the next enterFrame event
	if (_window->frozenLingoStateCount() > count)
		return;

	// If we've hit the recursion limit, don't enterFrame
	if (_version >= kFileVer400 && _window->frozenLingoRecursionCount() >= 2) {
		debugC(1, kDebugEvents, "Score::update: exiting early due to recursion depth limit");
		return;
	}

	// then call the enterFrame hook (if one exists)
	count = _window->frozenLingoStateCount();
	if (!_window->_playbackPaused) {
		_exitFrameCalled = false;
		if (_version >= kFileVer400) {
			_movie->processEvent(kEventEnterFrame);
		}
	}
	if (_window->frozenLingoStateCount() > count)
		return;

	// then execute any immediate scripts, i.e. handlers attached to sprites
	count = _window->frozenLingoStateCount();
	_lingo->executeImmediateScripts(_currentFrame);
	if (_window->frozenLingoStateCount() > count)
		return;

	// Attempt to thaw and continue any frozen execution after startMovie and enterFrame.
	// If they don't complete (i.e. another freezing event like a "go to frame"),
	// force another cycle of Score::update().
	if (!_nextFrame && _window->_nextMovie.movie.empty() && !processFrozenScripts())
		return;

	if (!_window->_playbackPaused) {
		if (_movie->_timeOutPlay)
			_movie->_lastTimeOut = _vm->getMacTicks();
	}

	// TODO Director 6 - another order
}

void Score::renderFrame(uint16 frameId, RenderMode mode, bool sound1Changed, bool sound2Changed) {
	// An embedded movie only refreshes its own channels for the host to
	// composite via getSubChannels(); it must never touch the shared window.
	if (_movie->_isEmbedded) {
		updateSprites(mode);
		return;
	}

	uint32 start = g_system->getMillis(false);
	// Force cursor update if a new movie's started.
	if (_window->_newMovieStarted)
		renderCursor(_movie->getWindow()->getMousePos(), true);

	// If we have transitions, sounds start in parallel
	playSoundChannel(false, sound1Changed, sound2Changed);

	if (_skipTransition) {
		incrementFilmLoops();
		_window->render();
		_skipTransition = false;
	} else if (_window->_playbackPaused) {
		updateSprites(mode);
		incrementFilmLoops();
		_window->render();
	} else if (!renderTransition(frameId, mode)) {
		bool skip = renderPrePaletteCycle(mode);
		setLastPalette();
		updateSprites(mode);
		incrementFilmLoops();
		_window->render();
		if (!skip)
			renderPaletteCycle(mode);
	}

	playQueuedSound(); // this is currently only used in FPlayXObj

	if (_cursorDirty) {
		renderCursor(_movie->getWindow()->getMousePos(), true);
		_cursorDirty = false;
	}
	uint32 end = g_system->getMillis(false);
	debugC(5, kDebugEvents, "Score::renderFrame() finished in %d millis", end - start);
}

bool Score::renderTransition(uint16 frameId, RenderMode mode) {
	Frame *currentFrame = _currentFrame;
	TransParams *tp = _window->_puppetTransition;

	if (tp) {
		setLastPalette();
		_window->playTransition(frameId, mode, tp->duration, tp->area, tp->chunkSize, tp->type, currentFrame->_mainChannels.scoreCachedPaletteId);
		delete _window->_puppetTransition;
		_window->_puppetTransition = nullptr;
		return true;
	} else if (currentFrame->_mainChannels.transType) {
		setLastPalette();
		_window->playTransition(frameId, mode, currentFrame->_mainChannels.transDuration, currentFrame->_mainChannels.transArea, currentFrame->_mainChannels.transChunkSize, currentFrame->_mainChannels.transType, currentFrame->_mainChannels.scoreCachedPaletteId);
		return true;
	} else if (!currentFrame->_mainChannels.trans.isNull()) {
		CastMember *member = _movie->getCastMember(currentFrame->_mainChannels.trans);
		if (member && member->_type == kCastTransition) {
			TransitionCastMember *trans = static_cast<TransitionCastMember *>(member);
			setLastPalette();
			_window->playTransition(frameId, mode, trans->_durationMillis, trans->_area, trans->_chunkSize, trans->_transType, currentFrame->_mainChannels.scoreCachedPaletteId);
			return true;
		}
	}
	return false;
}

// increment filmloops or movie cast members
void Score::incrementFilmLoops() {
	// Film loops do not advance while the movie is paused
	if (_window->_playbackPaused)
		return;

	// In D4, film loops freeze while an explicit jump holds the playhead on
	// one frame (a natural single-frame loop still advances them); D5+ always
	// animate. Movie cast members are independent and always keep running.
	bool filmLoopsFrozen = (_vm->getVersion() < 500 && _curFrameNumber == _filmLoopsLastFrame && _frameHeldByJump);
	if (!filmLoopsFrozen)
		_filmLoopsLastFrame = _curFrameNumber;

	for (auto &it : _channels) {
		if (!it->_sprite->_cast)
			continue;
		CastType type = it->_sprite->_cast->_type;

		if (type == kCastMovie) {
			// A movie cast member steps its own embedded score like a normal
			// movie, not the film loop flipbook.
			((MovieCastMember *)it->_sprite->_cast)->update();
		} else if (type == kCastBitmap && it->_sprite->_cast->_sourceType == kCastXtra) {
			DmWavesCastMember *waves = dynamic_cast<DmWavesCastMember *>(it->_sprite->_cast);
			if (waves && waves->step()) {
				it->replaceWidget(CastMemberID(), true);
				it->setNeedsDraw();
			}
		} else if (type == kCastFilmLoop && !filmLoopsFrozen) {
			FilmLoopCastMember *fl = ((FilmLoopCastMember *)it->_sprite->_cast);
			if (fl->_score && !fl->_score->_scoreCache.empty()) {
				// Director draws the cell the loop stands on and steps the
				// counter afterwards, so a freshly set counter owes its first
				// cell one turn on the Stage before it moves on.
				//
				// Measured in Director MX (D-5): a three-cell looping film
				// loop sampled over ten renders gives 1,2,3,1,2,3... with the
				// first render showing cell 1, and after the last cell it
				// comes back round to the first. This function runs just
				// before Window::render() at each of its call sites, so
				// letting the counter stand still the first time through
				// yields exactly that sequence; advancing right away showed
				// cell 2 first and never showed cell 1 at all until the loop
				// wrapped -- and a loop that does not repeat never showed it.
				if (!it->_filmLoopFrameShown) {
					it->_filmLoopFrameShown = true;
					continue;
				}

				if (fl->_looping) {
					it->_filmLoopFrame += 1;
					it->_filmLoopFrame %= fl->_score->_scoreCache.size();
				} else if (it->_filmLoopFrame < (fl->_score->_scoreCache.size() - 1)) {
					it->_filmLoopFrame += 1;
				}
			} else {
				warning("Score::incrementFilmLoops(): invalid film loop in castId %s", it->_sprite->_castId.asString().c_str());
			}
		}
	}
}

void Score::updateSprites(RenderMode mode, bool withClean, bool frameChanged) {
	if (_window->_newMovieStarted)
		mode = kRenderForceUpdate;

	debugC(5, kDebugImages, "Score::updateSprites(): starting render cycle, mode %d", mode);

	_movie->_videoPlayback = false;

	_movie->_currentKeyDownCastID = CastMemberID();
	_movie->_currentKeyDownSpriteScriptID = CastMemberID();
	_movie->_currentKeyDownSpriteImmediate = false;

	for (uint16 i = 0; i < _channels.size(); i++) {
		Channel *channel = _channels[i];
		Sprite *currentSprite = channel->_sprite;
		Sprite *nextSprite = _currentFrame->_sprites[i];

		// The score must be able to reclaim a channel from a stale auto-puppet. A Lingo
		// `set the member of sprite` (e.g. an unreleased hotspot/rollover "dummy"
		// graphic) auto-puppets the cast; isDirty(), setClean() and replaceSprite() all
		// then skip the cast for an auto-puppeted sprite, so the score's own sprite
		// would be blocked forever (TKKG5: the grandmother's gesture channel stuck on a
		// global dummy after a hotspot interaction). Dropping the auto-puppet here lets
		// the score's sprite take over.
		//
		// The reclaim is keyed on the channel's sprite span, not on the copy-back mask:
		// a channel that is not inside a live score span it already owns is fair game,
		// either because it has no span at all (a pure Lingo leftover, TKKG5) or because
		// the score just started a different one. A channel sitting inside its own,
		// unchanged span keeps the Lingo member -- the score is not asserting anything
		// new there. kSCBCastId alone must NOT be used for this: Score::loadFrame()
		// hands out a blanket kSCBNoMask on a backwards jump, so the bit is set for
		// every channel regardless of what the score actually says, which used to strip
		// the auto-puppet off untouched channels (TKKG4: the bar guests Sam Norton and
		// Elvis, set up in prepareMovie, vanished on the first backwards `go`). It is
		// kept as an additional guard only.
		//
		// Gated on frameChanged: a same-frame reload ("go to frame" loop) carries a
		// stale mask and span and must not clobber a live Lingo puppet (e.g. the TKKG5
		// member-card buttons). Explicit puppetSprite is always left untouched.
		bool autoPuppetContested = frameChanged && currentSprite && nextSprite &&
			!currentSprite->_puppet && currentSprite->_autoPuppet &&
			currentSprite->_castId != nextSprite->_castId;
		bool ownsLiveSpan = nextSprite && channel->_startFrame != -1 &&
			channel->_startFrame == nextSprite->_spriteInfo.startFrame;

		if (autoPuppetContested && !ownsLiveSpan && (nextSprite->_copyBackMask & kSCBCastId)) {
			// The other half of the puppet story: the score taking a channel back at a
			// frame boundary. Paired with the b_puppetSprite() lines, a run shows
			// whether a sprite that Lingo released is ever reclaimed, and when.
			debugC(3, kDebugEvents, "Score::updateSprites(): reclaiming auto-puppet on channel %d, cast %s -> %s, autoPuppet 0x%08x",
					i, currentSprite->_castId.asString().c_str(), nextSprite->_castId.asString().c_str(),
					currentSprite->_autoPuppet);
			currentSprite->_autoPuppet = 0;
		}

		// A channel the score never places a sprite in is not a channel Lingo can
		// draw into. Director 8 Demystified, under puppetSprite: "Puppeting is
		// still required when you want Lingo to control a sprite after the sprite
		// is no longer in the Score. Without puppeting, Lingo changes to a sprite
		// last only so long as the sprite is in the Score." A channel with no span
		// at all never has one, so an auto-puppeted member there shows nothing in
		// Director.
		//
		// TKKG 8's bar is written that way. One scene object serves all eight
		// variants of scene 80 and does
		//     sprite(53).member = member(91, "Sz80")
		// but only Sz80K1, T1, W1 and g1 carry a sprite in channel 53; G2, K2, T2
		// and W2 -- the one the player reaches -- do not. The line is dead code
		// there, and ScummVM painted the knot board (154x131) at the stage's top
		// left corner, clipped to 63x131 at 0,27: the white rectangle over the bar.
		//
		// The score's own span data is D6+, and below that startFrame is -1 for
		// every channel, so the test would throw out every Lingo-set sprite.
		// Explicit puppeting always wins, and a channel that is mid-span keeps
		// what it has -- that is the case the auto-puppet reclaim above covers.
		if (g_director->getVersion() >= 600 && currentSprite && nextSprite &&
				!currentSprite->_puppet && currentSprite->_autoPuppet &&
				!currentSprite->_castId.isNull() &&
				channel->_startFrame == -1 && nextSprite->_spriteInfo.startFrame == -1) {
			debugC(4, kDebugImages, "Score::updateSprites(): channel %d has no score sprite, dropping the Lingo member %s",
					i, currentSprite->_castId.asString().c_str());
			currentSprite->_autoPuppet = 0;
			currentSprite->setCast(CastMemberID(0, 0));
			// setCast() leaves the type alone for an empty member, and an empty
			// score channel reports kInactiveSprite.
			currentSprite->_spriteType = kInactiveSprite;
			channel->setDirty();
		}

		// widget content has changed and needs a redraw.
		// this doesn't include changes in dimension or position!
		bool widgetRedrawn = channel->updateWidget();

		if (channel->isActiveVideo()) {
			channel->updateVideoTime();
			_movie->_videoPlayback = true;
		}

		// A new score sprite span can begin on a channel without changing the cast
		// member or any visual field (e.g. TKKG5 Sz206's valve wheel: the decorative
		// span [50-50] is followed by span [51-59] carrying the #rad hotspot behaviors,
		// both member 51 at the same position). isDirty() only compares visual fields,
		// so it misses such a same-member span boundary; the partial setClean() path
		// then keeps the channel on the stale span with empty _behaviors and the hotspot
		// never instantiates. Detect it directly: the channel's current span start no
		// longer matches the span the freshly-read frame asserts for this channel.
		bool dirty = channel->isDirty(nextSprite);
		bool spanMismatch = g_director->getVersion() >= 600 && frameChanged && nextSprite && currentSprite &&
			channel->_startFrame != nextSprite->_spriteInfo.startFrame;
		// Don't force a puppeted sprite from the score (replaceSprite() would be a no-op
		// for it anyway, and the unmatched span would re-trigger every frame).
		bool spanStart = spanMismatch && !currentSprite->_puppet && !currentSprite->_autoPuppet;

		if (dirty || widgetRedrawn || mode == kRenderForceUpdate || spanStart) {

			if (currentSprite && currentSprite->_cast && currentSprite->_cast->_erase) {
				currentSprite->_cast->_erase = false;
				_movie->eraseCastMember(currentSprite->_castId);

				currentSprite->setCast(currentSprite->_castId);
				nextSprite->setCast(nextSprite->_castId);
			}

			// Only clean out the channel if we're moving to a different frame
			if (withClean)
				channel->setClean(nextSprite);
			// Check again to see if a video has just been started by setClean.
			if (channel->isActiveVideo())
				_movie->_videoPlayback = true;

			// flag channel for drawing
			channel->setNeedsDraw();

			// debugC() is an ordinary function, so C++ evaluates its arguments
			// whether or not the channel is switched on. Everything below is
			// only ever read by the message: a getBbox() and two
			// CastMemberID::asString(), each of which formats a Common::String
			// on the heap. That was paid for every dirty channel of every frame
			// -- one playthrough of TKKG 9 reaches this 30433 times, so roughly
			// 120000 string allocations thrown away again immediately.
			// debugChannelSet() is two comparisons and a hash lookup, so asking
			// first costs next to nothing.
			if (debugChannelSet(5, kDebugImages)) {
				if (currentSprite) {
					bool invalidCastMember = currentSprite->_spriteType == kCastMemberSprite && currentSprite->_cast == nullptr;
					Common::Rect bbox = channel->getBbox();
					debugC(5, kDebugImages,
						"Score::updateSprites(): CH: %-3d castId: %s invalid: %d [ink: %d, puppet: %d, moveable: %d, trails: %d, visible: %d] [bbox: %d,%d,%d,%d] [type: %d fg: %d bg: %d] [blend: %d thickness: 0x%02x hasBlend: %d] [script: %s]",
						i, currentSprite->_castId.asString().c_str(), invalidCastMember,
						currentSprite->_ink, currentSprite->_puppet, currentSprite->_moveable,
						currentSprite->_trails, channel->_visible,
						PRINT_RECT(bbox), currentSprite->_spriteType, currentSprite->_foreColor, currentSprite->_backColor,
						currentSprite->_blendAmount, currentSprite->_thickness,
						(currentSprite->_thickness & kTHasBlend) ? 1 : 0,
						currentSprite->_scriptId.asString().c_str());
				} else {
					debugC(5, kDebugImages, "Score::updateSprites(): CH: %-3d: No sprite", i);
				}
			}
		} else {
			channel->setClean(nextSprite, true);
		}

		// update editable text channel after we render the sprites. because for the current frame, we may get those sprites only when we finished rendering
		// (because we are creating widgets and setting active state when we rendering sprites)
		if (channel->isActiveText())
			_movie->_currentEditableTextChannel = i;
	}

	createScriptInstances(_curFrameNumber);

	// We've updated the channels from the frame, reset the copyback mask so that e.g.
	// disabling the puppet flag copies all the data as expected.
	for (auto &it : _currentFrame->_sprites) {
		it->_copyBackMask = static_cast<uint32>(kSCBNoMask);
	}
}

bool Score::renderPrePaletteCycle(RenderMode mode) {
	if (_puppetPalette)
		return false;

	// Skip this if we don't have a palette instruction
	CastMemberID currentPalette = _currentFrame->_mainChannels.palette.paletteId;
	if (currentPalette.isNull())
		return false;

	if (!_currentFrame->_mainChannels.palette.colorCycling &&
		!_currentFrame->_mainChannels.palette.overTime) {

		int frameRate = CLIP<int>(_currentFrame->_mainChannels.palette.speed, 1, 30);

		if (debugChannelSet(-1, kDebugFast))
			frameRate = 30;

		if (_vm->_fpsLimit)
			frameRate = MIN((int)_vm->_fpsLimit, frameRate);

		int frameDelay = 1000 / 60;
		int fadeFrames = kFadeColorFrames[frameRate - 1];
		if (_version >= kFileVer500)
			fadeFrames = kFadeColorFramesD5[frameRate - 1];
		byte calcPal[768];

		// Copy the current palette into the snapshot buffer
		memset(_paletteSnapshotBuffer, 0, 768);
		memcpy(_paletteSnapshotBuffer, _vm->getPalette(), _vm->getPaletteColorCount() * 3);
		PaletteV4 *destPal = _vm->getPalette(currentPalette);
		if (!destPal) {
			warning("Unable to fetch palette %s", currentPalette.asString().c_str());
			return false;
		}

		if (_currentFrame->_mainChannels.palette.normal) {
			// If the target palette ID is the same as the previous palette ID,
			// a normal fade is a no-op.
			if (_currentFrame->_mainChannels.palette.paletteId == _vm->_lastPalette) {
				return false;
			}

			// For fade palette transitions, the whole fade happens with
			// the previous frame's layout.
			debugC(2, kDebugImages, "Score::renderPrePaletteCycle(): fading palette to %s over %d frames", currentPalette.asString().c_str(), fadeFrames);
			for (int i = 0; i < fadeFrames; i++) {
				uint32 startTime = g_system->getMillis();
				lerpPalette(
					calcPal,
					_paletteSnapshotBuffer, 256,
					destPal->palette, destPal->length,
					i + 1,
					fadeFrames
				);
				_vm->setPalette(calcPal, 256);
				_vm->draw();
				if (_activeFade) {
					_activeFade = _soundManager->fadeChannels();
				}
				// On click, stop loop and reset palette
				if (_vm->processSysEvents(true)) {
					debugC(2, kDebugImages, "Score::renderPrePaletteCycle(): interrupted, setting palette to %s", currentPalette.asString().c_str());
					_vm->setPalette(currentPalette, "palette fade end");
					return true;
				}
				uint32 endTime = g_system->getMillis();
				int diff = (int)frameDelay - (int)(endTime - startTime);
				_vm->delayMillis(MAX(0, diff));
			}

		} else {
			// For fade to black and fade to white palette transitions,
			// the first half happens with the previous frame's layout.

			const byte *fadePal = nullptr;
			if (_currentFrame->_mainChannels.palette.fadeToBlack) {
				// Fade everything except color index 0 to black
				debugC(2, kDebugImages, "Score::renderPrePaletteCycle(): fading palette to black over %d frames", fadeFrames);
				fadePal = kBlackPalette;
			} else if (_currentFrame->_mainChannels.palette.fadeToWhite) {
				// Fade everything except color index 255 to white
				debugC(2, kDebugImages, "Score::renderPrePaletteCycle(): fading palette to white over %d frames", fadeFrames);
				fadePal = kWhitePalette;
			} else {
				// Shouldn't reach here
				return false;
			}

			for (int i = 0; i < fadeFrames; i++) {
				uint32 startTime = g_system->getMillis();
				lerpPalette(
					calcPal,
					_paletteSnapshotBuffer, 256,
					fadePal, 256,
					i + 1,
					fadeFrames
				);
				_vm->setPalette(calcPal, 256);
				_vm->draw();
				if (_activeFade) {
					_activeFade = _soundManager->fadeChannels();
				}
				// On click, stop loop and reset palette
				if (_vm->processSysEvents(true)) {
					debugC(2, kDebugImages, "Score::renderPrePaletteCycle(): interrupted, setting palette to %s", currentPalette.asString().c_str());
					_vm->setPalette(currentPalette, "palette fade end");
					return true;
				}
				uint32 endTime = g_system->getMillis();
				int diff = (int)frameDelay - (int)(endTime - startTime);
				_vm->delayMillis(MAX(0, diff));
			}
		}
	}
	return false;
}

void Score::setLastPalette() {
	if (_puppetPalette)
		return;

	bool isCachedPalette = false;
	CastMemberID currentPalette = _currentFrame->_mainChannels.palette.paletteId;
	// Director allows you to use palette IDs for cast members
	// that have long since been erased. Check all of them.
	if (!_vm->hasPalette(currentPalette))
		currentPalette = CastMemberID();
	// Palette not specified in the frame
	if (currentPalette.isNull()) {
		// Use the score cached palette ID
		isCachedPalette = true;
		currentPalette = _currentFrame->_mainChannels.scoreCachedPaletteId;
		if (!_vm->hasPalette(currentPalette))
			currentPalette = CastMemberID();
		// Neither the frame nor the cached score palette specify anything for
		// this frame. In Director the palette in effect simply carries over
		// until a palette-channel change, so keep the last applied palette
		// instead of reverting to the movie default. Reverting would reset
		// every static frame to the (often bogus -1/system) default and drop
		// the scene palette that was set on the prior palette-change frame --
		// which is what turned the jewels1 scenes green: the scene palette
		// only appears on the change frame, and Frame::reset() clears
		// scoreCachedPaletteId on every loop/rewind.
		if (currentPalette.isNull())
			return;
	}

	// The resolved palette can still be the bogus {castLib 0, negative member}
	// value (e.g. via the movie default palette, which is often {-1,0} for these
	// scene movies). That is not a real palette; switching to it would display
	// the scene with the wrong (Mac system) palette. Keep the palette currently
	// in effect instead.
	if (currentPalette.castLib == 0 && currentPalette.member < 0)
		return;

	// If the palette is defined in the frame and doesn't match
	// the current one, set it
	bool paletteChanged = (currentPalette != _vm->_lastPalette) && (!currentPalette.isNull());
	if (paletteChanged) {
		debugC(2, kDebugImages, "Score::setLastPalette(): palette changed to %s, from %s", currentPalette.asString().c_str(), isCachedPalette ? "cache" :"frame");
		_vm->_lastPalette = currentPalette;
		_paletteTransitionIndex = 0;

		// Switch to a new palette immediately if:
		// - this is color cycling mode, or
		// - the cached palette ID is different (i.e. we jumped in the score), or
		// - this is a normal (non-fade) palette set from the frame.
		//
		// In all these cases the whole stage must be re-rendered against the new
		// palette. Otherwise only the per-frame dirty rectangles (e.g. a moving
		// character) get the new palette while the static background keeps the old
		// one, which shows up as a brighter/mismatched rectangle around the moving
		// sprite (observed in TKKG1/TKKG2 when a figure carrying its own palette
		// "member 1 of castLib 2" walks into the scene).
		if (_currentFrame->_mainChannels.palette.colorCycling || isCachedPalette
				|| _currentFrame->_mainChannels.palette.normal) {
			_vm->setPalette(_vm->_lastPalette, "frame palette change");
			// Force a full-stage redraw so the background is re-rendered with the
			// new palette, not just the dirty rectangles.
			_window->_resetScreen = true;

			// Palette indices are turned into screen colours where they are read
			// -- Frame::readSprite() for sprite fore/back colours, loadArchive()
			// for the stage colour -- and never again. A frame read before this
			// point therefore still shows what the *previous* palette made of
			// its indices, which for the first frame of a movie is the palette
			// the movie before it left behind. Name the stage colour, the one
			// index every scene shows at full size, so the effect is visible in
			// a log instead of only on screen.
			if (_movie && _movie->getCast()) {
				uint32 restaged = Movie::configStageColor(_movie->getCast());
				if (restaged != _movie->_stageColor)
					debugC(2, kDebugImages, "Score::setLastPalette(): stage colour index %d was resolved to 0x%08x under the old palette, but is 0x%08x under %s",
							_movie->getCast()->_stageColor, _movie->_stageColor, restaged, currentPalette.asString().c_str());
			}
		}
	}

}

bool Score::isPaletteColorCycling() {
	return _currentFrame->_mainChannels.palette.colorCycling;
}

void Score::renderPaletteCycle(RenderMode mode) {
	if (_puppetPalette)
		return;

	// If the palette is defined in the frame and doesn't match
	// the current one, set it
	CastMemberID currentPalette = _currentFrame->_mainChannels.palette.paletteId;
	if (currentPalette.isNull())
		return;

	// For palette cycling, the only thing that is checked is if
	// the palette ID is the same. Different cycling configs with
	// the same palette ID will persist any mutated state.
	// e.g. if you use overTime to cycle the palette partially
	// through a cycle, then switch to doing a full color cycle
	// on the same palette, it will not reset and the weird
	// offset will remain.

	// Cycle speed in FPS
	int speed = _currentFrame->_mainChannels.palette.speed;
	if (speed == 0)
		return;

	// Apply the global FPS limit if required
	if (_vm->_fpsLimit)
		speed = MIN((int)_vm->_fpsLimit, speed);

	if (debugChannelSet(-1, kDebugFast))
		speed = 30;

	// 30 (the maximum) is actually unbounded
	int delay = speed == 30 ? 10 : 1000 / speed;
	if (_currentFrame->_mainChannels.palette.colorCycling) {
		// Cycle the colors of a chosen palette
		int firstColor = _currentFrame->_mainChannels.palette.firstColor;
		int lastColor = _currentFrame->_mainChannels.palette.lastColor;

		if (_currentFrame->_mainChannels.palette.overTime) {
			// Do a single color step in one frame transition
			debugC(2, kDebugImages, "Score::renderPaletteCycle(): color cycle palette %s, from colors %d to %d, by 1 frame", currentPalette.asString().c_str(), firstColor, lastColor);
			_vm->shiftPalette(firstColor, lastColor, false);
			_vm->draw();
		} else {
			// Short circuit for few frames renderer
			if (debugChannelSet(-1, kDebugFast)) {
				_vm->setPalette(currentPalette, "colour cycling end");
				return;
			}

			// Do a full color cycle in one frame transition
			int steps = lastColor - firstColor + 1;
			debugC(2, kDebugImages, "Score::renderPaletteCycle(): color cycle palette %s, from colors %d to %d, over %d steps %d times (delay: %d ms)", currentPalette.asString().c_str(), firstColor, lastColor, steps, _currentFrame->_mainChannels.palette.cycleCount, delay);
			for (int i = 0; i < _currentFrame->_mainChannels.palette.cycleCount; i++) {
				for (int j = 0; j < steps; j++) {
					uint32 startTime = g_system->getMillis();
					_vm->shiftPalette(firstColor, lastColor, false);
					_vm->draw();
					if (_activeFade) {
						_activeFade = _soundManager->fadeChannels();
					}
					// On click, stop loop and reset palette
					if (_vm->processSysEvents(true)) {
						_vm->setPalette(currentPalette, "colour cycling end");
						return;
					}
					uint32 endTime = g_system->getMillis();
					int diff = (int)delay - (int)(endTime - startTime);
					_vm->delayMillis(MAX(0, diff));
				}
				if (_currentFrame->_mainChannels.palette.autoReverse) {
					for (int j = 0; j < steps; j++) {
						uint32 startTime = g_system->getMillis();
						_vm->shiftPalette(firstColor, lastColor, true);
						_vm->draw();
						if (_activeFade) {
							_activeFade = _soundManager->fadeChannels();
						}
						// On click, stop loop and reset palette
						if (_vm->processSysEvents(true)) {
							_vm->setPalette(currentPalette, "colour cycling end");
							return;
						}
						uint32 endTime = g_system->getMillis();
						int diff = (int)delay - (int)(endTime - startTime);
						_vm->delayMillis(MAX(0, diff));
					}
				}
			}
		}
	} else {
		// Transition from the current palette to a new palette
		PaletteV4 *destPal = _vm->getPalette(currentPalette);
		if (!destPal) {
			warning("Score::renderPaletteCycle(): no match for palette id %s", currentPalette.asString().c_str());
			return;
		}
		int frameCount = _currentFrame->_mainChannels.palette.frameCount;
		byte calcPal[768];

		if (_currentFrame->_mainChannels.palette.overTime) {
			// Transition over a series of frames
			if (_paletteTransitionIndex == 0) {
				// Copy the current palette into the snapshot buffer
				memset(_paletteSnapshotBuffer, 0, 768);
				memcpy(_paletteSnapshotBuffer, _vm->getPalette(), _vm->getPaletteColorCount() * 3);
				debugC(2, kDebugImages, "Score::renderPaletteCycle(): fading palette to %s over %d frames", currentPalette.asString().c_str(), frameCount);
			}

			if (_currentFrame->_mainChannels.palette.normal) {
				// Fade the palette directly to the new palette
				lerpPalette(
					calcPal,
					_paletteSnapshotBuffer, 256,
					destPal->palette, destPal->length,
					_paletteTransitionIndex + 1,
					frameCount
				);
			} else {
				// Fade the palette to an intermediary color (black or white),
				// then to the new palette
				int halfway = frameCount / 2;

				const byte *fadePal = nullptr;
				if (_currentFrame->_mainChannels.palette.fadeToBlack) {
					// Fade everything except color index 0 to black
					fadePal = kBlackPalette;
				} else if (_currentFrame->_mainChannels.palette.fadeToWhite) {
					// Fade everything except color index 255 to white
					fadePal = kWhitePalette;
				} else {
					// Shouldn't reach here
					return;
				}

				if (_paletteTransitionIndex < halfway) {
					lerpPalette(
						calcPal,
						_paletteSnapshotBuffer, 256,
						fadePal, 256,
						_paletteTransitionIndex + 1,
						halfway
					);
				} else {
					lerpPalette(
						calcPal,
						fadePal, 256,
						destPal->palette, destPal->length,
						_paletteTransitionIndex - halfway + 1,
						frameCount - halfway
					);
				}
			}
			_vm->setPalette(calcPal, 256);
			_paletteTransitionIndex++;
			_paletteTransitionIndex %= frameCount;
		} else {
			// Short circuit for fast renderer
			if (debugChannelSet(-1, kDebugFast)) {
				debugC(2, kDebugImages, "Score::renderPaletteCycle(): setting palette to %s", currentPalette.asString().c_str());
				_vm->setPalette(currentPalette, "palette transition end");
				return;
			}

			// Do a full cycle in one frame transition
			// For normal mode, we've already faded the palette in renderPrePaletteCycle
			if (!_currentFrame->_mainChannels.palette.normal) {
				const byte *fadePal = nullptr;
				if (_currentFrame->_mainChannels.palette.fadeToBlack) {
					// Fade everything except color index 0 to black
					fadePal = kBlackPalette;
				} else if (_currentFrame->_mainChannels.palette.fadeToWhite) {
					// Fade everything except color index 255 to white
					fadePal = kWhitePalette;
				} else {
					// Shouldn't reach here
					return;
				}
				int frameRate = CLIP<int>(_currentFrame->_mainChannels.palette.speed, 1, 30);

				if (debugChannelSet(-1, kDebugFast))
					frameRate = 30;

				if (_vm->_fpsLimit)
					frameRate = MIN((int)_vm->_fpsLimit, frameRate);

				int frameDelay = 1000 / 60;
				int fadeFrames = kFadeColorFrames[frameRate - 1];
				if (_version >= kFileVer500)
					fadeFrames = kFadeColorFramesD5[frameRate - 1];

				// Wait for a fixed time
				_vm->setPalette(fadePal, 256);
				_vm->draw();
				for (int i = 0; i < kFadeColorWait; i++) {
					uint32 startTime = g_system->getMillis();
					if (_activeFade) {
						_activeFade = _soundManager->fadeChannels();
					}
					// On click, stop loop and reset palette
					if (_vm->processSysEvents(true)) {
						debugC(2, kDebugImages, "Score::renderPaletteCycle(): interrupted, setting palette to %s", currentPalette.asString().c_str());
						_vm->setPalette(currentPalette, "palette fade end");
						return;
					}
					uint32 endTime = g_system->getMillis();
					int diff = (int)frameDelay - (int)(endTime - startTime);
					_vm->delayMillis(MAX(0, diff));
				}

				debugC(2, kDebugImages, "Score::renderPaletteCycle(): fading palette to %s over %d frames", currentPalette.asString().c_str(), fadeFrames);

				for (int i = 0; i < fadeFrames; i++) {
					uint32 startTime = g_system->getMillis();
					lerpPalette(
						calcPal,
						fadePal, 256,
						destPal->palette, destPal->length,
						i + 1,
						fadeFrames
					);
					_vm->setPalette(calcPal, 256);
					_vm->draw();
					if (_activeFade) {
						_activeFade = _soundManager->fadeChannels();
					}
					// On click, stop loop and reset palette
					if (_vm->processSysEvents(true)) {
						debugC(2, kDebugImages, "Score::renderPaletteCycle(): interrupted, setting palette to %s", currentPalette.asString().c_str());
						_vm->setPalette(currentPalette, "palette transition end");
						return;
					}
					uint32 endTime = g_system->getMillis();
					int diff = (int)frameDelay - (int)(endTime - startTime);
					_vm->delayMillis(MAX(0, diff));
				}

			}
		}
	}
}

void Score::renderCursor(Common::Point pos, bool forceUpdate) {
	if (Director::DT::isMouseInputIgnored()) {
		pos = _movie->_lastMousePos;
	}

	if (_window != _vm->getCursorWindow()) {
		// The cursor is outside of this window.
		return;
	}

	if (_waitForClick) {
		_vm->setCursor(_waitForClickCursor ? kCursorMouseDown : kCursorMouseUp);
		return;
	}

	if (!_channels.empty() && _playState != kPlayStopped) {
		uint spriteId = 0;

		for (int i = _channels.size() - 1; i >= 0; i--) {
			CollisionTest test = _channels[i]->isMouseIn(pos);
			if (test == kCollisionYes && !_channels[i]->_cursor.isEmpty()) {
				spriteId = i;
				break;
			} else if (test == kCollisionHole) {
				break;
			}
		}

		if (!_channels[spriteId]->_cursor.isEmpty()) {
			if (!forceUpdate && _currentCursor == _channels[spriteId]->_cursor)
				return;

			// try to use the cursor read from exe file.
			// currently, we are using mac arrow to represent custom win cursor since we didn't find where it stores. So i comment it out here.
//			if (_vm->getPlatform() == Common::kPlatformWindows && _channels[spriteId]->_cursor._cursorType == Graphics::kMacCursorCustom)
//				_vm->_wm->replaceCursor(_channels[spriteId]->_cursor._cursorType, _vm->_winCursor[_channels[spriteId]->_cursor._cursorResId]);
			_vm->_wm->replaceCursor(_channels[spriteId]->_cursor._cursorType, &_channels[spriteId]->_cursor);
			_currentCursor = _channels[spriteId]->_cursor.getRef();
			return;
		}
	}

	if (!forceUpdate && _currentCursor == _defaultCursor)
		return;

	_vm->_wm->replaceCursor(_defaultCursor._cursorType, &_defaultCursor);
	_currentCursor = _defaultCursor.getRef();
}

void Score::clickFlashSprites(const Common::Point &pos, bool release) {
	// The topmost Flash sprite under the mouse gets the click
	for (int i = _channels.size() - 1; i >= 0; i--) {
		Channel *channel = _channels[i];
		CastMember *cast = channel->_sprite->_cast;
		if (!cast || cast->_type != kCastXtra || channel->isMouseIn(pos) != kCollisionYes)
			continue;

		FlashXtraCastMember *flash = dynamic_cast<FlashXtraCastMember *>(cast);
		// A vector shape has no buttons and does not hide those below
		if (flash && !flash->_vectorShape) {
			flash->mouseButton(channel, pos, release);
			return;
		}
	}
}

void Score::moveFlashSprites(const Common::Point &pos) {
	for (uint16 i = 0; i < _channels.size(); i++) {
		CastMember *cast = _channels[i]->_sprite->_cast;
		if (!cast || cast->_type != kCastXtra || !_channels[i]->_flash)
			continue;
		FlashXtraCastMember *flash = dynamic_cast<FlashXtraCastMember *>(cast);
		if (flash)
			flash->mouseMove(_channels[i], pos);
	}
}

// Every Flash sprite hears the keys; Director has no keyboard focus for them
void Score::keyFlashSprites(const Common::KeyState &key, bool down) {
	for (uint16 i = 0; i < _channels.size(); i++) {
		CastMember *cast = _channels[i]->_sprite->_cast;
		if (!cast || cast->_type != kCastXtra || !_channels[i]->_flash)
			continue;
		FlashXtraCastMember *flash = dynamic_cast<FlashXtraCastMember *>(cast);
		if (flash)
			flash->keyEvent(_channels[i], key, down);
	}
}

static FlashXtraCastMember *getFlashMember(Channel *channel) {
	CastMember *cast = channel->_sprite ? channel->_sprite->_cast : nullptr;
	return cast && cast->_type == kCastXtra ? dynamic_cast<FlashXtraCastMember *>(cast) : nullptr;
}

void Score::deliverFlashUrls() {
	for (uint16 i = 0; i < _channels.size(); i++) {
		FlashXtraCastMember *flash = getFlashMember(_channels[i]);
		if (flash)
			flash->deliverUrls(_channels[i], i);
	}
}

void Score::updateFlashSprites() {
	// Everything the movies have to tell Lingo arrives before they are drawn,
	// as getURL does in Director. Opening the navigation bar of Kommissar
	// Kugelblitz shows all it can hold and asks Lingo, item by item, to hide
	// what the player does not have yet. With a picture drawn between any two
	// answers the items flashed up and went out one after the other.
	deliverFlashUrls();

	for (uint16 i = 0; i < _channels.size(); i++) {
		FlashXtraCastMember *flash = getFlashMember(_channels[i]);
		// A sprite that no longer shows a movie takes its sounds with it
		if (flash)
			flash->update(_channels[i]);
		else
			_channels[i]->_flash.reset();
	}

	deliverFlashUrls();

	bool changed = false;
	for (uint16 i = 0; i < _channels.size(); i++) {
		Channel *channel = _channels[i];
		FlashXtraCastMember *flash = getFlashMember(channel);
		if (flash && flash->needsRedraw(channel)) {
			channel->replaceWidget(CastMemberID(), true);
			channel->setNeedsDraw();
			changed = true;
		}
	}

	if (changed)
		_window->render();
}

void Score::updateWidgets(bool hasVideoPlayback) {
	for (uint16 i = 0; i < _channels.size(); i++) {
		Channel *channel = _channels[i];
		CastMember *cast = channel->_sprite->_cast;
		if (hasVideoPlayback)
			channel->updateVideoTime();
		if (cast && (cast->_type != kCastDigitalVideo || hasVideoPlayback) && cast->isModified()) {
			channel->replaceWidget();
			channel->setNeedsDraw();
		}
	}
}

void Score::invalidateRectsForMember(CastMember *member) {
	for (uint16 i = 0; i < _channels.size(); i++) {
		Channel *channel = _channels[i];
		if (channel->_sprite->_cast == member) {
			channel->setDirty();
		}
	}
}

bool Score::checkShotSimilarity(const Graphics::Surface *oldSurface, const Graphics::Surface *newSurface) {
	if (oldSurface->w != newSurface->w || oldSurface->h != newSurface->h || oldSurface->format != newSurface->format) {
		warning("BUILDBOT: Score::checkShotSimilarity(): Dimensions or format do not match");
		return false;
	}

	uint32 absolute_pixel_differences = 0;
	uint32 different_pixel_count = 0;
	uint32 total_pixel_count = oldSurface->w * oldSurface->h;

	for (int y = 0; y < oldSurface->h; y++) {
		const uint32 *oldPtr = (const uint32 *)oldSurface->getBasePtr(0, y);
		const uint32 *newPtr = (const uint32 *)newSurface->getBasePtr(0, y);

		for (int x = 0; x < oldSurface->w; x++) {
			uint32 newColor = *newPtr++;
      		uint32 oldColor = *oldPtr++;

			if (newColor != oldColor) {
				absolute_pixel_differences++;

				for (int c = 0; c < 4; c++) {
					if (ABS<int32>((newColor & 0xFF) - (oldColor & 0xFF)) > kShotColorDiffThreshold) {
						different_pixel_count++;
						break;
					}

					newColor >>= 8;
					oldColor >>= 8;
				}
			}
		}
	}

	// Check 1: If two images are absolutely same, we don't need to check further
	if (absolute_pixel_differences == 0) {
		return true;
	}

	// Check 2: Images are different, but the difference can be small enough to be in threshold
	Common::Rational difference_percentage = Common::Rational(different_pixel_count, total_pixel_count);
	if (difference_percentage > kShotPercentPixelThreshold)
		warning("BUILDBOT: Score::checkShotSimilarity(): Screenshot is %d%% different from previous one, threshold is %d percent", difference_percentage.getNumerator() * 100 / difference_percentage.getDenominator(), kShotPercentPixelThreshold);

	return false;
}

void Score::screenShot() {
#ifndef USE_PNG
		warning("Screenshot requested, but PNG support is not compiled in");

		return;
#else

	Graphics::Surface rawSurface = _window->getSurface()->rawSurface();
	const Graphics::PixelFormat requiredFormat_4byte = Graphics::PixelFormat::createFormatRGBA32();
	Graphics::Surface *newSurface = rawSurface.convertTo(requiredFormat_4byte, _vm->getPalette());

	Common::String currentPath = _vm->getCurrentPath().c_str();
	Common::replace(currentPath, Common::String(_vm->_dirSeparator), "-"); // exclude dir separator from screenshot filename prefix
	Common::String prefix = Common::String::format("%s%s", currentPath.c_str(), Common::punycode_encodefilename(_movie->getMacName()).c_str());
	Common::Path filename = dumpScriptName(prefix.c_str(), kMovieScript, _vm->_framesRan, "png");

	const char *buildNumber = getenv("BUILD_NUMBER");

	// If we are not inside of buildbot, we just dump it
	if (buildNumber && ConfMan.hasKey("screenshotpath")) {
		// The filename is in the form:
		// ./dumps/theapartment/25/xn--Main Menu-zd0e-19.png

		Common::Path buildDir(Common::String::format("%s/%s", ConfMan.get("screenshotpath").c_str(),
			_vm->getTargetName().c_str()), '/');

		// We run for the first time, let's check if we had the directory previously
		if (_previousBuildBotBuild == -1) {
			Common::FSNode dir(buildDir);

			if (!dir.exists())
				_previousBuildBotBuild = 0; // We will skip attempts to search screenshots
			else
				_previousBuildBotBuild = atoi(buildNumber) - 1;
		}

		int prevbuild = _previousBuildBotBuild;

		// Now we try to find any previous dump
		while (prevbuild > 0) {
			filename = buildDir.join(Common::Path(Common::String::format("%d/%s-%d.png", prevbuild, prefix.c_str(), _vm->_framesRan), '/'));

			Common::FSNode fs(filename);

			if (fs.exists())
				break;

			prevbuild--;
		}

		// We found a previous screenshot. Let's compare it
		if (prevbuild > 0) {
			Common::FSNode fs(filename);
			Image::PNGDecoder decoder;
			Common::SeekableReadStream *stream = fs.createReadStream();

			if (stream && decoder.loadStream(*stream)) {
				if (checkShotSimilarity(decoder.getSurface(), newSurface)) {
					warning("Screenshot is equal to previous one, skipping: %s", filename.toString(Common::Path::kNativeSeparator).c_str());
					newSurface->free();
					delete newSurface;
					delete stream;
					return;
				}
			} else {
				warning("Error loading previous screenshot %s", filename.toString(Common::Path::kNativeSeparator).c_str());
			}

			delete stream;
		}

		// We are here because we either have nothing to compare with or
		// the screenshot was different from the previous one.
		//
		// Regenerate file name with the correct build number
		filename = buildDir.join(Common::Path(Common::String::format("%s/%s-%d.png", buildNumber, prefix.c_str(), _vm->_framesRan), '/'));
	}

	Common::DumpFile screenshotFile;
	if (screenshotFile.open(filename, true)) {
		debug("Dumping screenshot to %s", filename.toString(Common::Path::kNativeSeparator).c_str());

		Image::writePNG(screenshotFile, *newSurface);
	} else {
		warning("Cannot write screenshot to %s", filename.toString(Common::Path::kNativeSeparator).c_str());
	}

	newSurface->free();
	delete newSurface;

#endif // USE_PNG
}

uint16 Score::getSpriteIDOfActiveWidget() {
	Graphics::MacWidget *active = _vm->_wm->getActiveWidget();
	if (!active)
		return 0;
	for (int i = _channels.size() - 1; i >= 0; i--) {
		if (active == _channels[i]->_widget)
			return i;
	}
	return 0;
}

uint16 Score::getSpriteIDFromPos(Common::Point pos) {
	for (int i = _channels.size() - 1; i >= 0; i--) {
		CollisionTest test = _channels[i]->isMouseIn(pos);
		if (test == kCollisionYes)
			return i;
		else if (test == kCollisionHole)
			break;
	}

	return 0;
}

// In D6+ a sprite's behaviors are stored per frame: Score::loadFrameSpriteDetails()
// only fills Sprite::_behaviors on frames that carry a sprite-list index (the span
// keyframe), and Sprite::replaceFrom() copies that empty list into the persistent
// channel sprite on every continuation frame. The instantiated behaviors, however,
// live on Channel::_scriptInstanceList for the whole span (created at the span start,
// destroyed by killScriptInstances() at the span end). So on a continuation frame the
// channel still has live, mouse-handling behaviors even though _sprite->_behaviors is
// empty -- and Sprite::respondsToMouse()/isActive() (which consult _behaviors) wrongly
// report the sprite as inert, making a click there fall through.
//
// The event dispatch (queueEvent()/resolveScriptEvent()) already treats
// _scriptInstanceList as the source of truth, so the helper below aligns the hit
// test with it: a channel that carries live behavior instances is clickable anywhere
// within the behavior sprite's span, not just on the keyframe.
//
// As with Sprite::respondsToMouse(), only instances that actually define a mouse
// handler count. A behavior with e.g. only an on beginSprite handler must not capture
// clicks, or the dispatcher would drop the resolved event and the click would never
// reach a lower click-catcher sprite (e.g. TKKG5 Sz140's box-pushing playfield).
// Rollover handlers are left out when only clicks count, for the reason
// Sprite::scriptHandlesClick() sets out: a rollover sprite is not a click
// target, and treating it as one swallows the click meant for the sprite
// beneath it.
static bool instancesHandleMouse(Channel *channel, bool clicksOnly) {
	static const LEvent clickEvents[] = { kEventMouseDown, kEventMouseUp, kEventMouseUpOutSide };
	static const LEvent rollOverEvents[] = { kEventMouseWithin, kEventMouseEnter, kEventMouseLeave };
	for (uint i = 0; i < channel->_scriptInstanceList.size(); i++) {
		const Datum &scriptInstance = channel->_scriptInstanceList[i];
		if (scriptInstance.type != OBJECT || !scriptInstance.u.obj)
			continue;
		for (int j = 0; j < ARRAYSIZE(clickEvents); j++) {
			const char *name = g_lingo->_eventHandlerTypes[clickEvents[j]];
			if (name && scriptInstance.u.obj->getMethod(name).type != VOIDSYM)
				return true;
		}
		if (clicksOnly)
			continue;
		for (int j = 0; j < ARRAYSIZE(rollOverEvents); j++) {
			const char *name = g_lingo->_eventHandlerTypes[rollOverEvents[j]];
			if (name && scriptInstance.u.obj->getMethod(name).type != VOIDSYM)
				return true;
		}
	}
	return false;
}

uint16 Score::getMouseSpriteIDFromPos(Common::Point pos) {
	for (int i = _channels.size() - 1; i >= 0; i--) {
		CollisionTest test = _channels[i]->isMouseIn(pos);
		if (test == kCollisionYes && (_channels[i]->_sprite->respondsToMouse() || instancesHandleMouse(_channels[i], false)))
			return i;
		else if (test == kCollisionHole)
			break;
	}

	return 0;
}

// The same walk, but for a click: it stops at the topmost sprite that handles
// clicks and runs past the ones that only roll over. Measured in Director MX
// (D-7f) -- see Sprite::scriptHandlesClick().
uint16 Score::getClickSpriteIDFromPos(Common::Point pos) {
	for (int i = _channels.size() - 1; i >= 0; i--) {
		CollisionTest test = _channels[i]->isMouseIn(pos);
		if (test == kCollisionYes && (_channels[i]->_sprite->respondsToClick() || instancesHandleMouse(_channels[i], true)))
			return i;
		else if (test == kCollisionHole)
			break;
	}

	return 0;
}

uint16 Score::getActiveSpriteIDFromPos(Common::Point pos) {
	for (int i = _channels.size() - 1; i >= 0; i--) {
		CollisionTest test = _channels[i]->isMouseIn(pos);
		if (test == kCollisionYes && (_channels[i]->_sprite->isActive() || !_channels[i]->_scriptInstanceList.empty()))
			return i;
		else if (test == kCollisionHole)
			break;
	}
	return 0;
}

bool Score::checkSpriteRollOver(uint16 spriteId, Common::Point pos) {
	if (_channels[spriteId]->getRollOverBbox().contains(pos))
		return true;

	return false;
}

uint16 Score::getRollOverSpriteIDFromPos(Common::Point pos) {
	for (int i = _channels.size() - 1; i >= 0; i--) {
		// D4 and below: rollOver() checks against the sprite's last non-zero
		// contents even after the score cleared it (getRollOverBbox() keeps that
		// quirk), so keep the plain bounding-box test there.
		if (g_director->getVersion() < 500) {
			if (_channels[i]->getRollOverBbox().contains(pos))
				return i;
			continue;
		}

		// D5+: use the same visibility- and matte-aware hit test as every other
		// sprite lookup (getSpriteIDFromPos/getMouseSpriteIDFromPos). A raw
		// bounding-box test would also match invisible full-stage catch sprites
		// (e.g. TKKG6's HME city map layers an invisible matte bitmap and an
		// invisible full-screen shape on the two topmost channels), so rollOver()
		// returned one of those instead of the real hotspot underneath -- and the
		// map's rollover behavior copies `the loc of sprite (rollOver())` onto the
		// preview sprite, which then rendered at the wrong position.
		CollisionTest test = _channels[i]->isMouseIn(pos);
		if (test == kCollisionYes)
			return i;
		else if (test == kCollisionHole)
			break;
	}

	return 0;
}


Common::Array<Channel *> Score::getSpriteIntersections(const Common::Rect &r) {
	Common::Array<Channel *> intersections;
	Common::Array<Channel *> appendix;

	for (uint i = 0; i < _channels.size(); i++) {
		if (!_channels[i]->isEmpty() && !r.findIntersectingRect(_channels[i]->getBbox()).isEmpty()) {
			// Editable text sprites will (more or less) always be rendered in front of other sprites,
			// regardless of their order in the channel list.
			if (_channels[i]->getEditable()) {
				appendix.push_back(_channels[i]);
			} else {
				intersections.push_back(_channels[i]);
			}
		}
	}
	for (auto &ch : appendix) {
		intersections.push_back(ch);
	}

	return intersections;
}

uint16 Score::getSpriteIdByMemberId(CastMemberID id) {
	for (uint i = 0; i < _channels.size(); i++)
		if (_channels[i]->_sprite->_castId == id)
			return i;

	return 0;
}

Common::Rect Score::getChannelDirtyRectBounds() {
	// if we've just started a new movie, we need to redraw everything.
	if (_window->_newMovieFirstDraw) {
		return _window->_window->getInnerDimensions();
	}
	Common::Array<Common::Rect> dirtyRects;
	for (auto &it : _channels) {
		if (it->_needsDraw) {
			if (!it->_lastRenderedBbox.isEmpty())
				dirtyRects.push_back(it->_lastRenderedBbox);
			Common::Rect bbox = it->getBbox();
			if (!bbox.isEmpty())
				dirtyRects.push_back(bbox);
		}
	}

	Common::Rect result;
	if (dirtyRects.size() == 0)
		return result;
	result = Common::Rect(dirtyRects.front());
	for (auto &r : dirtyRects) {
		result.extend(r);
	}
	return result;
}

bool Score::refreshPointersForCastMemberID(CastMemberID id) {
	// FIXME: This can be removed once Sprite is refactored to not
	// keep a pointer to a CastMember.
	bool hit = false;
	for (auto &it : _channels) {
		if (it->_sprite->_castId == id) {
			it->_sprite->_cast = nullptr;
			it->setCast(id);
			hit = true;
		}
	}

	for (auto &it : _currentFrame->_sprites) {
		if (it->_castId == id) {
			it->_cast = nullptr;
			it->setCast(id);
			hit = true;
		}
	}
	return hit;
}

bool Score::refreshPointersForCastLib(uint16 castLib) {
	// FIXME: This can be removed once Sprite is refactored to not
	// keep a pointer to a CastMember.
	bool hit = false;
	for (auto &it : _channels) {
		if (it->_sprite->_castId.castLib == castLib) {
			it->_sprite->_cast = nullptr;
			it->setCast(it->_sprite->_castId);
			hit = true;
		}
	}

	// The frame may not be loaded yet, e.g. when Lingo swaps a cast lib
	// before the score started playing.
	if (!_currentFrame)
		return hit;

	for (auto &it : _currentFrame->_sprites) {
		if (it->_castId.castLib == castLib) {
			it->_cast = nullptr;
			it->setCast(it->_castId);
			hit = true;
		}
	}
	return hit;
}

Sprite *Score::getSpriteById(uint16 id) {
	Channel *channel = getChannelById(id);

	if (channel) {
		return channel->_sprite;
	} else {
		warning("Score::getSpriteById(): sprite on frame %d with id %d not found", _curFrameNumber, id);
		return nullptr;
	}
}

Sprite *Score::getOriginalSpriteById(uint16 id) {
	if (id < _currentFrame->_sprites.size())
		return _currentFrame->_sprites[id];
	warning("Score::getOriginalSpriteById(%d): out of bounds, >= %d", id, _currentFrame->_sprites.size());
	return nullptr;
}

Channel *Score::getChannelById(uint16 id) {
	if (id >= _channels.size()) {
		warning("Score::getChannelById(%d): out of bounds, >= %d", id, _channels.size());
		return nullptr;
	}

	return _channels[id];
}

void Score::playSoundChannel(bool puppetOnly, bool sound1Changed, bool sound2Changed) {
	DirectorSound *sound = _window->getSoundManager();
	CastMemberID sound1 = _currentFrame->_mainChannels.sound1;
	CastMemberID sound2 = _currentFrame->_mainChannels.sound2;
	for (int i = (int)_channels.size() - 1; i >= 0; i--) {
		if (_channels[i]->hasSubChannels()) {
			if (sound1.isNull())
				sound1 = _channels[i]->getSubChannelSound1();
			if (sound2.isNull())
				sound2 = _channels[i]->getSubChannelSound2();
		}
	}

	debugC(5, kDebugSound, "Score::playSoundChannel(): movie: %s, frame: %d, Sound1: %s [changed: %d, puppet: %d, type: %d, volume: %d], Sound2: %s [changed: %d, puppet: %d, type: %d, volume: %d]",
			_movie->getMacName().c_str(), _curFrameNumber,
			sound1.asString().c_str(), sound1Changed, sound->isChannelPuppet(1), _currentFrame->_mainChannels.soundType1, sound->getChannelVolume(1),
			sound2.asString().c_str(), sound2Changed, sound->isChannelPuppet(2), _currentFrame->_mainChannels.soundType2, sound->getChannelVolume(2));

	if (sound->isChannelPuppet(1)) {
		sound->playPuppetSound(1);
	} else if (!puppetOnly && sound1Changed) {
		if (_currentFrame->_mainChannels.soundType1 >= kMinSampledMenu && _currentFrame->_mainChannels.soundType1 <= kMaxSampledMenu) {
			sound->playExternalSound(_currentFrame->_mainChannels.soundType1, _currentFrame->_mainChannels.sound1.member, 1);
		} else {
			sound->playCastMember(sound1, 1);
		}
	}

	if (sound->isChannelPuppet(2)) {
		sound->playPuppetSound(2);
	} else if (!puppetOnly && sound2Changed) {
		if (_currentFrame->_mainChannels.soundType2 >= kMinSampledMenu && _currentFrame->_mainChannels.soundType2 <= kMaxSampledMenu) {
			sound->playExternalSound(_currentFrame->_mainChannels.soundType2, _currentFrame->_mainChannels.sound2.member, 2);
		} else {
			sound->playCastMember(sound2, 2);
		}
	}

	// Channels above 2 are only usable by Lingo.
	if (_version >= kFileVer300) {
		sound->playPuppetSound(3);
		sound->playPuppetSound(4);
	}
}

void Score::playQueuedSound() {
	DirectorSound *sound = _window->getSoundManager();
	sound->playFPlaySound();
	// The sound channel objects' play lists move on when a sound ends.
	sound->updatePlayLists();
}

void Score::loadFrames(Common::SeekableReadStreamEndian &stream, uint16 version, bool loadSprites) {
	debugC(1, kDebugLoading, "****** Loading frames VWSC");

	// Setup our streams for frames processing
	uint dataSize = stream.size();
	byte *data = (byte *)malloc(dataSize);
	stream.read(data, dataSize);

	_framesStream = new Common::MemoryReadStreamEndian(data, dataSize, stream.isBE(), DisposeAfterUse::YES);

	if (debugChannelSet(8, kDebugLoading)) {
		_framesStream->hexdump(_framesStream->size());
	}

	_frameDataOffset = 0;
	_maxChannelsUsed = 0;

	if (version < kFileVer100) {
		_framesStreamSize = _framesStream->readUint32();
		_numChannelsDisplayed = 24;

		_firstFramePosition = _framesStream->pos();
	} else if (version < kFileVer400) {
		_framesStreamSize = _framesStream->readUint32();
		_numChannelsDisplayed = 30;

		_firstFramePosition = _framesStream->pos();
	} else if (version >= kFileVer600) {
		_framesStreamSize = _framesStream->readUint32();
		int32 ver = (int32)_framesStream->readUint32();
		uint32 listStart = _framesStream->readUint32();

		debugC(1, kDebugLoading, "Score::loadFrames(): D6+ len: %d, version: %d, listStart: 0x%x",
			_framesStreamSize, ver, listStart);

		_framesStream->seek(listStart);
		int32 numEntries = (int32)_framesStream->readUint32();
		int32 listSize = (int32)_framesStream->readUint32();
		int32 maxDataLen = (int32)_framesStream->readUint32();

		debugC(1, kDebugLoading, "Score::loadFrames(): Sprite Details: numEntries: %d, maxVar: %d, maxDataLen: 0x%x",
			numEntries, listSize, maxDataLen);

		// 3 * 4 = 3 int32 from above
		_indexStart = listStart + 3 * 4;
		_frameDataOffset = _indexStart + listSize * 4;

		_spriteDetailOffsets.resize(numEntries);
		_spriteDetailAccessed.resize(numEntries);

		int prevOff = 0;
		for (int i = 0; i < numEntries; i++) {
			uint32 off = _framesStream->readUint32();
			_spriteDetailOffsets[i] = _frameDataOffset + off;
			_spriteDetailAccessed[i] = false;

			if (i > 0) {
				debugC(2, kDebugLoading, "  Detail entry %d offset: 0x%x (%d) -> 0x%x, size: %d",
					i - 1, prevOff, prevOff, _frameDataOffset + prevOff, off - prevOff);
			}
			prevOff = off;
		}

		// The index stores numEntries+1 offsets: the trailing one is an
		// end-of-data sentinel, needed to size the last detail entry
		if (numEntries > 0) {
			if (listSize == numEntries + 1) {
				uint32 endOff = _framesStream->readUint32();
				_spriteDetailOffsets.push_back(_frameDataOffset + endOff);
				_spriteDetailAccessed.push_back(true);
			} else {
				warning("Score::loadFrames(): Unexpected sprite detail list size %d for %d entries; last entry may be truncated",
					listSize, numEntries);
			}

			// now seek to the header, which is position 0 in the list
			_framesStream->seek(_indexStart, SEEK_SET);
			uint32 off = _framesStream->readUint32();
			_framesStream->seek(_frameDataOffset + off, SEEK_SET);
			_spriteDetailAccessed[0] = true;
		}
	}

	if (version >= kFileVer400) {
		_framesStreamSize = _framesStream->readUint32();
		_frame1Offset = _framesStream->readUint32();
		_numOfFrames = _framesStream->readUint32();
		_framesVersion = _framesStream->readUint16();
		_spriteRecordSize = _framesStream->readUint16();
		_numChannels = _framesStream->readUint16();

		if (_framesVersion >= 13) {
			// Number of channels this score actually uses, up to 1000.
			// D7 through D10 all write framesVersion 13 and all of them
			// fill in this field: movie scores carry the authored channel
			// count, film loop SCVW scores the highest channel their
			// sprites occupy, which may exceed 120. Verified against a
			// corpus of 13225 D7-D10 scores with zero mismatches.
			_numChannelsDisplayed = _framesStream->readUint16();

			if (!_numChannelsDisplayed)
				_numChannelsDisplayed = 120;
		} else {
			if (_framesVersion <= 7)    // Director5
				_numChannelsDisplayed = 48;
			else
				_numChannelsDisplayed = 120;    // D6

			// Up to D6 this field holds 0 or 256, not a channel count.
			// No score in a 12k-score D4-D6 corpus exceeds the limits above.
			_framesStream->readUint16(); // Skip
		}

		_firstFramePosition = _framesStream->pos();

		debugC(1, kDebugLoading, "Score::loadFrames(): size: %d, frame1Offset: %d, numOfFrames: %d, version: %d, spriteRecordSize: %d, numChannels: %d, numChannelsDisplayed: %d",
			_framesStreamSize, _frame1Offset, _numOfFrames, _framesVersion, _spriteRecordSize, _numChannels, _numChannelsDisplayed);
	}

	// partically by channels, hence we keep it and read the score from left to right
	// TODO Merge it with shared cast
	_currentFrame = new Frame(this, _numChannelsDisplayed);

	_currentTempo = 0;
	_currentPaletteId = CastMemberID(0, 0);

	// Prepare frameOffsets
	_version = version;

	// Pre-computing number of frames, as sometimes the frameNumber in stream mismatches
	debugC(1, kDebugLoading, "Score::loadFrames(): Precomputing total number of frames! First frame pos: 0x%x",
			_firstFramePosition);

	// Index 1 in the list contains the sprite order. We are not using it,
	if (_version >= kFileVer600) {
		Common::MemoryReadStreamEndian *stream1 = getSpriteDetailsStream(1);
		if (!stream1) {
			warning("Score::loadFrames: could not fetch sprite details stream");
		} else {
			int numSprites = stream1->readUint32();
			debugCN(2, kDebugLoading, "Sprites order: ");
			for (int i = 0; i < numSprites; i++) {
				int spriteId = stream1->readUint32();
				debugCN(2, kDebugLoading, "%d ", spriteId);
			}
			debugC(2, kDebugLoading, "%s", "");
			delete stream1;
		}
	}

	// Calculate number of frames and their positions
	// numOfFrames in the header is often incorrect
	for (_numFrames = 1; loadFrame(_numFrames, loadSprites); _numFrames++) {
		_scoreCache.push_back(new Frame(*_currentFrame));

		for (int i = 0; i < (int)_currentFrame->_sprites.size(); i++) {
			if (_currentFrame->_sprites[i]->_castId.member && i > _maxChannelsUsed)
				_maxChannelsUsed = i;
		}
	}

	debugC(1, kDebugLoading, "Score::loadFrames(): Calculated, total number of frames %d", _numFrames);

	if (_version >= kFileVer600) {
		// Note: use "i + 1 < size()" rather than "i < size() - 1" so that an
		// empty detail list (size() == 0, e.g. an empty VWSC score) does not
		// underflow the unsigned subtraction and run ~4 billion iterations.
		for (uint i = 0; i + 1 < _spriteDetailAccessed.size(); i++) {
			int size = _spriteDetailOffsets[i + 1] - _spriteDetailOffsets[i];
			if (!_spriteDetailAccessed[i] && size > 0) {
				int type = i % 3;
				const char *purpose = (type == 0) ? "spriteInfo" : (type == 1) ? "behavior" : "name";
				debugC(2, kDebugLoading, "Sprite detail %d not accessed, size: %d (%s)", i, size, purpose);

				Common::MemoryReadStreamEndian *stream1 = getSpriteDetailsStream(i);
				if (stream1) {
					stream1->hexdump(stream1->size());
					delete stream1;
				}
			}
		}
	}

	_currentFrame->reset();

	loadFrame(1, true);

	debugC(1, kDebugLoading, "Score::loadFrames(): Number of frames: %d, framesStreamSize: %d", _numFrames, _framesStreamSize);
}

BehaviorElement Score::loadSpriteBehavior(Common::MemoryReadStreamEndian *stream, bool skipLog) {
	BehaviorElement behavior;
	behavior.read(*stream);

	if (behavior.initializerIndex) {
		Common::MemoryReadStreamEndian *stream1 = getSpriteDetailsStream(behavior.initializerIndex);

		if (stream1) {
			// The initializer is a Lingo literal that b_value() hands to the
			// compiler, and its high bytes are stored the way every other
			// Director string is -- Mac Roman, on Windows too. Left raw, the
			// implicit U32String conversion in compileAnonymous() decodes it as
			// UTF-8, and decodeUTF8()'s single-byte branch masks a stray
			// continuation byte with & 0x7F. Loewenzahn Spielebox stores
			// "kaefer" as 6b 8a 66 65 72, and 0x8A & 0x7F is 0x0A: a newline
			// lands in the middle of a string literal, the lexer refuses it
			// ("unexpected '\n': expected ',' or ']'"), pLabel stays void and
			// the menu button jumps nowhere.
			//
			// Decode it the way the frame labels below already are, so both
			// sides of `go(pLabel)` are UTF-8 and compare equal.
			Common::String raw = stream1->readString();
			behavior.initializerParams = _movie->getCast()->decodeString(raw).encode(Common::kUtf8);
			delete stream1;
		}
	}

	if (!skipLog)
		debugC(2, kDebugLoading, "    Behavior: %s", behavior.toString().c_str());

	return behavior;
}

SpriteInfo Score::loadSpriteInfo(int spriteId, bool skipLog) {
	SpriteInfo info;

	Common::MemoryReadStreamEndian *stream = getSpriteDetailsStream(spriteId);
	if (stream) {
		info.read(*stream);
		delete stream;
	}

	stream = getSpriteDetailsStream(spriteId + 2);
	if (stream) {
		info.name = stream->readString();
		delete stream;
	}

	if (!skipLog)
		debugC(2, kDebugLoading, "  SpriteInfo: %s", info.toString().c_str());

	return info;
}

void Score::loadFrameSpriteDetails(bool skipLog) {
	Common::MemoryReadStreamEndian *stream = nullptr;
	for (uint i = 0; i < _currentFrame->_sprites.size(); i++) {
		Sprite *sprite = _currentFrame->_sprites[i];
		sprite->_behaviors.clear();
		if (sprite->_spriteListIdx) {
			if (!skipLog)
				debugC(2, kDebugLoading, "Sprite %d", i);
			sprite->_spriteInfo = loadSpriteInfo(sprite->_spriteListIdx, skipLog);

			stream = getSpriteDetailsStream(sprite->_spriteListIdx + 1);
			if (stream) {
				while (stream->pos() < stream->size()) {
					BehaviorElement behavior = loadSpriteBehavior(stream, skipLog);

					sprite->_behaviors.push_back(behavior);
				}
				delete stream;
			}
		}
	}

	// Script channel
	_currentFrame->_mainChannels.behaviors.clear();
	if (_currentFrame->_mainChannels.scriptSpriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Script channel");

		_currentFrame->_mainChannels.scriptSpriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.scriptSpriteListIdx, skipLog);

		stream = getSpriteDetailsStream(_currentFrame->_mainChannels.scriptSpriteListIdx + 1);
		// We can have only one behavior here
		if (stream) {
			_currentFrame->_mainChannels.behaviors.push_back(loadSpriteBehavior(stream, skipLog));
			delete stream;
		}
	}

	// Tempo channel
	if (_currentFrame->_mainChannels.tempoSpriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Tempo channel");
		_currentFrame->_mainChannels.tempoSpriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.tempoSpriteListIdx, skipLog);
	}

	// Transition channel
	if (_currentFrame->_mainChannels.transSpriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Transition channel");
		_currentFrame->_mainChannels.transSpriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.transSpriteListIdx, skipLog);
	}

	// Sound2 channel
	if (_currentFrame->_mainChannels.sound2SpriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Sound2 channel");
		_currentFrame->_mainChannels.sound2SpriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.sound2SpriteListIdx, skipLog);
	}

	// Sound1 channel
	if (_currentFrame->_mainChannels.sound1SpriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Sound1 channel");
		_currentFrame->_mainChannels.sound1SpriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.sound1SpriteListIdx, skipLog);
	}

	// Palette channel
	if (_currentFrame->_mainChannels.palette.spriteListIdx) {
		if (!skipLog)
			debugC(2, kDebugLoading, "Palette channel");
		_currentFrame->_mainChannels.palette.spriteInfo = loadSpriteInfo(_currentFrame->_mainChannels.palette.spriteListIdx, skipLog);
	}
}

void Score::seekToMemberInList(int frameNum) {
	if (frameNum < 1 || frameNum >= _numOfFrames) {
		warning("Score::seekToMemberInList(): frameNum %d out of bounds [1, %d)", frameNum, _numOfFrames);
		return;
	}

	_framesStream->seek(_indexStart + frameNum * 4, SEEK_SET);
	uint32 off = _framesStream->readUint32();
	uint32 size = _framesStream->readUint32() - off;

	debugC(3, kDebugLoading, "    off: 0x%x size: %d", _frameDataOffset + off, size);

	_framesStream->seek(_frameDataOffset + off, SEEK_SET);
}

bool Score::loadFrame(int frameNum, bool loadCast) {
	debugC(7, kDebugLoading, "****** Frame request %d, current pos: 0x%x, current frame number: %d", frameNum, (uint32)_framesStream->pos(), _curFrameNumber);

	int sourceFrame = _curFrameNumber;
	int targetFrame = frameNum;

	if (frameNum <= (int)_curFrameNumber) {
		debugC(7, kDebugLoading, "****** Resetting frame %d to start 0x%x", sourceFrame, (uint32)_framesStream->pos());
		// If we are going back, we need to rebuild frames from start
		_currentFrame->reset();

		// Reset position to start
		_framesStream->seek(_firstFramePosition);
		sourceFrame = 0;

		// Reset sprite contents
		for (auto &it : _currentFrame->_sprites)
			it->reset();
	}

	// Reset the copyback mask on all sprites, so we know what changed
	for (auto &it : _currentFrame->_sprites) {
		if (frameNum <= (int)_curFrameNumber) {
			// starting from rewind, copy back everything
			it->_copyBackMask = static_cast<uint32>(-1);
		} else {
			// starting at delta, only copy back changes
			it->_copyBackMask = 0;
		}
	}

	debugC(7, kDebugLoading, "****** Source frame %d to Destination frame %d, current offset 0x%x", sourceFrame, targetFrame, (uint32)_framesStream->pos());

	_curFrameNumber = sourceFrame + 1;
	while (sourceFrame < targetFrame - 1 && readOneFrame()) {
		sourceFrame++;
		_curFrameNumber = sourceFrame + 1;
	}

	// Finally read the target frame!
	debugC(2, kDebugLoading, "Loading target frame %d", targetFrame);

	bool isFrameRead = readOneFrame();
	if (!isFrameRead)
		return false;

	int64 pos = _framesStream->pos();

	if (_version >= kFileVer600)
		loadFrameSpriteDetails(loadCast);

	_framesStream->seek(pos, SEEK_SET);

	// We have read the frame, now update current frame number
	_curFrameNumber = targetFrame;

	if (loadCast) {
		// Load frame cast
		setSpriteCasts();
	}

	return true;
}

bool Score::readOneFrame() {
	uint16 channelSize;
	uint16 channelOffset;

	if (_framesStream->pos() - _frameDataOffset >= _framesStreamSize || _framesStream->eos())
		return false;

	uint16 frameSize = _framesStream->readUint16();
	debugC(4, kDebugLoading, "  pos: 0x%x frameSize: %d (0x%x) streamSize: %d", (uint32)(_framesStream->pos() - 2)	, frameSize, frameSize, _framesStreamSize);
	assert(frameSize < _framesStreamSize);

	debugC(3, kDebugLoading, "++++++++++ score load frame %d (frameSize %d) saveOffset", _curFrameNumber, frameSize);
	if (debugChannelSet(8, kDebugLoading)) {
		_framesStream->hexdump(MAX(0, frameSize - 2));
	}
	if (frameSize > 0) {
		frameSize -= 2;

		while (frameSize != 0) {

			if (_version < kFileVer400) {
				channelSize = _framesStream->readByte() * 2;
				channelOffset = _framesStream->readByte() * 2;
				frameSize -= channelSize + 2;
			} else {
				channelSize = _framesStream->readUint16();
				channelOffset = _framesStream->readUint16();
				frameSize -= channelSize + 4;
			}

			_currentFrame->readChannel(*_framesStream, channelOffset, channelSize, _version);
		}

		if (debugChannelSet(9, kDebugLoading)) {
			debugC(9, kDebugLoading, "%s", _currentFrame->formatChannelInfo().c_str());
		}

		debugC(8, kDebugLoading, "Score::readOneFrame(): Frame %d actionId: %s", _curFrameNumber, _currentFrame->_mainChannels.actionId.asString().c_str());
		return true;
	} else {
		warning("Score::readOneFrame(): Zero sized frame!? exiting loop until we know what to do with the tags that follow.");
	}

	return false; // Error in loading frame
}

Frame *Score::getFrameData(int frameNum){
	// This function is for previewing selected frame,
	// It doesn't make any changes to current render state
	// In case of any problem, it returns nullptr
	// Be sure to delete this frame after use

	// Backup variables
	int tempFrameNumber = _curFrameNumber;

	bool isFrameRead = loadFrame(frameNum, false);
	Frame *tempFrame = _currentFrame;

	_currentFrame = new Frame(this, _numChannelsDisplayed);
	loadFrame(frameNum, true);
	Frame *frame = _currentFrame;

	_currentFrame = tempFrame;
	_curFrameNumber = tempFrameNumber;

	if (isFrameRead) {
		return frame;
	}
	return nullptr;
}

void Score::setSpriteCasts() {
	// Update sprite cache of cast pointers/info
	for (uint16 j = 0; j < _currentFrame->_sprites.size(); j++) {
		_currentFrame->_sprites[j]->setCast(_currentFrame->_sprites[j]->_castId, !_currentFrame->_sprites[j]->_stretch);

		debugC(8, kDebugLoading, "Score::setSpriteCasts(): Frame: 0 Channel: %d castId: %s type: %d (%s)",
			 j, _currentFrame->_sprites[j]->_castId.asString().c_str(), _currentFrame->_sprites[j]->_spriteType,
			spriteType2str(_currentFrame->_sprites[j]->_spriteType));
	}

	if (_channels.size() == 0) {
		for (uint i = 0; i < _currentFrame->_sprites.size(); i++) {
			_channels.push_back(new Channel(this, _currentFrame->_sprites[i], i));
		}
	}
}

void Score::loadLabels(Common::SeekableReadStreamEndian &stream) {
	if (debugChannelSet(5, kDebugLoading)) {
		debug("Score::loadLabels()");
		stream.hexdump(stream.size());
	}

	_labels = new Common::SortedArray<Label *>(compareLabels);
	uint16 count = stream.readUint16() + 1;
	uint32 offset = count * 4 + 2;

	uint16 frame = stream.readUint16();
	uint32 stringPos = stream.readUint16() + offset;

	for (uint16 i = 1; i < count; i++) {
		uint16 nextFrame = stream.readUint16();
		uint32 nextStringPos = stream.readUint16() + offset;
		uint32 streamPos = stream.pos();

		stream.seek(stringPos);
		Common::String label;
		Common::String comment = "";
		char ch;

		uint32 j = stringPos;
		// handle label
		while (j < nextStringPos) {
			j++;
			ch = stream.readByte();
			if (ch == '\r')
				break;
			label += ch;
		}
		// handle label comments
		while (j < nextStringPos) {
			j++;
			ch = stream.readByte();
			if (ch == '\r')
				ch = '\n';
			comment += ch;
		}

		label = _movie->getCast()->decodeString(label).encode(Common::kUtf8);

		_labels->insert(new Label(label, frame, comment));
		stream.seek(streamPos);

		frame = nextFrame;
		stringPos = nextStringPos;
	}

	debugC(2, kDebugLoading, "****** Loading labels");
	for (auto &j : *_labels) {
		debugC(2, kDebugLoading, "Frame %d, Label '%s', Comment '%s'", j->number, utf8ToPrintable(j->name).c_str(), j->comment.c_str());
	}
}

int Score::compareLabels(const void *a, const void *b) {
	return ((const Label *)a)->number - ((const Label *)b)->number;
}

void Score::loadActions(Common::SeekableReadStreamEndian &stream) {
	debugC(2, kDebugLoading, "****** Loading Actions VWAC");

	uint16 count = stream.readUint16() + 1;
	uint32 offset = count * 4 + 2;

	byte id = stream.readByte();

	byte subId = stream.readByte(); // I couldn't find how it used in continuity (except print). Frame actionId = 1 byte.
	uint32 stringPos = stream.readUint16() + offset;

	for (uint16 i = 1; i <= count; i++) {
		uint16 nextId = stream.readByte();
		byte nextSubId = stream.readByte();
		uint32 nextStringPos = stream.readUint16() + offset;
		uint32 streamPos = stream.pos();

		stream.seek(stringPos);

		Common::String script = stream.readString(0, nextStringPos - stringPos);
		_actions[i] = _movie->getCast()->decodeString(script).encode(Common::kUtf8);

		debugC(3, kDebugLoading, "Action index: %d id: %d nextId: %d subId: %d, code: %s", i, id, nextId, subId, _actions[i].c_str());

		stream.seek(streamPos);

		id = nextId;
		subId = nextSubId;
		stringPos = nextStringPos;

		if ((int32)stringPos == stream.size())
			break;
	}

	for (auto &j : _actions) {
		if (!j._value.empty()) {
			if (ConfMan.getBool("dump_scripts"))
				_movie->getCast()->dumpScript(j._value.c_str(), kScoreScript, j._key);

			_movie->getMainLingoArch()->addCode(j._value, kScoreScript, j._key, nullptr, kLPPTrimGarbage);

			processImmediateFrameScript(j._value, j._key);
		}
	}
}

Common::String Score::formatChannelInfo() {
	Frame &frame = *_currentFrame;
	Common::String result;
	CastMemberID defaultPalette = _vm->getCurrentMovie()->_defaultPalette;
	result += Common::String::format("TMPO:   tempo: %d, skipFrameFlag: %d, blend: %d, currentFPS: %d\n",
		frame._mainChannels.tempo, frame._mainChannels.skipFrameFlag, frame._mainChannels.blend, _currentFrameRate);
	if (!frame._mainChannels.palette.paletteId.isNull()) {
		result += Common::String::format("PAL:    paletteId: %s, firstColor: %d, lastColor: %d, flags: %d, cycleCount: %d, speed: %d, frameCount: %d, fade: %d, delay: %d, style: %d, currentId: %s, defaultId: %s\n",
			frame._mainChannels.palette.paletteId.asString().c_str(), frame._mainChannels.palette.firstColor, frame._mainChannels.palette.lastColor, frame._mainChannels.palette.flags,
			frame._mainChannels.palette.cycleCount, frame._mainChannels.palette.speed, frame._mainChannels.palette.frameCount,
			frame._mainChannels.palette.fade, frame._mainChannels.palette.delay, frame._mainChannels.palette.style, _vm->_lastPalette.asString().c_str(), defaultPalette.asString().c_str());
	} else {
		result += Common::String::format("PAL:    paletteId: 000, currentId: %s, defaultId: %s\n", _vm->_lastPalette.asString().c_str(), defaultPalette.asString().c_str());
	}
	result += Common::String::format("TRAN:   transType: %d, transDuration: %d, transChunkSize: %d\n",
		frame._mainChannels.transType, frame._mainChannels.transDuration, frame._mainChannels.transChunkSize);
	result += Common::String::format("SND: 1  sound1: %d, soundType1: %d\n", frame._mainChannels.sound1.member, frame._mainChannels.soundType1);
	result += Common::String::format("SND: 2  sound2: %d, soundType2: %d\n", frame._mainChannels.sound2.member, frame._mainChannels.soundType2);
	result += Common::String::format("LSCR:   actionId: %s\n", frame._mainChannels.actionId.asString().c_str());

	bool skipped = false;

	for (int i = 0; (i < frame._numChannels && ((i + 1) < (int)_channels.size())); i++) {
		Channel &channel = *_channels[i + 1];
		Sprite &sprite = *channel._sprite;
		if (sprite._castId.member) {
			result += Common::String::format("CH: %-3d - %s\n", i + 1, channel.formatInfo().c_str());
			if (!sprite._behaviors.empty()) {
				result += Common::String::format("        behaviours: ");
				for (auto &it : sprite._behaviors) {
					result += Common::String::format("(%s), ", it.toString().c_str());
				}
				result += Common::String::format("\n");
			}

			skipped = false;
		} else {
			if (i == frame._numChannels - 1 || (i > 0 && _channels[i]->_sprite->_castId.member)) {
				result += Common::String::format("CH: %-3d - [sprite: castId: 000]\n", i + 1);
			} else {
				if (!skipped) {
					result += "...\n";
					skipped = true;
				}
			}
		}
	}

	return result;

}

void Score::writeVWSCResource(Common::SeekableWriteStream *writeStream, uint32 offset) {
	uint32 channelSize = 0;
	uint32 mainChannelSize = 0;
	if (_version >= kFileVer400 && _version < kFileVer500) {
		channelSize = kSprChannelSizeD4;
		mainChannelSize = kMainChannelSizeD4;
	} else if (_version >= kFileVer500 && _version < kFileVer600) {
		channelSize = kSprChannelSizeD5;
		mainChannelSize = kMainChannelSizeD5;
	} else if (_version >= kFileVer600 && _version < kFileVer700) {
		channelSize = kSprChannelSizeD6;
		mainChannelSize = kMainChannelSizeD6;
	} else if (_version >= kFileVer700 && _version < kFileVer1100) {
		channelSize = kSprChannelSizeD7;
		mainChannelSize = kMainChannelSizeD7;
	} else {
		warning("Score::writeVWSCResource: Writing this Director version is not supported yet");
		return;
	}

	writeStream->seek(offset);

	uint32 scoreSize = getVWSCResourceSize();

	writeStream->writeUint32LE(MKTAG('V', 'W', 'S', 'C'));
	writeStream->writeUint32LE(scoreSize);

	// The format of a score is similar to that of FilmLoopCastMember, or rather its vice-verca
	writeStream->writeUint32BE(scoreSize);

	// Headers
	writeStream->writeUint32BE(0);		// frame10Offset
	writeStream->writeUint32BE(0);		// numOfFrames
	writeStream->writeUint16BE(_framesVersion);
	writeStream->writeUint16BE(_spriteRecordSize);
	writeStream->writeUint16BE(_numChannels);

	writeStream->writeUint16BE(_numChannelsDisplayed);		// In case _framesVersion > 13, we ignore this while loading

	// until there are no more frames
		// size of the frame ->
		// until there are no more channels in the frame
			// width of message (One chunk of data) (This is the size of data for the sprite that needs to be read) ->
			// order of message (this order tells us the channel we're reading) ->
			// 1-20 bytes of Sprite data

	for (uint it = 0; it < _scoreCache.size(); it ++) {
		Frame frame = *(_scoreCache[it]);

		// The frame._sprites had an empty 0th index
		writeStream->writeUint16BE((mainChannelSize + 4) + (frame._sprites.size() - 1) * (channelSize + 4) + 2);		// frameSize

		// It's not necessary to make this code this modular, but for the sake of paralleling loading code
		// dividing this writing function into different parts
		// writeFrame is parallel to the combination of (loadFrame() and readOneFrame())
		writeFrame(writeStream, frame, channelSize, mainChannelSize);
	}
}

void Score::writeFrame(Common::SeekableWriteStream *writeStream, Frame frame, uint32 channelSize, uint32 mainChannelSize) {
	// The first sprite is the main channel
	writeStream->writeUint16BE(mainChannelSize);
	// the offset for the main channel should be 0 since we're writing all the 40/48 bytes
	writeStream->writeUint16BE(0);
	frame.writeMainChannels(writeStream, _version);

	for (uint it = 1; it < frame._sprites.size(); it++) {
		Sprite sprite = *(frame._sprites[it]);

		writeStream->writeUint16BE(channelSize);
		writeStream->writeUint16BE(((it - 1) * channelSize) + mainChannelSize);

		if (_version >= kFileVer400 && _version < kFileVer500) {
			writeSpriteDataD4(writeStream, sprite);
		} else if (_version >= kFileVer500 && _version < kFileVer600) {
			writeSpriteDataD5(writeStream, sprite);
		} else if (_version >= kFileVer600 && _version < kFileVer700) {
			writeSpriteDataD6(writeStream, sprite);
		} else if (_version >= kFileVer700 && _version < kFileVer1100) {
			writeSpriteDataD7(writeStream, sprite);
		}
	}
}

uint32 Score::getVWSCResourceSize() {
	uint32 channelSize = 0;
	uint32 mainChannelSize = 0;
	if (_version >= kFileVer400 && _version < kFileVer500) {
		channelSize = kSprChannelSizeD4;
		mainChannelSize = kMainChannelSizeD4;
	} else if (_version >= kFileVer500 && _version < kFileVer600) {
		channelSize = kSprChannelSizeD5;
		mainChannelSize = kMainChannelSizeD5;
	} else if (_version >= kFileVer600 && _version < kFileVer700) {
		// Must match writeVWSCResource()/Frame::readChannel() (D6: main channel 144).
		channelSize = kSprChannelSizeD6;
		mainChannelSize = kMainChannelSizeD6;
	} else if (_version >= kFileVer700 && _version < kFileVer1100) {
		channelSize = kSprChannelSizeD7;
		mainChannelSize = kMainChannelSizeD7;
	} else {
		warning("Score::getVWSCResourceSize: Director version unsupported");
	}

	uint32 framesSize = 0;
	for (Frame *frame : _scoreCache) {
		// Frame size
		framesSize += 2;

		framesSize += (2 + 2 + mainChannelSize);
		for (uint it = 1; it < frame->_sprites.size(); it++) {
			// message width: 2 bytes
			// order: 2 bytes
			// Sprite data: 20 bytes
			framesSize += 2 + 2 + channelSize;
		}
	}
	// _firstFramePosition is the header size
	// header + frames (main channel + sprite channels) (20 bytes)
	return _firstFramePosition + framesSize;
}

Common::MemoryReadStreamEndian *Score::getSpriteDetailsStream(int spriteIdx) {
	Common::MemoryReadStreamEndian *stream = nullptr;

	if (!_framesStream || _spriteDetailOffsets.size() == 0)
		return nullptr;

	if (spriteIdx >= 0 && spriteIdx < (int)_spriteDetailOffsets.size() - 1) {
		uint32 size = _spriteDetailOffsets[spriteIdx + 1] - _spriteDetailOffsets[spriteIdx];

		_spriteDetailAccessed[spriteIdx] = true;

		if (!size)
			return nullptr;

		byte *data = (byte *)malloc(size);
		_framesStream->seek(_spriteDetailOffsets[spriteIdx], SEEK_SET);
		_framesStream->read(data, size);
		stream = new Common::MemoryReadStreamEndian(data, size, _framesStream->isBE(), DisposeAfterUse::YES);
	}

	return stream;
}

} // End of namespace Director
