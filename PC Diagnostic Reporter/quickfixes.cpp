// Quick fixes menu: each fix asks first, then reports the result
#include <windows.h>
#include <shellapi.h>
#include <atomic>
#include <string>
#include <thread>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

static std::atomic<bool> fixing{ false };

static void tell(const char* text, UINT icon) {
    MessageBoxA(nullptr, text, "PC Diagnostic Tool", MB_OK | MB_SETFOREGROUND | icon);
}

// Run a Windows program, wait for it, and return true if it succeeded.
// verb "runas" asks for administrator permission.
static bool runAndWait(const std::string& program, const std::string& arguments,
    const char* verb) {
    SHELLEXECUTEINFOA info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;  // give us the process so we can wait
    info.lpVerb = verb;
    info.lpFile = program.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExA(&info) || !info.hProcess)
        return false;  // also happens if the user says No to the admin prompt
    DWORD code = 1;
    if (WaitForSingleObject(info.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code == 0;
}

void showQuickFixes(HWND window) {
    HMENU menu = CreatePopupMenu();
    AppendMenuA(menu, MF_STRING, 1, "Flush DNS cache");
    AppendMenuA(menu, MF_STRING, 2, "Restart Print Spooler");
    POINT mouse;
    GetCursorPos(&mouse);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD, mouse.x, mouse.y, 0, window, nullptr);
    DestroyMenu(menu);
    if (choice == 0)
        return;

    const char* question = choice == 1
        ? "Flush the DNS cache?"
        : "Restart the Print Spooler? Current print jobs may be affected.";
    if (MessageBoxA(window, question, "PC Diagnostic Tool", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    if (fixing.exchange(true))
        return;  // one fix at a time

    std::thread([choice] {  // background, so the HUD does not freeze
        char folder[MAX_PATH] = "";
        GetSystemDirectoryA(folder, MAX_PATH);  // full paths, so no look-alike program runs
        std::string system = folder;
        if (choice == 1) {
            bool ok = runAndWait(system + "\\ipconfig.exe", "/flushdns", "open");
            tell(ok ? "DNS cache flushed." : "Could not flush the DNS cache.",
                ok ? MB_ICONINFORMATION : MB_ICONERROR);
        }
        else {
            std::string net = system + "\\net.exe";
            bool ok = runAndWait(system + "\\cmd.exe",
                "/c " + net + " stop spooler /y & " + net + " start spooler", "runas");
            tell(ok ? "Print Spooler restarted."
                : "Print Spooler was not restarted. Administrator permission is needed.",
                ok ? MB_ICONINFORMATION : MB_ICONERROR);
        }
        fixing = false;
        }).detach();
}
