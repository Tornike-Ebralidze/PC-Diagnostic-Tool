// Live HUD: RAM, drives and uptime, refreshed every 2 seconds
#include <winsock2.h>  // must come before windows.h
#include <windows.h>
#include <richedit.h>
#include <shellapi.h>
#include <atomic>
#include <cstring>
#include <thread>
#pragma comment(lib, "shell32.lib")
#include <dwmapi.h>
#include <uxtheme.h>
#include <fstream>
#include <sstream>
#include <string>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

const int REPORT_BUTTON = 1;
const int THEME_BUTTON = 2;
const int COPY_BUTTON = 3;
const int FOLDER_BUTTON = 4;
const int HTML_BUTTON = 5;

// Defined in main.cpp
bool canPing(unsigned long target);
bool canResolve(const char* host);
bool rebootPending();
void colourReport();

std::atomic<int> internetState{ -1 }, dnsState{ -1 };  // -1 checking, 0 failed, 1 OK
std::atomic<bool> checking{ false };

// Runs in the background so the window never freezes
void checkNetwork() {
    if (checking.exchange(true))
        return;
    std::thread([] {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            internetState = canPing(0x08080808) ? 1 : 0;  // 8.8.8.8
            dnsState = canResolve("google.com") ? 1 : 0;
            WSACleanup();
        }
        checking = false;
        }).detach();
}
bool darkMode = true;
HWND reportWindow = nullptr;
HWND reportText = nullptr;

COLORREF backColour() { return darkMode ? RGB(30, 30, 30) : RGB(255, 255, 255); }
COLORREF textColour() { return darkMode ? RGB(230, 230, 230) : RGB(20, 20, 20); }

void fillBackground(HWND window, HDC dc) {
    RECT area;
    GetClientRect(window, &area);
    HBRUSH brush = CreateSolidBrush(backColour());
    FillRect(dc, &area, brush);
    DeleteObject(brush);
}

// Title bar and scroll bar follow the theme, then repaint
void applyTheme(HWND window) {
    if (!window)
        return;
    BOOL on = darkMode;
    DwmSetWindowAttribute(window, 20, &on, sizeof(on));  // 20 = dark title bar
    if (window == reportWindow)
        SetWindowTheme(reportText, darkMode ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    if (window == reportWindow)
        colourReport();
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

// We draw the buttons ourselves so they can be dark
void drawButton(const DRAWITEMSTRUCT* item) {
    HBRUSH brush = CreateSolidBrush(darkMode ? RGB(60, 60, 60) : RGB(225, 225, 225));
    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);
    char label[64] = "";
    GetWindowTextA(item->hwndItem, label, sizeof(label));
    RECT area = item->rcItem;
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, textColour());
    DrawTextA(item->hDC, label, -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK reportProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SIZE:
        MoveWindow(reportText, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        return 0;
    case WM_DESTROY:
        reportWindow = nullptr;
        return 0;
    }
    return DefWindowProcA(window, message, wParam, lParam);
}

std::string readReport() {
    std::ifstream file("health_report.txt");
    std::stringstream content;
    content << file.rdbuf();
    return content.str();
}

std::wstring widen(const std::string& text) {
    int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &wide[0], length);
    wide.resize(length - 1);
    return wide;
}

void setTextColourOf(WPARAM scope, COLORREF colour) {
    CHARFORMATW format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = colour;
    SendMessageW(reportText, EM_SETCHARFORMAT, scope, reinterpret_cast<LPARAM>(&format));
}

// Colour each [TAG ...] in the report window
void colourReport() {
    SendMessageW(reportText, EM_SETBKGNDCOLOR, 0, backColour());
    setTextColourOf(SCF_ALL, textColour());
    std::wstring text = widen(readReport());
    struct Tag { const wchar_t* start; COLORREF dark, light; };
    const Tag tags[] = {
        { L"[OK", RGB(90, 210, 120), RGB(0, 125, 50) },
        { L"[WARNING", RGB(240, 200, 60), RGB(155, 100, 0) },
        { L"[CRITICAL", RGB(255, 95, 95), RGB(190, 0, 0) },
        { L"[TIP", RGB(100, 180, 255), RGB(0, 90, 180) } };
    for (const Tag& tag : tags) {
        for (size_t at = text.find(tag.start); at != std::wstring::npos;
            at = text.find(tag.start, at + 1)) {
            size_t end = text.find(L']', at);
            if (end == std::wstring::npos)
                break;
            CHARRANGE range = { static_cast<LONG>(at), static_cast<LONG>(end + 1) };
            SendMessageW(reportText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
            setTextColourOf(SCF_SELECTION, darkMode ? tag.dark : tag.light);
        }
    }
    SendMessageW(reportText, EM_SETSEL, 0, 0);  // clear selection, back to top
}

void copyReport(HWND window) {
    std::wstring text;
    for (wchar_t c : widen(readReport())) {
        if (c == L'\n') text += L'\r';
        text += c;
    }
    if (text.empty()) {
        MessageBoxA(window, "Run the full report first.", "PC Health", MB_OK);
        return;
    }
    if (!OpenClipboard(window))
        return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory) {
        void* target = GlobalLock(memory);
        if (target) {
            memcpy(target, text.c_str(), bytes);
            GlobalUnlock(memory);
        }
        if (!target || !SetClipboardData(CF_UNICODETEXT, memory))
            GlobalFree(memory);  // Windows owns it only if this worked
    }
    CloseClipboard();
}

void saveHtml(HWND window) {
    std::istringstream lines(readReport());
    std::ostringstream body;
    std::string line;
    while (std::getline(lines, line)) {
        const char* style = line.find("[CRITICAL") != std::string::npos ? "bad"
            : line.find("[WARNING") != std::string::npos ? "warn"
            : line.find("[OK") != std::string::npos ? "ok" : "";
        body << "<span class='" << style << "'>";
        for (char c : line) {  // escape characters HTML treats as code
            if (c == '<') body << "&lt;";
            else if (c == '>') body << "&gt;";
            else if (c == '&') body << "&amp;";
            else body << c;
        }
        body << "</span>\n";
    }
    if (body.str().empty()) {
        MessageBoxA(window, "Run the full report first.", "PC Health", MB_OK);
        return;
    }
    std::ofstream file("health_report.html");
    file << "<!doctype html><meta charset='utf-8'><title>PC Health Report</title>"
        << "<style>body{background:#1e1e1e;color:#e6e6e6;padding:2em}"
        << "pre{font:15px Consolas,monospace;white-space:pre-wrap}"
        << ".ok{color:#5ad278}.warn{color:#f0c83c}.bad{color:#ff5f5f}</style><pre>"
        << body.str() << "</pre>";
    file.close();
    if (file)
        ShellExecuteA(window, "open", "health_report.html", nullptr, nullptr, SW_SHOWNORMAL);
    else
        MessageBoxA(window, "Could not save the HTML file.", "PC Health", MB_ICONERROR);
}

// A coloured dot with a label
void drawStatus(HDC dc, int& y, const std::string& label, int state) {
    COLORREF colour = state == 1 ? RGB(40, 180, 90) : state == 0 ? RGB(220, 60, 60) : RGB(150, 150, 150);
    HBRUSH brush = CreateSolidBrush(colour);
    HGDIOBJ old = SelectObject(dc, brush);
    Ellipse(dc, 20, y + 3, 32, y + 15);
    SelectObject(dc, old);
    DeleteObject(brush);
    TextOutA(dc, 40, y, label.c_str(), static_cast<int>(label.size()));
    y += 24;
}

// Show health_report.txt in our own window
void showReport() {
    if (!reportWindow) {
        HINSTANCE app = GetModuleHandleA(nullptr);
        WNDCLASSA type = {};
        type.lpfnWndProc = reportProc;
        type.hInstance = app;
        type.lpszClassName = "HealthReport";
        type.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassA(&type);  // harmless if already registered
        reportWindow = CreateWindowA("HealthReport", "Full report", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, 700, 700, nullptr, nullptr, app, nullptr);
        LoadLibraryA("Msftedit.dll");  // provides the rich text box
        reportText = CreateWindowW(L"RICHEDIT50W", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            0, 0, 0, 0, reportWindow, nullptr, app, nullptr);
        static HFONT font = CreateFontA(18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, "Consolas");
        SendMessageA(reportText, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        RECT area;
        GetClientRect(reportWindow, &area);
        MoveWindow(reportText, 0, 0, area.right, area.bottom, TRUE);
    }
    SetWindowTextW(reportText, widen(readReport()).c_str());
    applyTheme(reportWindow);
    ShowWindow(reportWindow, SW_SHOWNORMAL);
    SetForegroundWindow(reportWindow);
}
HANDLE reportProcess = nullptr;  // set while the full report is running

// A label with a coloured bar showing how full something is
void drawBar(HDC dc, int& y, const std::string& label, double percent, bool warn) {
    TextOutA(dc, 20, y, label.c_str(), static_cast<int>(label.size()));
    RECT bar = { 20, y + 22, 380, y + 36 };
    FillRect(dc, &bar, static_cast<HBRUSH>(GetStockObject(LTGRAY_BRUSH)));
    bar.right = 20 + static_cast<int>(360 * percent / 100);
    HBRUSH colour = CreateSolidBrush(warn ? RGB(200, 50, 50) : RGB(40, 150, 80));
    FillRect(dc, &bar, colour);
    DeleteObject(colour);  // free it, or the program leaks on every repaint
    y += 52;
}

void paintHud(HWND window) {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(window, &paint);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColour());
    int y = 95;

    MEMORYSTATUSEX mem = {};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem))
        drawBar(dc, y, "RAM in use: " + std::to_string(mem.dwMemoryLoad) + "%",
            mem.dwMemoryLoad, mem.dwMemoryLoad > 85);

    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        char root[] = { static_cast<char>('A' + i), ':', '\\', '\0' };
        ULARGE_INTEGER user, total, free;
        if (!(drives & (1u << i)) || GetDriveTypeA(root) != DRIVE_FIXED ||
            !GetDiskFreeSpaceExA(root, &user, &total, &free) || total.QuadPart == 0)
            continue;
        const double GB = 1024.0 * 1024.0 * 1024.0;
        double freeGB = free.QuadPart / GB;
        double used = 100.0 - 100.0 * free.QuadPart / total.QuadPart;
        drawBar(dc, y, std::string(root) + "  " + std::to_string(static_cast<int>(freeGB)) +
            " GB free", used, freeGB < 15 || used > 90);
    }

    ULONGLONG hours = GetTickCount64() / 3600000;
    std::string uptime = "Uptime: " + std::to_string(hours / 24) + " days, " +
        std::to_string(hours % 24) + " hours";
    if (hours > 7 * 24)
        uptime += "  (reboot recommended)";
    TextOutA(dc, 20, y, uptime.c_str(), static_cast<int>(uptime.size()));
    y += 30;
    bool pending = rebootPending();
    drawStatus(dc, y, pending ? "Restart pending: Yes" : "Restart pending: No", pending ? 0 : 1);
    int net = internetState, dns = dnsState;
    drawStatus(dc, y, net < 0 ? "Internet: checking..." : net ? "Internet: OK" : "Internet: no ping reply", net);
    drawStatus(dc, y, dns < 0 ? "DNS: checking..." : dns ? "DNS: OK" : "DNS: failed", dns);
    EndPaint(window, &paint);
}

// Run this same program with --silent in the background
void startReport(HWND window) {
    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (length == 0 || length == MAX_PATH)
        return;
    std::string command = "\"" + std::string(path) + "\" --silent";
    STARTUPINFOA startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    if (!CreateProcessA(path, &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &info)) {
        MessageBoxA(window, "Could not start the report.", "PC Health", MB_ICONERROR);
        return;
    }
    CloseHandle(info.hThread);
    reportProcess = info.hProcess;
    SetDlgItemTextA(window, REPORT_BUTTON, "Running...");
    EnableWindow(GetDlgItem(window, REPORT_BUTTON), FALSE);
}

void checkReport(HWND window) {
    if (!reportProcess || WaitForSingleObject(reportProcess, 0) != WAIT_OBJECT_0)
        return;
    DWORD code = 1;
    GetExitCodeProcess(reportProcess, &code);
    CloseHandle(reportProcess);
    reportProcess = nullptr;
    SetDlgItemTextA(window, REPORT_BUTTON, "Run full report");
    EnableWindow(GetDlgItem(window, REPORT_BUTTON), TRUE);
    if (code == 0)
        showReport();
    else
        MessageBoxA(window, "The report failed.", "PC Health", MB_ICONERROR);
}

LRESULT CALLBACK hudProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_TIMER:
        checkReport(window);
        {
            static int ticks = 0;
            if (++ticks % 5 == 0)  // every 10 seconds
                checkNetwork();
        }
        InvalidateRect(window, nullptr, TRUE);  // ask Windows to repaint
        return 0;
    case WM_PAINT:
        paintHud(window);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == REPORT_BUTTON)
            startReport(window);
        if (LOWORD(wParam) == COPY_BUTTON)
            copyReport(window);
        if (LOWORD(wParam) == FOLDER_BUTTON)
            ShellExecuteA(window, "open", ".", nullptr, nullptr, SW_SHOWNORMAL);
        if (LOWORD(wParam) == HTML_BUTTON)
            saveHtml(window);
        if (LOWORD(wParam) == THEME_BUTTON) {
            darkMode = !darkMode;
            SetDlgItemTextA(window, THEME_BUTTON, darkMode ? "Light mode" : "Dark mode");
            applyTheme(window);
            applyTheme(reportWindow);
        }
        return 0;
    case WM_ERASEBKGND:
        fillBackground(window, reinterpret_cast<HDC>(wParam));
        return 1;
    case WM_DRAWITEM:
        drawButton(reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wParam, lParam);
}

void runHud() {
    FreeConsole();  // hide the console window
    WNDCLASSA type = {};
    type.lpfnWndProc = hudProc;
    type.hInstance = GetModuleHandleA(nullptr);
    type.lpszClassName = "HealthHud";
    type.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&type);

    HWND window = CreateWindowA("HealthHud", "PC Health HUD",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 420, 560, nullptr, nullptr, type.hInstance, nullptr);
    if (!window)
        return;
    CreateWindowA("BUTTON", "Run full report", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 20, 15, 120, 30,
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(REPORT_BUTTON)),
        type.hInstance, nullptr);
    CreateWindowA("BUTTON", "Light mode", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        260, 50, 120, 30, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(THEME_BUTTON)), type.hInstance, nullptr);
    auto addButton = [&](const char* label, int id, int x, int y) {
        CreateWindowA("BUTTON", label, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x, y, 115, 30,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), type.hInstance, nullptr);
        };
    addButton("Copy report", COPY_BUTTON, 142, 15);
    addButton("Open folder", FOLDER_BUTTON, 262, 15);
    addButton("Save as HTML", HTML_BUTTON, 20, 50);
    checkNetwork();
    applyTheme(window);
    SetTimer(window, 1, 2000, nullptr);

    MSG message;
    while (GetMessageA(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
}
