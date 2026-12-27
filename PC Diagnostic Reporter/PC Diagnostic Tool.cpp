// PC Health Report - Windows diagnostic tool
#include <winsock2.h>  // must come before windows.h
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <setupapi.h>
#include <wuapi.h>
#include <wscapi.h>
#pragma comment(lib, "wscapi.lib")
#pragma comment(lib, "wuguid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#include <cfgmgr32.h>
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")
#include <winevt.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <lmcons.h>  // UNLEN (max user name length)
#include <ctime>
#include <fstream>
#include <functional>  // std::ref
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Tell the Visual Studio linker which libraries to use
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "wevtapi.lib")
#pragma comment(lib, "advapi32.lib")

const double BYTES_PER_GB = 1024.0 * 1024.0 * 1024.0;

// When the snapshot was taken (local time)
void addTimestamp(std::ostream& out) {
    time_t now = time(nullptr);
    tm local = {};
    if (localtime_s(&local, &now) == 0)  // 0 means success
        out << "Generated: " << std::put_time(&local, "%Y-%m-%d %H:%M:%S") << "\n";
    else
        out << "Generated: unavailable\n";
}

// Windows account running this program
void addUserName(std::ostream& out) {
    char username[UNLEN + 1];
    DWORD size = sizeof(username);
    if (GetUserNameA(username, &size))
        out << "User: " << username << "\n";
    else
        out << "User: unavailable\n";
}

// Name of this PC, so the report can be matched to a ticket
void addComputerName(std::ostream& out) {
    char name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = sizeof(name);  // in: buffer size, out: name length
    if (GetComputerNameA(name, &size))
        out << "Computer: " << name << "\n";
    else
        out << "Computer: unavailable\n";
}

// ---------- PC make, model and serial number ----------
// Look through the SMBIOS table (filled in by the PC maker) for "System Information"
void readSystemInfo(const std::vector<unsigned char>& table, std::string& make,
    std::string& model, std::string& serial) {
    size_t at = 8;  // skip the header Windows puts in front
    while (at + 4 <= table.size()) {
        unsigned char type = table[at], length = table[at + 1];
        if (length < 4 || at + length > table.size())
            return;
        std::vector<std::string> strings;  // the text follows the fixed part
        size_t pos = at + length;
        while (pos < table.size() && table[pos] != 0) {
            std::string text;
            while (pos < table.size() && table[pos] != 0)
                text += static_cast<char>(table[pos++]);
            strings.push_back(text);
            ++pos;
        }
        if (type == 1 && length >= 8) {
            auto pick = [&](size_t offset) {
                size_t number = table[at + offset];  // 1 means the first string
                return number > 0 && number <= strings.size() ? strings[number - 1] : "";
                };
            make = pick(4);
            model = pick(5);
            serial = pick(7);
            return;
        }
        at = pos + (strings.empty() ? 2 : 1);  // step over the closing zeros
    }
}

// Custom-built PCs often leave placeholder text here
void addHardwareLine(std::ostream& out, const char* label, const std::string& value) {
    // Compare in lower case, because makers capitalize these differently
    std::string low = value;
    for (char& c : low)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    bool missing = low.empty() || low.find("filled by o.e.m") != std::string::npos ||  // ignores extra spaces
        low == "default string" || low == "system serial number" ||
        low == "system product name" || low == "system manufacturer";
    out << label << ": " << (missing ? "Not Set By Manufacturer" : value) << "\n";
}

void addHardware(std::ostream& out) {
    std::string make, model, serial;
    DWORD size = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);  // ask how big it is
    if (size > 0) {
        std::vector<unsigned char> table(size);
        if (GetSystemFirmwareTable('RSMB', 0, table.data(), size) == size)
            readSystemInfo(table, make, model, serial);
    }
    addHardwareLine(out, "Make", make);
    addHardwareLine(out, "Model", model);
    addHardwareLine(out, "Serial number", serial);
}

// Turn an IPv4 socket address into text such as 192.168.1.10
std::string ipText(const SOCKADDR* address) {
    char text[INET_ADDRSTRLEN] = "";
    const sockaddr_in* ipv4 = reinterpret_cast<const sockaddr_in*>(address);
    inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text));
    return text;
}

// IP settings of every connected adapter (virtual adapters may show too)
void addAdapters(std::ostream& out, IPAddr& gateway) {
    ULONG size = 15000;
    std::vector<unsigned char> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES* first = nullptr;

    // If the buffer is too small, Windows updates size and we retry
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS,
            nullptr, first, &size);
    }
    if (result != NO_ERROR) {
        out << "Adapters: unavailable\n";
        return;
    }

    for (auto* a = first; a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;

        char name[256] = "";
        WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1,
            name, sizeof(name), nullptr, nullptr);
        out << "Adapter: " << name << "\n";

        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            IN_ADDR mask = {};
            ConvertLengthToIpv4Mask(u->OnLinkPrefixLength, &mask.S_un.S_addr);
            char maskText[INET_ADDRSTRLEN] = "";
            inet_ntop(AF_INET, &mask, maskText, sizeof(maskText));
            std::string ip = ipText(u->Address.lpSockaddr);
            out << "  IPv4: " << ip << "\n  Subnet mask: " << maskText << "\n";
            if (ip.rfind("169.254.", 0) == 0)
                out << "  [WARNING: Self-assigned address, check DHCP]\n";
        }
        for (auto* g = a->FirstGatewayAddress; g; g = g->Next)
            if (gateway == 0)  // remember the first router we find
                gateway = reinterpret_cast<sockaddr_in*>(g->Address.lpSockaddr)->sin_addr.S_un.S_addr;
        for (auto* g = a->FirstGatewayAddress; g; g = g->Next)
            out << "  Gateway: " << ipText(g->Address.lpSockaddr) << "\n";
        for (auto* d = a->FirstDnsServerAddress; d; d = d->Next)
            out << "  DNS: " << ipText(d->Address.lpSockaddr) << "\n";
    }
}

// Send one ping using the Windows ICMP functions
bool canPing(IPAddr target) {
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE)
        return false;
    char data[32] = "health check";
    unsigned char reply[sizeof(ICMP_ECHO_REPLY) + sizeof(data) + 8] = {};
    DWORD count = IcmpSendEcho(icmp, target, data, sizeof(data), nullptr,
        reply, sizeof(reply), 2000);
    IcmpCloseHandle(icmp);
    return count > 0 &&
        reinterpret_cast<ICMP_ECHO_REPLY*>(reply)->Status == IP_SUCCESS;
}

// Can the computer turn a name into an address?
bool canResolve(const char* host) {
    addrinfo hints = {};
    hints.ai_family = AF_INET;
    addrinfo* found = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &found) != 0)
        return false;
    freeaddrinfo(found);
    return true;
}

void addNetworkCheck(std::ostream& out) {
    IPAddr gateway = 0;
    addAdapters(out, gateway);

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        out << "Connectivity test: unavailable\n";
        return;
    }
    IN_ADDR google = {};
    inet_pton(AF_INET, "8.8.8.8", &google);
    bool routerOk = gateway != 0 && canPing(gateway);
    bool ipOk = canPing(google.S_un.S_addr);
    bool dnsOk = canResolve("google.com");
    WSACleanup();

    out << "Step 1 - router: " << (routerOk ? "[OK]" : "[WARNING: No reply]") << "\n"
        << "Step 2 - internet (8.8.8.8): " << (ipOk ? "[OK]" : "[WARNING: No reply]") << "\n"
        << "Step 3 - DNS (google.com): " << (dnsOk ? "[OK]" : "[WARNING: Failed]") << "\n";

    if (!ipOk && !dnsOk && !routerOk)
        out << "[CRITICAL: Cannot reach the router. Check cable, Wi-Fi and router]\n";
    else if (!ipOk && !dnsOk)
        out << "[CRITICAL: Router replies but internet does not. Check router or provider]\n";
    else if (!dnsOk)
        out << "[WARNING: Internet replies but names fail. Check DNS settings]\n";
    else if (!ipOk)
        out << "Note: DNS works but ping does not. Ping may be blocked\n";
    else if (!routerOk)
        out << "Note: Internet works. The router may just ignore ping\n";
    else
        out << "Network path looks fine [OK]\n";
}

void addMemory(std::ostream& out) {
    MEMORYSTATUSEX mem = {};
    mem.dwLength = sizeof(mem);  // Windows checks the struct size
    if (!GlobalMemoryStatusEx(&mem)) {
        out << "RAM: unavailable\n";
        return;
    }
    out << "RAM total: " << mem.ullTotalPhys / BYTES_PER_GB << " GB\n"
        << "RAM available: " << mem.ullAvailPhys / BYTES_PER_GB << " GB\n"
        << "RAM in use: " << mem.dwMemoryLoad << "% ";
    if (mem.dwMemoryLoad > 95)
        out << "[CRITICAL: Memory almost full]\n";
    else if (mem.dwMemoryLoad > 85)
        out << "[WARNING: High memory usage]\n";
    else
        out << "[OK]\n";
}

void addDrive(std::ostream& out, const char* root) {
    ULARGE_INTEGER freeToUser, total, totalFree;  // 64-bit sizes
    if (!GetDiskFreeSpaceExA(root, &freeToUser, &total, &totalFree) ||
        total.QuadPart == 0) {
        out << "Drive " << root << " unavailable\n";
        return;
    }
    double totalGB = total.QuadPart / BYTES_PER_GB;
    double freeGB = totalFree.QuadPart / BYTES_PER_GB;
    double freePercent = 100.0 * freeGB / totalGB;

    out << "Drive " << root << " " << freeGB << " GB free of " << totalGB << " GB ";
    if (freePercent < 5)
        out << "[CRITICAL: Disk almost full]\n";
    else if (freeGB < 15 || freePercent < 10)
        out << "[WARNING: Low disk space]\n";
    else
        out << "[OK]\n";
}

// Check every fixed drive. Bit 0 of the mask is A:, bit 1 is B:, and so on
void addDisks(std::ostream& out) {
    DWORD drives = GetLogicalDrives();
    if (drives == 0) {
        out << "Drives: unavailable\n";
        return;
    }
    for (int i = 0; i < 26; ++i) {
        if (!(drives & (1u << i)))
            continue;
        char root[] = { static_cast<char>('A' + i), ':', '\\', '\0' };
        if (GetDriveTypeA(root) == DRIVE_FIXED)
            addDrive(out, root);
    }
}

// Time since Windows last started (Fast Startup can make this longer than expected)
void addUptime(std::ostream& out) {
    ULONGLONG minutes = GetTickCount64() / 60000;  // milliseconds to minutes
    out << "Uptime: " << minutes / 1440 << " days, "
        << (minutes / 60) % 24 << " hours, "
        << minutes % 60 << " minutes";
    if (minutes >= 7 * 1440)
        out << " [CRITICAL: A week or more, restart recommended]";
    out << "\n";
}

// Convert Windows wide text to UTF-8
std::string toUtf8(const wchar_t* wide) {
    // First call asks how much room is needed, so long text is never lost
    int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1)
        return "";
    std::string text(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, &text[0], size, nullptr, nullptr);
    text.resize(size - 1);  // drop the terminator
    return text;
}

// ---------- v4: Windows version ----------
std::string readVersionValue(const char* valueName) {
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return "";
    char value[256] = "";
    DWORD size = sizeof(value) - 1;  // keep room for the terminator
    DWORD type = 0;
    LONG result = RegQueryValueExA(key, valueName, nullptr, &type,
        reinterpret_cast<BYTE*>(value), &size);
    RegCloseKey(key);
    return (result == ERROR_SUCCESS && type == REG_SZ) ? value : "";
}

void addWindowsVersion(std::ostream& out) {
    std::string product = readVersionValue("ProductName");
    std::string build = readVersionValue("CurrentBuildNumber");
    // Windows 11 can still say "Windows 10" here, so check the build number
    size_t pos = product.find("Windows 10");
    if (pos != std::string::npos && std::atoi(build.c_str()) >= 22000)
        product.replace(pos, 10, "Windows 11");
    out << "OS: " << product << " " << readVersionValue("DisplayVersion")
        << " (build " << build << ")\n";
}

// ---------- v5: services and pending reboot ----------
// Read a number from HKLM. Returns false if it is missing or unreadable
bool readNumber(const char* path, const char* name, DWORD& value) {
    DWORD size = sizeof(value);
    return RegGetValueA(HKEY_LOCAL_MACHINE, path, name,
        RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
        nullptr, &value, &size) == ERROR_SUCCESS;
}

void addSetting(std::ostream& out, const char* label, bool off) {
    out << label << ": " << (off ? "[CRITICAL: Off]" : "[OK]") << "\n";
}

bool defenderRunning() {
    SC_HANDLE manager = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return false;
    SC_HANDLE service = OpenServiceA(manager, "WinDefend", SERVICE_QUERY_STATUS);
    SERVICE_STATUS status = {};
    bool running = service && QueryServiceStatus(service, &status) &&
        status.dwCurrentState == SERVICE_RUNNING;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return running;
}

// Each Defender switch, as stored in the registry
void addDefenderSettings(std::ostream& out) {
    // The switches mean nothing if Defender itself is not running
    if (!defenderRunning()) {
        out << "Microsoft Defender: not running\n";
        return;
    }
    DWORD value = 0;
    // This value only exists once real-time protection has been changed
    addSetting(out, "Real-time protection",
        readNumber("SOFTWARE\\Microsoft\\Windows Defender\\Real-Time Protection",
            "DisableRealtimeMonitoring", value) && value == 1);
    value = 0;
    if (readNumber("SOFTWARE\\Microsoft\\Windows Defender\\Spynet", "SpyNetReporting", value))
        addSetting(out, "Cloud protection", value == 0);
    if (readNumber("SOFTWARE\\Microsoft\\Windows Defender\\Spynet", "SubmitSamplesConsent", value))
        addSetting(out, "Sample submission", value == 0 || value == 2);
    if (readNumber("SOFTWARE\\Microsoft\\Windows Defender\\Features", "TamperProtection", value))
        addSetting(out, "Tamper protection", value != 1 && value != 5);
}

void addServices(std::ostream& out) {
    addDefenderSettings(out);
    // Ask Windows Security Center whether antivirus protection is healthy
    WSC_SECURITY_PROVIDER_HEALTH health;
    HRESULT result = WscGetSecurityProviderHealth(WSC_SECURITY_PROVIDER_ANTIVIRUS, &health);
    out << "Antivirus protection: ";
    if (result != S_OK && !defenderRunning())
        out << "[CRITICAL: No working antivirus detected]\n";
    else if (result != S_OK)
        out << "unavailable\n";
    else if (health == WSC_SECURITY_PROVIDER_HEALTH_GOOD)
        out << "[OK]\n";
    else
        out << "[CRITICAL: Off or needs attention]\n";

    SC_HANDLE manager = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        out << "Services: unavailable\n";
        return;
    }
    for (const char* name : { "Spooler", "Dhcp", "Dnscache", "WinDefend" }) {
        SC_HANDLE service = OpenServiceA(manager, name, SERVICE_QUERY_STATUS);
        SERVICE_STATUS status = {};
        out << "Service " << name << ": ";
        if (!service || !QueryServiceStatus(service, &status))
            out << "unavailable\n";
        else if (status.dwCurrentState == SERVICE_RUNNING)
            out << "[OK]\n";
        else
            out << "[WARNING: Not running]\n";
        if (service)
            CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
}

bool keyExists(const char* path) {
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &key)
        != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
    return true;
}

bool rebootPending() {
    return
        keyExists("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\RebootPending") ||
        keyExists("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsUpdate\\Auto Update\\RebootRequired");
}

void addPendingReboot(std::ostream& out) {
    out << (rebootPending() ? "[WARNING: Restart pending]\n" : "No pending restart detected\n");
}

// The message Event Viewer would show
std::string eventMessage(const wchar_t* provider, EVT_HANDLE event) {
    std::string result = "(description unavailable)";
    EVT_HANDLE source = EvtOpenPublisherMetadata(nullptr, provider, nullptr, 0, 0);
    if (!source)
        return result;
    DWORD needed = 0;  // first call asks how big the text is
    EvtFormatMessage(source, event, 0, 0, nullptr, EvtFormatMessageEvent, 0, nullptr, &needed);
    if (needed > 0) {
        std::vector<wchar_t> text(needed + 1, L'\0');
        if (EvtFormatMessage(source, event, 0, 0, nullptr, EvtFormatMessageEvent,
            needed, text.data(), &needed)) {
            std::wstring line(text.data());
            std::replace(line.begin(), line.end(), L'\r', L' ');  // keep it all in one paragraph
            std::replace(line.begin(), line.end(), L'\n', L' ');
            result = toUtf8(line.c_str());
        }
    }
    EvtClose(source);
    return result;
}

// Wrap a long message into indented lines, and remove the extra spaces
std::string wrapText(const std::string& text) {
    const size_t width = 68;
    const std::string indent = "      ";
    std::istringstream words(text);
    std::string word, line, result;
    while (words >> word) {
        if (!line.empty() && line.size() + 1 + word.size() > width) {
            result += indent + line + "\n";
            line.clear();
        }
        while (word.size() > width) {  // long paths: break after a \ or _
            size_t cut = word.find_last_of("\\_", width - 1);
            if (cut == std::string::npos || cut < width / 3) {
                cut = width - 1;
                while (cut > 0 && (word[cut + 1] & 0xC0) == 0x80)  // don't split a character
                    --cut;
            }
            result += indent + word.substr(0, cut + 1) + "\n";
            word.erase(0, cut + 1);
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty())
        result += indent + line + "\n";
    return result;
}

// ---------- v6: errors from the last 24 hours ----------
void addEvents(std::ostream& out, const wchar_t* log) {
    out << "Recent errors in " << toUtf8(log) << " log:\n";
    EVT_HANDLE results = EvtQuery(nullptr, log,
        L"*[System[(Level=1 or Level=2) and TimeCreated[timediff(@SystemTime) <= 86400000]]]",
        EvtQueryChannelPath | EvtQueryReverseDirection);  // newest first
    EVT_HANDLE context = EvtCreateRenderContext(0, nullptr, EvtRenderContextSystem);
    if (!results || !context) {
        out << "  unavailable\n";
    }
    else {
        EVT_HANDLE event;
        DWORD returned = 0;
        int count = 0;
        while (count < 5 && EvtNext(results, 1, &event, INFINITE, 0, &returned)) {
            std::vector<EVT_VARIANT> values(256);  // room for values and their text
            DWORD used = 0, properties = 0;
            if (EvtRender(context, event, EvtRenderEventValues,
                static_cast<DWORD>(values.size() * sizeof(EVT_VARIANT)),
                values.data(), &used, &properties)) {
                FILETIME utc;
                ULONGLONG ticks = values[EvtSystemTimeCreated].FileTimeVal;
                utc.dwLowDateTime = static_cast<DWORD>(ticks);
                utc.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
                SYSTEMTIME st = {}, local = {};
                FileTimeToSystemTime(&utc, &st);
                SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
                out << "  " << local.wHour << ":" << (local.wMinute < 10 ? "0" : "")
                    << local.wMinute << "  ID " << values[EvtSystemEventID].UInt16Val
                    << "  " << toUtf8(values[EvtSystemProviderName].StringVal) << "\n"
                    << wrapText(eventMessage(values[EvtSystemProviderName].StringVal, event)) << "\n\n";
                ++count;
            }
            EvtClose(event);
        }
        if (count == 0)
            out << "  none found\n";
    }
    if (context) EvtClose(context);
    if (results) EvtClose(results);
}

// ---------- v7: fixes, only after a yes ----------
bool confirm(const char* question) {
    std::cout << question << " (y/n): ";
    std::string answer;
    std::getline(std::cin, answer);
    return answer == "y" || answer == "Y";
}

bool waitForState(SC_HANDLE service, DWORD wanted) {
    SERVICE_STATUS status = {};
    for (int i = 0; i < 40; ++i) {  // about 20 seconds
        if (QueryServiceStatus(service, &status) && status.dwCurrentState == wanted)
            return true;
        Sleep(500);
    }
    return false;
}

void restartSpooler() {
    SC_HANDLE manager = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE service = manager ? OpenServiceA(manager, "Spooler",
        SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS) : nullptr;
    if (!service) {
        std::cout << "Cannot open Spooler. Run as administrator.\n";
    }
    else {
        SERVICE_STATUS status = {};
        ControlService(service, SERVICE_CONTROL_STOP, &status);  // may already be stopped
        bool ok = waitForState(service, SERVICE_STOPPED) &&
            StartServiceA(service, 0, nullptr) &&
            waitForState(service, SERVICE_RUNNING);
        std::cout << (ok ? "Spooler restarted.\n" : "Spooler restart failed.\n");
        CloseServiceHandle(service);
    }
    if (manager) CloseServiceHandle(manager);
}

void runMenu() {
    if (confirm("Flush the DNS cache?") &&
        std::system("%SystemRoot%\\System32\\ipconfig.exe /flushdns") != 0)
        std::cout << "DNS flush failed.\n";
    if (confirm("Restart the Print Spooler? Current print jobs may be affected."))
        restartSpooler();
}

void runHud();  // defined in hud.cpp

// ---------- Drivers ----------
std::string deviceProperty(HDEVINFO devices, SP_DEVINFO_DATA& device, DWORD property) {
    wchar_t value[256] = L"";
    SetupDiGetDeviceRegistryPropertyW(devices, &device, property, nullptr,
        reinterpret_cast<BYTE*>(value), sizeof(value) - sizeof(wchar_t), nullptr);
    return toUtf8(value);
}

std::string driverValue(HKEY key, const wchar_t* name) {
    wchar_t value[128] = L"";
    DWORD size = sizeof(value) - sizeof(wchar_t);
    if (RegQueryValueExW(key, name, nullptr, nullptr,
        reinterpret_cast<BYTE*>(value), &size) != ERROR_SUCCESS)
        return "";
    return toUtf8(value);
}

const char* problemText(ULONG code) {
    switch (code) {
    case 10: return "device cannot start";
    case 22: return "device is disabled";
    case 28: return "no driver installed";
    case 31: return "Windows cannot load the driver";
    case 43: return "device reported a failure";
    default: return "check Device Manager";
    }
}

void addDrivers(std::ostream& out) {
    HDEVINFO devices = SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) {
        out << "Drivers: unavailable\n";
        return;
    }
    SYSTEMTIME today;
    GetLocalTime(&today);
    std::ostringstream problems, drivers;

    SP_DEVINFO_DATA device = {};
    device.cbSize = sizeof(device);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); ++i) {
        std::string name = deviceProperty(devices, device, SPDRP_FRIENDLYNAME);
        if (name.empty())
            name = deviceProperty(devices, device, SPDRP_DEVICEDESC);
        if (name.empty())
            name = "Unknown device";

        ULONG status = 0, code = 0;
        if (CM_Get_DevNode_Status(&status, &code, device.DevInst, 0) == CR_SUCCESS &&
            (status & DN_HAS_PROBLEM))
            problems << name << " [WARNING: Code " << code << ", " << problemText(code) << "]\n";

        std::string type = deviceProperty(devices, device, SPDRP_CLASS);
        if (type != "Display" && type != "Net" && type != "MEDIA")
            continue;
        HKEY key = SetupDiOpenDevRegKey(devices, &device, DICS_FLAG_GLOBAL, 0,
            DIREG_DRV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE)
            continue;
        std::string version = driverValue(key, L"DriverVersion");
        std::string date = driverValue(key, L"DriverDate");  // month-day-year
        std::string provider = driverValue(key, L"ProviderName");
        RegCloseKey(key);

        bool basic = name.find("Microsoft Basic Display") != std::string::npos;
        // Built-in Microsoft drivers often carry very old dates, so skip them
        if (provider == "Microsoft" && !basic)
            continue;
        drivers << name << ", version " << version << ", dated " << date;
        size_t dash = date.rfind('-');
        if (basic)
            drivers << " [WARNING: Generic display driver]";
        else if (dash != std::string::npos &&
            today.wYear - std::atoi(date.c_str() + dash + 1) > 5)
            drivers << " [WARNING: Driver over 5 years old]";
        drivers << "\n";
    }
    SetupDiDestroyDeviceInfoList(devices);

    if (problems.str().empty())
        out << "Device problems: none found [OK]\n";
    else
        out << problems.str();
    out << drivers.str();
}

// Ask Windows Update once for everything waiting, then sort Windows from drivers
void addUpdates(std::ostream& windowsOut, std::ostream& driverOut, std::string& pending) {
    HRESULT started = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUpdateSession* session = nullptr;
    IUpdateSearcher* searcher = nullptr;
    ISearchResult* result = nullptr;
    IUpdateCollection* updates = nullptr;
    // Without DeploymentAction, Windows leaves out optional updates
    std::wstring base = L"IsInstalled=0 and IsHidden=0 and DeploymentAction=";
    BSTR query = SysAllocString(
        (base + L"'Installation' or " + base + L"'OptionalInstallation'").c_str());
    OperationResultCode outcome = orcFailed;
    LONG count = 0;

    // Each step runs only if the one before it worked
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_UpdateSession, nullptr, CLSCTX_INPROC_SERVER,
        IID_IUpdateSession, reinterpret_cast<void**>(&session)))
        && SUCCEEDED(session->CreateUpdateSearcher(&searcher))
        && SUCCEEDED(searcher->Search(query, &result))
        && SUCCEEDED(result->get_ResultCode(&outcome)) && outcome == orcSucceeded
        && SUCCEEDED(result->get_Updates(&updates))
        && SUCCEEDED(updates->get_Count(&count));

    LONG windowsCount = 0, driverCount = 0;
    std::string windowsNames, driverNames;

    // Remember each name for NEEDS ATTENTION
    for (LONG i = 0; ok && i < count; ++i) {
        IUpdate* update = nullptr;
        if (FAILED(updates->get_Item(i, &update)))
            continue;
        UpdateType kind = utSoftware;
        update->get_Type(&kind);
        bool driver = kind == utDriver;
        ++(driver ? driverCount : windowsCount);
        BSTR title = nullptr;
        if (SUCCEEDED(update->get_Title(&title)) && title) {
            // Windows marks optional updates in one of two ways
            DeploymentAction action = daNone;
            bool optional = SUCCEEDED(update->get_DeploymentAction(&action)) &&
                static_cast<int>(action) == 4;  // 4 = optional installation
            IUpdate3* extra = nullptr;
            if (SUCCEEDED(update->QueryInterface(IID_IUpdate3, reinterpret_cast<void**>(&extra)))) {
                VARIANT_BOOL browseOnly = VARIANT_FALSE;
                if (SUCCEEDED(extra->get_BrowseOnly(&browseOnly)) && browseOnly == VARIANT_TRUE)
                    optional = true;
                extra->Release();
            }
            (driver ? driverNames : windowsNames) += std::string("  * ") +
                (driver ? "Driver" : "Windows") + " update: " +
                (optional ? "OPTIONAL - " : "") + toUtf8(title) + "\n";
            SysFreeString(title);
        }
        update->Release();
    }

    pending = windowsNames + driverNames;

    auto summary = [ok](std::ostream& out, const char* label, LONG found) {
        if (!ok)
            out << label << " update check: [WARNING: Could not complete]\n";
        else if (found == 0)
            out << label << " updates offered: none [OK]\n";
        else
            out << label << " updates offered: FOUND (" << found << ")\n";
        };
    summary(windowsOut, "Windows", windowsCount);
    summary(driverOut, "Driver", driverCount);

    // COM objects must be released by hand
    if (updates) updates->Release();
    if (result) result->Release();
    if (searcher) searcher->Release();
    if (session) session->Release();
    SysFreeString(query);
    if (SUCCEEDED(started)) CoUninitialize();
}

// Settings stores the end of a pause as text, such as 2027-01-05T10:00:00Z (UTC)
bool updatesPaused(std::string& until) {
    char value[64] = "";
    DWORD size = sizeof(value);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\WindowsUpdate\\UX\\Settings",
        "PauseUpdatesExpiryTime", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
        nullptr, value, &size) != ERROR_SUCCESS)
        return false;
    SYSTEMTIME now;
    GetSystemTime(&now);  // UTC, to match the stored text
    char today[32];
    sprintf_s(today, "%04d-%02d-%02dT%02d:%02d:%02dZ", now.wYear, now.wMonth, now.wDay,
        now.wHour, now.wMinute, now.wSecond);
    std::string end = value;
    if (end.size() < 10 || end <= today)  // empty or already over
        return false;
    until = end.substr(0, 10);
    return true;
}

void addUpdatePause(std::ostream& out) {
    std::string until;
    if (updatesPaused(until))
        out << "Windows Update: [WARNING: Paused until " << until << "]\n";
    else
        out << "Windows Update: not paused [OK]\n";
}

void section(std::ostream& out, const char* title) {
    out << "\n---------- " << title << " ----------\n";
}

// Capitalize the first letter of each word. Names and web addresses stay as they are
std::string capitalizeWords(const std::string& text) {
    std::istringstream lines(text);
    std::string line, result;
    while (std::getline(lines, line)) {
        bool keep = line.rfind("Computer:", 0) == 0 || line.rfind("User:", 0) == 0 ||
            line.rfind("Make:", 0) == 0 || line.rfind("Model:", 0) == 0 ||
            line.rfind("Serial Number:", 0) == 0 || line.rfind("Serial number:", 0) == 0;
        for (size_t i = 0; !keep && i < line.size(); ++i) {
            if (line[i] < 'a' || line[i] > 'z' ||
                (i > 0 && line[i - 1] != ' ' && line[i - 1] != '(' && line[i - 1] != '['))
                continue;
            size_t dot = line.find_first_of(" .", i);  // a dot inside means an address
            if (dot != std::string::npos && line[dot] == '.' &&
                dot + 1 < line.size() && std::isalnum(static_cast<unsigned char>(line[dot + 1])))
                continue;
            line[i] = static_cast<char>(line[i] - 'a' + 'A');
        }
        result += line + "\n";
    }
    return result;
}

// Title, then every flagged line and pending update, then the details
std::string tidyReport(const std::string& body, const std::string& pending) {
    std::istringstream lines(body);
    std::string line, problems;
    while (std::getline(lines, line))
        if (line.find("[WARNING") != std::string::npos ||
            line.find("[CRITICAL") != std::string::npos)
            problems += "  * " + line + "\n";
    problems += pending;
    if (problems.empty())
        problems = "  No problems flagged by these checks.\n";
    return capitalizeWords("=========== PC HEALTH REPORT ===========\n"
        "\n---------- NEEDS ATTENTION ----------\n" + problems + "\n" + body);
}

int main(int argc, char* argv[]) {
    std::string flag = argc > 1 ? argv[1] : "";
    if (argc > 2 || (flag != "" && flag != "--silent" && flag != "--refresh" &&
        flag != "--menu" && flag != "--hud" && flag != "--cli")) {
        std::cout << "Usage: program [--silent | --refresh | --menu | --hud | --cli]\n";
        return 2;
    }
    if (flag == "" || flag == "--hud") {  // double-click opens the HUD
        runHud();
        return 0;
    }
    bool silent = flag == "--silent" || flag == "--refresh";
    std::string pending;  // names of waiting updates

    std::ostringstream report;  // build once, then print and save
    report << std::fixed << std::setprecision(1);
    addTimestamp(report);
    section(report, "SYSTEM");
    addComputerName(report);
    addHardware(report);
    addUserName(report);
    addWindowsVersion(report);
    addUptime(report);
    addPendingReboot(report);
    addUpdatePause(report);
    // Windows Update is the slow part, so it runs while everything else is checked
    if (!silent)
        std::cout << "Checking the PC and Windows Update, this can take a while...\n";
    std::ostringstream windowsUpdates, driverUpdates, errors;
    std::thread updateCheck(addUpdates, std::ref(windowsUpdates), std::ref(driverUpdates),
        std::ref(pending));
    std::ostringstream checks;
    checks << std::fixed << std::setprecision(1);
    section(checks, "MEMORY");
    addMemory(checks);
    section(checks, "STORAGE");
    addDisks(checks);
    section(checks, "SERVICES");
    addServices(checks);
    section(checks, "NETWORK");
    addNetworkCheck(checks);
    section(checks, "DRIVERS");
    addDrivers(checks);
    section(errors, "ERRORS, LAST 24 HOURS");
    addEvents(errors, L"System");
    addEvents(errors, L"Application");
    updateCheck.join();  // wait for Windows Update to answer
    std::string text = tidyReport(report.str() + windowsUpdates.str() +
        checks.str() + driverUpdates.str() + errors.str(), pending);

    std::ofstream file("health_report.txt");
    file << text;
    file.close();
    bool saved = static_cast<bool>(file);
    if (silent)
        return saved ? 0 : 1;  // scripts read the exit code

    std::cout << text
        << (saved ? "\nSaved to health_report.txt\n" : "\nCould not save the report.\n");
    if (flag == "--menu")
        runMenu();

    std::cout << "Press Enter to close...";
    std::cin.get();
    return saved ? 0 : 1;
}
