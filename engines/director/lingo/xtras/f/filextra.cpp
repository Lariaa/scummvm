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

#include "common/system.h"
#include "common/fs.h"

#include "director/director.h"
#include "director/util.h"
#include "director/lingo/lingo.h"
#include "director/lingo/lingo-object.h"
#include "director/lingo/lingo-utils.h"
#include "director/lingo/xlibs/f/fileio.h"
#include "director/lingo/xtras/f/filextra.h"

/**************************************************
 *
 * USED IN:
 * I Spy
 * Loewenzahn 2 / 3 / 4 / 5 / 7 / 8 / Adventskalender / Spielebox
 * TKKG 7 / 8 / 9 / 10
 * Oscar the Balloonist Discovers the Sea
 * Ich sehe was...
 *
 **************************************************/

/*
-- xtra FileXtra
-- FileXtra v2.0.4 of 18-Apr-97 by Kent Kersten
-- Copyright (c) 1996-97 Little Planet Publishing
-- For updates see http://www.littleplanet.com/kent/kent.html
-- Contact the author at kent@littleplanet.com
-- This no-charge Xtra may be freely distributed as long as it is
-- accompanied by its documentation and sample movie.
--
-- Drive Functions --
* DriveExists string driveName
* DrivesToList
* DriveFreeSpace string driveName
* DriveIsCDROM string driveName
--
-- File Functions --
* FileOpenDialog string initialDir, string filtStr, string dlogTitle, Boolean createPrompt, Boolean fileMustExist
* FileSaveAsDialog string initialDir, string filename, string dlogTitle, Boolean overwritePrompt
* FileExists string fileName
* RenameFile string oldName, string newName
* DeleteFile string fileName
* CopyFile string fromFName, string toFName
* GetFileModDate string fileName
--
-- Directory Functions --
* DirectoryExists string dirName
* CreateDirectory string dirName
* DeleteDirectory string dirName
* XDeleteDirectory string dirName
* CopyDirectory string fromDirName, string toDirName
* XCopyDirectory string fromDirName, string toDirName
* DirectoryToList string dirName

 */

namespace Director {

// "FileXtra", not "File": Director takes the name an Xtra answers to from the
// header line of its msgTable, and FileXtra.x32 opens with "xtra FileXtra" (it is
// the only name string in the whole binary -- verified in Ghidra, registered from
// the MOA entry point at 10001b70 under the "msgTable" key). BudAPI is the control
// case and already matches: its table says "xtra BudAPI", and xlibName is "BudAPI".
//
// The name reaches Lingo two ways, and both were wrong here: getProp("name") below
// backs `xtra(i).name`, and b_xtra() matches `xtra("filextra")` against _openXtras.
// TKKG 10 walks the former in XtraAvailable() and halts on the start frame when no
// entry matches "filextra".
const char *FileXtra::xlibName = "FileXtra";
const XlibFileDesc FileXtra::fileNames[] = {
	{ "filextra",   nullptr },
	{ nullptr,        nullptr },
};

static MethodProto xlibMethods[] = {

	{ nullptr, nullptr, 0, 0, 0 }
};

static BuiltinProto xlibBuiltins[] = {
	{ "DriveExists", FileXtra::m_DriveExists, 1, 1, 500, HBLTIN },
	{ "DrivesToList", FileXtra::m_DrivesToList, 0, 0, 500, HBLTIN },
	{ "DriveFreeSpace", FileXtra::m_DriveFreeSpace, 1, 1, 500, HBLTIN },
	{ "DriveIsCDROM", FileXtra::m_DriveIsCDROM, 1, 1, 500, HBLTIN },
	{ "FileOpenDialog", FileXtra::m_FileOpenDialog, 5, 5, 500, HBLTIN },
	{ "FileSaveAsDialog", FileXtra::m_FileSaveAsDialog, 4, 4, 500, HBLTIN },
	{ "FileExists", FileXtra::m_FileExists, 1, 1, 500, HBLTIN },
	{ "RenameFile", FileXtra::m_RenameFile, 2, 2, 500, HBLTIN },
	{ "DeleteFile", FileXtra::m_DeleteFile, 1, 1, 500, HBLTIN },
	{ "CopyFile", FileXtra::m_CopyFile, 2, 2, 500, HBLTIN },
	{ "GetFileModDate", FileXtra::m_GetFileModDate, 1, 1, 500, HBLTIN },
	{ "DirectoryExists", FileXtra::m_DirectoryExists, 1, 1, 500, HBLTIN },
	{ "CreateDirectory", FileXtra::m_CreateDirectory, 1, 1, 500, HBLTIN },
	{ "DeleteDirectory", FileXtra::m_DeleteDirectory, 1, 1, 500, HBLTIN },
	{ "XDeleteDirectory", FileXtra::m_XDeleteDirectory, 1, 1, 500, HBLTIN },
	{ "CopyDirectory", FileXtra::m_CopyDirectory, 2, 2, 500, HBLTIN },
	{ "XCopyDirectory", FileXtra::m_XCopyDirectory, 2, 2, 500, HBLTIN },
	{ "DirectoryToList", FileXtra::m_DirectoryToList, 1, 1, 500, HBLTIN },
	{ nullptr, nullptr, 0, 0, 0, VOIDSYM }
};

FileXtraObject::FileXtraObject(ObjectType ObjectType) :Object<FileXtraObject>("FileXtra") {
	_objType = ObjectType;
}

bool FileXtraObject::hasProp(const Common::String &propName) {
	return (propName == "name");
}

Datum FileXtraObject::getProp(const Common::String &propName) {
	if (propName == "name")
		return Datum(FileXtra::xlibName);
	warning("FileXtra::getProp: unknown property '%s'", propName.c_str());
	return Datum();
}

void FileXtra::open(ObjectType type, const Common::Path &path) {
    FileXtraObject::initMethods(xlibMethods);
    FileXtraObject *xobj = new FileXtraObject(type);
	if (type == kXtraObj) {
		g_lingo->_openXtras.push_back(xlibName);
		g_lingo->_openXtraObjects.push_back(xobj);
	}
    g_lingo->exposeXObject(xlibName, xobj);
    g_lingo->initBuiltIns(xlibBuiltins);
}

void FileXtra::close(ObjectType type) {
    FileXtraObject::cleanupMethods();
    g_lingo->_globalvars[xlibName] = Datum();

}

void FileXtra::m_new(int nargs) {
	g_lingo->printSTUBWithArglist("FileXtra::m_new", nargs);
	g_lingo->dropStack(nargs);
	g_lingo->push(g_lingo->_state->me);
}

XOBJSTUB(FileXtra::m_DriveExists, 0)
// The game folder stands for two drives: the hard disk the projector runs
// from, C: as `the applicationPath` gives it, and the CD in D:. Every title in
// the corpus reads DriveIsCDROM() = 0 as "this is the CD" -- Oscar's workshop,
// TKKG Identikit, Oscar 4, TKKG 10 and Kugelblitz alike. Answering 0 for all
// drives made Oscar's workshop believe it was started from the CD and refuse to
// run. The Mac side names volumes instead of letters and stays as it was.
void FileXtra::m_DrivesToList(int nargs) {
	g_lingo->dropStack(nargs);

	if (g_director->getPlatform() != Common::kPlatformWindows) {
		g_lingo->push(Datum(0));
		return;
	}

	Datum drives;
	drives.type = ARRAY;
	drives.u.farr = new FArray;
	drives.u.farr->arr.push_back(Datum(Common::String("C:")));
	drives.u.farr->arr.push_back(Datum(Common::String("D:")));
	g_lingo->push(drives);
}

void FileXtra::m_DriveIsCDROM(int nargs) {
	ARGNUMCHECK(1)
	Common::String driveName = g_lingo->pop().asString();

	bool hardDisk = g_director->getPlatform() == Common::kPlatformWindows
			&& driveName.hasPrefixIgnoreCase("C");
	g_lingo->push(Datum(hardDisk ? 1 : 0));
}

void FileXtra::m_DriveFreeSpace(int nargs) {
	ARGNUMCHECK(1)
	Common::String driveName = g_lingo->pop().asString();

	// The number of free bytes on the drive, 0 on error -- the successor
	// method says so outright ("return the amount of free space on a volume
	// ... the number of bytes available ... False (0) is returned on error",
	// FileXtra4 documentation, fx_VolumeGetFreeBytes).
	//
	// As a stub this returned the error value, and a game that asks before it
	// installs reads that as a full disk. "Peter entdeckt die Steinzeit" does:
	// `Dateienkopieren` compares `DriveFreeSpace(systemdrive) < 8000000`, puts
	// up "nicht genug Speicherplatz zum Installieren des Spiels" and sets
	// `CDLauf = 1`, so the whole installation branch -- `CreateDirectory`, the
	// file copies and the `save(castLib "test", ...)` behind them -- is never
	// reached.
	//
	// Answer the same way BudAPI's baDiskInfo("free") already does: a round
	// gibibyte, enough for any check of this kind. Nothing here writes to a
	// host folder anyway; FileIO keeps the last path component and stores the
	// bytes through the save file manager.
	debugC(5, kDebugXObj, "FileXtra::m_DriveFreeSpace(\"%s\"): answering 1 GiB", driveName.c_str());
	g_lingo->push(Datum((int)0x40000000));
}
XOBJSTUB(FileXtra::m_FileOpenDialog, 0)
XOBJSTUB(FileXtra::m_FileSaveAsDialog, 0)
XOBJSTUB(FileXtra::m_RenameFile, 0)
XOBJSTUB(FileXtra::m_DeleteFile, 0)
XOBJSTUB(FileXtra::m_CopyFile, 0)
XOBJSTUB(FileXtra::m_GetFileModDate, 0)

void FileXtra::m_FileExists(int nargs) {
	ARGNUMCHECK(1)
	Common::String fileName = g_lingo->pop().asString();

	// Like m_DirectoryExists below: 0 means it is there, -1 means it is not.
	// FileXtra reports through the C runtime -- its existence check is the CRT
	// access() wrapper, which returns 0 or -1 with errno set (ENOENT/EACCES).
	//
	// What the game wrote itself with FileIO is not in the game folder but with
	// the saved games. Kommissar Kugelblitz looks for its list of players here
	// when it starts, and began anew every time.
	bool found = FileObject::hasSaved(fileName) || !findPath(fileName, true, true, false).empty();
	g_lingo->push(Datum(found ? 0 : -1));
}

void FileXtra::m_DirectoryExists(int nargs) {
	ARGNUMCHECK(1)
	Common::String dirName = g_lingo->pop().asString();

	Common::Path path = findPath(dirName, true, true, true);
	g_lingo->push(Datum(path.empty() ? -1 : 0));
}

void FileXtra::m_DirectoryToList(int nargs) {
	ARGNUMCHECK(1)
	Common::String dirName = g_lingo->pop().asString();

	Datum result;

	Common::Path path = findPath(dirName, true, true, true);
	if (path.empty()) {
		warning("FileXtra::m_DirectoryToList(): directory not found: %s", dirName.c_str());
		g_lingo->push(result);
		return;
	}

	Common::Path absPath = Common::Path(g_director->getGameDataDir()->getPath());
	absPath.appendInPlace(Common::String(g_director->_dirSeparator), g_director->_dirSeparator);
	absPath.appendInPlace(path);
	Common::FSNode dir(absPath);
	Common::FSList fslist;
	if (!dir.isDirectory() || !dir.getChildren(fslist, Common::FSNode::kListAll)) {
		g_lingo->push(result);
		return;
	}

	result.type = ARRAY;
	result.u.farr = new FArray();
	for (auto &node : fslist) {
		Common::String name = node.getName();
		if (node.isDirectory())
			name += g_director->_dirSeparator;
		result.u.farr->arr.push_back(Datum(name));
	}

	g_lingo->push(result);
}

XOBJSTUB(FileXtra::m_CreateDirectory, 0)
XOBJSTUB(FileXtra::m_DeleteDirectory, 0)
XOBJSTUB(FileXtra::m_XDeleteDirectory, 0)
XOBJSTUB(FileXtra::m_CopyDirectory, 0)
XOBJSTUB(FileXtra::m_XCopyDirectory, 0)

}
