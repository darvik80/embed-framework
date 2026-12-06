# Lua 5.4.9 (MIT) — VM only; no REPL (lua.c), no onelua, no tests.
# io / os / package loadlib omitted (sandbox for embed_lua).

set(LUA_SRCS
    lapi.c lauxlib.c lbaselib.c lcode.c lcorolib.c lctype.c ldebug.c
    ldo.c ldump.c lfunc.c lgc.c linit.c llex.c lmathlib.c lmem.c
    lobject.c lopcodes.c lparser.c lstate.c lstring.c lstrlib.c
    ltable.c ltablib.c ltm.c lundump.c lutf8lib.c lvm.c lzio.c
)

idf_component_register(
    SRCS ${LUA_SRCS}
    INCLUDE_DIRS "."
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-format)
# Avoid pulling POSIX dynamic loader paths.
target_compile_definitions(${COMPONENT_LIB} PUBLIC LUA_USE_C89)
