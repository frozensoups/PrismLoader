cmake_minimum_required(VERSION 3.20)
project(PrismLoader VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

set(JSON_BuildTests OFF CACHE INTERNAL "")
set(SOL2_BUILD_LUA OFF CACHE INTERNAL "")

set(GH "https://github.com")

# 1. MinHook
FetchContent_Declare(
    minhook_src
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

FetchContent_MakeAvailable(minhook_src json sol2 lua_src)

# Собираем MinHook из исходников
add_library(minhook STATIC
    "${minhook_src_SOURCE_DIR}/src/buffer.c"
    "${minhook_src_SOURCE_DIR}/src/hook.c"
    "${minhook_src_SOURCE_DIR}/src/trampoline.c"
    "${minhook_src_SOURCE_DIR}/src/hde/hde32.c"
    "${minhook_src_SOURCE_DIR}/src/hde/hde64.c"
)
target_include_directories(minhook PUBLIC "${minhook_src_SOURCE_DIR}/include")

# Собираем Lua из исходников
file(GLOB LUA_SOURCES "${lua_src_SOURCE_DIR}/*.c")
list(REMOVE_ITEM LUA_SOURCES 
    "${lua_src_SOURCE_DIR}/lua.c" 
    "${lua_src_SOURCE_DIR}/luac.c"
    "${lua_src_SOURCE_DIR}/onelua.c"
)
add_library(lua STATIC ${LUA_SOURCES})
target_include_directories(lua PUBLIC ${lua_src_SOURCE_DIR})

# Создаем прокси-DLL XInput9_1_0
add_library(PrismLoader SHARED
    src/main.cpp
    src/proxy.def
)

set_target_properties(PrismLoader PROPERTIES OUTPUT_NAME "XInput9_1_0")

# Передаем целевую версию GD (2.2084 или 2.2091)
if(NOT DEFINED GD_TARGET_VERSION)
    set(GD_TARGET_VERSION "2.2084")
endif()
target_compile_definitions(PrismLoader PRIVATE GD_TARGET_VERSION="${GD_TARGET_VERSION}")

target_include_directories(PrismLoader PRIVATE src)

target_link_libraries(PrismLoader PRIVATE 
    minhook 
    nlohmann_json::nlohmann_json 
    sol2::sol2 
    lua
    opengl32
)
