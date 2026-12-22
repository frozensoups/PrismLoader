#include <windows.h>
#include <winhttp.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <memory>
#include <thread>
#include <mutex>
#include <sol/sol.hpp>
#include <nlohmann/json.hpp>
#include <MinHook.h>
#include <miniz.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

// --- 1. ПРОКСИРОВАНИЕ СИСТЕМНОЙ VERSION.DLL ---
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

// --- 2. ГЛОБАЛЬНОЕ СОСТОЯНИЕ МОДОВ ---
struct LoadedMod {
    std::string name;
    std::unique_ptr<sol::state> lua;
    std::vector<std::pair<int, sol::protected_function>> keyCallbacks;
    std::vector<sol::protected_function> tickCallbacks;
};

static std::vector<LoadedMod> g_Mods;
static std::mutex g_ModsMutex;

// Упаковка папки мода в готовый .prsm файл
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

// Распаковка .prsm в prism/cache/<mod_name>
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

// --- 3. КОНФИГ И POLLINATIONS.AI HTTP ЗАПРОС ---
struct AiConfig {
    std::wstring host = L"gen.pollinations.ai";
    std::wstring path = L"/v1/chat/completions";
    std::string model = "openai/gpt-5.4-nano";
    std::string apiKey = "";
};

static char g_ApiKeyBuf[256] = "";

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
    std::ofstream("prism/config.json") << j.dump(4);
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
        cfg.model = j.value("ai_model", "openai/gpt-5.4-nano");
        cfg.apiKey = j.value("api_key", "");
        strncpy_s(g_ApiKeyBuf, cfg.apiKey.c_str(), sizeof(g_ApiKeyBuf) - 1);
    } catch (...) {}
    return cfg;
}

// --- 4. AI MOD BUILDER (ГЕНЕРАЦИЯ .PRSM ПО ПРОМПТУ) ---
void GenerateAIModTemplate(const std::string& modId, const std::string& userPrompt) {
    fs::path devDir = fs::path("prism/mods") / (modId + "_src");
    fs::create_directories(devDir);

    json manifest = {
        {"name", modId},
        {"version", "1.0.0"},
        {"description", userPrompt},
        {"entry", "main.lua"}
    };
    std::ofstream(devDir / "mod.json") << manifest.dump(4);

    // Генерируем готовый шаблон + копируем системный промпт для любого ИИ в буфер обмена
    std::string aiSystemPrompt =
        "Write ONLY valid Lua code for PrismLoader (Geometry Dash).\n"
        "Available API:\n"
        "- prism.log(str)\n"
        "- prism.notify(title, text)\n"
        "- prism.on_key(vk_code, function() ... end) -- e.g. 0x74 = F5\n"
        "- prism.on_tick(function() ... end)\n"
        "- prism.get_base_addr() / prism.read_float(addr) / prism.write_float(addr, val)\n"
        "Task: " + userPrompt;

    if (OpenClipboard(nullptr)) {
        EmptyClipboard();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, aiSystemPrompt.size() + 1);
        if (hg) {
            memcpy(GlobalLock(hg), aiSystemPrompt.c_str(), aiSystemPrompt.size() + 1);
            GlobalUnlock(hg);
            SetClipboardData(CF_TEXT, hg);
        }
        CloseClipboard();
    }

    std::ofstream luaOut(devDir / "main.lua");
    luaOut << "-- AI Prompt: " << userPrompt << "\n"
           << "prism.log('AI Mod [" << modId << "] loaded! Press F5 to test.')\n"
           << "prism.on_key(0x74, function()\n"
           << "    prism.notify('" << modId << "', 'Action triggered!')\n"
           << "end)\n";
    luaOut.close();

    fs::path outPrsm = fs::path("prism/mods") / (modId + ".prsm");
    if (PackPrsm(devDir, outPrsm)) {
        std::cout << "[AI Builder] Created " << outPrsm.string() << " and copied AI prompt to clipboard!\n";
        std::cout << "[AI Builder] Paste AI Lua response into " << (devDir / "main.lua").string() << " and run 'pack " << modId << "' or 'reload'.\n";
    }
}

void ConsoleCommandLoop() {
    std::cout << "\nCommands:\n"
              << "  reload               - Hot-reload all .prsm and folder mods\n"
              << "  ai <name> <prompt>   - Create AI mod scaffold + copy prompt to clipboard\n"
              << "  pack <name>          - Pack prism/mods/<name>_src into <name>.prsm\n\n";

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line == "reload") {
            ReloadAllMods();
        } else if (line.rfind("ai ", 0) == 0) {
            size_t sp = line.find(' ', 3);
            if (sp != std::string::npos) {
                GenerateAIModTemplate(line.substr(3, sp - 3), line.substr(sp + 1));
                ReloadAllMods();
            }
        } else if (line.rfind("pack ", 0) == 0) {
            std::string id = line.substr(5);
            fs::path src = fs::path("prism/mods") / (id + "_src");
            fs::path dst = fs::path("prism/mods") / (id + ".prsm");
            if (fs::exists(src) && PackPrsm(src, dst)) {
                std::cout << "[PrismLoader] Packed -> " << dst.string() << "\n";
                ReloadAllMods();
            }
        }
    }
}

void InitConsole() {
    AllocConsole();
    FILE* fOut;
    FILE* fIn;
    freopen_s(&fOut, "CONOUT$", "w", stdout);
    freopen_s(&fOut, "CONOUT$", "w", stderr);
    freopen_s(&fIn, "CONIN$", "r", stdin);
    SetConsoleTitleA("PrismLoader Console (v0.2 - .prsm + AI Builder)");
    std::cout << "[PrismLoader] Core initialized via version.dll!\n";
}

DWORD WINAPI MainThread(LPVOID) {
    InitConsole();
    if (MH_Initialize() != MH_OK) {
        std::cerr << "[PrismLoader] Failed to initialize MinHook!\n";
        return 1;
    }

    ReloadAllMods();
    std::thread(ConsoleCommandLoop).detach();

    // Основной цикл обработки клавиш и тиков модов
    bool prevKeyState[256]{};
    while (true) {
        {
            std::lock_guard<std::mutex> lock(g_ModsMutex);
            for (auto& mod : g_Mods) {
                for (auto& cb : mod.tickCallbacks) {
                    auto r = cb();
                    if (!r.valid()) {
                        sol::error err = r;
                        std::cerr << "[" << mod.name << "] Tick error: " << err.what() << "\n";
                    }
                }
                for (auto& [vk, cb] : mod.keyCallbacks) {
                    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
                    if (down && !prevKeyState[vk]) {
                        auto r = cb();
                        if (!r.valid()) {
                            sol::error err = r;
                            std::cerr << "[" << mod.name << "] Key error: " << err.what() << "\n";
                        }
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
