/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The header-only Lua binding, compiled against the program's own Lua. */
#include <string.h>

#include <lualib.h>

#include <ngnet/lua.h>

#include "check.h"

int main(void)
{
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    ngnet_lua_open(L);
    int rc = luaL_dostring(L,
                           "assert(ngnet_set('name', 'From Lua') == 0)\n"
                           "assert(ngnet_set('max_players', 24) == 0)\n"
                           "assert(ngnet_set('unlisted', true) == 0)\n"
                           "assert(ngnet_set('nope', 'x') == -1)\n"
                           "assert(ngnet_get('name') == 'From Lua')\n"
                           "assert(ngnet_get('turn') == nil)\n"
                           "ngnet_set('master', 'https://one.example')\n"
                           "ngnet_set('master', 'https://two.example')\n");
    if (rc != 0) {
        fprintf(stderr, "lua: %s\n", lua_tostring(L, -1));
    }
    CHECK(rc == 0);
    CHECK_STR(ngnet_get("name"), "From Lua");
    CHECK_STR(ngnet_get("max_players"), "24");
    CHECK_STR(ngnet_get("unlisted"), "1");
    CHECK_STR(ngnet_get("master"), "https://one.example https://two.example");
    lua_close(L);
    DONE();
}
