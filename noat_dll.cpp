#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <wchar.h>
#include <ctype.h>
#include <vector>
#include <string>

#include "MinHook.h"

using SetConsoleTitleW_t = BOOL (WINAPI *)(LPCWSTR);
using SetConsoleTitleA_t = BOOL (WINAPI *)(LPCSTR);

static HMODULE g_hModule = nullptr;
static SetConsoleTitleW_t g_origSetConsoleTitleW = nullptr;
static SetConsoleTitleA_t g_origSetConsoleTitleA = nullptr;

static constexpr wchar_t PREFIX_W[] = L"Administrator: ";
static constexpr char    PREFIX_A[] =  "Administrator: ";

struct Replacement {
    std::wstring from;
    std::wstring to;
};

static std::vector<Replacement> g_replacements;

static bool StartsWithPrefixW(const wchar_t* s)
{
    size_t len = wcslen(PREFIX_W);
    if (!s) return false;
    for (size_t i = 0; i < len; ++i) {
        if (!s[i]) return false;
        if (towlower((wint_t)s[i]) != towlower((wint_t)PREFIX_W[i])) return false;
    }
    return true;
}

static bool StartsWithPrefixA(const char* s)
{
    size_t len = strlen(PREFIX_A);
    if (!s) return false;
    for (size_t i = 0; i < len; ++i) {
        if (!s[i]) return false;
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)PREFIX_A[i])) return false;
    }
    return true;
}

static std::wstring ApplyReplacementsW(const wchar_t* input)
{
    std::wstring result = input ? input : L"";
    for (const auto& rep : g_replacements) {
        size_t pos = 0;
        while ((pos = result.find(rep.from, pos)) != std::wstring::npos) {
            result.replace(pos, rep.from.length(), rep.to);
            pos += rep.to.length();
        }
    }
    return result;
}

static std::string ApplyReplacementsA(const char* input)
{
    std::string result = input ? input : "";
    for (const auto& rep : g_replacements) {
        // Convert the wide replacement strings to ANSI for the A hook.
        int fromLen = WideCharToMultiByte(CP_ACP, 0, rep.from.c_str(), -1, nullptr, 0, nullptr, nullptr);
        int toLen = WideCharToMultiByte(CP_ACP, 0, rep.to.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (fromLen <= 0 || toLen <= 0) continue;

        std::string from(fromLen, '\0');
        std::string to(toLen, '\0');
        WideCharToMultiByte(CP_ACP, 0, rep.from.c_str(), -1, &from[0], fromLen, nullptr, nullptr);
        WideCharToMultiByte(CP_ACP, 0, rep.to.c_str(), -1, &to[0], toLen, nullptr, nullptr);
        // Remove the null terminator from the string content.
        from.resize(fromLen - 1);
        to.resize(toLen - 1);

        size_t pos = 0;
        while ((pos = result.find(from, pos)) != std::string::npos) {
            result.replace(pos, from.length(), to);
            pos += to.length();
        }
    }
    return result;
}

static void LoadReplacements()
{
    wchar_t dllPath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_hModule, dllPath, MAX_PATH) == 0) {
        return;
    }

    wchar_t* slash = wcsrchr(dllPath, L'\\');
    if (!slash) return;
    slash[1] = L'\0';

    if (wcscat_s(dllPath, MAX_PATH, L"noat.ini") != 0) {
        return;
    }

    // Enumerate all keys in the [replace] section.
    wchar_t keys[4096] = {};
    DWORD keysLen = GetPrivateProfileStringW(L"replace", nullptr, L"", keys, 4096, dllPath);
    if (keysLen == 0) return;

    const wchar_t* key = keys;
    while (*key) {
        wchar_t value[256] = {};
        if (GetPrivateProfileStringW(L"replace", key, L"", value, 256, dllPath) > 0) {
            g_replacements.push_back({key, value});
        }
        key += wcslen(key) + 1;
    }
}

static BOOL WINAPI HookSetConsoleTitleW(LPCWSTR lpConsoleTitle)
{
    std::wstring title = lpConsoleTitle ? lpConsoleTitle : L"";
    if (StartsWithPrefixW(title.c_str())) {
        title = title.substr(wcslen(PREFIX_W));
    }
    title = ApplyReplacementsW(title.c_str());
    return g_origSetConsoleTitleW(title.c_str());
}

static BOOL WINAPI HookSetConsoleTitleA(LPCSTR lpConsoleTitle)
{
    std::string title = lpConsoleTitle ? lpConsoleTitle : "";
    if (StartsWithPrefixA(title.c_str())) {
        title = title.substr(strlen(PREFIX_A));
    }
    title = ApplyReplacementsA(title.c_str());
    return g_origSetConsoleTitleA(title.c_str());
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        LoadReplacements();
        if (MH_Initialize() == MH_OK) {
            MH_CreateHookApi(L"kernelbase.dll", "SetConsoleTitleW",
                             (LPVOID)HookSetConsoleTitleW, (LPVOID*)&g_origSetConsoleTitleW);
            MH_CreateHookApi(L"kernelbase.dll", "SetConsoleTitleA",
                             (LPVOID)HookSetConsoleTitleA, (LPVOID*)&g_origSetConsoleTitleA);
            MH_EnableHook(MH_ALL_HOOKS);

            // Refresh the current title so an already-set "Administrator: ..." prefix is stripped immediately.
            wchar_t title[256] = {};
            if (GetConsoleTitleW(title, 256) > 0 && StartsWithPrefixW(title)) {
                SetConsoleTitleW(title + wcslen(PREFIX_W));
            }
        }
        break;
    case DLL_PROCESS_DETACH:
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        break;
    }
    return TRUE;
}
