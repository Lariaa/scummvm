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

#include "director/director.h"
#include "director/lingo/lingo.h"
#include "director/lingo/lingo-object.h"
#include "director/lingo/xtras/d/dmmwindow.h"

/**************************************************
 *
 * USED IN:
 * Thevius Raccoonus
 *
 **************************************************/

/*
 * dmm_window shapes the projector's window after a mask member. ScummVM keeps
 * its window rectangular, so both calls do nothing.
 */

namespace Director {

const char *DmmWindowXtra::xlibName = "dmm_window";
const XlibFileDesc DmmWindowXtra::fileNames[] = {
	{ "dmm_window",   nullptr },
	{ nullptr,        nullptr },
};

static BuiltinProto xlibBuiltins[] = {
	{ "dmm_RegWindow", DmmWindowXtra::m_dmm_RegWindow, 1, 1, 500, HBLTIN },
	{ "dmm_memberRgn", DmmWindowXtra::m_dmm_memberRgn, 1, 1, 500, HBLTIN },
	{ nullptr, nullptr, 0, 0, 0, VOIDSYM }
};

DmmWindowXtraObject::DmmWindowXtraObject(ObjectType ObjectType) :Object<DmmWindowXtraObject>("dmm_window") {
	_objType = ObjectType;
}

void DmmWindowXtra::open(ObjectType type, const Common::Path &path) {
	DmmWindowXtraObject *xobj = new DmmWindowXtraObject(type);
	if (type == kXtraObj) {
		g_lingo->_openXtras.push_back(xlibName);
		g_lingo->_openXtraObjects.push_back(xobj);
	}
	g_lingo->exposeXObject(xlibName, xobj);
	g_lingo->initBuiltIns(xlibBuiltins);
}

void DmmWindowXtra::close(ObjectType type) {
	DmmWindowXtraObject::cleanupMethods();
	g_lingo->_globalvars[xlibName] = Datum();
}

void DmmWindowXtra::m_dmm_RegWindow(int nargs) {
	g_lingo->dropStack(nargs);
}

void DmmWindowXtra::m_dmm_memberRgn(int nargs) {
	g_lingo->dropStack(nargs);
}

} // End of namespace Director
