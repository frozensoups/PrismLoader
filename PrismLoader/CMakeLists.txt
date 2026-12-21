cmake_minimum_required(VERSION 3.20)
project(PrismLoader VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# 1. MinHook для перехвата функций игры
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com
    GIT_TAG        v1.3.3
)

# 2. nlohmann_json для чтения mod.json
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com
    GIT_TAG        v3.11.3
)

# 3. Sol2 для удобной связи C++ и Lua
FetchContent_Declare(
    sol2
    GIT_REPOSITORY https://github.com
    GIT_TAG        v3.3.0
)

# 4. Lua (встроенный чистый Lua 5.4 для простоты сборки на старте, позже заменим на LuaJIT)
FetchContent_Declare(
    lua
    GIT_REPOSITORY https://github.com
    GIT_TAG        5.4.4
)

FetchContent_MakeAvailable(minhook json sol2 lua)

# Создаем нашу прокси-DLL
add_library(PrismLoader SHARED
    src/main.cpp
    src/proxy.def
)

set_target_properties(PrismLoader PROPERTIES OUTPUT_NAME "XInput9_1_0")

target_include_directories(PrismLoader PRIVATE src)
target_link_libraries(PrismLoader PRIVATE minhook nlohmann_json::nlohmann_json sol2::sol2 lua::lua)
