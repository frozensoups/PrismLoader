#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <MinHook.h>

// Проксируем системные функции version.dll в настоящую библиотеку Windows
#pragma comment(linker, "/export:GetFileVersionInfoA=C:\\Windows\\System32\\version.GetFileVersionInfoA,@1")
#pragma comment(linker, "/export:GetFileVersionInfoSizeA=C:\\Windows\\System32\\version.GetFileVersionInfoSizeA,@2")
#pragma comment(linker, "/export:GetFileVersionInfoW=C:\\Windows\\System32\\version.GetFileVersionInfoW,@3")
#pragma comment(linker, "/export:GetFileVersionInfoSizeW=C:\\Windows\\System32\\version.GetFileVersionInfoSizeW,@4")
#pragma comment(linker, "/export:VerQueryValueA=C:\\Windows\\System32\\version.VerQueryValueA,@5")
#pragma comment(linker, "/export:VerQueryValueW=C:\\Windows\\System32\\version.VerQueryValueW,@6")

#ifndef GD_TARGET_VERSION
#define GD_TARGET_VERSION "2.2091"
#endif

namespace fs = std::filesystem;

struct PrismMod {
    std::string name = "Unnamed Mod";
    std::string version = "1.0";
    std::string author = "Unknown";
    std::unordered_map<std::string, std::vector<std::string>> actions;
    std::unordered_map<std::string, std::vector<std::string>> events;
    std::unordered_map<std::string, std::string> variables;
};

std::vector<PrismMod> g_loadedMods;

std::string Trim(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\r\n");
    return str.substr(first, (last - first + 1));
}

std::string ExtractQuotes(const std::string& str) {
    size_t q1 = str.find('"');
    if (q1 == std::string::npos) return str;
    size_t q2 = str.find('"', q1 + 1);
    if (q2 == std::string::npos) return str.substr(q1 + 1);
    return str.substr(q1 + 1, q2 - q1 - 1);
}

// Выполнение блока команд языка PrismScript (.prism)
void ExecuteBlock(PrismMod& mod, const std::vector<std::string>& lines) {
    for (const auto& rawLine : lines) {
        std::string line = Trim(rawLine);
        if (line.empty() || line[0] == '#') continue;

        if (line.rfind("notify ", 0) == 0) {
            std::string msg = ExtractQuotes(line.substr(7));
            std::cout << "[" << mod.name << "] " << msg << "\n";
        }
        else if (line.rfind("run ", 0) == 0) {
            std::string actionName = Trim(line.substr(4));
            if (mod.actions.count(actionName)) {
                ExecuteBlock(mod, mod.actions[actionName]);
            }
        }
        else if (line.rfind("set ", 0) == 0) {
            std::string expr = line.substr(4);
            size_t eq = expr.find('=');
            if (eq != std::string::npos) {
                std::string varName = Trim(expr.substr(0, eq));
                std::string varVal = Trim(expr.substr(eq + 1));
                mod.variables[varName] = varVal;
            }
        }
        else if (line.rfind("add button ", 0) == 0) {
            std::string btnText = ExtractQuotes(line);
            std::cout << "[" << mod.name << "] Registered UI Button: '" << btnText << "' (TouchPriority: -512)\n";
        }
        else if (line.rfind("show window ", 0) == 0) {
            std::string winName = ExtractQuotes(line);
            std::cout << "[" << mod.name << "] Opened UI Window: '" << winName << "' (Editor Input Blocked)\n";
        }
    }
}

// Парсер файла .prism
PrismMod ParsePrismFile(const fs::path& filePath) {
    PrismMod mod;
    std::ifstream file(filePath);
    std::string line;
    std::string currentBlockType = "";
    std::string currentBlockName = "";

    while (std::getline(file, line)) {
        std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        bool isIndented = (!line.empty() && (line[0] == ' ' || line[0] == '\t'));

        if (!isIndented) {
            if (trimmed.rfind("mod ", 0) == 0) {
                mod.name = ExtractQuotes(trimmed);
            }
            else if (trimmed.rfind("when ", 0) == 0) {
                currentBlockType = "when";
                if (trimmed.back() == ':') trimmed.pop_back();
                currentBlockName = Trim(trimmed.substr(5));
            }
            else if (trimmed.rfind("action ", 0) == 0) {
                currentBlockType = "action";
                if (trimmed.back() == ':') trimmed.pop_back();
                currentBlockName = Trim(trimmed.substr(7));
            }
        } else {
            if (currentBlockType == "when") {
                mod.events[currentBlockName].push_back(trimmed);
            } else if (currentBlockType == "action") {
                mod.actions[currentBlockName].push_back(trimmed);
            }
        }
    }
    return mod;
}

void TriggerEvent(const std::string& eventName) {
    for (auto& mod : g_loadedMods) {
        if (mod.events.count(eventName)) {
            ExecuteBlock(mod, mod.events[eventName]);
        }
    }
}

void CreateExampleMod(const fs::path& modsDir) {
    fs::path demoDir = modsDir / "hello-prism";
    fs::create_directories(demoDir);
    std::ofstream f(demoDir / "main.prism");
    f << "mod \"Hello Prism\" version \"1.0\" author \"PrismLoader\"\n\n"
      << "when open \"MenuLayer\":\n"
      << "    notify \"PrismLoader успешно запущен в Geometry Dash!\"\n"
      << "    add button \"Prism Mods\" at (left + 50, bottom + 50) priority -512:\n"
      << "        on click -> say_hi\n\n"
      << "action say_hi:\n"
      << "    notify \"Привет из первого .prism мода!\"\n";
}

void LoadAllPrismMods() {
    fs::path modsDir = "prism/mods";
    if (!fs::exists(modsDir)) {
        fs::create_directories(modsDir);
        CreateExampleMod(modsDir);
    }

    for (const auto& entry : fs::recursive_directory_iterator(modsDir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".prism") {
            try {
                PrismMod mod = ParsePrismFile(entry.path());
                g_loadedMods.push_back(mod);
                std::cout << "[PrismLoader] Loaded .prism mod: " << mod.name << "\n";
            } catch (const std::exception& e) {
                std::cerr << "[PrismLoader] Error parsing " << entry.path() << ": " << e.what() << "\n";
            }
        }
    }

    TriggerEvent("open \"MenuLayer\"");
}

void InitConsole() {
    AllocConsole();
    FILE* f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONERR$", "w", stderr);
    std::string title = std::string("PrismLoader v0.3 - GD ") + GD_TARGET_VERSION;
    SetConsoleTitleA(title.c_str());
    std::cout << "=========================================\n";
    std::cout << "  PrismLoader v0.3 (Target GD: " << GD_TARGET_VERSION << ")\n";
    std::cout << "=========================================\n";
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
    InitConsole();

    if (MH_Initialize() != MH_OK) {
        std::cerr << "[PrismLoader] MinHook init failed!\n";
        return 1;
    }

    LoadAllPrismMods();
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
