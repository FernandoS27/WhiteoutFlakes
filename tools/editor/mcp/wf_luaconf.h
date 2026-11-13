/* Forced into every file of the editor's Lua (MCP_SERVER_PLAN.md N8): the
   string-hash seed a constant, as lstate.c lets a build define it, so two runs
   of one script -- and a dry run and the real one -- walk tables alike. */
#ifndef WF_LUACONF_H
#define WF_LUACONF_H

#define luai_makeseed(L) ((unsigned int)0x5bd1e995u)

#endif
