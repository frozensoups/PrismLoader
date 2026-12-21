#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sol/sol.hpp>
#include <nlohmann/json.hpp>
#include <MinHook.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

void InitConsole() {
    AllocConsole();
    FILE* f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    SetConsoleTitleA("PrismLoader Console");
    std::cout << "[PrismLoader] Core initialized!\n";
}

void LoadMods() {
    fs::path modsDir = "prism/mods";
    if (!fs::exists(modsDir)) {
        fs::create_directories(modsDir);
        std::cout << "[PrismLoader] Created directory: prism/mods\n";
    }

    for (const auto& entry : fs::directory_iterator(modsDir)) {
        if (!entry.is_directory()) continue;

        fs::path manifestPath = entry.path() / "mod.json";
        if (!fs::exists(manifestPath)) continue;

        try {
            std::ifstream f(manifestPath);
            json manifest = json::parse(f);

            std::string modName = manifest.value("name", "Unknown Mod");
            std::string entryFile = manifest.value("entry", "main.lua");
            fs::path scriptPath = entry.path() / entryFile;

            if (fs::exists(scriptPath)) {
                sol::state lua;
                lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table);

                // Регистрируем базовое API PrismLoader для Lua
                auto prism = lua.create_named_table("prism");
                prism.set_function("log", [modName](const std::string& msg) {
                    std::cout << "[" << modName << "] " << msg << "\n";
                });

                lua.script_file(scriptPath.string());
                std::cout << "[PrismLoader] Loaded mod: " << modName << "\n";
            }
        } catch (const std::exception& e) {
            std::cerr << "[PrismLoader] Error loading mod: " << e.what() << "\n";
        }
    }
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
    InitConsole();
    
    if (MH_Initialize() != MH_OK) {
        std::cerr << "[PrismLoader] Failed to initialize MinHook!\n";
        return 1;
    }

    LoadMods();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        MH_Uninitialize();
    }
    return TRUE;
}
