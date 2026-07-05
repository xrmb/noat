#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <wchar.h>
#include <ctype.h>

#include "MinHook.h"

using SetConsoleTitleW_t = BOOL (WINAPI *)(LPCWSTR);
using SetConsoleTitleA_t = BOOL (WINAPI *)(LPCSTR);

static SetConsoleTitleW_t g_origSetConsoleTitleW = nullptr;
static SetConsoleTitleA_t g_origSetConsoleTitleA = nullptr;

static constexpr wchar_t PREFIX_W[] = L"Administrator: ";
static constexpr char    PREFIX_A[] =  "Administrator: ";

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

static BOOL WINAPI HookSetConsoleTitleW(LPCWSTR lpConsoleTitle)
{
    if (StartsWithPrefixW(lpConsoleTitle)) {
        return g_origSetConsoleTitleW(lpConsoleTitle + wcslen(PREFIX_W));
    }
    return g_origSetConsoleTitleW(lpConsoleTitle);
}

static BOOL WINAPI HookSetConsoleTitleA(LPCSTR lpConsoleTitle)
{
    if (StartsWithPrefixA(lpConsoleTitle)) {
        return g_origSetConsoleTitleA(lpConsoleTitle + strlen(PREFIX_A));
    }
    return g_origSetConsoleTitleA(lpConsoleTitle);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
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
