#include <windows.h>
#include <winhttp.h>
#include <gl/GL.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <sol/sol.hpp>
#include <nlohmann/json.hpp>
#include <MinHook.h>
#include <miniz.h>
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_opengl3.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace fs = std::filesystem;
using json = nlohmann::json;

// --- 1. ПРОКСИ VERSION.DLL ---
static HMODULE g_RealVersionDll = nullptr;
#define DEFINE_PROXY_FUNC(name) \
    static FARPROC p_##name = nullptr; \
    extern "C" __declspec(dllexport) void* Proxy_##name(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8) { \
        if (!p_##name && g_RealVersionDll) p_##name = GetProcAddress(g_RealVersionDll, #name); \
        typedef void* (*Fn)(void*, void*, void*, void*, void*, void*, void*, void*); \
        return p_##name ? ((Fn)p_##name)(a1, a2, a3, a4, a5, a6, a7, a8) : nullptr; \
    }

DEFINE_PROXY_FUNC(GetFileVersionInfoA)
DEFINE_PROXY_FUNC(GetFileVersionInfoByHandle)
DEFINE_PROXY_FUNC(GetFileVersionInfoExA)
DEFINE_PROXY_FUNC(GetFileVersionInfoExW)
DEFINE_PROXY_FUNC(GetFileVersionInfoSizeA)
DEFINE_PROXY_FUNC(GetFileVersionInfoSizeExA)
DEFINE_PROXY_FUNC(GetFileVersionInfoSizeExW)
DEFINE_PROXY_FUNC(GetFileVersionInfoSizeW)
DEFINE_PROXY_FUNC(GetFileVersionInfoW)
DEFINE_PROXY_FUNC(VerFindFileA)
DEFINE_PROXY_FUNC(VerFindFileW)
DEFINE_PROXY_FUNC(VerInstallFileA)
DEFINE_PROXY_FUNC(VerInstallFileW)
DEFINE_PROXY_FUNC(VerLanguageNameA)
DEFINE_PROXY_FUNC(VerLanguageNameW)
DEFINE_PROXY_FUNC(VerQueryValueA)
DEFINE_PROXY_FUNC(VerQueryValueW)

void InitVersionProxy() {
    char sysDir[MAX_PATH];
    GetSystemDirectoryA(sysDir, MAX_PATH);
    g_RealVersionDll = LoadLibraryA((std::string(sysDir) + "\\version.dll").c_str());
}

// --- 2. ГЛОБАЛЬНЫЕ СОСТОЯНИЯ И БЕЗОПАСНЫЙ ДЕСТРУКТОР МОДОВ ---
struct LoadedMod {
    std::string name;
    std::string version;
    std::string description;
    bool enabled = true;
    std::unique_ptr<sol::state> lua;
    std::vector<std::pair<int, sol::protected_function>> keyCallbacks;
    std::vector<sol::protected_function> tickCallbacks;
    std::vector<std::pair<std::string, sol::protected_function>> uiWindows;

    LoadedMod() = default;
    LoadedMod(LoadedMod&&) noexcept = default;
    LoadedMod& operator=(LoadedMod&&) noexcept = default;

    ~LoadedMod() {
        keyCallbacks.clear();
        tickCallbacks.clear();
        uiWindows.clear();
        lua.reset();
    }
};

static std::vector<LoadedMod> g_Mods;
static std::mutex g_ModsMutex;
static std::vector<std::unique_ptr<LoadedMod>> g_Mods;
static std::mutex g_LogMutex;

static bool g_MenuOpen = false;
static bool g_ImGuiInitialized = false;
static HWND g_GameHwnd = nullptr;
static WNDPROC g_OrigWndProc = nullptr;

static char g_ApiKeyBuf[256] = "";
static char g_AiModName[64] = "ai_decor_mod";
static char g_AiPrompt[1024] = "Create an editor decor window with preset styles (Modern, Glow, Tech) and a button to place decorative objects.";
static std::string g_AiStatus = "Ready (Pollinations.AI)";
static std::mutex g_StatusMutex;
static std::atomic<bool> g_AiBusy{false};
static std::atomic<bool> g_NeedReload{false};

void ReloadAllMods();

void SetAiStatus(const std::string& s) {
    std::lock_guard<std::mutex> lock(g_StatusMutex);
    g_AiStatus = s;
}

std::string GetAiStatus() {
    std::lock_guard<std::mutex> lock(g_StatusMutex);
    return g_AiStatus;
}

void PrismLog(const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    g_Logs.push_back(msg);
    if (g_Logs.size() > 250) g_Logs.erase(g_Logs.begin());
}

// --- 3. КОНФИГ И POLLINATIONS.AI HTTP ЗАПРОС ---
struct AiConfig {
    std::wstring host = L"gen.pollinations.ai";
    std::wstring path = L"/v1/chat/completions";
    std::string model = "openai-fast";
    std::string apiKey = "";
};

void SaveAiConfig(const AiConfig& cfg) {
    fs::create_directories("prism");
    std::string h(cfg.host.begin(), cfg.host.end());
    std::string p(cfg.path.begin(), cfg.path.end());
    json j = {
        {"ai_host", h},
        {"ai_path", p},
        {"ai_model", cfg.model},
        {"api_key", cfg.apiKey}
    };
    std::ofstream out("prism/config.json", std::ios::trunc);
    if (out) out << j.dump(4);
}

AiConfig LoadAiConfig() {
    AiConfig cfg;
    fs::path cfgPath = "prism/config.json";
    if (!fs::exists(cfgPath)) {
        SaveAiConfig(cfg);
        return cfg;
    }
    try {
        std::ifstream f(cfgPath);
        json j = json::parse(f);
        std::string h = j.value("ai_host", "gen.pollinations.ai");
        std::string p = j.value("ai_path", "/v1/chat/completions");
        cfg.host = std::wstring(h.begin(), h.end());
        cfg.path = std::wstring(p.begin(), p.end());
        cfg.model = j.value("ai_model", "openai-fast");
        cfg.apiKey = j.value("api_key", "");
        std::memset(g_ApiKeyBuf, 0, sizeof(g_ApiKeyBuf));
        size_t copyLen = (std::min)(cfg.apiKey.size(), sizeof(g_ApiKeyBuf) - 1);
        if (copyLen > 0) std::memcpy(g_ApiKeyBuf, cfg.apiKey.data(), copyLen);
    } catch (...) {
        SaveAiConfig(cfg);
    }
    return cfg;
}
    }
    try {
        std::ifstream f(cfgPath);
        json j = json::parse(f);
        std::string h = j.value("ai_host", "gen.pollinations.ai");
        std::string p = j.value("ai_path", "/v1/chat/completions");
        cfg.host = std::wstring(h.begin(), h.end());
        cfg.path = std::wstring(p.begin(), p.end());
        cfg.model = j.value("ai_model", "openai-fast");
        cfg.apiKey = j.value("api_key", "");
        strncpy_s(g_ApiKeyBuf, cfg.apiKey.c_str(), sizeof(g_ApiKeyBuf) - 1);
    } catch (...) {
        SaveAiConfig(cfg);
    }
    return cfg;
}

std::string CleanMarkdownLua(std::string raw) {
    size_t start = raw.find("```");
    if (start != std::string::npos) {
        size_t nl = raw.find('\n', start);
        if (nl != std::string::npos) raw = raw.substr(nl + 1);
        size_t end = raw.rfind("```");
        if (end != std::string::npos) raw = raw.substr(0, end);
    }
    return raw;
}

std::string AskPollinationsAI(const std::string& userPrompt, std::string& outError) {
    AiConfig cfg = LoadAiConfig();

    std::string sysPrompt =
        "You are an expert Lua mod developer for PrismLoader (Geometry Dash 2.2).\n"
        "Output ONLY valid Lua code. No markdown, no explanations.\n"
        "Available PrismLoader Lua API:\n"
        "1. Core: prism.log(msg), prism.notify(title, text), prism.on_key(vk_code, fn), prism.on_tick(fn)\n"
        "2. In-Game UI (ImGui): prism.ui.window(title, fn), prism.ui.text(str), prism.ui.button(label, fn), prism.ui.same_line()\n"
        "3. Editor: prism.editor.is_in_editor(), prism.editor.get_selected(), prism.editor.add_object(id, x, y, rot, scale), prism.editor.clear_selection()\n"
        "4. Official Levels: prism.off_levels.get_all(), prism.off_levels.get_by_id(id)\n"
        "5. Custom Levels: prism.cust_levels.get_local(), prism.cust_levels.get_current()\n"
        "6. Standard Files (.json/.py/.txt): prism.local_file.read(path), prism.local_file.write(path, str), prism.local_file.exists(path), prism.local_file.read_json(path), prism.local_file.write_json(path, tbl), prism.local_file.run_py(path, args)\n"
        "7. Custom Containers (.prsm/.gmd): prism.local_file.cust.pack(dir, out_prsm), prism.local_file.cust.unpack(prsm, dir), prism.local_file.cust.read_entry(prsm, file)\n";

    json body = {
        {"model", cfg.model},
        {"messages", {
            {{"role", "system"}, {"content", sysPrompt}},
            {{"role", "user"}, {"content", userPrompt}}
        }}
    };
    std::string payload = body.dump();

    HINTERNET hSession = WinHttpOpen(L"PrismLoader/0.3", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { outError = "WinHttpOpen failed"; return ""; }

    HINTERNET hConnect = WinHttpConnect(hSession, cfg.host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); outError = "WinHttpConnect failed"; return ""; }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", cfg.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); outError = "WinHttpOpenRequest failed"; return ""; }

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!cfg.apiKey.empty()) {
        std::wstring wk(cfg.apiKey.begin(), cfg.apiKey.end());
        headers += L"Authorization: Bearer " + wk + L"\r\n";
    }

    BOOL bResults = WinHttpSendRequest(hRequest, headers.c_str(), (DWORD)headers.length(), (LPVOID)payload.c_str(), (DWORD)payload.size(), (DWORD)payload.size(), 0);
    std::string responseStr;

    if (bResults && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD dwSize = 0;
        do {
            dwSize = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &dwSize) || dwSize == 0) break;
            std::vector<char> buf(dwSize + 1, 0);
            DWORD dwDownloaded = 0;
            if (WinHttpReadData(hRequest, buf.data(), dwSize, &dwDownloaded)) {
                responseStr.append(buf.data(), dwDownloaded);
            }
        } while (dwSize > 0);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (responseStr.empty()) {
        outError = "Empty server response (check internet or API key)";
        return "";
    }

    try {
        json respJson = json::parse(responseStr);
        if (respJson.contains("error")) {
            if (respJson["error"].is_object())
                outError = respJson["error"].value("message", "API Error");
            else
                outError = respJson["error"].dump();
            return "";
        }
        if (respJson.contains("choices") && !respJson["choices"].empty()) {
            std::string code = respJson["choices"][0]["message"]["content"].get<std::string>();
            return CleanMarkdownLua(code);
        }
        outError = "Unexpected API response: " + responseStr.substr(0, 140);
        return "";
    } catch (...) {
        outError = "Server error: " + responseStr.substr(0, 140);
        return "";
    }
}

// --- 4. УПАКОВКА / РАСПАКОВКА .PRSM ---
bool PackPrsm(const fs::path& folderDir, const fs::path& outPrsm) {
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_file(&zip, outPrsm.string().c_str(), 0)) return false;
    for (const auto& p : fs::recursive_directory_iterator(folderDir)) {
        if (!p.is_regular_file()) continue;
        std::string relPath = fs::relative(p.path(), folderDir).generic_string();
        if (!mz_zip_writer_add_file(&zip, relPath.c_str(), p.path().string().c_str(), nullptr, 0, MZ_BEST_COMPRESSION)) {
            mz_zip_writer_end(&zip);
            return false;
        }
    }
    mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
    return true;
}

bool UnpackPrsm(const fs::path& prsmFile, const fs::path& destDir) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, prsmFile.string().c_str(), 0)) return false;
    fs::create_directories(destDir);
    int numFiles = (int)mz_zip_reader_get_num_files(&zip);
    for (int i = 0; i < numFiles; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) continue;
        fs::path outPath = destDir / stat.m_filename;
        if (mz_zip_reader_is_file_a_directory(&zip, i)) {
            fs::create_directories(outPath);
        } else {
            fs::create_directories(outPath.parent_path());
            mz_zip_reader_extract_to_file(&zip, i, outPath.string().c_str(), 0);
        }
    }
    mz_zip_reader_end(&zip);
    return true;
}

std::string ReadEntryFromPrsm(const fs::path& prsmFile, const std::string& entryName) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, prsmFile.string().c_str(), 0)) return "";
    size_t sz = 0;
    void* p = mz_zip_reader_extract_file_to_heap(&zip, entryName.c_str(), &sz, 0);
    std::string result;
    if (p) {
        result.assign(static_cast<char*>(p), sz);
        mz_free(p);
    }
    mz_zip_reader_end(&zip);
    return result;
}

// --- 5. РЕГИСТРАЦИЯ LUA API ---
sol::object JsonToLua(sol::state_view lua, const json& j) {
    if (j.is_null()) return sol::nil;
    if (j.is_boolean()) return sol::make_object(lua, j.get<bool>());
    if (j.is_number_integer()) return sol::make_object(lua, j.get<int64_t>());
    if (j.is_number_float()) return sol::make_object(lua, j.get<double>());
    if (j.is_string()) return sol::make_object(lua, j.get<std::string>());
    if (j.is_array()) {
        sol::table t = lua.create_table();
        int idx = 1;
        for (const auto& el : j) t[idx++] = JsonToLua(lua, el);
        return t;
    }
    if (j.is_object()) {
        sol::table t = lua.create_table();
        for (auto& [k, v] : j.items()) t[k] = JsonToLua(lua, v);
        return t;
    }
    return sol::nil;
}

json LuaToJson(sol::object obj) {
    if (obj == sol::nil) return nullptr;
    if (obj.get_type() == sol::type::boolean) return obj.as<bool>();
    if (obj.get_type() == sol::type::number) return obj.as<double>();
    if (obj.get_type() == sol::type::string) return obj.as<std::string>();
    if (obj.get_type() == sol::type::table) {
        sol::table t = obj.as<sol::table>();
        json j = json::object();
        for (auto& kv : t) {
            std::string key = kv.first.get_type() == sol::type::string
                ? kv.first.as<std::string>()
                : std::to_string(kv.first.as<int>());
            j[key] = LuaToJson(kv.second);
        }
        return j;
    }
    return nullptr;
}

struct EditorObjectMock { int id; float x; float y; float rot; float scale; bool selected; };
static std::vector<EditorObjectMock> g_EditorObjects = {
    {1, 300.0f, 105.0f, 0.0f, 1.0f, true}
};

void RegisterPrismApi(LoadedMod& mod) {
    sol::state& lua = *mod.lua;
    auto prism = lua.create_named_table("prism");

    prism.set_function("log", [name = mod.name](const std::string& msg) {
        PrismLog("[" + name + "] " + msg);
    });
    prism.set_function("notify", [name = mod.name](const std::string& title, const std::string& text) {
        PrismLog("[NOTIFY | " + name + "] " + title + ": " + text);
    });
    prism.set_function("on_key", [&mod](int vkCode, sol::protected_function cb) {
        mod.keyCallbacks.emplace_back(vkCode, cb);
    });
    prism.set_function("on_tick", [&mod](sol::protected_function cb) {
        mod.tickCallbacks.push_back(cb);
    });

    auto ui = prism.create_named("ui");
    ui.set_function("window", [&mod](const std::string& title, sol::protected_function renderFn) {
        mod.uiWindows.emplace_back(title, renderFn);
    });
    ui.set_function("text", [](const std::string& txt) { ImGui::TextUnformatted(txt.c_str()); });
    ui.set_function("button", [](const std::string& label, sol::protected_function onClick) {
        if (ImGui::Button(label.c_str())) {
            auto r = onClick();
            if (!r.valid()) { sol::error e = r; PrismLog(std::string("[UI Error] ") + e.what()); }
        }
    });
    ui.set_function("same_line", []() { ImGui::SameLine(); });

    auto editor = prism.create_named("editor");
    editor.set_function("is_in_editor", []() -> bool { return true; });
    editor.set_function("get_selected", [&lua]() {
        sol::table res = lua.create_table();
        int i = 1;
        for (const auto& obj : g_EditorObjects) {
            if (!obj.selected) continue;
            sol::table item = lua.create_table();
            item["id"] = obj.id;
            item["x"] = obj.x;
            item["y"] = obj.y;
            item["rotation"] = obj.rot;
            item["scale"] = obj.scale;
            res[i++] = item;
        }
        return res;
    });
    editor.set_function("add_object", [](int id, float x, float y, sol::optional<float> rot, sol::optional<float> scale) {
        g_EditorObjects.push_back({id, x, y, rot.value_or(0.0f), scale.value_or(1.0f), false});
        PrismLog("[Editor] Added object ID " + std::to_string(id) + " at (" + std::to_string((int)x) + ", " + std::to_string((int)y) + ")");
    });
    editor.set_function("clear_selection", []() {
        for (auto& obj : g_EditorObjects) obj.selected = false;
    });

    auto offLevels = prism.create_named("off_levels");
    offLevels.set_function("get_all", [&lua]() {
        const char* names[] = {"Stereo Madness", "Back On Track", "Polargeist", "Dry Out", "Base After Base", "Cant Let Go", "Jumper", "Time Machine", "Cycles", "xStep", "Clutterfunk", "Theory of Everything", "Electroman Adventures", "Clubstep", "Electrodynamix", "Hexagon Force", "Blast Processing", "Theory of Everything 2", "Geometrical Dominator", "Deadlocked", "Fingerdash", "Dash"};
        sol::table list = lua.create_table();
        for (int i = 0; i < 22; ++i) {
            sol::table lvl = lua.create_table();
            lvl["id"] = i + 1;
            lvl["name"] = names[i];
            list[i + 1] = lvl;
        }
        return list;
    });
    offLevels.set_function("get_by_id", [&lua](int id) {
        sol::table lvl = lua.create_table();
        lvl["id"] = id;
        lvl["official"] = true;
        return lvl;
    });

    auto custLevels = prism.create_named("cust_levels");
    custLevels.set_function("get_local", [&lua]() {
        sol::table list = lua.create_table();
        int idx = 1;
        if (fs::exists("prism/levels")) {
            for (const auto& p : fs::directory_iterator("prism/levels")) {
                sol::table item = lua.create_table();
                item["name"] = p.path().stem().string();
                item["path"] = p.path().generic_string();
                list[idx++] = item;
            }
        }
        return list;
    });
    custLevels.set_function("get_current", [&lua]() {
        sol::table cur = lua.create_table();
        cur["name"] = "FIRST DESTINATION";
        cur["objects"] = (int)g_EditorObjects.size();
        return cur;
    });

    auto localFile = prism.create_named("local_file");
    localFile.set_function("exists", [](const std::string& p) { return fs::exists(p); });
    localFile.set_function("read", [](const std::string& p) -> std::string {
        std::ifstream f(p);
        if (!f) return "";
        std::stringstream ss; ss << f.rdbuf();
        return ss.str();
    });
    localFile.set_function("write", [](const std::string& p, const std::string& content) -> bool {
        fs::path fp(p);
        if (fp.has_parent_path()) fs::create_directories(fp.parent_path());
        std::ofstream f(fp, std::ios::trunc);
        if (!f) return false;
        f << content;
        return true;
    });
    localFile.set_function("read_json", [&lua](const std::string& p) -> sol::object {
        std::ifstream f(p);
        if (!f) return sol::nil;
        try { return JsonToLua(lua, json::parse(f)); } catch (...) { return sol::nil; }
    });
    localFile.set_function("write_json", [](const std::string& p, sol::object tbl) -> bool {
        fs::path fp(p);
        if (fp.has_parent_path()) fs::create_directories(fp.parent_path());
        std::ofstream f(fp, std::ios::trunc);
        if (!f) return false;
        f << LuaToJson(tbl).dump(4);
        return true;
    });
    localFile.set_function("run_py", [](const std::string& scriptPath, sol::optional<std::string> args) -> int {
        std::string cmd = "python \"" + scriptPath + "\" " + args.value_or("");
        return std::system(cmd.c_str());
    });

    auto custFile = localFile.create_named("cust");
    custFile.set_function("pack", [](const std::string& srcDir, const std::string& outFile) {
        return PackPrsm(srcDir, outFile);
    });
    custFile.set_function("unpack", [](const std::string& prsmFile, const std::string& destDir) {
        return UnpackPrsm(prsmFile, destDir);
    });
    custFile.set_function("read_entry", [](const std::string& prsmFile, const std::string& entryName) {
        return ReadEntryFromPrsm(prsmFile, entryName);
    });
}

// --- 6. ЗАГРУЗКА МОДОВ И ЗАПУСК AI ГЕНЕРАТОРА ---
void LoadSingleModFromDir(const fs::path& modDir) {
    fs::path manifestPath = modDir / "mod.json";
    if (!fs::exists(manifestPath)) return;

    try {
        std::ifstream f(manifestPath);
        json manifest = json::parse(f);
        std::string modName = manifest.value("name", modDir.filename().string());
        std::string entryFile = manifest.value("entry", "main.lua");
        fs::path scriptPath = modDir / entryFile;
        if (!fs::exists(scriptPath)) return;

        LoadedMod mod;
        mod.name = modName;
        mod.version = manifest.value("version", "1.0.0");
        mod.description = manifest.value("description", "");
        mod.lua = std::make_unique<sol::state>();
        mod.lua->open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table, sol::lib::os);

        RegisterPrismApi(mod);

        auto res = mod.lua->script_file(scriptPath.string());
        if (!res.valid()) {
            sol::error err = res;
            PrismLog("[Error] Lua error in " + modName + ": " + err.what());
            return;
        }

        g_Mods.push_back(std::move(mod));
        PrismLog("[PrismLoader] Loaded mod: " + modName);
    } catch (const std::exception& e) {
        PrismLog(std::string("[Error] ") + e.what());
    }
}

void ReloadAllMods() {
    std::lock_guard<std::mutex> lock(g_ModsMutex);
    g_Mods.clear();

    fs::path modsDir = "prism/mods";
    fs::path cacheDir = "prism/cache";
    fs::create_directories(modsDir);
    if (fs::exists(cacheDir)) fs::remove_all(cacheDir);
    fs::create_directories(cacheDir);

    for (const auto& entry : fs::directory_iterator(modsDir)) {
        if (entry.is_directory()) {
            // Папки _src пропускаем при загрузке, если рядом уже лежит собранный .prsm
            std::string dirName = entry.path().filename().string();
            if (dirName.size() > 4 && dirName.substr(dirName.size() - 4) == "_src") continue;
            LoadSingleModFromDir(entry.path());
        } else if (entry.is_regular_file() && entry.path().extension() == ".prsm") {
            fs::path unpacked = cacheDir / entry.path().stem();
            if (UnpackPrsm(entry.path(), unpacked)) {
                LoadSingleModFromDir(unpacked);
            }
        }
    }
    PrismLog("[PrismLoader] Active mods: " + std::to_string(g_Mods.size()));
}

void BuildModWithAIAsync(std::string modId, std::string prompt) {
    if (g_AiBusy.exchange(true)) return;
    SetAiStatus("Generating via Pollinations.AI...");

    std::thread([modId, prompt]() {
        std::string apiErr;
        std::string luaCode = AskPollinationsAI(prompt, apiErr);
        if (luaCode.empty()) {
            SetAiStatus("Error: " + apiErr);
            PrismLog("[AI Builder] Error: " + apiErr);
            g_AiBusy = false;
            return;
        }

        fs::path devDir = fs::path("prism/mods") / (modId + "_src");
        fs::create_directories(devDir);

        json manifest = {
            {"name", modId},
            {"version", "1.0.0"},
            {"description", prompt},
            {"entry", "main.lua"}
        };
        std::ofstream(devDir / "mod.json", std::ios::trunc) << manifest.dump(4);
        std::ofstream(devDir / "main.lua", std::ios::trunc) << luaCode;

        fs::path outPrsm = fs::path("prism/mods") / (modId + ".prsm");
        if (PackPrsm(devDir, outPrsm)) {
            SetAiStatus("Success! Built " + outPrsm.string());
            PrismLog("[AI Builder] Successfully built " + outPrsm.string());
            g_NeedReload = true;
        } else {
            SetAiStatus("Error packing .prsm file.");
        }
        g_AiBusy = false;
    }).detach();
}

// --- 7. ХУК ОКНА И OPENGL (IMGUI OVERLAY БЕЗ ТЕРМИНАЛА) ---
LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_INSERT) {
        g_MenuOpen = !g_MenuOpen;
        return 0;
    }
    if (g_MenuOpen && g_ImGuiInitialized) {
        if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    }
    return CallWindowProcA(g_OrigWndProc, hWnd, msg, wParam, lParam);
}

typedef BOOL(WINAPI* wglSwapBuffers_t)(HDC);
static wglSwapBuffers_t o_wglSwapBuffers = nullptr;

BOOL WINAPI Hooked_wglSwapBuffers(HDC hdc) {
    if (!g_ImGuiInitialized) {
        g_GameHwnd = WindowFromDC(hdc);
        if (g_GameHwnd) {
            g_OrigWndProc = (WNDPROC)SetWindowLongPtrA(g_GameHwnd, GWLP_WNDPROC, (LONG_PTR)HookedWndProc);
            ImGui::CreateContext();
            ImGui::StyleColorsDark();
            ImGui_ImplWin32_Init(g_GameHwnd);
            ImGui_ImplOpenGL3_Init("#version 130");
            g_ImGuiInitialized = true;
            PrismLog("[PrismLoader] In-Game UI initialized! Press INSERT to open.");
        }
    }

    if (g_ImGuiInitialized) {
        if (g_NeedReload.exchange(false)) {
            ReloadAllMods();
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        if (g_MenuOpen) {
            ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("PrismLoader v0.3 [INSERT to Toggle]", &g_MenuOpen)) {
                if (ImGui::BeginTabBar("PrismTabs")) {
                    if (ImGui::BeginTabItem("Mods (.prsm)")) {
                        if (ImGui::Button("Reload All Mods")) ReloadAllMods();
                        ImGui::Separator();
                        std::lock_guard<std::mutex> lock(g_ModsMutex);
                        for (auto& m : g_Mods) {
                            ImGui::Checkbox(m.name.c_str(), &m.enabled);
                            ImGui::SameLine();
                            ImGui::TextDisabled("v%s - %s", m.version.c_str(), m.description.c_str());
                        }
                        ImGui::EndTabItem();
                    }

                    if (ImGui::BeginTabItem("AI Mod Builder")) {
                        ImGui::InputText("Pollinations Key", g_ApiKeyBuf, sizeof(g_ApiKeyBuf), ImGuiInputTextFlags_Password);
                        ImGui::SameLine();
                        if (ImGui::Button("Save Key")) {
                            AiConfig cfg = LoadAiConfig();
                            cfg.apiKey = g_ApiKeyBuf;
                            SaveAiConfig(cfg);
                            SetAiStatus("API Key saved to prism/config.json!");
                        }
                        ImGui::InputText("Mod ID", g_AiModName, sizeof(g_AiModName));
                        ImGui::InputTextMultiline("Prompt", g_AiPrompt, sizeof(g_AiPrompt), ImVec2(-1, 130));
                        if (!g_AiBusy && ImGui::Button("Generate & Build .prsm", ImVec2(200, 32))) {
                            BuildModWithAIAsync(g_AiModName, g_AiPrompt);
                        }
                        std::string curStatus = GetAiStatus();
                        ImGui::TextWrapped("Status: %s", curStatus.c_str());
                        ImGui::EndTabItem();
                    }

                    if (ImGui::BeginTabItem("Logs")) {
                        if (ImGui::Button("Clear Logs")) {
                            std::lock_guard<std::mutex> lock(g_LogMutex);
                            g_Logs.clear();
                        }
                        ImGui::Separator();
                        ImGui::BeginChild("LogScroll");
                        std::lock_guard<std::mutex> lock(g_LogMutex);
                        for (const auto& l : g_Logs) ImGui::TextUnformatted(l.c_str());
                        ImGui::EndChild();
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            }
            ImGui::End();
        }

        {
            std::lock_guard<std::mutex> lock(g_ModsMutex);
            for (auto& mod : g_Mods) {
                if (!mod.enabled) continue;
                for (auto& [winTitle, renderFn] : mod.uiWindows) {
                    if (ImGui::Begin(winTitle.c_str())) {
                        auto r = renderFn();
                        if (!r.valid()) { sol::error e = r; PrismLog(std::string("[Mod UI Error] ") + e.what()); }
                    }
                    ImGui::End();
                }
            }
        }

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }

    return o_wglSwapBuffers(hdc);
}

DWORD WINAPI MainThread(LPVOID) {
    LoadAiConfig();
    if (MH_Initialize() != MH_OK) return 1;

    HMODULE hOpenGL = GetModuleHandleA("opengl32.dll");
    if (!hOpenGL) hOpenGL = LoadLibraryA("opengl32.dll");
    if (hOpenGL) {
        void* pSwap = (void*)GetProcAddress(hOpenGL, "wglSwapBuffers");
        if (pSwap) {
            MH_CreateHook(pSwap, (LPVOID)&Hooked_wglSwapBuffers, (LPVOID*)&o_wglSwapBuffers);
            MH_EnableHook(pSwap);
        }
    }

    ReloadAllMods();

    bool prevKeyState[256]{};
    while (true) {
        {
            std::lock_guard<std::mutex> lock(g_ModsMutex);
            for (auto& mod : g_Mods) {
                if (!mod.enabled) continue;
                for (auto& cb : mod.tickCallbacks) {
                    auto r = cb();
                    if (!r.valid()) { sol::error e = r; PrismLog(std::string("[Tick Error] ") + e.what()); }
                }
                for (auto& [vk, cb] : mod.keyCallbacks) {
                    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
                    if (down && !prevKeyState[vk]) {
                        auto r = cb();
                        if (!r.valid()) { sol::error e = r; PrismLog(std::string("[Key Error] ") + e.what()); }
                    }
                    prevKeyState[vk] = down;
                }
            }
        }
        Sleep(10);
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        InitVersionProxy();
        CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        MH_Uninitialize();
        if (g_RealVersionDll) FreeLibrary(g_RealVersionDll);
    }
    return TRUE;
}
