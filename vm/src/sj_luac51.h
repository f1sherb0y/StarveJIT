/*
** StarveJIT: Native PUC-Rio Lua 5.1 bytecode (\x1bLuaQ) frontend & emitter.
*/

#ifndef _SJ_LUAC51_H
#define _SJ_LUAC51_H

#include "lj_obj.h"
#include "lj_lex.h"

/* PUC-Rio Lua 5.1 (\x1bLuaQ) format & VM limits. */
#define L51_HEADER_SIZE		12u
#define L51_SIZE_Bx		18u
#define L51_MAXARG_Bx		((1u << L51_SIZE_Bx) - 1u)
#define L51_MAXARG_sBx		(L51_MAXARG_Bx >> 1)
#define L51_MAXSTACK		250u
#define L51_LFIELDS_PER_FLUSH	50u
#define L51_MAX_NESTING		200

/* Read and transpile a PUC-Rio Lua 5.1 bytecode stream (\x1bLuaQ) into a
** native LuaJIT 2 GCproto (with full JIT support, >65k constants, debug info,
** VARARG_NEEDSARG, and obfuscated bytecode compatibility).
** Called from lj_bcread() after '\x1b' is in ls->c and "Lua" is peeked.
*/
LJ_FUNC GCproto *sj_luac51_read(LexState *ls);

/* Unwind-safe cleanup for partial Lua 5.1 bytecode reader/transpiler state.
** Called from lj_lex_cleanup() if a streaming reader or allocator throws.
*/
LJ_FUNC void sj_luac51_cleanup(LexState *ls);

/* Emit a GCproto as standard PUC-Rio Lua 5.1 bytecode (\x1bLuaQ).
** Works for both .luac-loaded prototypes and Lua-source-compiled prototypes.
*/
LJ_FUNC int sj_luac51_dump(lua_State *L, GCproto *pt,
                           lua_Writer writer, void *data, int strip);

#endif
