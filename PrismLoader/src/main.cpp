#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <MinHook.h>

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
};

std::vector<PrismMod> g_loadedMods;
std::ofstream g_logFile;

void Log(const std::string& msg) {
    if (g_logFile.is_open()) {
        g_logFile << msg << std::endl;
        g_logFile.flush();
    }
}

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

// =========================================================================
// Привязка к libcocos2d.dll
// =========================================================================
struct CCPoint { float x; float y; };

typedef void* (__cdecl* fn_CCDirector_sharedDirector)();
typedef void* (__thiscall* fn_CCDirector_getRunningScene)(void* self);
typedef void (__thiscall* fn_CCDirector_replaceScene)(void* self, void* scene);
typedef void* (__cdecl* fn_CCLabelBMFont_create)(const char* str, const char* fntFile);
typedef void* (__cdecl* fn_CCMenuItemLabel_create)(void* label, void* target, void* selector);
typedef void* (__cdecl* fn_CCMenu_createWithItem)(void* item);
typedef void (__thiscall* fn_CCNode_addChild)(void* self, void* child, int zOrder);
typedef void (__thiscall* fn_CCNode_setPosition)(void* self, const CCPoint& pos);
typedef void (__thiscall* fn_CCNode_setScale)(void* self, float scale);
typedef void (__thiscall* fn_CCLayer_setTouchPriority)(void* self, int priority);

fn_CCDirector_sharedDirector p_sharedDirector = nullptr;
fn_CCDirector_getRunningScene p_getRunningScene = nullptr;
fn_CCDirector_replaceScene p_replaceScene = nullptr;
fn_CCDirector_replaceScene orig_replaceScene = nullptr;
fn_CCLabelBMFont_create p_labelCreate = nullptr;
fn_CCMenuItemLabel_create p_menuItemLabelCreate = nullptr;
fn_CCMenu_createWithItem p_menuCreateWithItem = nullptr;
fn_CCNode_addChild p_addChild = nullptr;
fn_CCNode_setPosition p_setPosition = nullptr;
fn_CCNode_setScale p_setScale = nullptr;
fn_CCLayer_setTouchPriority p_setTouchPriority = nullptr;

void OpenPrismMenuWindow() {
    std::string modList = "PrismLoader v0.3 (GD " + std::string(GD_TARGET_VERSION) + ")\n\n";
    modList += "Загружено модов (.prism): " + std::to_string(g_loadedMods.size()) + "\n";
    for (const auto& m : g_loadedMods) {
        modList += "• " + m.name + " v" + m.version + "\n";
    }
    modList += "\nГорячая клавиша: Tab";
    MessageBoxA(nullptr, modList.c_str(), "PrismLoader - Менеджер модов", MB_OK | MB_ICONINFORMATION);
}

void __fastcall OnPrismButtonClicked(void* self, void* edx, void* sender) {
    OpenPrismMenuWindow();
}

void InjectNativeButtonToScene(void* scene) {
    if (!scene || !p_labelCreate || !p_menuItemLabelCreate || !p_menuCreateWithItem || !p_addChild || !p_setPosition) {
        return;
    }

    void* label = p_labelCreate("PRISM", "goldFont.fnt");
    if (!label) label = p_labelCreate("PRISM", "bigFont.fnt");
    if (!label) return;

    if (p_setScale) {
        p_setScale(label, 0.75f);
    }

    void* callbackPtr = (void*)&OnPrismButtonClicked;
    void* menuItem = p_menuItemLabelCreate(label, scene, callbackPtr);
    if (!menuItem) return;

    void* menu = p_menuCreateWithItem(menuItem);
    if (!menu) return;

    if (p_setTouchPriority) {
        p_setTouchPriority(menu, -512);
    }

    // Ставим кнопку вверху слева правее кнопки X (чтобы не перекрывалась)
    CCPoint pos = { 115.0f, 302.0f };
    p_setPosition(menu, pos);

    p_addChild(scene, menu, 9999);
    Log("[PrismLoader] Injected PRISM button into scene!");
}

void __fastcall Hooked_replaceScene(void* self, void* edx, void* newScene) {
    orig_replaceScene(self, newScene);
    InjectNativeButtonToScene(newScene);
}

bool InitCocosHooks() {
    HMODULE hCocos = nullptr;
    for (int i = 0; i < 100; ++i) {
        hCocos = GetModuleHandleA("libcocos2d.dll");
        if (hCocos) break;
        Sleep(50);
    }

    if (!hCocos) {
        Log("[PrismLoader] Error: libcocos2d.dll not found!");
        return false;
    }

    p_sharedDirector = (fn_CCDirector_sharedDirector)GetProcAddress(hCocos, "?sharedDirector@CCDirector@cocos2d@@SAPEAV12@XZ");
    p_getRunningScene = (fn_CCDirector_getRunningScene)GetProcAddress(hCocos, "?getRunningScene@CCDirector@cocos2d@@QEAAPEAVCCScene@2@XZ");
    p_replaceScene = (fn_CCDirector_replaceScene)GetProcAddress(hCocos, "?replaceScene@CCDirector@cocos2d@@QEAAXPEAVCCScene@2@@Z");
    p_labelCreate = (fn_CCLabelBMFont_create)GetProcAddress(hCocos, "?create@CCLabelBMFont@cocos2d@@SAPEAV12@PEBD0@Z");
    p_menuItemLabelCreate = (fn_CCMenuItemLabel_create)GetProcAddress(hCocos, "?create@CCMenuItemLabel@cocos2d@@SAPEAV12@PEAVCCNode@2@PEAVCCObject@2@P832@EAAX1@Z@Z");
    p_menuCreateWithItem = (fn_CCMenu_createWithItem)GetProcAddress(hCocos, "?createWithItem@CCMenu@cocos2d@@SAPEAV12@PEAVCCMenuItem@2@@Z");
    p_addChild = (fn_CCNode_addChild)GetProcAddress(hCocos, "?addChild@CCNode@cocos2d@@UEAAXPEAV12@H@Z");
    p_setPosition = (fn_CCNode_setPosition)GetProcAddress(hCocos, "?setPosition@CCNode@cocos2d@@UEAAXAEBVCCPoint@2@@Z");
    p_setScale = (fn_CCNode_setScale)GetProcAddress(hCocos, "?setScale@CCNode@cocos2d@@UEAAXM@Z");
    p_setTouchPriority = (fn_CCLayer_setTouchPriority)GetProcAddress(hCocos, "?setTouchPriority@CCLayer@cocos2d@@UEAAXH@Z");

    if (p_replaceScene) {
        MH_CreateHook((LPVOID)p_replaceScene, (LPVOID)&Hooked_replaceScene, (LPVOID*)&orig_replaceScene);
        MH_EnableHook((LPVOID)p_replaceScene);
        Log("[PrismLoader] Hooked replaceScene!");
    }

    // Ждем 1.5 секунды, пока появится первая сцена MenuLayer, и сразу добавляем кнопку туда
    Sleep(1500);
    if (p_sharedDirector && p_getRunningScene) {
        void* director = p_sharedDirector();
        if (director) {
            void* currentScene = p_getRunningScene(director);
            if (currentScene) {
                InjectNativeButtonToScene(currentScene);
            }
        }
    }

    return true;
}

// =========================================================================
// Парсер модов .prism
// =========================================================================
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
            } else if (trimmed.rfind("when ", 0) == 0) {
                currentBlockType = "when";
                if (trimmed.back() == ':') trimmed.pop_back();
                currentBlockName = Trim(trimmed.substr(5));
            } else if (trimmed.rfind("action ", 0) == 0) {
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

void CreateExampleMod(const fs::path& modsDir) {
    fs::path demoDir = modsDir / "hello-prism";
    fs::create_directories(demoDir);
    std::ofstream f(demoDir / "main.prism");
    f << "mod \"Hello Prism\" version \"1.0\" author \"PrismLoader\"\n\n"
      << "when open \"MenuLayer\":\n"
      << "    notify \"PrismLoader успешно запущен в Geometry Dash!\"\n";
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
                Log("[PrismLoader] Loaded .prism mod: " + mod.name);
            } catch (const std::exception& e) {
                Log(std::string("[PrismLoader] Error parsing mod: ") + e.what());
            }
        }
    }
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
    fs::create_directories("prism");
    g_logFile.open("prism/prism.log", std::ios::out | std::ios::trunc);
    Log("PrismLoader v0.3 initialized (Target GD: " + std::string(GD_TARGET_VERSION) + ")");

    if (MH_Initialize() != MH_OK) {
        Log("[PrismLoader] MinHook init failed!");
        return 1;
    }

    LoadAllPrismMods();
    InitCocosHooks();

    // Фоновый слушатель клавиши Tab для открытия меню PrismLoader в любой момент
    while (true) {
        if (GetAsyncKeyState(VK_TAB) & 1) {
            OpenPrismMenuWindow();
        }
        Sleep(100);
    }

    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        MH_Uninitialize();
        if (g_logFile.is_open()) g_logFile.close();
    }
    return TRUE;
}
