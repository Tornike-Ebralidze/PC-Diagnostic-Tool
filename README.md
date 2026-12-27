# PC Diagnostic Tool

## Table of contents

- [Overview](#-overview)
- [Features](#-features)
- [Usage](#-usage)
- [Built with](#️-built-with)
- [Author](#️-author)
- [Limitations](#️-limitations)
- [How it was built](#-how-it-was-built)

## 🔎 Overview

**PC Diagnostic Tool** is a lightweight, native **C++** Windows diagnostic suite featuring both a real-time **Win32 Live HUD** and a **CLI / silent reporting engine**. It is designed to streamline Tier 1 IT Support troubleshooting by surfacing hardware identity, network path isolation, Windows Update status, security posture, driver faults, and Event Log errors in one place, with one-click remediation for common fixes.

Instead of opening a dozen separate Windows consoles to diagnose a slow or broken machine, the tool gathers everything automatically and flags what needs attention first.

<img width="398" height="608" alt="image" src="https://github.com/user-attachments/assets/500aa2a7-ba61-4bcf-b177-0c0149eadc3c" />
<img width="400" height="606" alt="image" src="https://github.com/user-attachments/assets/244ea9eb-ac84-4a36-a80d-08d1e72d1872" />

## 📚 Features

- **Live Win32 HUD (Default Launch):** Refreshes every 2 seconds with 20-segment usage bars for RAM and all fixed drives, plus live status tiles for Router, Internet, DNS, Services, Pending Restart, and Uptime.
- **Non-Blocking Background Checks:** Network probes (ICMP ping & DNS) run on a detached thread every 10 seconds, while full reports prefetch and auto-refresh in the background without freezing the UI.
- **Dark & Light Mode:** Full theme toggle with custom owner-drawn buttons, DWM dark title bar integration, and Explorer dark scrollbars.
- **Interactive Report Viewer:** Built-in RichEdit window with color-coded status tags (`[OK]`, `[WARNING]`, `[CRITICAL]`, `FOUND`, Windows vs. Driver updates), animated checking indicator, and scroll-preserving auto-updates.
- **Quick Fixes Menu:** Confirmation-prompted remediation to flush the DNS cache or restart the Print Spooler (elevated via UAC `runas`, using full `System32` paths).
- **SMBIOS Hardware Identity:** Parses the raw `RSMB` firmware table to extract Make, Model, and Serial Number (filtering OEM placeholders), alongside OS build, uptime, pending reboot registry keys, and Windows Update pause expiry.
- **Multi-Threaded Windows Update Check:** Queries the Windows Update Agent COM API (`wuapi`) on a background thread in parallel with local checks, separating Windows vs. Driver updates and flagging optional updates.
- **Network Path Isolation:** Enumerates active IPv4 adapters, subnet masks, gateways, and DNS servers (flagging APIPA `169.254.x.x` addresses), then runs a 3-step check: Router (ICMP) → Internet (`8.8.8.8`) → DNS (`google.com`).
- **Security & Core Services:** Checks Windows Security Center (`wscapi`) antivirus health, Microsoft Defender registry flags, and critical services (`Spooler`, `Dhcp`, `Dnscache`, `WinDefend`).
- **Driver & Device Manager Audit:** Uses `SetupAPI` and `CfgMgr32` to catch device problem codes (`10`, `22`, `28`, `31`, `43`), generic display drivers, and third-party drivers over 5 years old.
- **24-Hour Event Log Summary:** Queries `System` and `Application` logs via `wevtapi` for the 5 newest Level 1/2 errors with formatted descriptions.
- **Export & Utilities:** One-click Copy to Clipboard (Unicode), Save as HTML (styled dark-theme report), Open Folder, and a prioritized **NEEDS ATTENTION** summary inside `health_report.txt`.

## 📋 Usage

1. **Download the executable** from the [Releases](https://github.com/Tornike-Ebralidze/PC-Diagnostic-Tool/releases) page.
2. **Double-click** `PC Diagnostic Tool.exe` to open the HUD. The app is not code-signed, so Windows SmartScreen may warn you. The full source is here if you would rather read it or build it yourself.
3. **Optional command-line flags:**
   - `--hud`: Launches the Win32 Live HUD (default when no flag is passed).
   - `--cli`: Runs the full diagnostic scan in the console, prints the report, and saves `health_report.txt`.
   - `--menu`: Runs the CLI scan followed by an interactive prompt to flush DNS or restart the Print Spooler.
   - `--silent` / `--refresh`: Runs headless and saves `health_report.txt` with exit code `0` (success) or `1` (failure).

No additional installations or runtimes are required on Windows 10/11 (x64).

## 🛠️ Built with

- **C++** - Core language (multi-threaded with `std::thread` & `std::atomic`)
- **Win32 API** - GUI, DWM, UxTheme, RichEdit, Registry, Service Control Manager, ShellAPI
- **Networking & Diagnostics** - Winsock2, IP Helper (`iphlpapi`), ICMP (`icmpapi`), Windows Update Agent COM (`wuapi`), Security Center (`wscapi`), SetupAPI, CfgMgr32, Windows Event Log (`wevtapi`)
- **Visual Studio** - Build environment (Windows x64)

## ⚠️ Limitations

- "All checks passed" covers the HUD only, not drivers, updates or event logs.
- Firewalls and some routers block ping.
- Windows Update results may not include the newest AMD or NVIDIA drivers.
- Reports contain personal details such as user name and IP addresses, so check them before sharing.

## 🤝 How it was built

A learning project built with AI assistance, designed, directed, and tested by me across multiple real PCs.

## ✒️ Author

- **Tornike Ebralidze** - *Developer and documentation* - [Profile](https://github.com/Tornike-Ebralidze)
