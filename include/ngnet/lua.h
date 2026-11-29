/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_LUA_H
#define NGNET_LUA_H

/*
 * A header-only Lua binding for programs that already embed Lua (Lua 5.1 to
 * 5.4, LuaJIT): it compiles against the host program's own Lua headers, so the
 * library itself has no Lua dependency.
 *
 *     #include <ngnet/lua.h>
 *     ...
 *     ngnet_lua_open(L);          // after luaL_newstate / luaL_openlibs
 *
 * and a script may then say, anywhere in its config:
 *
 *     ngnet_set("master", "https://master.example.org")
 *     ngnet_set("name", "My server")
 *
 * ngnet_set returns 0, or -1 for an unknown key. The library starts on the
 * program's first ENet service call, so the settings are in time even when
 * the script runs after the program made its host.
 */

#include <lauxlib.h>
#include <lua.h>

#include "ngnet/ngnet.h"

static inline int ngnet_lua_set(lua_State* L)
{
    const char* key   = luaL_checkstring(L, 1);
    const char* value = lua_isnumber(L, 2) || lua_isstring(L, 2) ? lua_tostring(L, 2)
                        : lua_isboolean(L, 2)                    ? (lua_toboolean(L, 2) ? "1" : "0")
                                                                  : "";
    lua_pushinteger(L, ngnet_set(key, value));
    return 1;
}

static inline int ngnet_lua_get(lua_State* L)
{
    const char* v = ngnet_get(luaL_checkstring(L, 1));
    if (v != NULL) {
        lua_pushstring(L, v);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

/* registers the global functions ngnet_set(key, value) and ngnet_get(key) */
static inline void ngnet_lua_open(lua_State* L)
{
    lua_pushcfunction(L, ngnet_lua_set);
    lua_setglobal(L, "ngnet_set");
    lua_pushcfunction(L, ngnet_lua_get);
    lua_setglobal(L, "ngnet_get");
}

#endif
