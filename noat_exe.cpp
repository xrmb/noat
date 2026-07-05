#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <tlhelp32.h>
#include <wchar.h>
#include <string.h>
#include <errno.h>

static bool IsElevated()
{
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }

    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    bool elevated = false;
    if (GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &size)) {
        elevated = elevation.TokenIsElevated != 0;
    }
    CloseHandle(hToken);
    return elevated;
}

static DWORD GetParentProcessId()
{
    DWORD currentPid = GetCurrentProcessId();
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }

    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    DWORD parentPid = 0;
    if (Process32FirstW(hSnapshot, &pe)) {
        do {
            if (pe.th32ProcessID == currentPid) {
                parentPid = pe.th32ParentProcessID;
                break;
            }
        } while (Process32NextW(hSnapshot, &pe));
    }
    CloseHandle(hSnapshot);
    return parentPid;
}

static bool IsSupportedShell(DWORD pid)
{
    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess) {
        return false;
    }

    wchar_t path[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    bool supported = false;
    if (QueryFullProcessImageNameW(hProcess, 0, path, &size)) {
        const wchar_t* name = wcsrchr(path, L'\\');
        if (!name) {
            name = path;
        } else {
            ++name;
        }
        supported = (
            _wcsicmp(name, L"cmd.exe") == 0 ||
            _wcsicmp(name, L"powershell.exe") == 0 ||
            _wcsicmp(name, L"pwsh.exe") == 0);
    }
    CloseHandle(hProcess);
    return supported;
}

static bool GetRemoteModuleHandle(DWORD pid, const wchar_t* dllName, HMODULE* phModule)
{
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (hSnapshot == INVALID_HANDLE_VALUE) {
        return false;
    }

    MODULEENTRY32W me = {};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(hSnapshot, &me)) {
        do {
            const wchar_t* name = wcsrchr(me.szModule, L'\\');
            if (!name) {
                name = me.szModule;
            } else {
                ++name;
            }
            if (_wcsicmp(name, dllName) == 0) {
                *phModule = me.hModule;
                found = true;
                break;
            }
        } while (Module32NextW(hSnapshot, &me));
    }
    CloseHandle(hSnapshot);
    return found;
}

static bool InjectDll(DWORD pid, const wchar_t* dllPath)
{
    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!hProcess) {
        return false;
    }

    size_t pathLen = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    LPVOID remoteMem = VirtualAllocEx(hProcess, nullptr, pathLen,
                                        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        CloseHandle(hProcess);
        return false;
    }

    bool ok = false;
    if (WriteProcessMemory(hProcess, remoteMem, dllPath, pathLen, nullptr)) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        if (hKernel32) {
            #pragma GCC diagnostic push
            #pragma GCC diagnostic ignored "-Wcast-function-type"
            LPTHREAD_START_ROUTINE loadLibrary =
                (LPTHREAD_START_ROUTINE)GetProcAddress(hKernel32, "LoadLibraryW");
            #pragma GCC diagnostic pop
            if (loadLibrary) {
                HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0,
                                                    loadLibrary, remoteMem, 0, nullptr);
                if (hThread) {
                    WaitForSingleObject(hThread, INFINITE);
                    DWORD exitCode = 0;
                    if (GetExitCodeThread(hThread, &exitCode) && exitCode != 0) {
                        ok = true;
                    }
                    CloseHandle(hThread);
                }
            }
        }
    }

    VirtualFreeEx(hProcess, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProcess);
    return ok;
}

static bool UnloadDll(DWORD pid, HMODULE hModule)
{
    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION,
        FALSE, pid);
    if (!hProcess) {
        return false;
    }

    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!hKernel32) {
        CloseHandle(hProcess);
        return false;
    }

    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wcast-function-type"
    LPTHREAD_START_ROUTINE freeLibrary =
        (LPTHREAD_START_ROUTINE)GetProcAddress(hKernel32, "FreeLibrary");
    #pragma GCC diagnostic pop
    if (!freeLibrary) {
        CloseHandle(hProcess);
        return false;
    }

    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0,
                                        freeLibrary, (LPVOID)hModule, 0, nullptr);
    if (!hThread) {
        CloseHandle(hProcess);
        return false;
    }

    WaitForSingleObject(hThread, INFINITE);
    DWORD exitCode = 0;
    bool ok = false;
    if (GetExitCodeThread(hThread, &exitCode) && exitCode != 0) {
        ok = true;
    }
    CloseHandle(hThread);
    CloseHandle(hProcess);
    return ok;
}

static bool GetModuleDirectory(wchar_t* out, size_t outSize)
{
    DWORD len = GetModuleFileNameW(nullptr, out, (DWORD)outSize);
    if (len == 0 || len >= outSize) {
        return false;
    }
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) {
        slash[1] = L'\0';
        return true;
    }
    return false;
}

static bool GetAutoRunCommand(wchar_t* out, size_t outSize)
{
    wchar_t modulePath[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return false;
    }
    int err = swprintf_s(out, outSize, L"\"%ls\" -s", modulePath);
    return err >= 0;
}

static bool ReadAutoRunValue(wchar_t* out, size_t outSize)
{
    HKEY hKey;
    LONG result = RegOpenKeyExW(HKEY_CURRENT_USER,
                                L"Software\\Microsoft\\Command Processor",
                                0, KEY_QUERY_VALUE, &hKey);
    if (result != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = (DWORD)(outSize * sizeof(wchar_t));
    result = RegQueryValueExW(hKey, L"AutoRun", nullptr, &type, (LPBYTE)out, &size);
    RegCloseKey(hKey);
    return result == ERROR_SUCCESS && type == REG_SZ;
}

static bool WriteAutoRunValue(const wchar_t* value)
{
    HKEY hKey;
    LONG result = RegCreateKeyExW(HKEY_CURRENT_USER,
                                 L"Software\\Microsoft\\Command Processor",
                                 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr);
    if (result != ERROR_SUCCESS) {
        return false;
    }
    if (value && value[0]) {
        result = RegSetValueExW(hKey, L"AutoRun", 0, REG_SZ,
                                (const BYTE*)value,
                                (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(hKey, L"AutoRun");
    }
    RegCloseKey(hKey);
    return result == ERROR_SUCCESS;
}

static bool IsAutoRunInstalled(const wchar_t* autoRun, const wchar_t* noatCmd)
{
    return wcsstr(autoRun, noatCmd) != nullptr;
}

static bool InstallAutoRun(const wchar_t* noatCmd, bool silent)
{
    wchar_t autoRun[4096] = {};
    bool exists = ReadAutoRunValue(autoRun, 4096);
    if (exists && IsAutoRunInstalled(autoRun, noatCmd)) {
        if (!silent) {
            wprintf(L"noat: already installed for current user\n");
        }
        return true;
    }
    if (!exists || autoRun[0] == L'\0') {
        if (!WriteAutoRunValue(noatCmd)) {
            return false;
        }
    } else {
        wchar_t newAutoRun[4096] = {};
        int err = swprintf_s(newAutoRun, 4096, L"%ls && %ls", autoRun, noatCmd);
        if (err < 0) {
            return false;
        }
        if (!WriteAutoRunValue(newAutoRun)) {
            return false;
        }
    }
    if (!silent) {
        wprintf(L"noat: installed for current user\n");
    }
    return true;
}

static bool UninstallAutoRun(const wchar_t* noatCmd, bool silent)
{
    wchar_t autoRun[4096] = {};
    if (!ReadAutoRunValue(autoRun, 4096)) {
        if (!silent) {
            wprintf(L"noat: not installed for current user\n");
        }
        return true;
    }

    const wchar_t* pos = wcsstr(autoRun, noatCmd);
    if (!pos) {
        if (!silent) {
            wprintf(L"noat: not installed for current user\n");
        }
        return true;
    }

    size_t totalLen = wcslen(autoRun);
    size_t cmdLen = wcslen(noatCmd);
    size_t matchStart = (size_t)(pos - autoRun);
    size_t matchEnd = matchStart + cmdLen;

    size_t removeStart = matchStart;
    size_t removeEnd = matchEnd;

    // Prefer removing a surrounding " && ".
    if (removeStart >= 4 &&
        wcsncmp(autoRun + removeStart - 4, L" && ", 4) == 0) {
        removeStart -= 4;
    } else if (removeEnd + 4 <= totalLen &&
               wcsncmp(autoRun + removeEnd, L" && ", 4) == 0) {
        removeEnd += 4;
    }

    wchar_t newAutoRun[4096] = {};
    if (removeStart > 0) {
        wcsncpy_s(newAutoRun, 4096, autoRun, removeStart);
    }
    if (removeEnd < totalLen) {
        wcscat_s(newAutoRun, 4096, autoRun + removeEnd);
    }

    // Trim leftover " && " at the start or end.
    if (wcsncmp(newAutoRun, L" && ", 4) == 0) {
        size_t len = wcslen(newAutoRun + 4);
        memmove(newAutoRun, newAutoRun + 4, (len + 1) * sizeof(wchar_t));
    }
    size_t newLen = wcslen(newAutoRun);
    if (newLen >= 4 && wcsncmp(newAutoRun + newLen - 4, L" && ", 4) == 0) {
        newAutoRun[newLen - 4] = L'\0';
    }

    if (!WriteAutoRunValue(newAutoRun[0] ? newAutoRun : nullptr)) {
        return false;
    }
    if (!silent) {
        wprintf(L"noat: uninstalled for current user\n");
    }
    return true;
}

static void PrintHelp()
{
    wprintf(L"noat.exe - strip the Administrator: prefix from elevated shells\n\n");
    wprintf(L"Usage: noat.exe [options]\n\n");
    wprintf(L"Options:\n");
    wprintf(L"  -h, --help      Show this help and exit\n");
    wprintf(L"  -s, --silent    Suppress all output\n");
    wprintf(L"  -u, --unload    Unload the hook DLL from the current shell\n");
    wprintf(L"  -i, --install   Install AutoRun for cmd.exe (current user only)\n");
    wprintf(L"  -d, --uninstall Remove AutoRun for cmd.exe (current user only)\n");
    wprintf(L"\nWhen run without options, noat.exe injects its hook DLL into the\n");
    wprintf(L"cmd.exe / powershell.exe / pwsh.exe process it was launched from.\n");
}

int wmain(int argc, wchar_t* argv[])
{
    bool help = false;
    bool unload = false;
    bool install = false;
    bool uninstall = false;
    bool silent = false;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"-h") == 0 || wcscmp(argv[i], L"--help") == 0) {
            help = true;
        } else if (wcscmp(argv[i], L"-u") == 0 || wcscmp(argv[i], L"--unload") == 0) {
            unload = true;
        } else if (wcscmp(argv[i], L"-s") == 0 || wcscmp(argv[i], L"--silent") == 0) {
            silent = true;
        } else if (wcscmp(argv[i], L"-i") == 0 || wcscmp(argv[i], L"--install") == 0) {
            install = true;
        } else if (wcscmp(argv[i], L"-d") == 0 || wcscmp(argv[i], L"--uninstall") == 0) {
            uninstall = true;
        }
    }

    if (help) {
        PrintHelp();
        return 0;
    }

    // Install/uninstall operate on the current user's registry and do not require elevation.
    if (install || uninstall) {
        wchar_t noatCmd[4096] = {};
        if (!GetAutoRunCommand(noatCmd, 4096)) {
            if (!silent) {
                fwprintf(stderr, L"noat: could not build AutoRun command\n");
            }
            return 1;
        }
        if (install) {
            if (!InstallAutoRun(noatCmd, silent)) {
                if (!silent) {
                    fwprintf(stderr, L"noat: install failed\n");
                }
                return 1;
            }
        } else {
            if (!UninstallAutoRun(noatCmd, silent)) {
                if (!silent) {
                    fwprintf(stderr, L"noat: uninstall failed\n");
                }
                return 1;
            }
        }
        return 0;
    }

    if (!IsElevated()) {
        if (!silent) {
            wprintf(L"noat: not elevated; nothing to do\n");
        }
        return 0;
    }

    DWORD parentPid = GetParentProcessId();
    if (parentPid == 0) {
        if (!silent) {
            fwprintf(stderr, L"noat: could not determine parent process\n");
        }
        return 1;
    }

    if (!IsSupportedShell(parentPid)) {
        if (!silent) {
            fwprintf(stderr, L"noat: parent process is not cmd.exe / powershell.exe / pwsh.exe\n");
        }
        return 1;
    }

    HMODULE hModule = nullptr;
    bool attached = GetRemoteModuleHandle(parentPid, L"noat.dll", &hModule);

    if (unload) {
        if (!attached) {
            if (!silent) {
                wprintf(L"noat: not attached\n");
            }
            return 0;
        }
        if (!UnloadDll(parentPid, hModule)) {
            if (!silent) {
                fwprintf(stderr, L"noat: unload failed\n");
            }
            return 1;
        }
        if (!silent) {
            wprintf(L"noat: detached\n");
        }
        return 0;
    }

    if (attached) {
        if (!silent) {
            wprintf(L"noat: already attached; did you mean --unload / -u?\n");
        }
        return 0;
    }

    wchar_t dir[MAX_PATH];
    if (!GetModuleDirectory(dir, MAX_PATH)) {
        if (!silent) {
            fwprintf(stderr, L"noat: could not locate module directory\n");
        }
        return 1;
    }

    wchar_t dllPath[MAX_PATH];
    errno_t err = wcscpy_s(dllPath, MAX_PATH, dir);
    if (err != 0) {
        if (!silent) {
            fwprintf(stderr, L"noat: path too long\n");
        }
        return 1;
    }
    err = wcscat_s(dllPath, MAX_PATH, L"noat.dll");
    if (err != 0) {
        if (!silent) {
            fwprintf(stderr, L"noat: path too long\n");
        }
        return 1;
    }

    if (!InjectDll(parentPid, dllPath)) {
        if (!silent) {
            fwprintf(stderr, L"noat: injection failed\n");
        }
        return 1;
    }

    if (!silent) {
        wprintf(L"noat: attached\n");
    }
    return 0;
}
