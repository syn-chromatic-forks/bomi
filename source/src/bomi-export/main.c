// bomi-export.exe [video]: opens only Bomi's export window. Everything is in bomi.exe, so this stays tiny and exports
// use the graphics card that is chosen for Bomi.
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>

#define LEN 32768

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, LPWSTR args, int show)
{
    static wchar_t exe[LEN], dir[LEN], file[LEN], line[LEN];
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const DWORD n = GetModuleFileNameW(NULL, dir, LEN);
    wchar_t *end = n && n < LEN ? wcsrchr(dir, L'\\') : NULL;
    (void)instance; (void)prev; (void)args; (void)show;
    if (!end)
        return 1;
    *end = 0;
    if (_snwprintf(exe, LEN - 1, L"%ls\\bomi.exe", dir) < 0 || _snwprintf(line, LEN - 1, L"\"%ls\"", exe) < 0)
        return 1;
    // not as an argument: bomi.exe would open the file in the player
    SetEnvironmentVariableW(L"BOMI_EXPORT_WINDOW", L"1");
    if (argv && argc > 1 && GetFullPathNameW(argv[1], LEN, file, NULL))
        SetEnvironmentVariableW(L"BOMI_EXPORT_FILE", file);
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    if (!CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        MessageBoxW(NULL, L"bomi.exe could not be started. It has to be in the same folder as bomi-export.exe.", L"Bomi Export",
                    MB_ICONERROR);
        return 1;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
