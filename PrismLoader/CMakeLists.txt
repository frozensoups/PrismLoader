cmake_minimum_required(VERSION 3.20)
project(PrismLoader VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

include(FetchContent)

set(JSON_BuildTests OFF CACHE INTERNAL "")
set(SOL2_BUILD_LUA OFF CACHE INTERNAL "")

set(GH "https://github.com")

FetchContent_Declare(minhook_src GIT_REPOSITORY "${GH}/TsudaKageyu/minhook.git" GIT_TAG v1.3.3)
FetchContent_Declare(json GIT_REPOSITORY "${GH}/nlohmann/json.git" GIT_TAG v3.11.3)
FetchContent_Declare(sol2 GIT_REPOSITORY "${GH}/ThePhD/sol2.git" GIT_TAG v3.3.0)
FetchContent_Declare(lua_src GIT_REPOSITORY "${GH}/lua/lua.git" GIT_TAG v5.4.6)
FetchContent_Declare(miniz_src GIT_REPOSITORY "${GH}/richgel999/miniz.git" GIT_TAG 3.0.2 SOURCE_SUBDIR non_existent_dir)
FetchContent_Declare(imgui_src GIT_REPOSITORY "${GH}/ocornut/imgui.git" GIT_TAG v1.91.6 SOURCE_SUBDIR non_existent_dir)

FetchContent_MakeAvailable(minhook_src json sol2 lua_src miniz_src imgui_src)

add_library(minhook STATIC
    "${minhook_src_SOURCE_DIR}/src/buffer.c"
    "${minhook_src_SOURCE_DIR}/src/hook.c"
    "${minhook_src_SOURCE_DIR}/src/trampoline.c"
    "${minhook_src_SOURCE_DIR}/src/hde/hde32.c"
    "${minhook_src_SOURCE_DIR}/src/hde/hde64.c"
)
target_include_directories(minhook PUBLIC "${minhook_src_SOURCE_DIR}/include")

file(GLOB LUA_SOURCES "${lua_src_SOURCE_DIR}/*.c")
list(REMOVE_ITEM LUA_SOURCES "${lua_src_SOURCE_DIR}/lua.c" "${lua_src_SOURCE_DIR}/luac.c" "${lua_src_SOURCE_DIR}/onelua.c")
add_library(lua STATIC ${LUA_SOURCES})
target_include_directories(lua PUBLIC ${lua_src_SOURCE_DIR})

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniz_export.h" "#define MINIZ_EXPORT\n")
add_library(miniz STATIC
    "${miniz_src_SOURCE_DIR}/miniz.c"
    "${miniz_src_SOURCE_DIR}/miniz_tdef.c"
    "${miniz_src_SOURCE_DIR}/miniz_tinfl.c"
    "${miniz_src_SOURCE_DIR}/miniz_zip.c"
)
target_include_directories(miniz PUBLIC "${miniz_src_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")

add_library(imgui STATIC
    "${imgui_src_SOURCE_DIR}/imgui.cpp"
    "${imgui_src_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_src_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_src_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_src_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_src_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
)
target_include_directories(imgui PUBLIC "${imgui_src_SOURCE_DIR}" "${imgui_src_SOURCE_DIR}/backends")

add_library(PrismLoader SHARED
    src/main.cpp
    src/proxy.def
)

set_target_properties(PrismLoader PROPERTIES OUTPUT_NAME "version")
target_include_directories(PrismLoader PRIVATE 
    src 
    "${sol2_SOURCE_DIR}/include"
)
target_link_libraries(PrismLoader PRIVATE minhook nlohmann_json::nlohmann_json sol2::sol2 lua miniz imgui opengl32 winhttp)
