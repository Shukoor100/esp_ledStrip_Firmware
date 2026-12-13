
set(LUA_DIR "${CMAKE_CURRENT_LIST_DIR}/lua-5.4.8/src")

file(GLOB LUA_SOURCES "${LUA_DIR}/*.c")

list(REMOVE_ITEM LUA_SOURCES
    "${LUA_DIR}/lua.c"
    "${LUA_DIR}/luac.c"
    "${LUA_DIR}/onelua.c"
)

idf_component_register(
    SRCS ${LUA_SOURCES}
    INCLUDE_DIRS "${LUA_DIR}"
)

target_compile_definitions(${COMPONENT_LIB} PUBLIC LUA_32BITS)
