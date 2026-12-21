cmake_minimum_required(VERSION 3.20)
project(PrismLoader VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

set(JSON_BuildTests OFF CACHE INTERNAL "")
set(SOL2_BUILD_LUA OFF CACHE INTERNAL "")

set(GH "https://github.com")

# 1. MinHook
FetchContent_Declare(
    minhook
    GIT_REPOSITORY "${GH}/TsudaKageyu/minhook.git"
    GIT_TAG        v1.3.3
)

# 2. nlohmann_json
FetchContent_Declare(
    json
    GIT_REPOSITORY "${GH}/nlohmann/json.git"
    GIT_TAG        v3.11.3
)

# 3. Sol2
FetchContent_Declare(
    sol2
    GIT_REPOSITORY "${GH}/ThePhD/sol2.git"
    GIT_TAG        v3.3.0
)

# 4. Lua 5.4
FetchContent_Declare(
    lua_src
    GIT_REPOSITORY "${GH}/lua/lua.git"
    GIT_TAG        v5.4.6
)

FetchContent_MakeAvailable(minhook json sol2 lua_src)

# Собираем Lua как статическую библиотеку (исключая lua.c, luac.c и onelua.c)
file(GLOB LUA_SOURCES "${lua_src_SOURCE_DIR}/*.c")
list(REMOVE_ITEM LUA_SOURCES 
    "${lua_src_SOURCE_DIR}/lua.c" 
    "${lua_src_SOURCE_DIR}/luac.c"
    "${lua_src_SOURCE_DIR}/onelua.c"
)
add_library(lua STATIC ${LUA_SOURCES})
target_include_directories(lua PUBLIC ${lua_src_SOURCE_DIR})

# Создаем нашу прокси-DLL
add_library(PrismLoader SHARED
    src/main.cpp
    src/proxy.def
)

set_target_properties(PrismLoader PROPERTIES OUTPUT_NAME "XInput9_1_0")

target_include_directories(PrismLoader PRIVATE 
    src
    "${minhook_SOURCE_DIR}/include"
)

target_link_libraries(PrismLoader PRIVATE 
    minhook 
    nlohmann_json::nlohmann_json 
    sol2::sol2 
    lua
)
