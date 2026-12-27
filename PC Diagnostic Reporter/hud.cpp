// Live HUD: RAM, drives and uptime, refreshed every 2 seconds
#include <winsock2.h>  // must come before windows.h
#include <windows.h>
#include <richedit.h>
#include <shellapi.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#pragma comment(lib, "shell32.lib")
#include <dwmapi.h>
#include <uxtheme.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "resource.h"  // IDI_ICON1
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

bool darkMode = true;
void colourReport();  // defined further down

const int REPORT_BUTTON = 1;
const int THEME_BUTTON = 2;
const int COPY_BUTTON = 3;
const int FOLDER_BUTTON = 4;
const int HTML_BUTTON = 5;
COLORREF accent() { return darkMode ? RGB(34, 230, 255) : RGB(0, 115, 140); }

void fillBox(HDC dc, int left, int top, int right, int bottom, COLORREF colour) {
    RECT box = { left, top, right, bottom };
    HBRUSH brush = CreateSolidBrush(colour);
    FillRect(dc, &box, brush);
    DeleteObject(brush);
}

void writeText(HDC dc, int x, int y, const std::string& text, COLORREF colour) {
    SetTextColor(dc, colour);
    TextOutA(dc, x, y, text.c_str(), static_cast<int>(text.size()));
}

// Defined in main.cpp
bool canPing(unsigned long target);
bool canResolve(const char* host);
bool rebootPending();
bool updatesPaused(std::string& until);
void addAdapters(std::ostream& out, unsigned long& gateway);
void addServices(std::ostream& out);
std::atomic<int> routerState{ -1 };

std::atomic<int> internetState{ -1 }, dnsState{ -1 };  // -1 checking, 0 failed, 1 OK
std::atomic<bool> checking{ false };

// Runs in the background so the window never freezes
void checkNetwork() {
    if (checking.exchange(true))
        return;
    std::thread([] {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            std::ostringstream unused;  // we only want the gateway address
            unsigned long gateway = 0;
            addAdapters(unused, gateway);
            routerState = gateway != 0 && canPing(gateway) ? 1 : 0;
            internetState = canPing(0x08080808) ? 1 : 0;  // 8.8.8.8
            dnsState = canResolve("google.com") ? 1 : 0;
            WSACleanup();
        }
        checking = false;
        }).detach();
}
HWND reportWindow = nullptr;
HWND reportText = nullptr;

COLORREF backColour() { return darkMode ? RGB(5, 11, 20) : RGB(245, 250, 252); }
COLORREF textColour() { return darkMode ? RGB(216, 246, 255) : RGB(10, 30, 45); }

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
    HBRUSH brush = CreateSolidBrush(darkMode ? RGB(10, 24, 38) : RGB(225, 240, 245));
    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);
    HBRUSH border = CreateSolidBrush(accent());
    FrameRect(item->hDC, &item->rcItem, border);
    DeleteObject(border);
    char label[64] = "";
    GetWindowTextA(item->hwndItem, label, sizeof(label));
    RECT area = item->rcItem;
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, accent());
    DrawTextA(item->hDC, label, -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// ---------- Status strip at the top of the report window ----------
const int STRIP = 30;          // height in pixels
int stripState = 0;            // 0 done, 1 checking, 2 check failed
int frame = 0;                 // which dot is lit
std::string refreshedAt;       // such as 19:34
bool checkNow = false;          // set when the report window is closed

void layoutReport() {
    RECT area;
    GetClientRect(reportWindow, &area);
    MoveWindow(reportText, 0, STRIP, area.right, area.bottom - STRIP, TRUE);
}

void repaintStrip() {
    RECT strip = { 0, 0, 4000, STRIP };
    InvalidateRect(reportWindow, &strip, TRUE);
}

void showStrip(int state) {
    if (!reportWindow)
        return;
    stripState = state;
    if (state == 1)
        SetTimer(reportWindow, 2, 200, nullptr);  // animate only while checking
    else
        KillTimer(reportWindow, 2);
    repaintStrip();
}

void paintStrip(HWND window) {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(window, &paint);
    RECT area;
    GetClientRect(window, &area);
    fillBox(dc, 0, 0, area.right, STRIP, darkMode ? RGB(10, 24, 38) : RGB(225, 240, 245));
    fillBox(dc, 0, STRIP - 1, area.right, STRIP, accent());
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    if (stripState == 1) {
        writeText(dc, 12, 8, "Checking for updates", accent());
        for (int i = 0; i < 3; ++i) {  // three dots, lit one after another
            int x = 145 + i * 12;
            fillBox(dc, x, 12, x + 7, 19, i == frame % 3 ? accent()
                : darkMode ? RGB(29, 90, 112) : RGB(150, 190, 205));
        }
    }
    else if (stripState == 2)
        writeText(dc, 12, 8, "Could not refresh, showing the last report", RGB(255, 77, 109));
    else
        writeText(dc, 12, 8, "Report refreshed at " + refreshedAt,
            darkMode ? RGB(77, 255, 166) : RGB(0, 125, 60));
    SelectObject(dc, oldFont);
    EndPaint(window, &paint);
}

LRESULT CALLBACK reportProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SIZE:
        if (reportText) {
            layoutReport();
            repaintStrip();
        }
        return 0;
    case WM_TIMER:
        ++frame;
        repaintStrip();
        return 0;
    case WM_PAINT:
        paintStrip(window);
        return 0;
    case WM_DESTROY:
        reportWindow = nullptr;
        reportText = nullptr;
        stripState = 0;
        checkNow = true;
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
        { L"FOUND (", RGB(255, 150, 50), RGB(200, 85, 0) } };
    for (const Tag& tag : tags) {
        for (size_t at = text.find(tag.start); at != std::wstring::npos;
            at = text.find(tag.start, at + 1)) {
            // Tags end with ], the FOUND count ends with )
            size_t end = text.find(tag.start[0] == L'[' ? L']' : L')', at);
            if (end == std::wstring::npos)
                break;
            CHARRANGE range = { static_cast<LONG>(at), static_cast<LONG>(end + 1) };
            SendMessageW(reportText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
            setTextColourOf(SCF_SELECTION, darkMode ? tag.dark : tag.light);
        }
    }
    // Update lines: blue for Windows, purple for drivers
    const Tag kinds[] = {
        { L"  * Windows Update:", RGB(90, 170, 255), RGB(0, 90, 200) },
        { L"  * Driver Update:", RGB(200, 140, 255), RGB(120, 40, 180) } };
    for (const Tag& kind : kinds) {
        for (size_t at = text.find(kind.start); at != std::wstring::npos;
            at = text.find(kind.start, at + 1)) {
            size_t end = text.find(L'\n', at);
            if (end == std::wstring::npos)
                end = text.size();
            CHARRANGE range = { static_cast<LONG>(at), static_cast<LONG>(end) };
            SendMessageW(reportText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
            setTextColourOf(SCF_SELECTION, darkMode ? kind.dark : kind.light);
        }
    }
    // Section headings get the accent colour
    for (const wchar_t* start : { L"----------", L"===========" }) {
        size_t at = text.find(start);
        while (at != std::wstring::npos) {
            size_t end = text.find(L'\n', at);
            if (end == std::wstring::npos)
                end = text.size();
            CHARRANGE range = { static_cast<LONG>(at), static_cast<LONG>(end) };
            SendMessageW(reportText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
            setTextColourOf(SCF_SELECTION, accent());
            at = text.find(start, end);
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
        MessageBoxA(window, "Run the full report first.", "PC Diagnostic Tool", MB_OK);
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
        const char* style = line.find("  * Windows Update:") == 0 ? "win"
            : line.find("  * Driver Update:") == 0 ? "drv"
            : line.find("[CRITICAL") != std::string::npos ? "bad"
            : line.find("[WARNING") != std::string::npos ||
            line.find("FOUND (") != std::string::npos ? "warn"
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
        MessageBoxA(window, "Run the full report first.", "PC Diagnostic Tool", MB_OK);
        return;
    }
    std::ofstream file("health_report.html");
    file << "<!doctype html><meta charset='utf-8'><title>PC Health Report</title>"
        << "<style>body{background:#1e1e1e;color:#e6e6e6;padding:2em}"
        << "pre{font:15px Consolas,monospace;white-space:pre-wrap}"
        << ".ok{color:#5ad278}.warn{color:#f0c83c}.bad{color:#ff5f5f}.win{color:#5aaaff}.drv{color:#c88cff}</style><pre>"
        << body.str() << "</pre>";
    file.close();
    if (file)
        ShellExecuteA(window, "open", "health_report.html", nullptr, nullptr, SW_SHOWNORMAL);
    else
        MessageBoxA(window, "Could not save the HTML file.", "PC Diagnostic Tool", MB_ICONERROR);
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
        type.hIcon = LoadIconA(app, MAKEINTRESOURCEA(IDI_ICON1));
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
        layoutReport();
    }
    SetWindowTextW(reportText, widen(readReport()).c_str());
    applyTheme(reportWindow);
    ShowWindow(reportWindow, SW_SHOWNORMAL);
    SetForegroundWindow(reportWindow);
}
HANDLE reportProcess = nullptr;  // set while the full report is running

// A label with a 20-segment bar showing how full something is
void drawBar(HDC dc, int& y, const std::string& label, double percent, bool warn) {
    COLORREF colour = warn ? RGB(255, 77, 109) : accent();
    writeText(dc, 20, y, label, warn ? colour : textColour());
    int lit = static_cast<int>(percent / 5 + 0.5);
    for (int i = 0; i < 20; ++i) {
        int x = 20 + i * 18;
        fillBox(dc, x, y + 22, x + 15, y + 38,
            i < lit ? colour : darkMode ? RGB(19, 40, 58) : RGB(212, 228, 235));
    }
    y += 52;
}

// A bordered tile. state: 1 good, 0 bad, -1 unknown
void drawTile(HDC dc, int x, int y, const char* label, const std::string& value, int state) {
    RECT box = { x, y, x + 176, y + 52 };
    HBRUSH border = CreateSolidBrush(darkMode ? RGB(29, 90, 112) : RGB(150, 190, 205));
    FrameRect(dc, &box, border);
    DeleteObject(border);
    writeText(dc, x + 10, y + 8, label, darkMode ? RGB(127, 169, 187) : RGB(70, 100, 115));
    COLORREF colour = state == 1 ? (darkMode ? RGB(77, 255, 166) : RGB(0, 125, 60))
        : state == 0 ? RGB(255, 77, 109) : textColour();
    writeText(dc, x + 10, y + 28, value, colour);
}

void paintHud(HWND window) {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(window, &paint);
    SetBkMode(dc, TRANSPARENT);
    static HFONT font = CreateFontA(17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
        0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, "Consolas");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetTextAlign(dc, TA_CENTER);
    writeText(dc, 200, 95, "SYSTEM // HEALTH", accent());
    SetTextAlign(dc, TA_LEFT);  // put it back for the rest of the HUD
    int y = 128;
    std::vector<std::string> problems;  // each one says what to do

    MEMORYSTATUSEX mem = {};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem))
        drawBar(dc, y, "RAM in use: " + std::to_string(mem.dwMemoryLoad) + "%",
            mem.dwMemoryLoad, mem.dwMemoryLoad > 85);
    if (mem.dwMemoryLoad > 85)
        problems.push_back("RAM is high. Close apps you are not using.");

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
        if (freeGB < 15 || used > 90)
            problems.push_back(std::string(1, root[0]) +
                ": is low on space. Free up files in Settings > System > Storage.");
    }

    ULONGLONG hours = GetTickCount64() / 3600000;
    std::string uptime = std::to_string(hours / 24) + "d " + std::to_string(hours % 24) + "h";
    bool pending = rebootPending();
    int net = internetState, dns = dnsState;
    y += 4;
    int router = routerState;
    std::ostringstream services;
    addServices(services);
    std::string result = services.str();
    bool servicesOk = result.find("WARNING") == std::string::npos &&
        result.find("CRITICAL") == std::string::npos &&
        result.find("unavailable") == std::string::npos;

    // Network path first: router, internet, DNS
    drawTile(dc, 20, y, "Router", router < 0 ? "Checking..." : router ? "OK" : "No reply",
        router == 0 && net == 1 ? -1 : router);  // not red if internet works
    drawTile(dc, 204, y, "Internet", net < 0 ? "Checking..." : net ? "OK" : "No reply", net);
    drawTile(dc, 20, y + 60, "DNS", dns < 0 ? "Checking..." : dns ? "OK" : "Failed", dns);
    drawTile(dc, 204, y + 60, "Services", servicesOk ? "OK" : "Check report", servicesOk);
    drawTile(dc, 20, y + 120, "Restart pending", pending ? "Yes" : "No", pending ? 0 : 1);
    drawTile(dc, 204, y + 120, "Uptime", hours >= 7 * 24 ? uptime + " reboot" : uptime,
        hours >= 7 * 24 ? 0 : -1);
    // Network: report only the first broken step
    if (net == 0 && router == 0)
        problems.push_back("Cannot reach the router. Check the cable or Wi-Fi.");
    else if (net == 0)
        problems.push_back("No internet reply. Restart the router or call your provider.");
    else if (dns == 0)
        problems.push_back("DNS failed. Check your DNS settings.");
    if (!servicesOk)
        problems.push_back("Check antivirus or services in the full report.");
    if (pending)
        problems.push_back("Restart the PC to finish updates.");
    else if (hours >= 7 * 24)
        problems.push_back("Restart the PC, it has been on for a week or more.");

    std::string until;
    if (updatesPaused(until))
        problems.push_back("Windows Update is paused. Resume it in Settings > Windows Update.");

    std::string summary;
    COLORREF colour = RGB(255, 77, 109);
    if (!problems.empty()) {
        summary = problems[0];
        if (problems.size() > 1)
            summary += " (+" + std::to_string(problems.size() - 1) + " more)";
    }
    else if (net < 0 || dns < 0) {
        summary = "Checking the network...";
        colour = textColour();
    }
    else {
        summary = "All checks passed";
        colour = darkMode ? RGB(77, 255, 166) : RGB(0, 125, 60);
    }
    RECT area = { 20, y + 184, 380, y + 260 };
    SetTextColor(dc, colour);
    DrawTextA(dc, summary.c_str(), -1, &area, DT_CENTER | DT_WORDBREAK);
    SelectObject(dc, oldFont);
    EndPaint(window, &paint);
}

bool refreshing = false;   // is the current run an automatic one?
ULONGLONG lastRun = 0;     // when the last run finished
bool prefetching = false;  // getting a report ready before anyone asks
bool haveReport = false;   // has a report been made since the app opened?

// Run this same program in the background
void startReport(HWND window, bool refresh = false) {
    if (!refresh && reportProcess && prefetching) {
        // Already half way there: wait for this run instead of starting over
        prefetching = refreshing = false;
        SetDlgItemTextA(window, REPORT_BUTTON, "Running...");
        EnableWindow(GetDlgItem(window, REPORT_BUTTON), FALSE);
        return;
    }
    bool openSaved = !refresh && haveReport;
    if (openSaved) {
        showReport();    // open the last report at once...
        refresh = true;  // ...and check again behind it
        if (reportProcess) {
            showStrip(1);
            return;
        }
    }
    if (reportProcess) {
        if (refresh || !refreshing)
            return;
        // The button was clicked during a refresh: stop it and do a full run
        TerminateProcess(reportProcess, 1);
        WaitForSingleObject(reportProcess, 1000);
        CloseHandle(reportProcess);
        reportProcess = nullptr;
    }
    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (length == 0 || length == MAX_PATH)
        return;
    std::string command = "\"" + std::string(path) + "\"" +
        (refresh ? " --refresh" : " --silent");
    STARTUPINFOA startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    if (!CreateProcessA(path, &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &info)) {
        if (!refresh)
            MessageBoxA(window, "Could not start the report.", "PC Diagnostic Tool", MB_ICONERROR);
        return;
    }
    CloseHandle(info.hThread);
    reportProcess = info.hProcess;
    refreshing = refresh;
    if (refresh && reportWindow)
        showStrip(1);
    if (!refresh) {
        SetDlgItemTextA(window, REPORT_BUTTON, "Running...");
        EnableWindow(GetDlgItem(window, REPORT_BUTTON), FALSE);
    }
}

// Reload the open report without jumping back to the top
void updateReport() {
    DWORD from = 0, to = 0;
    SendMessageW(reportText, EM_GETSEL, reinterpret_cast<WPARAM>(&from),
        reinterpret_cast<LPARAM>(&to));
    if (from != to)
        return;  // don't wipe text the user is selecting
    POINT scroll = {};
    SendMessageW(reportText, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    SendMessageW(reportText, WM_SETREDRAW, FALSE, 0);
    SetWindowTextW(reportText, widen(readReport()).c_str());
    colourReport();
    SendMessageW(reportText, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    SendMessageW(reportText, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(reportText, nullptr, TRUE);
}

void checkReport(HWND window) {
    if (!reportProcess) {
        // Keep checking while the app is open, even with the report closed
        if (checkNow || GetTickCount64() - lastRun >= 60000) {
            checkNow = false;
            startReport(window, true);
        }
        return;
    }
    if (WaitForSingleObject(reportProcess, 0) != WAIT_OBJECT_0)
        return;
    DWORD code = 1;
    GetExitCodeProcess(reportProcess, &code);
    CloseHandle(reportProcess);
    reportProcess = nullptr;
    lastRun = GetTickCount64();
    if (code == 0) {
        haveReport = true;
        SYSTEMTIME now;
        GetLocalTime(&now);
        char time[8];
        snprintf(time, sizeof(time), "%02d:%02d", now.wHour, now.wMinute);
        refreshedAt = time;
    }
    showStrip(code == 0 ? 0 : 2);
    if (prefetching) {  // finished before anyone clicked: keep it for later
        prefetching = false;
        return;
    }
    if (refreshing) {
        if (code == 0 && reportWindow)
            updateReport();
        return;
    }
    SetDlgItemTextA(window, REPORT_BUTTON, "Run full report");
    EnableWindow(GetDlgItem(window, REPORT_BUTTON), TRUE);
    if (code == 0)
        showReport();
    else
        MessageBoxA(window, "The report failed.", "PC Diagnostic Tool", MB_ICONERROR);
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
    type.hIcon = LoadIconA(type.hInstance, MAKEINTRESOURCEA(IDI_ICON1));
    RegisterClassA(&type);

    HWND window = CreateWindowA("HealthHud", "PC Diagnostic Tool",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 420, 620, nullptr, nullptr, type.hInstance, nullptr);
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
    startReport(window, true);  // start preparing the full report straight away
    prefetching = reportProcess != nullptr;

    MSG message;
    while (GetMessageA(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
}
