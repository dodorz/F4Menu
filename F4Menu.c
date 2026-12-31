/*
 * F4Menu - Windows File Launcher and Configuration Tool
 * 
 * A native Win32 application written in pure C that provides:
 * 1. Configuration Mode: GUI to manage program associations
 * 2. Launch Mode: Context menu to open files with configured programs
 * 
 * Compatible with Windows XP to Windows 11 (32-bit and 64-bit)
 * No frameworks - pure Win32 API only
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0501  // Windows XP compatibility
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winver.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <wchar.h>
#include <wctype.h>

// CRT-parsed command line (wide), see wWinMain
extern int __argc;
extern wchar_t** __wargv;

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "delayimp.lib")

// The launch path only needs user32/gdi32.  The common controls (ListView),
// the common dialogs, the version API and shell32 (ShellExecuteExW, drag&drop,
// SHGetFolderPathW) are used by the configuration mode and by the act of
// starting a program, i.e. after the menu has been dismissed.  F4Menu.vcxproj
// delay-loads those DLLs (/DELAYLOAD), which keeps shcore, combase,
// Windows.Storage and friends out of the process that runs on every
// right-click.  (The linker ignores the same directive from a #pragma when the
// import library has not been read yet, hence the project setting.)

// Constants
#include "version.h"

#define MAX_PROGRAMS 100
#define MAX_PATH_LEN 1024
#define MAX_COMMAND_LEN 2048   // the Path value: program plus its arguments
#define MAX_PARAM_LEN 512      // the argument part of a divided command line
#define MAX_TYPE_LEN 1024
#define MAX_NAME_LEN 256
#define MAX_EXTRA_LEN 1024     // keys of a program section this version does not know
#define MAX_COMMENT_LEN 1024   // comment lines kept inside a program section
#define LISTVIEW_COLUMNS 7     // icon, name, command, start, mode, window, types

// Launch mode of a program
#define MODE_SEPARATE 0
#define MODE_MERGE 1
#define MODE_INHERIT (-1)    // take the [General] default

// Window state requested on launch
#define WINDOW_NORMAL 0
#define WINDOW_MAX 1
#define WINDOW_MIN 2
#define WINDOW_INHERIT (-1)  // take the [General] default

#define IDC_LISTVIEW 1001
#define IDC_BTN_ADD 1002
#define IDC_BTN_EDIT 1003
#define IDC_BTN_DELETE 1004
#define IDC_BTN_SAVE 1005
#define IDC_BTN_ABOUT 1006
#define IDC_BTN_EXIT 1007
#define IDC_BTN_UP 1008
#define IDC_BTN_DOWN 1009
#define IDC_BTN_EDITINI 1010

#define IDD_EDIT_NAME 2001
#define IDD_EDIT_PATH 2002
#define IDD_EDIT_START 2004
#define IDD_EDIT_ICON_FILE 2005
#define IDD_EDIT_TYPE 2006
#define IDD_COMBO_MODE 2007
#define IDD_COMBO_WINDOW 2008
#define IDD_BTN_BROWSE_PATH 2009
#define IDD_BTN_BROWSE_ICON_FILE 2010
#define IDD_BTN_OK 2011
#define IDD_BTN_CANCEL 2012
#define IDD_ICON_LIST 2013
#define IDD_ICON_INDEX 2014

// Fill the ListView icons after the main window has been painted
#define WM_APP_FILLICONS (WM_APP + 1)
// One extracted icon from the icon worker: lParam = IconReady*
#define WM_APP_ICON_READY (WM_APP + 2)

// Program configuration structure.
// A program is one section of the config file: the section header is its display
// name and the position of the section in the file is its position in the list.
// 'extra' and 'comments' carry over the parts of a section this version does not
// interpret, so hand-written notes and keys survive a rewrite.
typedef struct {
    WCHAR name[MAX_NAME_LEN];
    WCHAR path[MAX_COMMAND_LEN];           // raw command line: program plus arguments
    WCHAR resolvedProgram[MAX_PATH_LEN];   // program after %ENV%, $(...) and the PATH lookup
    WCHAR resolvedArgs[MAX_PARAM_LEN];     // arguments after %ENV% and $(...)
    WCHAR start[MAX_PATH_LEN];
    WCHAR icon[MAX_PATH_LEN];          // raw value as written in the INI
    WCHAR resolvedIcon[MAX_PATH_LEN];  // icon string after %ENV% and $(...) expansion
    WCHAR type[MAX_TYPE_LEN];
    int mode;                 // MODE_SEPARATE, MODE_MERGE or MODE_INHERIT
    int window;               // WINDOW_NORMAL/MAX/MIN or WINDOW_INHERIT
    BOOL resolved;            // resolvedProgram / resolvedArgs / resolvedIcon are current
    WCHAR extra[MAX_EXTRA_LEN];
    WCHAR comments[MAX_COMMENT_LEN];
} ProgramConfig;

// DPI scaling
int g_dpi = 96;
#define DPI_SCALE(val) MulDiv(val, g_dpi, 96)

// Global variables
HINSTANCE g_hInst;
WCHAR g_iniPath[MAX_PATH];
ProgramConfig g_programs[MAX_PROGRAMS];
int g_programCount = 0;

// [General] defaults, applied to every program that does not set its own
int g_defaultMode = MODE_SEPARATE;
int g_defaultWindow = WINDOW_NORMAL;

// [General] TextEditor: what the "编辑配置" button opens the INI with.  Either
// the section name of one of the configured programs or a command line of its
// own (path, arguments, %ENV%, $(...)).  Empty: the shell's .ini handler.
WCHAR g_textEditor[MAX_COMMAND_LEN];
HWND g_hListView = NULL;
HIMAGELIST g_hImageList = NULL;
HFONT g_hFont = NULL;

// Image list index displayed by each ListView row (-1 = no image)
int g_rowImage[MAX_PROGRAMS];

// Pre-fill data for add dialog
WCHAR g_prefillPath[MAX_PATH_LEN] = {0};
WCHAR g_prefillName[MAX_NAME_LEN] = {0};
WCHAR g_prefillStart[MAX_PATH_LEN] = {0};
WCHAR g_prefillType[MAX_TYPE_LEN] = {0};
int g_editIndex = -1;
int g_selectedIconIndex = 0;

// ListView drag-and-drop reordering state
BOOL g_dragging = FALSE;
int g_dragIndex = -1;
int g_dragTarget = -1;
HIMAGELIST g_dragImageList = NULL;

// Settings
typedef struct {
    int winPosX;
    int winPosY;
    int winWidth;
    int winHeight;
    int columnWidths[LISTVIEW_COLUMNS];
} Settings;

Settings g_settings = {0};

// Custom INI path from command line
WCHAR g_customIniPath[MAX_PATH] = {0};

// Runtime data file path (.dat)
WCHAR g_datPath[MAX_PATH] = {0};

// ---------------------------------------------------------------------------
// Opt-in timing log for startup measurements
//
// F4MENU_TIMING=1 appends one block per run to
// %USERPROFILE%\Sync\Temp\F4Menu-timing.log (override the target with
// F4MENU_TIMING_FILE).  The block starts with the command line and then lists
// each phase as "<elapsed> <delta> <label> ms", plus counters for the parts
// that repeat (file probes, PATH searches, $(...) commands, icon work).  With
// the switch off a run pays one GetEnvironmentVariableW call for the feature.
// ---------------------------------------------------------------------------
static BOOL g_timingOn = FALSE;
static BOOL g_timingRequested = FALSE;
// Set while the config-mode icon worker is being stopped: the $(...) command
// wait loop aborts on it, so closing the window does not wait for a command
static volatile LONG g_iconFillCancel = 0;
static LARGE_INTEGER g_timingFreq;
static LARGE_INTEGER g_timingStart;
static double g_timingLastMs = 0.0;
static HANDLE g_timingFile = INVALID_HANDLE_VALUE;
static WCHAR g_timingLogPath[MAX_PATH];
// The config-mode icon worker logs too, so lines are serialised
static CRITICAL_SECTION g_timingLock;
static BOOL g_timingLockReady = FALSE;

typedef struct {
    int resolveCalls;        // ResolveProgramPaths runs
    int statCalls;           // GetFileAttributesW probes behind PathExists
    double statMs;
    int searchCalls;         // SearchForCommand runs
    double searchMs;
    int substRuns;           // $(...) commands actually executed
    int substHits;           // answers reused within one load
    double substMs;
    int iconLoads;           // LoadIconFromPath calls
    double iconLoadMs;
    int iconHits;            // served from F4Menu.icons.cache
    int iconExtracts;        // ExtractIconExW calls
    double iconExtractMs;
    double iconDecodeMs;     // CreateDIBSection + CreateIconIndirect
    int iconBitmaps;         // GetCachedIconBitmap calls
    double iconBitmapMs;
    int iconCacheEntries;
    int iconStatFailed;      // icon sources GetFileAttributesExW rejected
    int iconEncodeFailed;    // GetIconInfo/GetDIBits could not capture the icon
    int iconPuts;            // entries added to the persistent cache
    int menuCacheHits;       // rendered menu bitmaps served from disk
    int menuCacheMisses;
    int menuCacheEntries;
    DWORD menuCacheBytes;
    double menuBitmapDecodeMs;
    int pathCacheHits;       // resolved command lines served from disk
    int pathCacheMisses;
    int pathCacheEntries;
    int substPersistHits;    // $(...) answers served from disk
    DWORD iconCacheBytes;
} TimingCounters;

static TimingCounters g_timing;

static double TimingNowMs(void) {
    LARGE_INTEGER now;

    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - g_timingStart.QuadPart) * 1000.0
         / (double)g_timingFreq.QuadPart;
}

// TRUE when the current mark opened a measurement; the matching TimingSpan()
// adds the elapsed time to a counter (and returns it).
static double TimingBegin(void) {
    return g_timingOn ? TimingNowMs() : 0.0;
}

static double TimingSpan(double t0, double* accMs) {
    double ms;

    if (!g_timingOn) return 0.0;
    ms = TimingNowMs() - t0;
    if (accMs) *accMs += ms;
    return ms;
}

static void TimingWriteRaw(const char* text, int len) {
    DWORD written = 0;

    if (g_timingFile == INVALID_HANDLE_VALUE || len <= 0) return;
    WriteFile(g_timingFile, text, (DWORD)len, &written, NULL);
}

static void TimingLine(const char* body) {
    char line[600];
    double now;
    double delta;

    if (g_timingLockReady) EnterCriticalSection(&g_timingLock);
    now = TimingNowMs();
    delta = now - g_timingLastMs;
    g_timingLastMs = now;
    _snprintf_s(line, sizeof line, _TRUNCATE, "%8.3f %8.3f  %s\n", now, delta, body);
    TimingWriteRaw(line, (int)strlen(line));
    if (g_timingLockReady) LeaveCriticalSection(&g_timingLock);
}

// One phase mark: TimingMark("icons: loaded=%d", n)
static void TimingMark(const char* fmt, ...) {
    char body[400];
    va_list ap;

    if (!g_timingOn) return;
    va_start(ap, fmt);
    _vsnprintf_s(body, sizeof body, _TRUNCATE, fmt, ap);
    va_end(ap);
    TimingLine(body);
}

// A mark whose interesting part is a wide string (path, command line)
static void TimingMarkW(const char* label, const WCHAR* value) {
    char body[400];
    char utf8[4000];
    WCHAR tail[1000];
    int n;

    if (!g_timingOn) return;
    wcsncpy_s(tail, 1000, value ? value : L"", _TRUNCATE);
    n = WideCharToMultiByte(CP_UTF8, 0, tail, -1, utf8, sizeof utf8, NULL, NULL);
    if (n <= 0) utf8[0] = '\0';
    _snprintf_s(body, sizeof body, _TRUNCATE, "%s: %s", label, utf8);
    TimingLine(body);
}

// Called by LoadIconFromPath once per icon: keeps the totals and logs only the
// slow ones, so a menu with fifty icons does not bury the interesting lines.
static void TimingIconDone(const WCHAR* key, double t0) {
    double ms;

    if (!g_timingOn) return;
    ms = TimingNowMs() - t0;
    g_timing.iconLoads++;
    g_timing.iconLoadMs += ms;
    if (ms >= 8.0) {
        TimingMark("icon: slow load ms=%.3f", ms);
        TimingMarkW("icon: source", key);
    }
}

// Open (and create when needed) one candidate path, appending to it.
static BOOL TimingOpenAt(const WCHAR* path) {
    g_timingFile = CreateFileW(path, FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    return g_timingFile != INVALID_HANDLE_VALUE;
}

void TimingInit(void) {
    WCHAR envPath[MAX_PATH];
    WCHAR path[MAX_PATH];
    WCHAR dir[MAX_PATH] = {0};
    char header[240];
    SYSTEMTIME st;
    DWORD len;
    DWORD lastErr = 0;
    double preWinMainMs = 0.0;

    len = GetEnvironmentVariableW(L"F4MENU_TIMING", envPath, MAX_PATH);
    if (len == 0 || envPath[0] == L'0') return;

    g_timingRequested = TRUE;
    g_timingOn = TRUE;
    if (!g_timingLockReady) {
        InitializeCriticalSection(&g_timingLock);
        g_timingLockReady = TRUE;
    }
    g_timingLogPath[0] = L'\0';
    QueryPerformanceFrequency(&g_timingFreq);
    QueryPerformanceCounter(&g_timingStart);

    // Time the OS and the CRT needed before wWinMain: exe and DLL loading still
    // happens before the first mark, and it is part of what the user waits for.
    {
        FILETIME created, exitTime, kernelTime, userTime, nowFt;
        ULARGE_INTEGER c, t;

        if (GetProcessTimes(GetCurrentProcess(), &created, &exitTime, &kernelTime, &userTime)) {
            GetSystemTimeAsFileTime(&nowFt);
            c.LowPart = created.dwLowDateTime;
            c.HighPart = created.dwHighDateTime;
            t.LowPart = nowFt.dwLowDateTime;
            t.HighPart = nowFt.dwHighDateTime;
            if (t.QuadPart > c.QuadPart) {
                preWinMainMs = (double)(t.QuadPart - c.QuadPart) / 10000.0;
            }
        }
    }

    // The override comes first, then the folder the user collects the logs in,
    // then %LOCALAPPDATA% (where the icon cache already lives) and finally the
    // program directory, so a read-only or busy sync folder cannot silently
    // swallow the measurements.
    path[0] = L'\0';
    if (GetEnvironmentVariableW(L"F4MENU_TIMING_FILE", path, MAX_PATH) > 0 &&
        path[0] && TimingOpenAt(path)) {
        goto opened;
    }
    lastErr = GetLastError();

    if (GetEnvironmentVariableW(L"USERPROFILE", dir, MAX_PATH) > 0) {
        wcscpy_s(path, MAX_PATH, dir);
        if (wcslen(path) + wcslen(L"\\Sync\\Temp\\F4Menu-timing.log") < MAX_PATH) {
            wcscat_s(path, MAX_PATH, L"\\Sync");
            CreateDirectoryW(path, NULL);
            wcscat_s(path, MAX_PATH, L"\\Temp");
            CreateDirectoryW(path, NULL);
            wcscat_s(path, MAX_PATH, L"\\F4Menu-timing.log");
            if (TimingOpenAt(path)) goto opened;
            lastErr = GetLastError();
        }
    }

    if (GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH) > 0) {
        wcscpy_s(path, MAX_PATH, dir);
        if (wcslen(path) + wcslen(L"\\F4Menu\\F4Menu-timing.log") < MAX_PATH) {
            wcscat_s(path, MAX_PATH, L"\\F4Menu");
            CreateDirectoryW(path, NULL);
            wcscat_s(path, MAX_PATH, L"\\F4Menu-timing.log");
            if (TimingOpenAt(path)) goto opened;
            lastErr = GetLastError();
        }
    }

    GetModuleFileNameW(NULL, path, MAX_PATH);
    {
        WCHAR* slash = wcsrchr(path, L'\\');
        if (slash) *(slash + 1) = L'\0';
        else path[0] = L'\0';
    }
    if (wcslen(path) + wcslen(L"F4Menu-timing.log") < MAX_PATH) {
        wcscat_s(path, MAX_PATH, L"F4Menu-timing.log");
        if (TimingOpenAt(path)) goto opened;
        lastErr = GetLastError();
    }
    path[0] = L'\0';

    // F4MENU_TIMING is a developer switch: a failure has to be visible instead
    // of looking like "the run produced no log".
    {
        WCHAR msg[MAX_PATH * 3];

        swprintf(msg, MAX_PATH * 3,
            L"F4MENU_TIMING is set, but no timing log could be created.\n"
            L"Last error: %lu\n\n"
            L"Tried:\n"
            L"  F4MENU_TIMING_FILE\n"
            L"  %%USERPROFILE%%\\Sync\\Temp\\F4Menu-timing.log\n"
            L"  %%LOCALAPPDATA%%\\F4Menu\\F4Menu-timing.log\n"
            L"  F4Menu-timing.log next to F4Menu.exe",
            (unsigned long)lastErr);
        MessageBoxW(NULL, msg, L"F4Menu timing log", MB_OK | MB_ICONWARNING);
    }
    g_timingOn = FALSE;
    return;

opened:
    wcscpy_s(g_timingLogPath, MAX_PATH, path);

    GetLocalTime(&st);
    _snprintf_s(header, sizeof header, _TRUNCATE,
        "=== %04u-%02u-%02u %02u:%02u:%02u.%03u  pid=%lu  v%d.%d.%d  preWinMain=%.3fms ===\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        st.wMilliseconds, GetCurrentProcessId(),
        F4MENU_VER_MAJOR, F4MENU_VER_MINOR, F4MENU_VER_PATCH, preWinMainMs);
    TimingWriteRaw(header, (int)strlen(header));

    TimingMarkW("cmd", GetCommandLineW());
    TimingMarkW("timing log", g_timingLogPath);
}

void TimingClose(void) {
    char body[500];

    if (!g_timingOn) return;

    _snprintf_s(body, sizeof body, _TRUNCATE,
        "summary resolve=%d stat=%d/%.3fms search=%d/%.3fms "
        "subst=%d/%.3fms hits=%d icons=%d/%.3fms hits=%d extract=%d/%.3fms "
        "decode=%.3fms bitmap=%d/%.3fms cache=%d/%luB puts=%d encfail=%d statfail=%d "
        "menu=%d/%luB mhit=%d mmiss=%d mdecode=%.3fms path=%d phit=%d pmiss=%d subhit=%d",
        g_timing.resolveCalls, g_timing.statCalls, g_timing.statMs,
        g_timing.searchCalls, g_timing.searchMs,
        g_timing.substRuns, g_timing.substMs, g_timing.substHits,
        g_timing.iconLoads, g_timing.iconLoadMs, g_timing.iconHits,
        g_timing.iconExtracts, g_timing.iconExtractMs, g_timing.iconDecodeMs,
        g_timing.iconBitmaps, g_timing.iconBitmapMs,
        g_timing.iconCacheEntries, (unsigned long)g_timing.iconCacheBytes,
        g_timing.iconPuts, g_timing.iconEncodeFailed, g_timing.iconStatFailed,
        g_timing.menuCacheEntries, (unsigned long)g_timing.menuCacheBytes,
        g_timing.menuCacheHits, g_timing.menuCacheMisses, g_timing.menuBitmapDecodeMs,
        g_timing.pathCacheEntries, g_timing.pathCacheHits, g_timing.pathCacheMisses,
        g_timing.substPersistHits);
    TimingLine(body);
    TimingLine("=== end ===");
    TimingWriteRaw("\n", 1);
    CloseHandle(g_timingFile);
    g_timingFile = INVALID_HANDLE_VALUE;
    g_timingOn = FALSE;
}

// Function declarations
void GetIniFilePath(WCHAR* path, DWORD size);
void LoadSettings();
void SaveSettings();
void LoadPrograms();
void SavePrograms();
void InitListView(HWND hwnd);
void PopulateListView();
void UpdateListViewRow(int row);
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK EditBoxSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData);
LRESULT CALLBACK EditDialogSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData);
void ShowEditDialog(HWND parent, int index);
void DeleteSelectedPrograms(HWND hwnd);
void ShowAboutDialog(HWND parent);
void LaunchMode(int argc, WCHAR** argv);
BOOL MatchExtension(const WCHAR* fileExt, const WCHAR* typeList);
void ExecuteProgram(ProgramConfig* prog, WCHAR** files, int fileCount);
BOOL ParamUsesPlaceholders(const WCHAR* param);
HICON LoadIconFromPath(const WCHAR* iconPath);
void ExpandEnvStrings(const WCHAR* src, WCHAR* dst, DWORD dstSize);
BOOL ResolvePathString(const WCHAR* src, WCHAR* dst, DWORD dstSize);
void ResolveProgramPaths(ProgramConfig* prog);
const WCHAR* ProgramPath(ProgramConfig* prog);
const WCHAR* ProgramArgs(ProgramConfig* prog);
const WCHAR* ProgramIcon(ProgramConfig* prog);
static BOOL PathExists(const WCHAR* path);
static BOOL SubstCacheGet(const WCHAR* command, WCHAR* out, DWORD outChars);
static void SubstCachePut(const WCHAR* command, const WCHAR* output);
static void SubstCacheSave(void);
static BOOL PathCacheGet(const WCHAR* envPath, const WCHAR* envIcon, ProgramConfig* prog);
static void PathCachePut(const WCHAR* envPath, const WCHAR* envIcon, const ProgramConfig* prog);
static void OpenConfigFileInEditor(HWND hwnd);
static BOOL IniFileChanged(void);
static void IniStampNow(void);
static void PathCacheSave(void);
BOOL GetExeProductName(const WCHAR* exePath, WCHAR* name, DWORD nameSize);
void AddProgramFromFilePath(HWND hwnd, const WCHAR* exePath);

// Get INI file path
void GetIniFilePath(WCHAR* path, DWORD size) {
    if (wcslen(g_customIniPath) > 0) {
        wcscpy_s(path, size, g_customIniPath);
        return;
    }
    GetModuleFileNameW(NULL, path, size);
    WCHAR* lastSlash = wcsrchr(path, L'\\');
    if (lastSlash) {
        *(lastSlash + 1) = L'\0';
    }
    wcscat_s(path, size, L"F4Menu.ini");
}

// Last path separator in a user supplied path.  Windows file APIs accept '/' as
// well as '\', and an extension swap must not stop at a dot inside a directory.
static WCHAR* LastPathSep(WCHAR* path) {
    WCHAR* back = wcsrchr(path, L'\\');
    WCHAR* fwd = wcsrchr(path, L'/');
    if (!back) return fwd;
    if (fwd && fwd > back) return fwd;
    return back;
}

// Build %LOCALAPPDATA%\F4Menu\<fileName>, creating the directory on demand.
// Returns FALSE when the directory cannot be used - callers then keep the old
// behaviour (files next to the exe) instead of pointing at an unwritable path.
static BOOL GetAppDataDir(WCHAR* path, DWORD size, const WCHAR* fileName) {
    static BOOL resolved = FALSE;
    static BOOL usable = FALSE;
    static WCHAR dir[MAX_PATH];
    double t0;

    // The shell-folder lookup and the directory check are done once per
    // process: the launch path asks for two cache files and every extra
    // CreateDirectory/GetFileAttributes pair cost ~0.6 ms on a writer
    // filesystem.  %LOCALAPPDATA% is the same folder SHGetFolderPathW
    // returns, and reading it costs microseconds; XP has no LOCALAPPDATA, so
    // the API stays as the fallback.
    if (!resolved) {
        WCHAR base[MAX_PATH];
        DWORD len;
        DWORD attr;
        size_t need;

        resolved = TRUE;
        t0 = TimingBegin();

        base[0] = L'\0';
        len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) {
            if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, base))) {
                len = ExpandEnvironmentStringsW(L"%LOCALAPPDATA%", base, MAX_PATH);
                if (len == 0 || len > MAX_PATH) base[0] = L'\0';
            }
        }
        if (base[0]) {
            need = wcslen(base) + wcslen(L"\\F4Menu") + 1;
            if (need <= MAX_PATH) {
                wcscpy_s(dir, MAX_PATH, base);
                wcscat_s(dir, MAX_PATH, L"\\F4Menu");
                if (CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) {
                    attr = GetFileAttributesW(dir);
                    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                        usable = TRUE;
                    }
                }
            }
        }
        if (g_timingOn) {
            TimingMark("appdata: resolved=%d ms=%.3f", (int)usable, TimingSpan(t0, NULL));
            TimingMarkW("appdata: dir", usable ? dir : L"");
        }
    }

    if (!usable) return FALSE;
    if (wcslen(dir) + 1 + wcslen(fileName) + 1 > (size_t)size) return FALSE;
    swprintf(path, size, L"%ls\\%ls", dir, fileName);
    return TRUE;
}

// Build the path of one side cache file.  Next to a custom INI (so a portable
// install keeps everything together), otherwise in %LOCALAPPDATA%\F4Menu.
static void GetCacheFilePath(WCHAR* path, DWORD size,
                             const WCHAR* fileName, const WCHAR* suffix) {
    WCHAR* dot;
    WCHAR* lastSlash;

    if (g_customIniPath[0]) {
        wcscpy_s(path, size, g_customIniPath);
        lastSlash = LastPathSep(path);
        dot = wcsrchr(path, L'.');
        // Only a dot in the file name itself is the extension
        if (dot && (!lastSlash || dot > lastSlash)) {
            wcscpy_s(dot, size - (size_t)(dot - path), suffix);
        } else {
            wcscat_s(path, size, suffix);
        }
        return;
    }

    if (GetAppDataDir(path, size, fileName)) return;

    GetModuleFileNameW(NULL, path, size);
    lastSlash = wcsrchr(path, L'\\');
    if (lastSlash) *(lastSlash + 1) = L'\0';
    wcscat_s(path, size, fileName);
}

// Get .dat file path.  Next to a custom INI; otherwise in %LOCALAPPDATA%\F4Menu
// so a read-only install location can still save settings.
void GetDatFilePath(WCHAR* path, DWORD size) {
    WCHAR* dot;
    WCHAR* lastSlash;

    if (wcslen(g_customIniPath) > 0) {
        wcscpy_s(path, size, g_customIniPath);
        lastSlash = LastPathSep(path);
        dot = wcsrchr(path, L'.');
        if (dot && (!lastSlash || dot > lastSlash)) wcscpy_s(dot, size - (dot - path), L".dat");
        else wcscat_s(path, size, L".dat");
        return;
    }

    if (GetAppDataDir(path, size, L"F4Menu.dat")) return;

    GetModuleFileNameW(NULL, path, size);
    lastSlash = wcsrchr(path, L'\\');
    if (lastSlash) {
        *(lastSlash + 1) = L'\0';
    }
    wcscat_s(path, size, L"F4Menu.dat");
}

// Paths of the side caches.  All work the same way: next to a custom INI
// (F4Menu.ini -> F4Menu.<suffix>), otherwise %LOCALAPPDATA%\F4Menu.
static void GetIconCachePath(WCHAR* path, DWORD size) {
    GetCacheFilePath(path, size, L"F4Menu.icons.cache", L".icons.cache");
}

static void GetMenuCachePath(WCHAR* path, DWORD size) {
    GetCacheFilePath(path, size, L"F4Menu.menu.cache", L".menu.cache");
}

static void GetPathCachePath(WCHAR* path, DWORD size) {
    GetCacheFilePath(path, size, L"F4Menu.paths.cache", L".paths.cache");
}

static void GetSubstCachePath(WCHAR* path, DWORD size) {
    GetCacheFilePath(path, size, L"F4Menu.subst.cache", L".subst.cache");
}

// Expand environment variables
void ExpandEnvStrings(const WCHAR* src, WCHAR* dst, DWORD dstSize) {
    ExpandEnvironmentStringsW(src, dst, dstSize);
}

// ---------------------------------------------------------------------------
// $(...) command substitution
//
// A path may contain "$(...)": the text between the parentheses is run through
// the command processor, and the string it writes to standard output replaces
// the whole expression.  Only the resolved value is cached (in
// ProgramConfig::resolvedProgram / resolvedArgs / resolvedIcon); the INI file,
// the main list and the edit dialog keep the unresolved text the user wrote.
// ---------------------------------------------------------------------------
#define RESOLVE_TIMEOUT_MS       15000   // a hanging command must not freeze the UI; real tools
                                         // like "scoopx binpath X" (a pwsh script) need ~11 s
#define RESOLVE_MAX_OUTPUT       8192    // bytes captured from standard output
#define RESOLVE_MAX_SUBSTITUTES  8       // expressions handled in one value

// Path and Icon normally hold the same command (the icon only adds ",0"), and
// both are resolved during one pass - running the command a second time right
// away is pure wait for anything that starts an interpreter.  The last answer
// is reused instead.  It is dropped when a fresh pass begins (loading the INI,
// pressing OK in the edit dialog) so a retry really does run the command again.
static WCHAR g_lastSubCommand[MAX_PATH_LEN];
static WCHAR g_lastSubOutput[MAX_PATH_LEN * 2];
static BOOL g_lastSubValid = FALSE;

static void ResetSubstitutionCache(void) {
    g_lastSubCommand[0] = L'\0';
    g_lastSubOutput[0] = L'\0';
    g_lastSubValid = FALSE;
}

static void AppendLimited(WCHAR* dst, DWORD dstSize, DWORD* pos, const WCHAR* src) {
    while (*src && *pos + 1 < dstSize) dst[(*pos)++] = *src++;
    dst[*pos] = L'\0';
}

// Reduce captured output to the value that is used as a path: the first
// non-empty line (a command may print extra lines after it), trimmed, without
// the quotes it may have echoed around the value.
//
// Progress output needs care: tools write "\r<status>" without a newline so the
// status overwrites itself on a console.  In a pipe those carriage returns stay
// in the text, so a line can read "\r[scoopx] Installing...\rC:\path\app.exe".
// Every line is therefore reduced to what a console would leave visible - the
// text after its last '\r' - before it is considered as the answer.
static void NormalizeCommandOutput(WCHAR* text) {
    const WCHAR* line = text;

    while (*line) {
        const WCHAR* lineEnd = line;
        const WCHAR* visible = line;
        const WCHAR* start;
        const WCHAR* end;
        size_t len;

        while (*lineEnd && *lineEnd != L'\n') lineEnd++;

        // The '\r' of a CRLF terminator is not part of the line
        while (lineEnd > line && lineEnd[-1] == L'\r') lineEnd--;

        // Text written in front of a '\r' was overwritten on the console
        for (start = line; start < lineEnd; start++) {
            if (*start == L'\r') visible = start + 1;
        }

        // Trim the indentation and the blank space padding the status lines use
        start = visible;
        while (start < lineEnd && (*start == L' ' || *start == L'\t')) start++;
        end = lineEnd;
        while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) end--;

        if (end > start) {
            len = (size_t)(end - start);

            // A command that echoes a quoted path means the path without quotes
            if (len >= 2 && ((start[0] == L'"' && start[len - 1] == L'"') ||
                             (start[0] == L'\'' && start[len - 1] == L'\''))) {
                start++;
                len -= 2;
            }

            // MoveMemory: the answer is shifted down over the text in front of it
            MoveMemory(text, start, len * sizeof(WCHAR));
            text[len] = L'\0';
            return;
        }

        if (!*lineEnd) break;
        line = lineEnd + 1;
        while (*line == L'\r' || *line == L'\n') line++;
    }

    text[0] = L'\0';
}

// Decode captured bytes as UTF-8 (what most tools emit), falling back to the
// ANSI code page (what cmd.exe itself writes).
static void DecodeCommandOutput(const BYTE* bytes, DWORD len, WCHAR* out, DWORD outChars) {
    UINT codePage = CP_UTF8;
    int wideLen;

    out[0] = L'\0';
    if (!bytes || len == 0) return;

    if (len >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        bytes += 3;
        len -= 3;
    }

    wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)bytes, (int)len, NULL, 0);
    if (wideLen <= 0) {
        codePage = CP_ACP;
        wideLen = MultiByteToWideChar(CP_ACP, 0, (const char*)bytes, (int)len, NULL, 0);
    }
    if (wideLen <= 0) return;

    if ((DWORD)wideLen >= outChars) wideLen = (int)outChars - 1;
    MultiByteToWideChar(codePage, 0, (const char*)bytes, (int)len, out, wideLen);
    out[wideLen] = L'\0';
}

// Run "command" through cmd.exe with a hidden window and capture its stdout.
static BOOL RunCommandCaptureOutput(const WCHAR* command, WCHAR* out, DWORD outChars, int* why) {
    WCHAR comspec[MAX_PATH] = L"cmd.exe";
    WCHAR cmdLine[MAX_PATH_LEN * 2];
    DWORD comspecLen;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hReadPipe = NULL;
    HANDLE hWritePipe = NULL;
    HANDLE hNul = INVALID_HANDLE_VALUE;
    HANDLE hErr;
    STARTUPINFOW si = {0};
    PROCESS_INFORMATION pi = {0};
    BYTE captured[RESOLVE_MAX_OUTPUT];
    DWORD capturedLen = 0;
    DWORD startTick;
    BOOL started;

    out[0] = L'\0';
    if (why) *why = 0;
    if (!command || !*command) return TRUE;

    comspecLen = GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH);
    if (comspecLen == 0 || comspecLen >= MAX_PATH) wcscpy_s(comspec, MAX_PATH, L"cmd.exe");

    if (wcslen(comspec) + wcslen(command) + 32 >= MAX_PATH_LEN * 2) {
        if (why) *why = 3;
        return FALSE;
    }
    swprintf(cmdLine, MAX_PATH_LEN * 2, L"\"%s\" /d /s /c \"%s\"", comspec, command);

    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
        if (why) *why = 3;
        return FALSE;
    }
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    hNul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    hErr = (hNul != INVALID_HANDLE_VALUE) ? hNul : hWritePipe;

    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWritePipe;
    si.hStdError = hErr;    // stderr must not end up in the substituted value
    si.hStdInput = (hNul != INVALID_HANDLE_VALUE) ? hNul : NULL;

    started = CreateProcessW(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                             NULL, NULL, &si, &pi);

    CloseHandle(hWritePipe);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    if (!started) {
        if (why) *why = 3;
        CloseHandle(hReadPipe);
        return FALSE;
    }
    CloseHandle(pi.hThread);

    // Peek-and-read instead of a blocking ReadFile so a command that never
    // terminates still returns control after RESOLVE_TIMEOUT_MS.
    startTick = GetTickCount();
    for (;;) {
        DWORD avail = 0;

        // Checked before the read as well: a command that keeps printing
        // progress must not be able to extend its own deadline forever
        if (GetTickCount() - startTick > RESOLVE_TIMEOUT_MS) {
            TerminateProcess(pi.hProcess, 1);
            if (why) *why = 1;
            break;
        }

        // The config window is closing or refreshing: stop waiting at once, and
        // report a failure so the partial output is not cached either
        if (g_iconFillCancel) {
            TerminateProcess(pi.hProcess, 1);
            if (why) *why = 2;
            break;
        }

        if (!PeekNamedPipe(hReadPipe, NULL, 0, NULL, &avail, NULL)) break;

        if (avail > 0) {
            DWORD got = 0;
            if (capturedLen < RESOLVE_MAX_OUTPUT) {
                DWORD want = avail;
                if (want > RESOLVE_MAX_OUTPUT - capturedLen) want = RESOLVE_MAX_OUTPUT - capturedLen;
                if (!ReadFile(hReadPipe, captured + capturedLen, want, &got, NULL) || got == 0) break;
                capturedLen += got;
            } else {
                // Drain the rest so the child is not blocked on a full pipe;
                // the value is already as long as one substitution can carry.
                BYTE discard[1024];
                DWORD want = avail > sizeof(discard) ? (DWORD)sizeof(discard) : avail;
                if (!ReadFile(hReadPipe, discard, want, &got, NULL) || got == 0) break;
            }
            continue;
        }

        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            // Take whatever arrived between the last peek and the exit
            if (!PeekNamedPipe(hReadPipe, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
            continue;
        }

        Sleep(1);
    }

    WaitForSingleObject(pi.hProcess, 200);
    CloseHandle(pi.hProcess);
    CloseHandle(hReadPipe);

    if (why && *why) {
        // The partial output of a killed command is not an answer: reporting it
        // as one would turn e.g. a progress line into the resolved value
        out[0] = L'\0';
        return FALSE;
    }

    if (capturedLen > 0) DecodeCommandOutput(captured, capturedLen, out, outChars);
    NormalizeCommandOutput(out);
    return TRUE;
}

// Run one $(...) command, or hand back the answer it just produced for the
// same command text.  FALSE when the command produced no usable answer (it was
// killed at the timeout or could not be started): nothing is cached then, so
// the next run tries again instead of serving the failure for the whole TTL.
static BOOL CaptureSubstitution(const WCHAR* command, WCHAR* out, DWORD outChars) {
    double t0 = TimingBegin();
    int why = 0;

    out[0] = L'\0';

    if (g_lastSubValid && wcscmp(command, g_lastSubCommand) == 0) {
        wcsncpy_s(out, outChars, g_lastSubOutput, _TRUNCATE);
        if (g_timingOn) g_timing.substHits++;
        return TRUE;
    }

    // A persisted answer from a previous run avoids starting cmd.exe at all.
    if (SubstCacheGet(command, out, outChars)) {
        wcscpy_s(g_lastSubCommand, MAX_PATH_LEN, command);
        wcsncpy_s(g_lastSubOutput, MAX_PATH_LEN * 2, out, _TRUNCATE);
        g_lastSubValid = TRUE;
        if (g_timingOn) {
            TimingMarkW("subst: cache hit", command);
            TimingSpan(t0, NULL);
        }
        return TRUE;
    }

    if (!RunCommandCaptureOutput(command, out, outChars, &why)) {
        out[0] = L'\0';
        if (g_timingOn) {
            TimingMark("subst: command %s, left unresolved",
                       why == 2 ? "cancelled" : (why == 3 ? "could not be started" : "timed out"));
            TimingMarkW("subst: command", command);
            TimingSpan(t0, NULL);
        }
        return FALSE;
    }

    wcscpy_s(g_lastSubCommand, MAX_PATH_LEN, command);
    wcsncpy_s(g_lastSubOutput, MAX_PATH_LEN * 2, out, _TRUNCATE);
    g_lastSubValid = TRUE;
    SubstCachePut(command, out);

    if (g_timingOn) {
        double ms = TimingSpan(t0, &g_timing.substMs);

        g_timing.substRuns++;
        if (ms >= 10.0) {
            TimingMark("subst: command returned after %.3f ms", ms);
            TimingMarkW("subst: command", command);
        }
    }
    return TRUE;
}

// Expand %ENV% variables and $(...) expressions.  An expression without a
// closing parenthesis is left as literal text, and a value without "$(" is
// merely environment-expanded, which is what every field used to do.
//
// Returns FALSE when at least one $(...) could not be evaluated (its command
// timed out or could not be started); that expression is left as literal text
// and the caller must not cache the result.
BOOL ResolvePathString(const WCHAR* src, WCHAR* dst, DWORD dstSize) {
    DWORD pos = 0;
    int substitutions = 0;
    BOOL ok = TRUE;
    const WCHAR* p;

    if (!dst || dstSize == 0) return FALSE;
    dst[0] = L'\0';
    if (!src) return TRUE;

    p = src;
    while (*p) {
        if (*p == L'$' && p[1] == L'(' && substitutions < RESOLVE_MAX_SUBSTITUTES) {
            const WCHAR* q = p + 2;
            int depth = 1;

            while (*q) {
                if (*q == L'(') {
                    depth++;
                } else if (*q == L')') {
                    depth--;
                    if (depth == 0) break;
                }
                q++;
            }

            DWORD cmdLen = (DWORD)(q - (p + 2));
            if (depth == 0 && cmdLen < MAX_PATH_LEN) {
                WCHAR command[MAX_PATH_LEN];
                WCHAR output[MAX_PATH_LEN * 2] = {0};

                CopyMemory(command, p + 2, cmdLen * sizeof(WCHAR));
                command[cmdLen] = L'\0';
                if (CaptureSubstitution(command, output, MAX_PATH_LEN * 2)) {
                    AppendLimited(dst, dstSize, &pos, output);
                } else {
                    // No answer: keep the expression as written, so the value
                    // names no file instead of silently naming none at all
                    AppendLimited(dst, dstSize, &pos, L"$(");
                    AppendLimited(dst, dstSize, &pos, command);
                    AppendLimited(dst, dstSize, &pos, L")");
                    ok = FALSE;
                }
                substitutions++;
                p = q + 1;
                continue;
            }
        }

        WCHAR ch[2] = { *p, L'\0' };
        AppendLimited(dst, dstSize, &pos, ch);
        p++;
    }

    // %ENV% still applies to the result (and to plain values without any "$(")
    WCHAR expanded[MAX_PATH_LEN * 4];
    DWORD expandedLen = ExpandEnvironmentStringsW(dst, expanded, MAX_PATH_LEN * 4);
    if (expandedLen > 0 && expandedLen <= MAX_PATH_LEN * 4) {
        pos = 0;
        dst[0] = L'\0';
        AppendLimited(dst, dstSize, &pos, expanded);
    }
    return ok;
}

// TRUE when every "$(" in the value has a matching ")".  The edit dialog uses
// this to hold back the icon preview while the expression is still being typed,
// which keeps it from starting a command on every keystroke.
static BOOL SubstitutionsBalanced(const WCHAR* s) {
    while (s && *s) {
        if (*s == L'$' && s[1] == L'(') {
            int depth = 1;
            const WCHAR* q = s + 2;

            while (*q && depth > 0) {
                if (*q == L'(') depth++;
                else if (*q == L')') depth--;
                q++;
            }
            if (depth > 0) return FALSE;
            s = q;
            continue;
        }
        s++;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Bare command names
//
// A Path value is normally a complete path, but a bare command name such as
// "notepad" or "scoopx" is accepted as well: it is looked up the way the shell
// does - the current directory, the directory F4Menu runs from, then every PATH
// entry and finally the system directories - trying the extensions of PATHEXT
// (or the built-in list when there is none).  "scoopx" therefore resolves to the
// scoopx.bat shim next to it, and "notepad" to notepad.exe.
//
// The lookup only runs while the value is not an existing file, and its answer
// replaces the value for everything downstream: the existence test behind the
// greyed-out menu items, the icon source and the launch itself.
// ---------------------------------------------------------------------------
#define SEARCH_MAX_WAIT_MS   200    // a dead network drive on PATH must not stall the menu
#define SEARCH_MAX_DIRS      256    // directories examined at most
#define SEARCH_MAX_EXTS      16     // PATHEXT entries examined at most
#define SEARCH_EXT_LEN       16     // characters per extension

// The list cmd.exe falls back to when PATHEXT is missing.  A 32/64-bit pair in
// one directory resolves to the architecture of the running process, so the x86
// variant comes last - and a 32-bit build never tries it.
static const WCHAR* g_defaultExts[] = {
    L".com", L".exe", L".bat", L".cmd",
#ifdef _M_IX86
    NULL
#else
    L".x86"
#endif
};
#define DEFAULT_EXT_COUNT (sizeof(g_defaultExts) / sizeof(g_defaultExts[0]))

// TRUE for a value the shell would have searched for rather than a path to open
static BOOL HasPathSeparator(const WCHAR* value) {
    return wcschr(value, L'\\') != NULL || wcschr(value, L'/') != NULL ||
           wcschr(value, L':') != NULL;
}

// TRUE when the name already ends in one of the extensions the search adds; such
// a name is probed as written instead of with every extension appended
static BOOL HasCommandExtension(const WCHAR* name,
                                WCHAR exts[][SEARCH_EXT_LEN], int extCount) {
    const WCHAR* dot = wcsrchr(name, L'.');

    if (!dot || dot == name) return FALSE;

    for (int i = 0; i < extCount; i++) {
        if (_wcsicmp(exts[i], dot) == 0) return TRUE;
    }

    return FALSE;
}

// Copy of an environment variable, sized from what the variable says it holds.
// A PATH longer than any fixed buffer therefore still works, and the caller
// frees the result with HeapFree.
static WCHAR* DupEnvironmentW(const WCHAR* name) {
    DWORD size = 512;

    for (;;) {
        WCHAR* buffer = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)size * sizeof(WCHAR));
        DWORD len;

        if (!buffer) return NULL;

        len = GetEnvironmentVariableW(name, buffer, size);
        if (len == 0) {
            HeapFree(GetProcessHeap(), 0, buffer);
            return NULL;
        }
        if (len < size) return buffer;

        // The buffer was too small: 'len' is the size that is needed
        HeapFree(GetProcessHeap(), 0, buffer);
        size = len + 1;
    }
}

// Append one directory to the probe list, dropping the quotes, the padding and
// the trailing separator a PATH entry or a hand written value may carry.  A
// drive root ("C:\") keeps its separator.
static void AddSearchDir(WCHAR* list, int* count, const WCHAR* dir) {
    WCHAR* slot;
    size_t len;

    if (!dir || *count >= SEARCH_MAX_DIRS) return;

    while (*dir == L' ' || *dir == L'\t') dir++;
    len = wcslen(dir);
    while (len > 0 && (dir[len - 1] == L' ' || dir[len - 1] == L'\t')) len--;
    if (len >= 2 && dir[0] == L'"' && dir[len - 1] == L'"') {
        dir++;
        len -= 2;
    }
    if (len == 0) return;
    if (len >= MAX_PATH_LEN) len = MAX_PATH_LEN - 1;

    slot = list + (size_t)(*count) * MAX_PATH_LEN;
    CopyMemory(slot, dir, len * sizeof(WCHAR));
    slot[len] = L'\0';

    while (len > 3 && (slot[len - 1] == L'\\' || slot[len - 1] == L'/')) {
        slot[--len] = L'\0';
    }

    (*count)++;
}

// Pick the extensions to append from PATHEXT, falling back to the built-in list
static void BuildSearchExtensions(WCHAR exts[][SEARCH_EXT_LEN], int* extCount) {
    WCHAR* pathext = DupEnvironmentW(L"PATHEXT");

    *extCount = 0;

    if (pathext) {
        WCHAR* p = pathext;

        while (*p && *extCount < SEARCH_MAX_EXTS) {
            WCHAR* sep = wcschr(p, L';');

            if (sep) *sep = L'\0';
            if (*p == L'.' && wcslen(p) < SEARCH_EXT_LEN) {
                wcscpy_s(exts[*extCount], SEARCH_EXT_LEN, p);
                (*extCount)++;
            }
            if (!sep) break;
            p = sep + 1;
        }

        HeapFree(GetProcessHeap(), 0, pathext);
    }

    if (*extCount == 0) {
        for (size_t i = 0; i < DEFAULT_EXT_COUNT && *extCount < SEARCH_MAX_EXTS; i++) {
            if (!g_defaultExts[i]) continue;
            wcscpy_s(exts[*extCount], SEARCH_EXT_LEN, g_defaultExts[i]);
            (*extCount)++;
        }
    }
}

// Collect the directories to probe: the current one, the application directory,
// every PATH entry and the system directories.  'dirs' is one block of
// SEARCH_MAX_DIRS * MAX_PATH_LEN characters owned by the caller.
static void BuildSearchDirs(WCHAR* dirs, int* dirCount) {
    WCHAR appPath[MAX_PATH_LEN];
    WCHAR current[MAX_PATH_LEN];
    WCHAR sysDir[MAX_PATH_LEN];
    WCHAR winDir[MAX_PATH_LEN];
    WCHAR* path;
    WCHAR* p;

    *dirCount = 0;

    if (GetCurrentDirectoryW(MAX_PATH_LEN, current)) {
        AddSearchDir(dirs, dirCount, current);
    }

    if (GetModuleFileNameW(NULL, appPath, MAX_PATH_LEN)) {
        WCHAR* sep = wcsrchr(appPath, L'\\');
        if (sep) {
            *sep = L'\0';
            AddSearchDir(dirs, dirCount, appPath);
        }
    }

    // PATH entries cannot contain a semicolon themselves
    path = DupEnvironmentW(L"PATH");
    if (path) {
        p = path;
        while (*p && *dirCount < SEARCH_MAX_DIRS) {
            WCHAR* sep = wcschr(p, L';');

            if (sep) *sep = L'\0';
            AddSearchDir(dirs, dirCount, p);
            if (!sep) break;
            p = sep + 1;
        }
        HeapFree(GetProcessHeap(), 0, path);
    }

    // The system directories, which PATH does not always list
    if (GetSystemDirectoryW(sysDir, MAX_PATH_LEN)) {
        AddSearchDir(dirs, dirCount, sysDir);
    }
    if (GetWindowsDirectoryW(winDir, MAX_PATH_LEN)) {
        AddSearchDir(dirs, dirCount, winDir);
    }
}

// Probe one directory.  'unreachable' is set when the directory itself cannot be
// opened (a network drive that is gone); a directory that merely holds no match
// is not an error, and neither is a PATH entry that does not exist.
static BOOL TrySearchDir(const WCHAR* dir, const WCHAR* name,
                         WCHAR exts[][SEARCH_EXT_LEN], int extCount,
                         WCHAR* out, DWORD outSize, BOOL* unreachable) {
    WCHAR candidate[MAX_PATH_LEN];
    size_t dirLen = wcslen(dir);
    DWORD attr;
    BOOL asWritten = HasCommandExtension(name, exts, extCount);
    int passes = asWritten ? 1 : extCount + 1;

    *unreachable = FALSE;

    attr = GetFileAttributesW(dir);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        switch (GetLastError()) {
            case ERROR_BAD_NETPATH:
            case ERROR_NETNAME_DELETED:
            case ERROR_NOT_READY:
            case ERROR_DEV_NOT_EXIST:
            case ERROR_SEM_TIMEOUT:
            case ERROR_TIMEOUT:
                *unreachable = TRUE;
                break;
            default:
                break;
        }
        return FALSE;
    }
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;

    for (int pass = 0; pass < passes; pass++) {
        // The last pass probes the name exactly as written, which covers
        // extensions outside the list
        const WCHAR* ext = (asWritten || pass == extCount) ? L"" : exts[pass];
        size_t need = dirLen + 1 + wcslen(name) + wcslen(ext) + 1;

        if (need > (size_t)MAX_PATH_LEN) continue;
        swprintf(candidate, MAX_PATH_LEN, L"%ls\\%ls%ls", dir, name, ext);

        if (PathExists(candidate)) {
            wcsncpy_s(out, outSize, candidate, _TRUNCATE);
            return TRUE;
        }
    }

    return FALSE;
}

// Locate a bare command name.  Explicit paths are left alone - this is only for
// values someone would expect the shell to search for.  On success 'out' receives
// the full path, including the extension that was added.
static BOOL SearchForCommand(const WCHAR* name, WCHAR* out, DWORD outSize) {
    WCHAR* dirs;
    WCHAR exts[SEARCH_MAX_EXTS][SEARCH_EXT_LEN];
    int dirCount = 0;
    int extCount = 0;
    DWORD startTick;
    BOOL found = FALSE;
    double t0;

    if (!name || !*name || HasPathSeparator(name)) return FALSE;

    dirs = (WCHAR*)HeapAlloc(GetProcessHeap(), 0,
                             (size_t)SEARCH_MAX_DIRS * MAX_PATH_LEN * sizeof(WCHAR));
    if (!dirs) return FALSE;

    t0 = TimingBegin();
    BuildSearchExtensions(exts, &extCount);
    BuildSearchDirs(dirs, &dirCount);
    startTick = GetTickCount();

    for (int i = 0; i < dirCount; i++) {
        BOOL unreachable = FALSE;

        if (TrySearchDir(dirs + (size_t)i * MAX_PATH_LEN, name, exts, extCount,
                         out, outSize, &unreachable)) {
            found = TRUE;
            break;
        }

        // An unreachable directory gets a short budget, so a detached network
        // drive on PATH cannot freeze the popup menu
        if (unreachable && GetTickCount() - startTick > SEARCH_MAX_WAIT_MS) break;
    }

    HeapFree(GetProcessHeap(), 0, dirs);

    if (g_timingOn) {
        double ms = TimingSpan(t0, &g_timing.searchMs);

        g_timing.searchCalls++;
        if (ms >= 20.0) {
            TimingMark("search: %d dirs, %d exts, found=%d, %.3f ms",
                       dirCount, extCount, (int)found, ms);
            TimingMarkW("search: name", name);
        }
    }
    return found;
}

// Small helper for the callers: TRUE when the value names an existing file
// (a bare name that the search could not resolve is reported as missing).
static BOOL PathExists(const WCHAR* path) {
    DWORD attr;
    BOOL exists;
    double t0 = TimingBegin();

    if (!path || !*path) {
        exists = FALSE;
    } else {
        attr = GetFileAttributesW(path);
        exists = attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    if (g_timingOn) {
        g_timing.statCalls++;
        TimingSpan(t0, &g_timing.statMs);
    }
    return exists;
}

// Resolve one field only when it can actually change: a value without "$"
// (and without "%") is copied verbatim, so ordinary paths cost nothing.
// FALSE when a $(...) in the value could not be evaluated.
static BOOL ResolveFieldIfNeeded(const WCHAR* src, WCHAR* dst, DWORD dstSize) {
    if (wcschr(src, L'$') || wcschr(src, L'%')) {
        return ResolvePathString(src, dst, dstSize);
    }
    wcscpy_s(dst, dstSize, src);
    return TRUE;
}

// A resolved value that still names no file, and that is a bare command name,
// is looked up on the search path.  Anything else is returned unchanged.
static void ResolveBareCommand(const WCHAR* value, WCHAR* toward, DWORD outSize) {
    WCHAR found[MAX_PATH_LEN];

    if (!PathExists(value) && value[0] && !HasPathSeparator(value) &&
        SearchForCommand(value, found, MAX_PATH_LEN)) {
        wcsncpy_s(toward, outSize, found, _TRUNCATE);
    }
}

// The same for an icon value of the form "file,index": only the file part is
// searched, the index that is selected in the dialog stays attached.
static void ResolveIconFilePart(WCHAR* iconValue, DWORD size) {
    WCHAR file[MAX_PATH_LEN];
    WCHAR suffix[MAX_PATH_LEN];
    WCHAR* comma;
    WCHAR found[MAX_PATH_LEN];

    wcsncpy_s(file, MAX_PATH_LEN, iconValue, _TRUNCATE);
    suffix[0] = L'\0';
    comma = wcsrchr(file, L',');
    if (comma) {
        // Keep the ",index" text: the comma itself is the terminator below
        wcsncpy_s(suffix, MAX_PATH_LEN, comma, _TRUNCATE);
        *comma = L'\0';
    }

    if (!file[0] || PathExists(file) || HasPathSeparator(file)) return;
    if (!SearchForCommand(file, found, MAX_PATH_LEN)) return;

    swprintf(iconValue, size, L"%ls%ls", found, suffix);
}

// Split a command line into the program and its arguments.
//
// The value may be written in any of the usual shapes: a quoted program
// ("C:\Program Files\App\App.exe" -x), an unquoted path that contains spaces
// (C:\Program Files\App\App.exe -x) or a bare command name followed by
// arguments (scoopx JPEGView).  An unquoted program is taken to be the longest
// prefix that names an existing file, which is what keeps paths with spaces
// working without quotes; when no prefix exists, the first word is the program
// and the rest are arguments.
static void SplitCommandLine(const WCHAR* cmdLine, WCHAR* program, DWORD progSize,
                             WCHAR* args, DWORD argsSize) {
    const WCHAR* t = cmdLine;
    const WCHAR* best = NULL;
    size_t progLen = 0;

    if (!program || progSize == 0) return;
    program[0] = L'\0';
    if (args && argsSize) args[0] = L'\0';
    if (!cmdLine) return;

    while (*t == L' ' || *t == L'\t') t++;

    if (*t == L'"') {
        // A quoted program ends at the matching quote
        const WCHAR* q = t + 1;
        while (*q && *q != L'"') q++;
        if (*q == L'"') progLen = (size_t)(q - t) + 1;
    }

    if (progLen == 0) {
        // Longest prefix that exists: try every space-separated prefix
        const WCHAR* p = t;

        while (*p) {
            if (*p == L' ' || *p == L'\t') {
                WCHAR candidate[MAX_COMMAND_LEN];
                size_t len = (size_t)(p - t);

                while (len > 0 && (t[len - 1] == L' ' || t[len - 1] == L'\t')) len--;
                if (len < MAX_COMMAND_LEN) {
                    CopyMemory(candidate, t, len * sizeof(WCHAR));
                    candidate[len] = L'\0';
                    if (PathExists(candidate)) best = t + len;
                }
            }
            p++;
        }

        if (best) {
            progLen = (size_t)(best - t);
        } else {
            p = t;
            while (*p && *p != L' ' && *p != L'\t') p++;
            progLen = (size_t)(p - t);
        }
    }

    // Copy the program without the quotes, then everything after it
    {
        const WCHAR* src = t;
        size_t len = progLen;

        if (len >= 2 && src[0] == L'"' && src[len - 1] == L'"') {
            src++;
            len -= 2;
        } else {
            while (len > 0 && (src[len - 1] == L' ' || src[len - 1] == L'\t')) len--;
        }

        if (len >= progSize) len = progSize - 1;
        CopyMemory(program, src, len * sizeof(WCHAR));
        program[len] = L'\0';
    }

    if (args && argsSize) {
        const WCHAR* p = t + progLen;
        size_t len;

        while (*p == L' ' || *p == L'\t') p++;
        len = wcslen(p);
        if (len >= argsSize) len = argsSize - 1;
        CopyMemory(args, p, len * sizeof(WCHAR));
        args[len] = L'\0';
    }
}

// Join the program and its arguments into the single line the edit dialog
// shows: the program is quoted when it contains a space, so the value can be
// split again without guessing.
static void JoinCommandLine(const WCHAR* program, const WCHAR* args,
                            WCHAR* out, DWORD outSize) {
    WCHAR text[MAX_COMMAND_LEN];

    if (!program || !*program) {
        wcsncpy_s(out, outSize, L"", _TRUNCATE);
        return;
    }

    if (wcschr(program, L' ')) {
        swprintf(text, MAX_COMMAND_LEN, L"\"%ls\"", program);
    } else {
        wcsncpy_s(text, MAX_COMMAND_LEN, program, _TRUNCATE);
    }

    if (args && *args) {
        size_t len = wcslen(text);
        if (len + 1 < MAX_COMMAND_LEN) {
            text[len] = L' ';
            text[len + 1] = L'\0';
            wcsncat_s(text, MAX_COMMAND_LEN, args, _TRUNCATE);
        }
    }

    wcsncpy_s(out, outSize, text, _TRUNCATE);
}

// Re-resolve the command line and the icon of a program and cache both in its
// state.  The raw text stays in prog->path / prog->icon for the file, the main
// list and the edit dialog; resolvedProgram / resolvedArgs / resolvedIcon are
// what launching, the existence check and the icons use.
//
// The program part is looked up on the search path when it is not an existing
// file and carries no separator, so "scoopx JPEGView" resolves to the scoopx
// shim next to it with JPEGView as its argument.
void ResolveProgramPaths(ProgramConfig* prog) {
    WCHAR expanded[MAX_COMMAND_LEN];
    WCHAR program[MAX_PATH_LEN];
    WCHAR args[MAX_PARAM_LEN];
    WCHAR envPath[MAX_COMMAND_LEN];
    WCHAR envIcon[MAX_PATH_LEN];
    double t0 = TimingBegin();

    // The cache key is the %ENV%-expanded text with $(...) left intact: a
    // changed environment variable invalidates the entry, while a changed
    // command output is covered by the $(...) cache's own TTL.
    if (!ExpandEnvironmentStringsW(prog->path, envPath, MAX_COMMAND_LEN)) {
        wcscpy_s(envPath, MAX_COMMAND_LEN, prog->path);
    }
    if (!ExpandEnvironmentStringsW(prog->icon, envIcon, MAX_PATH_LEN)) {
        wcscpy_s(envIcon, MAX_PATH_LEN, prog->icon);
    }

    if (PathCacheGet(envPath, envIcon, prog)) {
        if (g_timingOn) {
            g_timing.resolveCalls++;
            TimingSpan(t0, NULL);
        }
        return;
    }

    BOOL pathOk = ResolveFieldIfNeeded(prog->path, expanded, MAX_COMMAND_LEN);
    BOOL iconOk = ResolveFieldIfNeeded(prog->icon, prog->resolvedIcon, MAX_PATH_LEN);

    SplitCommandLine(expanded, program, MAX_PATH_LEN, args, MAX_PARAM_LEN);

    // Only a name without a separator can be searched for; anything else stays
    // as written and the callers report it as missing
    if (program[0]) {
        ResolveBareCommand(program, program, MAX_PATH_LEN);
    }

    wcscpy_s(prog->resolvedProgram, MAX_PATH_LEN, program);
    wcscpy_s(prog->resolvedArgs, MAX_PARAM_LEN, args);

    if (!prog->resolvedIcon[0] && prog->resolvedProgram[0]) {
        // No Icon key: the icon of the program itself is what the user expects
        swprintf(prog->resolvedIcon, MAX_PATH_LEN, L"%ls,0", prog->resolvedProgram);
    } else if (prog->resolvedIcon[0]) {
        ResolveIconFilePart(prog->resolvedIcon, MAX_PATH_LEN);
    }

    prog->resolved = TRUE;
    // A value holding an unevaluated $(...) (its command timed out or could not
    // be started) is kept in memory but not written to the path cache, so the
    // next run runs the command again instead of reusing the empty result
    if (pathOk && iconOk) PathCachePut(envPath, envIcon, prog);

    if (g_timingOn) {
        g_timing.resolveCalls++;
        TimingSpan(t0, NULL);
    }
}

// Resolved values for launching / icon extraction.  LoadPrograms() and the edit
// dialog's OK button both refresh the cache, so these normally just read it.
const WCHAR* ProgramPath(ProgramConfig* prog) {
    if (!prog->resolved) ResolveProgramPaths(prog);
    return prog->resolvedProgram;
}

const WCHAR* ProgramArgs(ProgramConfig* prog) {
    if (!prog->resolved) ResolveProgramPaths(prog);
    return prog->resolvedArgs;
}

const WCHAR* ProgramIcon(ProgramConfig* prog) {
    if (!prog->resolved) ResolveProgramPaths(prog);
    return prog->resolvedIcon;
}


// INI file parser - single read, in-memory parse (replaces per-field GetPrivateProfile API calls)
#define INI_MAX_ENTRIES 4096
#define INI_MAX_SECTIONS 256

// Read a text file into a newly allocated wide-char string.
// Supported encodings: UTF-16LE (BOM), UTF-8 (BOM or bare) and, when the data is
// not valid UTF-8, the system ANSI code page (this is what the Win32 profile API
// writes when every character fits in the ANSI code page).
static WCHAR* ReadTextFileW(const WCHAR* path) {
    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return NULL;

    DWORD fileSize = GetFileSize(hFile, NULL);
    if (fileSize == INVALID_FILE_SIZE || fileSize == 0) {
        CloseHandle(hFile);
        return NULL;
    }

    BYTE* rawBytes = (BYTE*)HeapAlloc(GetProcessHeap(), 0, fileSize);
    if (!rawBytes) {
        CloseHandle(hFile);
        return NULL;
    }

    DWORD bytesRead = 0;
    BOOL ok = ReadFile(hFile, rawBytes, fileSize, &bytesRead, NULL);
    CloseHandle(hFile);
    if (!ok || bytesRead == 0) {
        HeapFree(GetProcessHeap(), 0, rawBytes);
        return NULL;
    }

    const BYTE* src = rawBytes;
    UINT srcLen = bytesRead;
    WCHAR* buffer = NULL;
    int wideLen = 0;

    if (bytesRead >= 2 && rawBytes[0] == 0xFF && rawBytes[1] == 0xFE) {
        // UTF-16LE with BOM
        src += 2;
        srcLen -= 2;
        wideLen = (int)(srcLen / sizeof(WCHAR));
        buffer = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((size_t)wideLen + 1) * sizeof(WCHAR));
        if (buffer) {
            CopyMemory(buffer, src, (size_t)wideLen * sizeof(WCHAR));
            buffer[wideLen] = L'\0';
        }
        HeapFree(GetProcessHeap(), 0, rawBytes);
        return buffer;
    }

    if (bytesRead >= 3 && rawBytes[0] == 0xEF && rawBytes[1] == 0xBB && rawBytes[2] == 0xBF) {
        src += 3;
        srcLen -= 3;
    }

    // UTF-8 first; fall back to the ANSI code page for legacy files
    UINT codePage = CP_UTF8;
    wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)src, (int)srcLen, NULL, 0);
    if (wideLen <= 0) {
        codePage = CP_ACP;
        wideLen = MultiByteToWideChar(CP_ACP, 0, (const char*)src, (int)srcLen, NULL, 0);
    }

    if (wideLen > 0) {
        buffer = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((size_t)wideLen + 1) * sizeof(WCHAR));
        if (buffer) {
            MultiByteToWideChar(codePage, 0, (const char*)src, (int)srcLen, buffer, wideLen);
            buffer[wideLen] = L'\0';
        }
    }

    HeapFree(GetProcessHeap(), 0, rawBytes);
    return buffer;
}

// Write text to a file in a single operation (instead of one full-file rewrite per
// key, as the profile APIs do). Always UTF-8 with BOM: section names are user data
// and may contain characters the ANSI code page cannot represent.
static BOOL WriteTextFileW(const WCHAR* path, const WCHAR* text, int charCount) {
    if (charCount < 0) charCount = (int)wcslen(text);

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, text, charCount, NULL, 0, NULL, NULL);
    if (utf8Len <= 0) return FALSE;

    BYTE* bytes = (BYTE*)HeapAlloc(GetProcessHeap(), 0, (size_t)utf8Len + 3);
    if (!bytes) return FALSE;

    bytes[0] = 0xEF;
    bytes[1] = 0xBB;
    bytes[2] = 0xBF;
    WideCharToMultiByte(CP_UTF8, 0, text, charCount, (char*)(bytes + 3), utf8Len, NULL, NULL);

    DWORD byteCount = (DWORD)utf8Len + 3;
    BOOL ok = FALSE;
    HANDLE hFile = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ok = WriteFile(hFile, bytes, byteCount, &written, NULL) && written == byteCount;
        CloseHandle(hFile);
    }

    HeapFree(GetProcessHeap(), 0, bytes);
    return ok;
}

// Growable wide-char text buffer used to build a whole file image in memory
typedef struct {
    WCHAR* data;
    int len;
    int cap;
} TextBuf;

static BOOL TextBufGrow(TextBuf* tb, int extra) {
    if (extra < 0) return FALSE;
    if (tb->len + extra + 1 <= tb->cap) return TRUE;

    int cap = tb->cap > 0 ? tb->cap : 4096;
    while (cap < tb->len + extra + 1) {
        if (cap > (1 << 26)) return FALSE;  // sanity limit (~256 MB of wide text)
        cap *= 2;
    }

    WCHAR* p;
    if (tb->data) {
        p = (WCHAR*)HeapReAlloc(GetProcessHeap(), 0, tb->data, (size_t)cap * sizeof(WCHAR));
    } else {
        p = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)cap * sizeof(WCHAR));
    }
    if (!p) return FALSE;

    tb->data = p;
    tb->cap = cap;
    return TRUE;
}

static BOOL TextBufAppendN(TextBuf* tb, const WCHAR* s, int count) {
    if (count <= 0) return TRUE;
    if (!TextBufGrow(tb, count)) return FALSE;

    CopyMemory(tb->data + tb->len, s, (size_t)count * sizeof(WCHAR));
    tb->len += count;
    tb->data[tb->len] = L'\0';
    return TRUE;
}

static BOOL TextBufAppend(TextBuf* tb, const WCHAR* s) {
    return TextBufAppendN(tb, s, (int)wcslen(s));
}

static void TextBufFree(TextBuf* tb) {
    if (tb->data) {
        HeapFree(GetProcessHeap(), 0, tb->data);
        tb->data = NULL;
    }
    tb->len = 0;
    tb->cap = 0;
}

// Append "key=value\r\n"
static BOOL TextBufAppendKey(TextBuf* tb, const WCHAR* key, const WCHAR* value) {
    if (!TextBufAppend(tb, key)) return FALSE;
    if (!TextBufAppend(tb, L"=")) return FALSE;
    if (!TextBufAppend(tb, value)) return FALSE;
    return TextBufAppend(tb, L"\r\n");
}

// One parsed line of an INI file. section/key/value point into IniFile::buffer and
// stay valid until IniFree. Comment lines are kept as entries with key == NULL so
// that comments living inside a program section survive a rewrite of the file.
// sectionLen is cached at parse time: every section lookup used to recompute it
// with a wcslen() per entry.
typedef struct {
    const WCHAR* section;   // NULL while no section header has been seen before
    int sectionLen;         // length of section, 0 while there is no section
    const WCHAR* key;       // NULL for comment lines
    const WCHAR* value;
} IniEntry;

typedef struct {
    WCHAR* buffer;
    IniEntry* entries;
    int count;
} IniFile;

static void IniFree(IniFile* ini) {
    if (ini->buffer) {
        HeapFree(GetProcessHeap(), 0, ini->buffer);
        ini->buffer = NULL;
    }
    if (ini->entries) {
        HeapFree(GetProcessHeap(), 0, ini->entries);
        ini->entries = NULL;
    }
    ini->count = 0;
}

// Parse a text buffer the caller owns; IniFile takes over the buffer.
static void IniParseText(IniFile* ini, WCHAR* text) {
    ini->count = 0;
    ini->buffer = text;
    ini->entries = NULL;
    if (!text) return;

    ini->entries = (IniEntry*)HeapAlloc(GetProcessHeap(), 0, sizeof(IniEntry) * INI_MAX_ENTRIES);
    if (!ini->entries) return;

    const WCHAR* curSection = NULL;
    int curSectionLen = 0;
    WCHAR* context = NULL;
    WCHAR* line = wcstok_s(text, L"\r\n", &context);

    while (line && ini->count < INI_MAX_ENTRIES) {
        WCHAR* p = line;
        while (*p == L' ' || *p == L'\t') p++;
        if (*p == L'\0') { line = wcstok_s(NULL, L"\r\n", &context); continue; }

        if (*p == L'[') {
            WCHAR* end = wcschr(p, L']');
            if (end) {
                *end = L'\0';
                curSection = p + 1;
                WCHAR* e = (WCHAR*)curSection + wcslen(curSection);
                while (e > (WCHAR*)curSection && (e[-1] == L' ' || e[-1] == L'\t')) *--e = L'\0';
                curSectionLen = (int)(e - (WCHAR*)curSection);
            }
            line = wcstok_s(NULL, L"\r\n", &context);
            continue;
        }

        IniEntry* entry = &ini->entries[ini->count];
        entry->section = curSection;
        entry->sectionLen = curSectionLen;

        if (*p == L';' || *p == L'#') {
            entry->key = NULL;
            entry->value = p;
            ini->count++;
            line = wcstok_s(NULL, L"\r\n", &context);
            continue;
        }

        WCHAR* eq = wcschr(p, L'=');
        if (eq) {
            *eq = L'\0';
            WCHAR* key = p;
            WCHAR* value = eq + 1;

            size_t klen = wcslen(key);
            while (klen > 0 && (key[klen - 1] == L' ' || key[klen - 1] == L'\t'))
                key[--klen] = L'\0';

            entry->key = key;
            entry->value = value;
            ini->count++;
        }

        line = wcstok_s(NULL, L"\r\n", &context);
    }
}

static BOOL IniLoad(IniFile* ini, const WCHAR* path) {
    WCHAR* text;
    double t0 = TimingBegin();
    int chars = 0;

    text = ReadTextFileW(path);
    if (!text) {
        if (g_timingOn) TimingMarkW("ini: read failed", path);
        return FALSE;
    }
    chars = (int)wcslen(text);
    if (g_timingOn) TimingMark("ini: read chars=%d ms=%.3f", chars, TimingSpan(t0, NULL));

    t0 = TimingBegin();
    IniParseText(ini, text);
    if (g_timingOn) TimingMark("ini: parse entries=%d ms=%.3f", ini->count, TimingSpan(t0, NULL));
    return TRUE;
}

static BOOL SectionEquals(const WCHAR* a, int aLen, const WCHAR* b, int bLen) {
    return aLen == bLen && _wcsnicmp(a, b, aLen) == 0;
}

static const WCHAR* IniGetN(IniFile* ini, const WCHAR* section, int sectionLen, const WCHAR* key) {
    for (int i = 0; i < ini->count; i++) {
        const IniEntry* entry = &ini->entries[i];
        if (!entry->key || !entry->section) continue;
        if (!SectionEquals(entry->section, entry->sectionLen, section, sectionLen)) continue;
        if (_wcsicmp(entry->key, key) == 0) return entry->value;
    }
    return NULL;
}

static const WCHAR* IniGet(IniFile* ini, const WCHAR* section, const WCHAR* key) {
    return IniGetN(ini, section, (int)wcslen(section), key);
}

// Extract product name from PE version info
BOOL GetExeProductName(const WCHAR* exePath, WCHAR* name, DWORD nameSize) {
    DWORD verHandle = 0;
    DWORD verSize = GetFileVersionInfoSizeW(exePath, &verHandle);
    if (verSize == 0) return FALSE;
    
    BYTE* verData = (BYTE*)HeapAlloc(GetProcessHeap(), 0, verSize);
    if (!verData) return FALSE;
    
    if (!GetFileVersionInfoW(exePath, 0, verSize, verData)) {
        HeapFree(GetProcessHeap(), 0, verData);
        return FALSE;
    }
    
    UINT len = 0;
    WCHAR* prodName = NULL;
    // Try Chinese first, then English, then neutral
    if (VerQueryValueW(verData, L"\\StringFileInfo\\080404b0\\ProductName", (LPVOID*)&prodName, &len) && len > 0) {
        wcscpy_s(name, nameSize, prodName);
        HeapFree(GetProcessHeap(), 0, verData);
        return TRUE;
    }
    if (VerQueryValueW(verData, L"\\StringFileInfo\\040904b0\\ProductName", (LPVOID*)&prodName, &len) && len > 0) {
        wcscpy_s(name, nameSize, prodName);
        HeapFree(GetProcessHeap(), 0, verData);
        return TRUE;
    }
    if (VerQueryValueW(verData, L"\\StringFileInfo\\000004b0\\ProductName", (LPVOID*)&prodName, &len) && len > 0) {
        wcscpy_s(name, nameSize, prodName);
        HeapFree(GetProcessHeap(), 0, verData);
        return TRUE;
    }
    
    HeapFree(GetProcessHeap(), 0, verData);
    return FALSE;
}

// Load settings from .dat file
void LoadSettings() {
    IniFile ini = {0};
    const WCHAR* v;
    DWORD winPos = 15598003;
    DWORD winSize = 25428634;
    WCHAR columnStr[512];
    int widths[16] = {0};
    int n = 0;
    WCHAR* context = NULL;
    WCHAR* token;
    static const int legacyIndex[]
        = {0, 1, 2, 4, 5, 6, 7};     // icon, name, command, start, mode, window, types
    int defaults[LISTVIEW_COLUMNS] = {24, 150, 320, 150, 60, 60, 150};
    double t0 = TimingBegin();

    GetDatFilePath(g_datPath, MAX_PATH);
    wcscpy_s(columnStr, 512, L"24,150,320,150,60,60,150,");

    // One read of the .dat instead of three profile API calls, each of which
    // opened and parsed the whole file again (together they cost ~9 ms).
    if (IniLoad(&ini, g_datPath)) {
        v = IniGet(&ini, L"Settings", L"WinPos");
        if (v && *v) winPos = (DWORD)wcstoul(v, NULL, 0);
        v = IniGet(&ini, L"Settings", L"WinSize");
        if (v && *v) winSize = (DWORD)wcstoul(v, NULL, 0);
        v = IniGet(&ini, L"Settings", L"Column");
        if (v) wcsncpy_s(columnStr, 512, v, _TRUNCATE);
        IniFree(&ini);
    }

    g_settings.winPosX = LOWORD(winPos);
    g_settings.winPosY = HIWORD(winPos);
    g_settings.winWidth = LOWORD(winSize);
    g_settings.winHeight = HIWORD(winSize);

    // Default window size if invalid.
    // Note: CreateWindowExW receives the outer window size, and WM_CLOSE saves
    // the size from GetWindowRect, so the thresholds below compare like with
    // like (outer size, not client area).
    if (g_settings.winWidth < DPI_SCALE(400)) g_settings.winWidth = DPI_SCALE(800);
    if (g_settings.winHeight < DPI_SCALE(300)) g_settings.winHeight = DPI_SCALE(600);

    // Load column widths.  Configurations written by older versions still hold
    // a "Param" column (and, before that, a "Main" one), so only the widths of
    // the columns that are still shown are taken, from both sides of the list
    // that is gone: the old order was icon, name, path, param, start, mode,
    // window, types.
    token = wcstok(columnStr, L",", &context);
    while (token && n < 16) {
        widths[n++] = _wtoi(token);
        token = wcstok(NULL, L",", &context);
    }

    for (int i = 0; i < LISTVIEW_COLUMNS; i++) {
        int src = legacyIndex[i] + (n > 8 && legacyIndex[i] >= 7 ? 1 : 0);
        g_settings.columnWidths[i] = (src < n && widths[src] > 0) ? widths[src] : 0;
    }

    // Default column widths; the command column takes the room the removed
    // parameter column used to have
    for (int i = 0; i < LISTVIEW_COLUMNS; i++) {
        if (g_settings.columnWidths[i] <= 0) {
            g_settings.columnWidths[i] = defaults[i];
        }
    }

    if (g_timingOn) TimingMark("settings: loaded ms=%.3f", TimingSpan(t0, NULL));
}

// Save settings to .dat file
void SaveSettings() {
    WCHAR buffer[64];
    
    DWORD winPos = MAKELONG(g_settings.winPosX, g_settings.winPosY);
    DWORD winSize = MAKELONG(g_settings.winWidth, g_settings.winHeight);
    
    swprintf(buffer, 64, L"%u", winPos);
    WritePrivateProfileStringW(L"Settings", L"WinPos", buffer, g_datPath);
    
    swprintf(buffer, 64, L"%u", winSize);
    WritePrivateProfileStringW(L"Settings", L"WinSize", buffer, g_datPath);
    
    // Save column widths
    WCHAR columnStr[512] = {0};
    WCHAR temp[32];
    for (int i = 0; i < LISTVIEW_COLUMNS; i++) {
        int width = (int)SendMessageW(g_hListView, LVM_GETCOLUMNWIDTH, i, 0);
        if (width > 0) {
            swprintf(temp, 32, L"%d,", width);
            wcscat_s(columnStr, 512, temp);
        }
    }
    WritePrivateProfileStringW(L"Settings", L"Column", columnStr, g_datPath);
}

// ---------------------------------------------------------------------------
// Program configuration file format
//
// One section per program, in list order: the section header is the display
// name, so adding an entry means adding a section and removing one means
// removing a section - there is no counter to keep in sync. A section is a
// program if and only if it carries a non-empty Path key. [General] is managed
// too and holds the defaults; every other section, comment and blank line in the
// file is preserved verbatim.
// ---------------------------------------------------------------------------

static int ParseModeValue(const WCHAR* value) {
    if (!value || !*value) return MODE_SEPARATE;
    if (_wcsicmp(value, L"merge") == 0 || _wcsicmp(value, L"1") == 0) return MODE_MERGE;
    return MODE_SEPARATE;   // "separate", legacy 0, or anything unrecognized
}

static int ParseWindowValue(const WCHAR* value) {
    if (!value || !*value) return WINDOW_NORMAL;
    if (_wcsicmp(value, L"max") == 0 || _wcsicmp(value, L"maximized") == 0 || _wcsicmp(value, L"1") == 0)
        return WINDOW_MAX;
    if (_wcsicmp(value, L"min") == 0 || _wcsicmp(value, L"minimized") == 0 || _wcsicmp(value, L"2") == 0)
        return WINDOW_MIN;
    return WINDOW_NORMAL;   // "normal", legacy 0, or anything unrecognized
}

static const WCHAR* ModeName(int mode) {
    return (mode == MODE_MERGE) ? L"merge" : L"separate";
}

static const WCHAR* WindowName(int window) {
    if (window == WINDOW_MAX) return L"max";
    if (window == WINDOW_MIN) return L"min";
    return L"normal";
}

// Mode and Window are left out of the file when they are the default, so a
// program only carries the values it actually differs on. Changing a default in
// [General] therefore reaches every program that did not choose its own value.
static int ProgramMode(const ProgramConfig* prog) {
    return (prog->mode == MODE_INHERIT) ? g_defaultMode : prog->mode;
}

static int ProgramWindow(const ProgramConfig* prog) {
    return (prog->window == WINDOW_INHERIT) ? g_defaultWindow : prog->window;
}

// A program name is also a section header, so the characters that would end the
// header or split the line are dropped and the rest is trimmed.
static void SanitizeProgramName(WCHAR* name) {
    WCHAR* w = name;
    WCHAR* r = name;
    while (*w) {
        if (*w != L'[' && *w != L']' && *w != L'\r' && *w != L'\n') *r++ = *w;
        w++;
    }
    *r = L'\0';

    WCHAR* first = name;
    while (*first == L' ' || *first == L'\t') first++;
    if (first != name) {
        size_t len = wcslen(first);
        MoveMemory(name, first, (len + 1) * sizeof(WCHAR));
    }

    size_t len = wcslen(name);
    while (len > 0 && (name[len - 1] == L' ' || name[len - 1] == L'\t')) name[--len] = L'\0';
}

// Fallback display name for a program whose section header is blank
static void ProgramNameFromPath(const WCHAR* path, WCHAR* out, size_t outSize) {
    const WCHAR* lastSlash = wcsrchr(path, L'\\');
    const WCHAR* stem = lastSlash ? lastSlash + 1 : path;

    size_t len = wcslen(stem);
    for (size_t i = 0; i < len; i++) {
        if (stem[i] == L'.') {
            if (i > 0) len = i;
            break;
        }
    }

    if (len == 0 || len >= outSize) {
        wcscpy_s(out, outSize, L"Program");
        return;
    }

    CopyMemory(out, stem, len * sizeof(WCHAR));
    out[len] = L'\0';
}

// The section header is the identity of a program, so two programs must not end
// up with the same name: a "#2", "#3" ... suffix is appended until it is free.
static void MakeProgramNameUnique(WCHAR* name, int ignoreIndex) {
    WCHAR base[MAX_NAME_LEN];
    wcscpy_s(base, MAX_NAME_LEN, name);

    for (int n = 2; n < 1000; n++) {
        BOOL clash = FALSE;
        for (int i = 0; i < g_programCount; i++) {
            if (i == ignoreIndex) continue;
            if (_wcsicmp(g_programs[i].name, name) == 0) {
                clash = TRUE;
                break;
            }
        }
        if (!clash) return;

        WCHAR suffix[16];
        swprintf(suffix, 16, L"#%d", n);

        size_t baseLen = wcslen(base);
        size_t suffixLen = wcslen(suffix);
        size_t keep = (baseLen + suffixLen < MAX_NAME_LEN) ? baseLen : MAX_NAME_LEN - suffixLen - 1;
        CopyMemory(name, base, keep * sizeof(WCHAR));
        wcscpy_s(name + keep, MAX_NAME_LEN - keep, suffix);
    }
}

// Name and Main belong to the old numbered format, Param to the format that
// had a separate argument field: all three are recognized so that they are
// read (Param is joined into Path) instead of being carried over as unknown
// keys.
static BOOL IsKnownProgramKey(const WCHAR* key) {
    static const WCHAR* const known[] = {
        L"Name", L"Path", L"Param", L"Start", L"Icon", L"Type", L"Mode", L"Window", L"Main"
    };
    for (int i = 0; i < (int)(sizeof(known) / sizeof(known[0])); i++) {
        if (_wcsicmp(key, known[i]) == 0) return TRUE;
    }
    return FALSE;
}

// Append one "text\r\n" line, dropping whatever no longer fits
static void AppendLine(WCHAR* dst, size_t size, const WCHAR* text) {
    size_t len = wcslen(dst);
    size_t add = wcslen(text);
    if (len + add + 2 >= size) return;

    CopyMemory(dst + len, text, add * sizeof(WCHAR));
    dst[len + add] = L'\r';
    dst[len + add + 1] = L'\n';
    dst[len + add + 2] = L'\0';
}

// Copy a value from the file into a field: over-long values are truncated instead
// of being dropped, which wcscpy_s would do.
static void CopyField(WCHAR* dst, size_t size, const WCHAR* src) {
    if (!src) {
        dst[0] = L'\0';
        return;
    }

    size_t len = wcslen(src);
    if (len >= size) len = size - 1;
    CopyMemory(dst, src, len * sizeof(WCHAR));
    dst[len] = L'\0';
}

// Fill one program from its section.  The whole section - the fields, the
// comments and the keys this version does not know - is collected in a single
// walk over the file.  The old code issued one IniGet() per field plus a
// second walk for the carry-over data, and every one of those scans re-tested
// all entries against the section name; with a few dozen programs and a few
// hundred entries that was the dominant part of the load time.
//
// Comments and foreign keys are still picked up here, so hand-written notes
// survive a rewrite of the file.  As before, the first occurrence of a key wins.
static void LoadProgramFromSection(ProgramConfig* prog, IniFile* ini, const WCHAR* section, const WCHAR* path) {
    memset(prog, 0, sizeof(*prog));

    const WCHAR* name = NULL;
    const WCHAR* param = NULL;
    const WCHAR* start = NULL;
    const WCHAR* icon = NULL;
    const WCHAR* type = NULL;
    const WCHAR* mode = NULL;
    const WCHAR* window = NULL;

    for (int i = 0; i < ini->count; i++) {
        const IniEntry* entry = &ini->entries[i];
        if (!entry->section || _wcsicmp(entry->section, section) != 0) continue;

        if (!entry->key) {
            // comment inside this section
            AppendLine(prog->comments, MAX_COMMENT_LEN, entry->value);
            continue;
        }

        if (!name && _wcsicmp(entry->key, L"Name") == 0) name = entry->value;
        else if (!param && _wcsicmp(entry->key, L"Param") == 0) param = entry->value;
        else if (!start && _wcsicmp(entry->key, L"Start") == 0) start = entry->value;
        else if (!icon && _wcsicmp(entry->key, L"Icon") == 0) icon = entry->value;
        else if (!type && _wcsicmp(entry->key, L"Type") == 0) type = entry->value;
        else if (!mode && _wcsicmp(entry->key, L"Mode") == 0) mode = entry->value;
        else if (!window && _wcsicmp(entry->key, L"Window") == 0) window = entry->value;
        else if (IsKnownProgramKey(entry->key)) continue;   // Path / Main
        else {
            WCHAR line[MAX_NAME_LEN + MAX_PATH_LEN + 8] = {0};
            if (wcslen(entry->key) + wcslen(entry->value) + 3 >= sizeof(line) / sizeof(line[0])) continue;
            swprintf(line, sizeof(line) / sizeof(line[0]), L"%s=%s", entry->key, entry->value);
            AppendLine(prog->extra, MAX_EXTRA_LEN, line);
        }
    }

    // The section header is the display name; configurations written by older
    // versions used a numbered section plus a Name key, which still works.
    const WCHAR* val = (name && *name) ? name : section;
    CopyField(prog->name, MAX_NAME_LEN, val);
    SanitizeProgramName(prog->name);

    // Path and the Param key of older versions describe one command line: they
    // are joined here, so every section ends up with a single value and files
    // written by older versions lose nothing.
    if (param && *param) {
        WCHAR joined[MAX_COMMAND_LEN];
        swprintf(joined, MAX_COMMAND_LEN, L"%ls %ls", path, param);
        CopyField(prog->path, MAX_COMMAND_LEN, joined);
    } else {
        CopyField(prog->path, MAX_COMMAND_LEN, path);
    }
    if (start) CopyField(prog->start, MAX_PATH_LEN, start);
    if (icon)  CopyField(prog->icon, MAX_PATH_LEN, icon);
    if (type)  CopyField(prog->type, MAX_TYPE_LEN, type);

    // Resolution is deferred to the first use of the program (ProgramPath /
    // ProgramArgs / ProgramIcon): the launch menu only builds items for the
    // programs whose Type matches the clicked file, so resolving every section
    // here meant one GetFileAttributesW probe - and one $(...) command run -
    // per configured program on every right-click.  The raw values stay in
    // prog->path / prog->icon for the file, the main list and the edit dialog;
    // resolved* are filled in by ResolveProgramPaths() when first read.
    prog->resolved = FALSE;

    // An empty section name still needs the resolved program for a readable
    // fallback name
    if (prog->name[0] == L'\0') {
        ResolveProgramPaths(prog);
        ProgramNameFromPath(prog->resolvedProgram, prog->name, MAX_NAME_LEN);
    }

    // A value equal to the default is not worth a line in the file
    prog->mode = (mode && *mode) ? ParseModeValue(mode) : MODE_INHERIT;
    if (prog->mode == g_defaultMode) prog->mode = MODE_INHERIT;

    prog->window = (window && *window) ? ParseWindowValue(window) : WINDOW_INHERIT;
    if (prog->window == g_defaultWindow) prog->window = WINDOW_INHERIT;
}

// Load programs from the config file (single-read in-memory parser)
void LoadPrograms() {
    double t0 = TimingBegin();

    GetIniFilePath(g_iniPath, MAX_PATH);
    g_programCount = 0;
    g_textEditor[0] = L'\0';
    ResetSubstitutionCache();

    if (g_timingOn) TimingMarkW("LoadPrograms: ini", g_iniPath);

    IniFile ini = {0};
    if (!IniLoad(&ini, g_iniPath)) {
        IniStampNow();
        return;
    }

    // Defaults every program inherits unless it sets its own
    const WCHAR* val = IniGet(&ini, L"General", L"DefaultMode");
    g_defaultMode = (val && *val) ? ParseModeValue(val) : MODE_SEPARATE;
    val = IniGet(&ini, L"General", L"DefaultWindow");
    g_defaultWindow = (val && *val) ? ParseWindowValue(val) : WINDOW_NORMAL;
    val = IniGet(&ini, L"General", L"TextEditor");
    CopyField(g_textEditor, MAX_COMMAND_LEN, val);

    // Sections are taken in the order they appear in the file, and a section is a
    // program when it has a non-empty Path key.  Consecutive entries of the same
    // header share one pointer, so only a change of section has to be checked
    // against the list of sections handled so far.
    const WCHAR* seen[INI_MAX_SECTIONS];
    int seenCount = 0;
    const WCHAR* lastSection = NULL;

    for (int i = 0; i < ini.count; i++) {
        const WCHAR* section = ini.entries[i].section;
        if (!section || !ini.entries[i].key) continue;
        if (section == lastSection) continue;
        lastSection = section;
        if (seenCount >= INI_MAX_SECTIONS) break;

        BOOL known = FALSE;
        for (int s = 0; s < seenCount; s++) {
            if (_wcsicmp(seen[s], section) == 0) {
                known = TRUE;
                break;
            }
        }
        if (known) continue;
        seen[seenCount++] = section;

        const WCHAR* path = IniGet(&ini, section, L"Path");
        if (!path || !*path) continue;
        if (g_programCount >= MAX_PROGRAMS) break;

        LoadProgramFromSection(&g_programs[g_programCount], &ini, section, path);
        MakeProgramNameUnique(g_programs[g_programCount].name, -1);
        g_programCount++;
    }

    IniFree(&ini);
    IniStampNow();

    if (g_timingOn) {
        TimingMark("LoadPrograms: done programs=%d sections=%d ms=%.3f",
                   g_programCount, seenCount, TimingSpan(t0, NULL));
    }
}

// The sections the program owns: the programs themselves plus the [General]
// defaults. Everything else in the file belongs to the user.
static BOOL IsManagedSection(IniFile* ini, const WCHAR* section, int sectionLen) {
    if (SectionEquals(section, sectionLen, L"General", 7)) return TRUE;

    const WCHAR* path = IniGetN(ini, section, sectionLen, L"Path");
    return path && *path;
}

// Copy every line the program does not manage: comments, blank lines, and all
// sections that are neither a program nor the [General] defaults.
static void CopyUnmanagedLines(TextBuf* tb, const WCHAR* text, IniFile* ini) {
    const WCHAR* section = NULL;
    int sectionLen = 0;
    BOOL skip = FALSE;

    const WCHAR* p = text;
    while (*p) {
        const WCHAR* lineEnd = p;
        while (*lineEnd && *lineEnd != L'\r' && *lineEnd != L'\n') lineEnd++;
        int lineLen = (int)(lineEnd - p);

        // Step over one line ending only, so that an empty line is a line of its own
        const WCHAR* next = lineEnd;
        if (*next == L'\r' && next[1] == L'\n') next += 2;
        else if (*next == L'\r' || *next == L'\n') next += 1;

        const WCHAR* s = p;
        while (*s == L' ' || *s == L'\t') s++;

        if (*s == L'[') {
            const WCHAR* e = wcschr(s, L']');
            if (e) {
                section = s + 1;
                sectionLen = (int)(e - s - 1);
                while (sectionLen > 0 && (section[sectionLen - 1] == L' ' || section[sectionLen - 1] == L'\t'))
                    sectionLen--;

                skip = IsManagedSection(ini, section, sectionLen);
            }
        }

        if (!skip) {
            TextBufAppendN(tb, p, lineLen);
            TextBufAppend(tb, L"\r\n");
        }

        p = next;
    }
}

// Sections are written after a single empty line, unless the file already ends
// with one (or is still empty).
static BOOL EnsureBlankLine(TextBuf* tb) {
    if (!tb->data || tb->len == 0) return TRUE;
    if (tb->len >= 4 && tb->data[tb->len - 1] == L'\n' && tb->data[tb->len - 2] == L'\r' &&
        tb->data[tb->len - 3] == L'\n') {
        return TRUE;
    }
    return TextBufAppend(tb, L"\r\n");
}

// The defaults every program inherits. It is written even when it holds the
// built-in values, so the file says where "nothing written" comes from.
static BOOL AppendGeneralSection(TextBuf* tb) {
    if (!EnsureBlankLine(tb)) return FALSE;
    if (!TextBufAppend(tb, L"[General]\r\n")) return FALSE;
    if (!TextBufAppendKey(tb, L"DefaultMode", ModeName(g_defaultMode))) return FALSE;
    if (!TextBufAppendKey(tb, L"DefaultWindow", WindowName(g_defaultWindow))) return FALSE;
    // Written even when empty, so the key is visible in the file
    return TextBufAppendKey(tb, L"TextEditor", g_textEditor);
}

// Keys are written in the order the edit dialog shows them. Empty optional fields
// are left out, and so are Mode and Window when they are the default.
static BOOL AppendProgramSection(TextBuf* tb, const ProgramConfig* prog) {
    WCHAR header[MAX_NAME_LEN + 8];
    if (!EnsureBlankLine(tb)) return FALSE;

    swprintf(header, MAX_NAME_LEN + 8, L"[%s]\r\n", prog->name);
    if (!TextBufAppend(tb, header)) return FALSE;
    if (!TextBufAppend(tb, prog->comments)) return FALSE;
    if (!TextBufAppendKey(tb, L"Path", prog->path)) return FALSE;
    if (wcslen(prog->start) > 0 && !TextBufAppendKey(tb, L"Start", prog->start)) return FALSE;
    if (wcslen(prog->icon) > 0 && !TextBufAppendKey(tb, L"Icon", prog->icon)) return FALSE;
    if (prog->mode != MODE_INHERIT && !TextBufAppendKey(tb, L"Mode", ModeName(prog->mode))) return FALSE;
    if (prog->window != WINDOW_INHERIT && !TextBufAppendKey(tb, L"Window", WindowName(prog->window))) return FALSE;
    if (wcslen(prog->type) > 0 && !TextBufAppendKey(tb, L"Type", prog->type)) return FALSE;
    return TextBufAppend(tb, prog->extra);
}

// Save programs to the config file.
// The whole file image is built in memory and written with a single file write.
// The previous implementation issued one WritePrivateProfileStringW call per key,
// and each of those calls rewrites the complete file, which froze the UI for
// several seconds on every up/down click.
void SavePrograms() {
    // 1. Parse the file (which tokenizes its buffer) to learn which sections are managed
    IniFile ini = {0};
    WCHAR* parsedText = ReadTextFileW(g_iniPath);
    if (parsedText) IniParseText(&ini, parsedText);

    // 2. Copy everything the program does not manage
    TextBuf tb = {0};
    WCHAR* rawText = ReadTextFileW(g_iniPath);
    if (rawText && ini.entries) {
        CopyUnmanagedLines(&tb, rawText, &ini);
        HeapFree(GetProcessHeap(), 0, rawText);
    } else if (rawText) {
        HeapFree(GetProcessHeap(), 0, rawText);
    }

    // 3. The defaults, then one section per program in list order
    if (!AppendGeneralSection(&tb)) {
        TextBufFree(&tb);
        IniFree(&ini);
        return;
    }

    for (int i = 0; i < g_programCount; i++) {
        if (!AppendProgramSection(&tb, &g_programs[i])) {
            TextBufFree(&tb);
            IniFree(&ini);
            return;
        }
    }

    // 4. One single write
    WriteTextFileW(g_iniPath, tb.data, tb.len);
    TextBufFree(&tb);
    IniFree(&ini);
    IniStampNow();
}

// ---------------------------------------------------------------------------
// Persistent icon cache (F4Menu.icons.cache next to the INI)
//
// ExtractIconExW is by far the most expensive call on the launch path: it
// opens the icon source, decodes it and builds an HICON for every matched
// program and for every entry of the "更多程序" submenu.  The picture behind a
// given icon index only changes when the source file changes, so the decoded
// bitmaps are written to a small file next to the INI and reused by the next
// run: a right-click then reads one file instead of decoding a few dozen icons.
//
// An entry keeps the XOR colour bitmap and the AND mask the way GetIconInfo()
// + GetDIBits() hand them out (normalised to bottom-up rows) and rebuilds the
// icon with CreateIconIndirect(), so nothing about alpha or transparency is
// guessed and a rebuilt icon renders like a freshly extracted one.
//
// A missing, truncated or otherwise unusable cache file is not an error: the
// icons are decoded again and the file is rewritten at exit.
// ---------------------------------------------------------------------------

#define ICON_PERSIST_MAX_ENTRIES 256
#define ICON_PERSIST_MAX_BLOB    (1u << 20)      /* per icon   */
#define ICON_PERSIST_MAX_FILE    (16u << 20)     /* whole file */
#define ICON_PERSIST_MAGIC       "F4ICACH1"
#define ICON_PERSIST_VERSION     1u

typedef struct {
    WCHAR key[MAX_PATH_LEN]; /* "<expanded source>,<index>", NUL terminated */
    ULONGLONG srcSize;       /* size of the source file when it was decoded  */
    ULONGLONG srcTime;       /* last write time of the source file           */
    DWORD colorInfoSize;     /* BITMAPINFO (+ palette) of the colour bitmap  */
    DWORD colorBitsSize;     /* DIB bits of the colour bitmap                */
    DWORD maskInfoSize;      /* BITMAPINFO (+ palette) of the AND mask       */
    DWORD maskBitsSize;      /* DIB bits of the AND mask                     */
    BYTE* blob;              /* colorInfo | colorBits | maskInfo | maskBits  */
} IconPersistEntry;

static IconPersistEntry g_iconPersist[ICON_PERSIST_MAX_ENTRIES];
static int g_iconPersistCount = 0;
static BOOL g_iconPersistLoaded = FALSE;
static BOOL g_iconPersistDirty = FALSE;

static LONG AbsLong(LONG v) { return v < 0 ? -v : v; }

// Size of a BITMAPINFO header including what follows it: the three colour
// masks of BI_BITFIELDS (which is what GetDIBits reports for the 32-bpp
// bitmaps of icons on current Windows) or the palette of a low-colour DIB.
static DWORD DibInfoBytes(const BITMAPINFOHEADER* h) {
    DWORD header = h->biSize;
    DWORD colors = 0;

    if (header < sizeof(BITMAPINFOHEADER)) header = sizeof(BITMAPINFOHEADER);
    if (h->biCompression == BI_BITFIELDS && header <= sizeof(BITMAPINFOHEADER)) {
        return header + 3 * sizeof(RGBQUAD);
    }
    if (h->biBitCount > 0 && h->biBitCount <= 8) {
        colors = h->biClrUsed ? h->biClrUsed : (1u << h->biBitCount);
        if (colors > 256) colors = 256;
    }
    return header + colors * sizeof(RGBQUAD);
}

// Byte size of the DIB bits, computed from the geometry instead of trusting
// biSizeImage (which may be 0 for BI_RGB)
static DWORD DibBitsBytes(const BITMAPINFOHEADER* h) {
    ULONGLONG stride;
    ULONGLONG total;

    if (h->biWidth <= 0 || h->biBitCount == 0 || h->biBitCount > 32) return 0;
    if (AbsLong(h->biHeight) == 0 || AbsLong(h->biHeight) > 4096) return 0;

    stride = (((ULONGLONG)h->biWidth * h->biBitCount + 31u) / 32u) * 4u;
    total = stride * (ULONGLONG)AbsLong(h->biHeight);
    if (total == 0 || total > ICON_PERSIST_MAX_BLOB) return 0;
    return (DWORD)total;
}

// The file stores bottom-up rows whatever orientation the source DIB had, so a
// rebuilt section can be memcpy'd without guessing
static BOOL DibFlipRows(void* bits, const BITMAPINFOHEADER* h) {
    DWORD stride = (DWORD)((((ULONGLONG)h->biWidth * h->biBitCount + 31u) / 32u) * 4u);
    DWORD height = (DWORD)AbsLong(h->biHeight);
    BYTE* p = (BYTE*)bits;
    BYTE* tmp;
    DWORD i;

    if (stride == 0 || height < 2) return TRUE;
    tmp = (BYTE*)HeapAlloc(GetProcessHeap(), 0, stride);
    if (!tmp) return FALSE;

    for (i = 0; i < height / 2; i++) {
        BYTE* a = p + (size_t)i * stride;
        BYTE* b = p + (size_t)(height - 1 - i) * stride;
        CopyMemory(tmp, a, stride);
        CopyMemory(a, b, stride);
        CopyMemory(b, tmp, stride);
    }
    HeapFree(GetProcessHeap(), 0, tmp);
    return TRUE;
}

// Copy one bitmap into an owned DIB (header, palette, bits) with bottom-up
// rows.  The caller frees both results with HeapFree.
static BOOL CaptureDib(HDC hdc, HBITMAP hbm, LONG expectedHeight,
                       BITMAPINFO** outInfo, DWORD* outInfoSize,
                       void** outBits, DWORD* outBitsSize, int* stage) {
    BITMAPINFO* info;
    BITMAPINFOHEADER* hdr;
    void* bits = NULL;
    DWORD infoSize = 0;
    DWORD bitsSize = 0;
    UINT lines = 0;

    *outInfo = NULL;
    *outInfoSize = 0;
    *outBits = NULL;
    *outBitsSize = 0;
    *stage = 0;

    info = (BITMAPINFO*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                  sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD));
    if (!info) { *stage = 110; return FALSE; }
    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);

    // Query call: fills the header (and, for <= 8 bpp, the palette) in place
    GetDIBits(hdc, hbm, 0, 0, NULL, info, DIB_RGB_COLORS);
    hdr = &info->bmiHeader;
    if (hdr->biWidth <= 0 || hdr->biBitCount == 0 || hdr->biBitCount > 32) { *stage = 111; goto fail; }
    // BI_BITFIELDS is normal for 32-bpp icons: the three masks follow the
    // header and are kept in the cache entry, so CreateDIBSection can rebuild
    // the exact format.
    if (hdr->biCompression != BI_RGB && hdr->biCompression != BI_BITFIELDS) {
        *stage = 112; goto fail;
    }
    if (AbsLong(hdr->biHeight) != expectedHeight) { *stage = 113; goto fail; }

    lines = (UINT)AbsLong(hdr->biHeight);
    bitsSize = DibBitsBytes(hdr);
    if (lines == 0 || bitsSize == 0) { *stage = 114; goto fail; }

    // 64 spare bytes: GetDIBits must never be able to run past the buffer.
    // Zeroed as well, so a partial copy could not leave stale rows behind.
    bits = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size_t)bitsSize + 64);
    if (!bits) { *stage = 115; goto fail; }
    if (GetDIBits(hdc, hbm, 0, lines, bits, info, DIB_RGB_COLORS) != (int)lines) { *stage = 116; goto fail; }

    hdr = &info->bmiHeader;
    if (hdr->biHeight < 0) {
        if (!DibFlipRows(bits, hdr)) { *stage = 117; goto fail; }
        hdr->biHeight = -hdr->biHeight;
    }

    // CreateDIBSection wants the image size filled in for the stored header
    hdr->biSizeImage = bitsSize;
    infoSize = DibInfoBytes(hdr);
    if (infoSize < sizeof(BITMAPINFOHEADER) ||
        infoSize > sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD)) { *stage = 118; goto fail; }

    *outInfo = info;
    *outInfoSize = infoSize;
    *outBits = bits;
    *outBitsSize = bitsSize;
    return TRUE;

fail:
    if (g_timingOn) {
        TimingMark("icon: capture fail stage=%d w=%ld h=%ld bpp=%u comp=%lu expected=%ld",
                   *stage, (long)info->bmiHeader.biWidth, (long)info->bmiHeader.biHeight,
                   (unsigned)info->bmiHeader.biBitCount,
                   (unsigned long)info->bmiHeader.biCompression,
                   (long)expectedHeight);
    }
    if (bits) HeapFree(GetProcessHeap(), 0, bits);
    HeapFree(GetProcessHeap(), 0, info);
    return FALSE;
}

// Decode one HICON into a heap blob.  Any failure means "do not cache this
// icon"; the icon is simply decoded again next time.
static BOOL IconPersistEncode(HICON hIcon, const WCHAR* key,
                              ULONGLONG srcSize, ULONGLONG srcTime,
                              IconPersistEntry* out, int* stage) {
    ICONINFO ii;
    BITMAP bmColor;
    BITMAP bmMask;
    BITMAPINFO* colorInfo = NULL;
    BITMAPINFO* maskInfo = NULL;
    void* colorBits = NULL;
    void* maskBits = NULL;
    DWORD colorInfoSize = 0, colorBitsSize = 0, maskInfoSize = 0, maskBitsSize = 0;
    DWORD blobSize;
    BYTE* blob = NULL;
    HDC hdc = NULL;
    BOOL ok = FALSE;

    *stage = 1;
    ZeroMemory(&ii, sizeof ii);
    if (!GetIconInfo(hIcon, &ii)) { *stage = 1; return FALSE; }
    if (!ii.hbmColor || !ii.hbmMask) { *stage = 2; goto done; }   // monochrome icon: skip

    ZeroMemory(&bmColor, sizeof bmColor);
    ZeroMemory(&bmMask, sizeof bmMask);
    if (!GetObjectW(ii.hbmColor, sizeof bmColor, &bmColor)) { *stage = 3; goto done; }
    if (!GetObjectW(ii.hbmMask, sizeof bmMask, &bmMask)) { *stage = 4; goto done; }
    if (bmColor.bmWidth <= 0 || bmMask.bmWidth <= 0) { *stage = 5; goto done; }
    if (bmColor.bmWidth != bmMask.bmWidth || AbsLong(bmColor.bmHeight) != AbsLong(bmMask.bmHeight)) { *stage = 6; goto done; }

    hdc = GetDC(NULL);
    if (!hdc) { *stage = 7; goto done; }

    if (!CaptureDib(hdc, ii.hbmColor, AbsLong(bmColor.bmHeight),
                    &colorInfo, &colorInfoSize, &colorBits, &colorBitsSize, stage)) {
        *stage += 100;
        goto done;
    }
    if (!CaptureDib(hdc, ii.hbmMask, AbsLong(bmMask.bmHeight),
                    &maskInfo, &maskInfoSize, &maskBits, &maskBitsSize, stage)) {
        *stage += 200;
        goto done;
    }

    blobSize = colorInfoSize + colorBitsSize + maskInfoSize + maskBitsSize;
    if (blobSize < colorInfoSize || blobSize > ICON_PERSIST_MAX_BLOB) { *stage = 9; goto done; }
    blob = (BYTE*)HeapAlloc(GetProcessHeap(), 0, blobSize);
    if (!blob) { *stage = 10; goto done; }

    CopyMemory(blob, colorInfo, colorInfoSize);
    CopyMemory(blob + colorInfoSize, colorBits, colorBitsSize);
    CopyMemory(blob + colorInfoSize + colorBitsSize, maskInfo, maskInfoSize);
    CopyMemory(blob + colorInfoSize + colorBitsSize + maskInfoSize, maskBits, maskBitsSize);

    ZeroMemory(out, sizeof *out);
    wcscpy_s(out->key, MAX_PATH_LEN, key);
    out->srcSize = srcSize;
    out->srcTime = srcTime;
    out->colorInfoSize = colorInfoSize;
    out->colorBitsSize = colorBitsSize;
    out->maskInfoSize = maskInfoSize;
    out->maskBitsSize = maskBitsSize;
    out->blob = blob;
    blob = NULL;
    ok = TRUE;

done:
    if (blob) HeapFree(GetProcessHeap(), 0, blob);
    if (colorInfo) HeapFree(GetProcessHeap(), 0, colorInfo);
    if (colorBits) HeapFree(GetProcessHeap(), 0, colorBits);
    if (maskInfo) HeapFree(GetProcessHeap(), 0, maskInfo);
    if (maskBits) HeapFree(GetProcessHeap(), 0, maskBits);
    if (hdc) ReleaseDC(NULL, hdc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok;
}

// Rebuild an HICON from a cache entry.  The bitmaps are recreated as DIB
// sections in exactly the layout that was stored, so the icon comes back as a
// byte-for-byte copy of what GetIconInfo() once reported.
static HICON IconPersistDecode(const IconPersistEntry* e) {
    BITMAPINFO* colorInfo = (BITMAPINFO*)e->blob;
    BITMAPINFO* maskInfo;
    void* colorBitsDst = NULL;
    void* maskBitsDst = NULL;
    HBITMAP hbmColor = NULL;
    HBITMAP hbmMask = NULL;
    HICON hIcon = NULL;
    HDC hdc;
    ICONINFO ii;

    if (!e->blob) return NULL;
    maskInfo = (BITMAPINFO*)(e->blob + e->colorInfoSize + e->colorBitsSize);

    hdc = GetDC(NULL);
    if (!hdc) return NULL;

    hbmColor = CreateDIBSection(hdc, colorInfo, DIB_RGB_COLORS, &colorBitsDst, NULL, 0);
    if (!hbmColor) goto done;
    CopyMemory(colorBitsDst, e->blob + e->colorInfoSize, e->colorBitsSize);

    hbmMask = CreateDIBSection(hdc, maskInfo, DIB_RGB_COLORS, &maskBitsDst, NULL, 0);
    if (!hbmMask) goto done;
    CopyMemory(maskBitsDst,
               e->blob + e->colorInfoSize + e->colorBitsSize + e->maskInfoSize,
               e->maskBitsSize);

    ZeroMemory(&ii, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmColor = hbmColor;
    ii.hbmMask = hbmMask;
    hIcon = CreateIconIndirect(&ii);

done:
    if (hbmColor) DeleteObject(hbmColor);
    if (hbmMask) DeleteObject(hbmMask);
    if (hdc) ReleaseDC(NULL, hdc);
    return hIcon;
}

static void IconPersistRelease(void) {
    for (int i = 0; i < g_iconPersistCount; i++) {
        if (g_iconPersist[i].blob) HeapFree(GetProcessHeap(), 0, g_iconPersist[i].blob);
        g_iconPersist[i].blob = NULL;
    }
    g_iconPersistCount = 0;
}

// Bounds checked reader for the cache file
typedef struct {
    const BYTE* p;
    const BYTE* end;
    BOOL failed;
} IconCacheReader;

static BOOL CacheRead(IconCacheReader* r, void* dst, DWORD n) {
    if (r->failed) return FALSE;
    if (n > (DWORD)(r->end - r->p)) { r->failed = TRUE; return FALSE; }
    if (dst) CopyMemory(dst, r->p, n);
    r->p += n;
    return TRUE;
}

static BOOL CacheReadU32(IconCacheReader* r, DWORD* v) { return CacheRead(r, v, sizeof(DWORD)); }
static BOOL CacheReadU64(IconCacheReader* r, ULONGLONG* v) { return CacheRead(r, v, sizeof(ULONGLONG)); }

static void IconPersistLoad(void) {
    WCHAR path[MAX_PATH];
    HANDLE hFile;
    LARGE_INTEGER fileSize;
    BYTE* buf = NULL;
    DWORD size = 0, read = 0;
    IconCacheReader r;
    BYTE magic[8];
    DWORD version = 0, count = 0, i;
    double t0 = TimingBegin();

    if (g_iconPersistLoaded) return;
    g_iconPersistLoaded = TRUE;

    GetIconCachePath(path, MAX_PATH);
    if (g_timingOn) {
        TimingMark("icons: cache path resolved ms=%.3f", TimingNowMs() - t0);
        TimingMarkW("icons: cache path", path);
    }
    hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (g_timingOn) TimingMark("icons: no cache file (open failed)");
        return;
    }
    if (g_timingOn) TimingMark("icons: cache file opened");

    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 16 ||
        fileSize.QuadPart > ICON_PERSIST_MAX_FILE) {
        CloseHandle(hFile);
        if (g_timingOn) TimingMark("icons: cache ignored (size)");
        return;
    }
    size = (DWORD)fileSize.QuadPart;
    if (g_timingOn) {
        g_timing.iconCacheBytes = size;
        TimingMark("icons: cache size=%lu", (unsigned long)size);
    }
    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf) { CloseHandle(hFile); return; }

    if (!ReadFile(hFile, buf, size, &read, NULL) || read != size) {
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(hFile);
        if (g_timingOn) TimingMark("icons: cache read failed");
        return;
    }
    CloseHandle(hFile);

    if (g_timingOn) TimingMark("icons: cache bytes read");
    r.p = buf;
    r.end = buf + size;
    r.failed = FALSE;

    if (!CacheRead(&r, magic, sizeof magic) || memcmp(magic, ICON_PERSIST_MAGIC, sizeof magic) != 0)
        goto bad;
    if (!CacheReadU32(&r, &version) || version != ICON_PERSIST_VERSION) goto bad;
    if (!CacheReadU32(&r, &count) || count > ICON_PERSIST_MAX_ENTRIES) goto bad;

    for (i = 0; i < count; i++) {
        IconPersistEntry e;
        DWORD keyLen = 0;
        DWORD blobSize;

        ZeroMemory(&e, sizeof e);
        if (!CacheReadU32(&r, &keyLen) || keyLen == 0 || keyLen > MAX_PATH_LEN) goto bad;
        if (!CacheRead(&r, e.key, keyLen * sizeof(WCHAR))) goto bad;
        e.key[MAX_PATH_LEN - 1] = L'\0';
        if (!CacheReadU64(&r, &e.srcSize)) goto bad;
        if (!CacheReadU64(&r, &e.srcTime)) goto bad;
        if (!CacheReadU32(&r, &e.colorInfoSize)) goto bad;
        if (!CacheReadU32(&r, &e.colorBitsSize)) goto bad;
        if (!CacheReadU32(&r, &e.maskInfoSize)) goto bad;
        if (!CacheReadU32(&r, &e.maskBitsSize)) goto bad;

        blobSize = e.colorInfoSize + e.colorBitsSize + e.maskInfoSize + e.maskBitsSize;
        if (blobSize < e.colorInfoSize || blobSize > ICON_PERSIST_MAX_BLOB) goto bad;
        if (e.colorInfoSize < sizeof(BITMAPINFOHEADER) || e.maskInfoSize < sizeof(BITMAPINFOHEADER)) goto bad;

        e.blob = (BYTE*)HeapAlloc(GetProcessHeap(), 0, blobSize);
        if (!e.blob) goto bad;
        if (!CacheRead(&r, e.blob, blobSize)) {
            HeapFree(GetProcessHeap(), 0, e.blob);
            goto bad;
        }

        g_iconPersist[g_iconPersistCount++] = e;
    }

    if (g_timingOn) {
        g_timing.iconCacheEntries = g_iconPersistCount;
        TimingMark("icons: cache loaded entries=%d bytes=%lu ms=%.3f",
                   g_iconPersistCount, (unsigned long)size, TimingNowMs() - t0);
    }

    HeapFree(GetProcessHeap(), 0, buf);
    return;

bad:
    IconPersistRelease();
    HeapFree(GetProcessHeap(), 0, buf);
    if (g_timingOn) TimingMark("icons: cache discarded (damaged)");
}

// Returns a fresh HICON for a cache hit, or NULL when the entry is missing,
// stale or cannot be rebuilt
static HICON IconPersistGet(const WCHAR* key, ULONGLONG srcSize, ULONGLONG srcTime) {
    int i;

    IconPersistLoad();
    for (i = 0; i < g_iconPersistCount; i++) {
        if (g_iconPersist[i].srcSize != srcSize || g_iconPersist[i].srcTime != srcTime) continue;
        if (_wcsicmp(g_iconPersist[i].key, key) != 0) continue;
        if (g_timingOn) {
            double t0 = TimingNowMs();
            HICON hIcon = IconPersistDecode(&g_iconPersist[i]);

            g_timing.iconDecodeMs += TimingNowMs() - t0;
            return hIcon;
        }
        return IconPersistDecode(&g_iconPersist[i]);
    }
    return NULL;
}

static void IconPersistPut(const WCHAR* key, ULONGLONG srcSize, ULONGLONG srcTime, HICON hIcon) {
    IconPersistEntry entry;
    int i;
    int stage = 0;

    IconPersistLoad();
    ZeroMemory(&entry, sizeof entry);
    if (!IconPersistEncode(hIcon, key, srcSize, srcTime, &entry, &stage)) {
        if (g_timingOn) {
            g_timing.iconEncodeFailed++;
            TimingMark("icon: cache encode failed stage=%d", stage);
            TimingMarkW("icon: cache encode key", key);
        }
        return;
    }

    for (i = 0; i < g_iconPersistCount; i++) {
        if (_wcsicmp(g_iconPersist[i].key, key) != 0) continue;
        HeapFree(GetProcessHeap(), 0, g_iconPersist[i].blob);
        g_iconPersist[i] = entry;
        g_iconPersistDirty = TRUE;
        if (g_timingOn) g_timing.iconPuts++;
        return;
    }

    if (g_iconPersistCount >= ICON_PERSIST_MAX_ENTRIES) {
        HeapFree(GetProcessHeap(), 0, entry.blob);
        return;
    }
    g_iconPersist[g_iconPersistCount++] = entry;
    g_iconPersistDirty = TRUE;
    if (g_timingOn) g_timing.iconPuts++;
}

// Bounds checked writer
typedef struct {
    BYTE* p;
    BYTE* end;
    BOOL failed;
} IconCacheWriter;

static BOOL CacheWrite(IconCacheWriter* w, const void* src, DWORD n) {
    if (w->failed) return FALSE;
    if (n > (DWORD)(w->end - w->p)) { w->failed = TRUE; return FALSE; }
    CopyMemory(w->p, src, n);
    w->p += n;
    return TRUE;
}

static BOOL CacheWriteU32(IconCacheWriter* w, DWORD v) { return CacheWrite(w, &v, sizeof(DWORD)); }
static BOOL CacheWriteU64(IconCacheWriter* w, ULONGLONG v) { return CacheWrite(w, &v, sizeof(ULONGLONG)); }

// Called once on the way out of both modes; writes through a temporary file so
// a second F4Menu instance (or a crash) can never leave a half written cache
static void IconPersistSave(void) {
    WCHAR path[MAX_PATH];
    WCHAR tmpPath[MAX_PATH];
    BYTE* buf = NULL;
    size_t total = 16;
    IconCacheWriter w;
    int i;
    HANDLE hFile;
    DWORD written = 0;
    BOOL ok = FALSE;
    double t0 = TimingBegin();

    if (!g_iconPersistDirty || g_iconPersistCount == 0) return;
    g_iconPersistDirty = FALSE;

    for (i = 0; i < g_iconPersistCount; i++) {
        const IconPersistEntry* e = &g_iconPersist[i];
        DWORD keyLen = (DWORD)(wcslen(e->key) + 1);
        total += 4 + (size_t)keyLen * sizeof(WCHAR) + 8 + 8 + 16
               + (size_t)e->colorInfoSize + e->colorBitsSize + e->maskInfoSize + e->maskBitsSize;
    }
    if (total > ICON_PERSIST_MAX_FILE) return;

    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, total);
    if (!buf) return;

    w.p = buf;
    w.end = buf + total;
    w.failed = FALSE;

    ok = CacheWrite(&w, ICON_PERSIST_MAGIC, 8)
      && CacheWriteU32(&w, ICON_PERSIST_VERSION)
      && CacheWriteU32(&w, (DWORD)g_iconPersistCount);

    for (i = 0; ok && i < g_iconPersistCount; i++) {
        const IconPersistEntry* e = &g_iconPersist[i];
        DWORD keyLen = (DWORD)(wcslen(e->key) + 1);

        ok = CacheWriteU32(&w, keyLen)
          && CacheWrite(&w, e->key, keyLen * sizeof(WCHAR))
          && CacheWriteU64(&w, e->srcSize)
          && CacheWriteU64(&w, e->srcTime)
          && CacheWriteU32(&w, e->colorInfoSize)
          && CacheWriteU32(&w, e->colorBitsSize)
          && CacheWriteU32(&w, e->maskInfoSize)
          && CacheWriteU32(&w, e->maskBitsSize)
          && CacheWrite(&w, e->blob, e->colorInfoSize)
          && CacheWrite(&w, e->blob + e->colorInfoSize, e->colorBitsSize)
          && CacheWrite(&w, e->blob + e->colorInfoSize + e->colorBitsSize, e->maskInfoSize)
          && CacheWrite(&w, e->blob + e->colorInfoSize + e->colorBitsSize + e->maskInfoSize,
                        e->maskBitsSize);
    }
    ok = ok && (w.p == w.end) && !w.failed;
    if (!ok) {
        HeapFree(GetProcessHeap(), 0, buf);
        return;
    }

    GetIconCachePath(path, MAX_PATH);
    wcscpy_s(tmpPath, MAX_PATH, path);
    wcscat_s(tmpPath, MAX_PATH, L".tmp");

    hFile = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        BOOL wrote = WriteFile(hFile, buf, (DWORD)total, &written, NULL) && written == (DWORD)total;
        CloseHandle(hFile);
        if (wrote && MoveFileExW(tmpPath, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            /* cache is in place */
        } else {
            DeleteFileW(tmpPath);
        }
    }

    HeapFree(GetProcessHeap(), 0, buf);

    if (g_timingOn) {
        TimingMark("icons: cache saved entries=%d bytes=%lu ms=%.3f",
                   g_iconPersistCount, (unsigned long)total, TimingSpan(t0, NULL));
    }
}

// ---------------------------------------------------------------------------
// Menu bitmap cache (F4Menu.menu.cache)
//
// The popup needs an HBITMAP, not an HICON.  Without this cache every launch
// builds a HICON (either decoding a persistent icon cache entry or calling
// ExtractIconExW), draws it into a compatible bitmap and then throws the icon
// away.  The rendered bitmap only depends on the icon source and the menu
// size, so the exact bitmap is stored as a DIB and handed back with
// CreateDIBitmap() - the launch path then reads one small file and creates the
// bitmap directly, skipping the icon decode and the drawing.
// ---------------------------------------------------------------------------

#define MENU_CACHE_MAX_ENTRIES 256
#define MENU_CACHE_MAX_BLOB    (1u << 20)
#define MENU_CACHE_MAX_FILE    (8u << 20)
#define MENU_CACHE_MAGIC       "F4MNCAC1"
#define MENU_CACHE_VERSION     1u

typedef struct {
    WCHAR key[MAX_PATH_LEN];   /* canonical "<source>,<index>", shared with the icon cache */
    ULONGLONG srcSize;
    ULONGLONG srcTime;
    DWORD width;
    DWORD height;
    DWORD infoSize;
    DWORD bitsSize;
    BYTE* blob;                /* BITMAPINFO (+ palette/masks) | bits */
} MenuCacheEntry;

static MenuCacheEntry g_menuCache[MENU_CACHE_MAX_ENTRIES];
static int g_menuCacheCount = 0;
static BOOL g_menuCacheLoaded = FALSE;
static BOOL g_menuCacheDirty = FALSE;

static void MenuCacheRelease(void) {
    int i;

    for (i = 0; i < g_menuCacheCount; i++) {
        if (g_menuCache[i].blob) HeapFree(GetProcessHeap(), 0, g_menuCache[i].blob);
        g_menuCache[i].blob = NULL;
    }
    g_menuCacheCount = 0;
}

// A missing, truncated or damaged cache file is not an error: the bitmaps are
// rendered again and the file is rewritten at exit.
static void MenuCacheLoad(void) {
    WCHAR path[MAX_PATH];
    HANDLE hFile;
    LARGE_INTEGER fileSize;
    BYTE* buf = NULL;
    DWORD size = 0, read = 0;
    IconCacheReader r;
    BYTE magic[8];
    DWORD version = 0, count = 0, i;
    double t0 = TimingBegin();

    if (g_menuCacheLoaded) return;
    g_menuCacheLoaded = TRUE;

    GetMenuCachePath(path, MAX_PATH);
    hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return;

    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 16 ||
        fileSize.QuadPart > MENU_CACHE_MAX_FILE) {
        CloseHandle(hFile);
        return;
    }
    size = (DWORD)fileSize.QuadPart;
    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf) { CloseHandle(hFile); return; }
    if (!ReadFile(hFile, buf, size, &read, NULL) || read != size) {
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(hFile);
        return;
    }
    CloseHandle(hFile);

    r.p = buf;
    r.end = buf + size;
    r.failed = FALSE;

    if (!CacheRead(&r, magic, sizeof magic) || memcmp(magic, MENU_CACHE_MAGIC, sizeof magic) != 0)
        goto bad;
    if (!CacheReadU32(&r, &version) || version != MENU_CACHE_VERSION) goto bad;
    if (!CacheReadU32(&r, &count) || count > MENU_CACHE_MAX_ENTRIES) goto bad;

    for (i = 0; i < count; i++) {
        MenuCacheEntry e;
        DWORD keyLen = 0;
        DWORD blobSize;

        ZeroMemory(&e, sizeof e);
        if (!CacheReadU32(&r, &keyLen) || keyLen == 0 || keyLen > MAX_PATH_LEN) goto bad;
        if (!CacheRead(&r, e.key, keyLen * sizeof(WCHAR))) goto bad;
        e.key[MAX_PATH_LEN - 1] = L'\0';
        if (!CacheReadU64(&r, &e.srcSize)) goto bad;
        if (!CacheReadU64(&r, &e.srcTime)) goto bad;
        if (!CacheReadU32(&r, &e.width)) goto bad;
        if (!CacheReadU32(&r, &e.height)) goto bad;
        if (!CacheReadU32(&r, &e.infoSize)) goto bad;
        if (!CacheReadU32(&r, &e.bitsSize)) goto bad;

        if (e.width == 0 || e.width > 4096 || e.height == 0 || e.height > 4096) goto bad;
        if (e.infoSize < sizeof(BITMAPINFOHEADER) || e.infoSize > MENU_CACHE_MAX_BLOB) goto bad;
        if (e.bitsSize == 0 || e.bitsSize > MENU_CACHE_MAX_BLOB) goto bad;
        blobSize = e.infoSize + e.bitsSize;
        if (blobSize < e.infoSize || blobSize > MENU_CACHE_MAX_BLOB) goto bad;

        e.blob = (BYTE*)HeapAlloc(GetProcessHeap(), 0, blobSize);
        if (!e.blob) goto bad;
        if (!CacheRead(&r, e.blob, e.infoSize) ||
            !CacheRead(&r, e.blob + e.infoSize, e.bitsSize)) {
            HeapFree(GetProcessHeap(), 0, e.blob);
            goto bad;
        }
        if (DibBitsBytes((const BITMAPINFOHEADER*)e.blob) != e.bitsSize) {
            HeapFree(GetProcessHeap(), 0, e.blob);
            goto bad;
        }

        g_menuCache[g_menuCacheCount++] = e;
    }

    if (g_timingOn) {
        g_timing.menuCacheEntries = g_menuCacheCount;
        g_timing.menuCacheBytes = size;
        TimingMark("menu: cache loaded entries=%d bytes=%lu ms=%.3f",
                   g_menuCacheCount, (unsigned long)size, TimingNowMs() - t0);
    }

    HeapFree(GetProcessHeap(), 0, buf);
    return;

bad:
    MenuCacheRelease();
    HeapFree(GetProcessHeap(), 0, buf);
    if (g_timingOn) TimingMark("menu: cache discarded (damaged)");
}

static HBITMAP MenuCacheDecode(const MenuCacheEntry* e) {
    BITMAPINFO* info;
    HDC hdc;
    HBITMAP hBitmap;

    if (!e->blob || e->infoSize < sizeof(BITMAPINFOHEADER)) return NULL;
    info = (BITMAPINFO*)e->blob;

    hdc = GetDC(NULL);
    if (!hdc) return NULL;
    hBitmap = CreateDIBitmap(hdc, &info->bmiHeader, CBM_INIT,
                             e->blob + e->infoSize, info, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdc);
    return hBitmap;
}

// Returns a bitmap for a cache hit, or NULL when the entry is missing/stale.
static HBITMAP MenuCacheGet(const WCHAR* key, ULONGLONG srcSize, ULONGLONG srcTime,
                            DWORD width, DWORD height) {
    int i;
    double t0;

    MenuCacheLoad();
    for (i = 0; i < g_menuCacheCount; i++) {
        const MenuCacheEntry* e = &g_menuCache[i];

        if (e->width != width || e->height != height) continue;
        if (e->srcSize != srcSize || e->srcTime != srcTime) continue;
        if (_wcsicmp(e->key, key) != 0) continue;

        t0 = TimingBegin();
        {
            HBITMAP hBitmap = MenuCacheDecode(e);
            if (!hBitmap) continue;    // damaged entry: treat as a miss
            if (g_timingOn) {
                g_timing.menuCacheHits++;
                g_timing.menuBitmapDecodeMs += TimingNowMs() - t0;
            }
            return hBitmap;
        }
    }
    if (g_timingOn) g_timing.menuCacheMisses++;
    return NULL;
}

// Capture the finished menu bitmap as a DIB.  CaptureDib() stores the rows the
// way GetDIBits hands them out, which is exactly what CreateDIBitmap() expects,
// so a rebuilt bitmap is pixel-identical to the drawn one.
static void MenuCachePut(const WCHAR* key, ULONGLONG srcSize, ULONGLONG srcTime,
                         DWORD width, DWORD height, HBITMAP hBitmap) {
    MenuCacheEntry entry;
    BITMAPINFO* info = NULL;
    void* bits = NULL;
    DWORD infoSize = 0, bitsSize = 0;
    BITMAP bm;
    HDC hdc;
    int stage = 0;
    int i;

    if (!hBitmap) return;
    MenuCacheLoad();
    if (!GetObjectW(hBitmap, sizeof bm, &bm)) return;
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0) return;

    hdc = GetDC(NULL);
    if (!hdc) return;
    ZeroMemory(&entry, sizeof entry);
    if (!CaptureDib(hdc, hBitmap, bm.bmHeight, &info, &infoSize, &bits, &bitsSize, &stage)) {
        ReleaseDC(NULL, hdc);
        if (g_timingOn) TimingMark("menu: bitmap capture failed stage=%d", stage);
        return;
    }
    ReleaseDC(NULL, hdc);

    entry.blob = (BYTE*)HeapAlloc(GetProcessHeap(), 0, (size_t)infoSize + bitsSize);
    if (!entry.blob) {
        HeapFree(GetProcessHeap(), 0, info);
        HeapFree(GetProcessHeap(), 0, bits);
        return;
    }
    CopyMemory(entry.blob, info, infoSize);
    CopyMemory(entry.blob + infoSize, bits, bitsSize);
    HeapFree(GetProcessHeap(), 0, info);
    HeapFree(GetProcessHeap(), 0, bits);

    wcscpy_s(entry.key, MAX_PATH_LEN, key);
    entry.srcSize = srcSize;
    entry.srcTime = srcTime;
    entry.width = width;
    entry.height = height;
    entry.infoSize = infoSize;
    entry.bitsSize = bitsSize;

    for (i = 0; i < g_menuCacheCount; i++) {
        if (g_menuCache[i].width != width || g_menuCache[i].height != height) continue;
        if (_wcsicmp(g_menuCache[i].key, entry.key) != 0) continue;
        /* keep the first slot and replace its content */
        if (g_menuCache[i].blob) HeapFree(GetProcessHeap(), 0, g_menuCache[i].blob);
        g_menuCache[i] = entry;
        g_menuCacheDirty = TRUE;
        return;
    }

    if (g_menuCacheCount >= MENU_CACHE_MAX_ENTRIES) {
        /* No room: drop the entry instead of growing without bound. */
        HeapFree(GetProcessHeap(), 0, entry.blob);
        return;
    }
    g_menuCache[g_menuCacheCount++] = entry;
    g_menuCacheDirty = TRUE;
}

// Called once on the way out; writes through a temporary file so a second
// instance or a crash can never leave a half written cache.
static void MenuCacheSave(void) {
    WCHAR path[MAX_PATH];
    WCHAR tmpPath[MAX_PATH];
    BYTE* buf = NULL;
    size_t total = 16;
    int i;
    HANDLE hFile;
    DWORD written = 0;
    BOOL ok = FALSE;
    double t0 = TimingBegin();

    if (!g_menuCacheDirty || g_menuCacheCount == 0) return;
    g_menuCacheDirty = FALSE;

    for (i = 0; i < g_menuCacheCount; i++) {
        const MenuCacheEntry* e = &g_menuCache[i];
        total += 4 + (size_t)(wcslen(e->key) + 1) * sizeof(WCHAR)
               + 8 + 8 + 16 + (size_t)e->infoSize + e->bitsSize;
    }
    if (total > MENU_CACHE_MAX_FILE) return;

    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, total);
    if (!buf) return;

    {
        IconCacheWriter w;
        w.p = buf;
        w.end = buf + total;
        w.failed = FALSE;

        ok = CacheWrite(&w, MENU_CACHE_MAGIC, 8)
          && CacheWriteU32(&w, MENU_CACHE_VERSION)
          && CacheWriteU32(&w, (DWORD)g_menuCacheCount);

        for (i = 0; ok && i < g_menuCacheCount; i++) {
            const MenuCacheEntry* e = &g_menuCache[i];
            DWORD keyLen = (DWORD)(wcslen(e->key) + 1);

            ok = CacheWriteU32(&w, keyLen)
              && CacheWrite(&w, e->key, keyLen * sizeof(WCHAR))
              && CacheWriteU64(&w, e->srcSize)
              && CacheWriteU64(&w, e->srcTime)
              && CacheWriteU32(&w, e->width)
              && CacheWriteU32(&w, e->height)
              && CacheWriteU32(&w, e->infoSize)
              && CacheWriteU32(&w, e->bitsSize)
              && CacheWrite(&w, e->blob, e->infoSize)
              && CacheWrite(&w, e->blob + e->infoSize, e->bitsSize);
        }
        ok = ok && (w.p == w.end) && !w.failed;
    }
    if (!ok) {
        HeapFree(GetProcessHeap(), 0, buf);
        return;
    }

    GetMenuCachePath(path, MAX_PATH);
    wcscpy_s(tmpPath, MAX_PATH, path);
    wcscat_s(tmpPath, MAX_PATH, L".tmp");

    hFile = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        BOOL wrote = WriteFile(hFile, buf, (DWORD)total, &written, NULL) && written == (DWORD)total;
        CloseHandle(hFile);
        if (wrote && MoveFileExW(tmpPath, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            /* cache is in place */
        } else {
            DeleteFileW(tmpPath);
        }
    }

    HeapFree(GetProcessHeap(), 0, buf);

    if (g_timingOn) {
        TimingMark("menu: cache saved entries=%d bytes=%lu ms=%.3f",
                   g_menuCacheCount, (unsigned long)total, TimingSpan(t0, NULL));
    }
}

// ---------------------------------------------------------------------------
// Resolved-command cache (F4Menu.paths.cache)
//
// Resolving a command line is not free: SplitCommandLine probes every prefix
// that could be a path, ResolveBareCommand may scan the whole PATH/PATHEXT
// list, and $(...) starts a command interpreter.  Config mode and the "more
// programs" submenu resolve every program, so the answer is stored on disk:
// the key is the environment-expanded Path/Icon text (a %VAR% change therefore
// invalidates the entry), the directory context is fingerprinted separately,
// and a resolved path is only trusted for a while (12 hours when it named an
// existing file, 10 minutes when the search found nothing - an app that gets
// installed later should show up soon).  A raw INI edit changes the key, so no
// separate INI timestamp is needed.
// ---------------------------------------------------------------------------

#define PATH_CACHE_MAX_ENTRIES 128
#define PATH_CACHE_MAX_FILE    (2u << 20)
#define PATH_CACHE_MAGIC       "F4PTHC01"
#define PATH_CACHE_VERSION     1u
#define PATH_CACHE_FOUND_TTL   (12ull * 60 * 60 * 1000)   /* ms */
#define PATH_CACHE_MISS_TTL    (10ull * 60 * 1000)        /* ms */
#define TICKS_PER_MS           10000ull

typedef struct {
    WCHAR envPath[MAX_COMMAND_LEN];   /* Path with %ENV% expanded, $(...) intact */
    WCHAR envIcon[MAX_PATH_LEN];
    WCHAR resProgram[MAX_PATH_LEN];
    WCHAR resArgs[MAX_PARAM_LEN];
    WCHAR resIcon[MAX_PATH_LEN];
    BOOL existed;
    ULONGLONG stamp;                  /* system time in 100 ns units */
} PathCacheEntry;

static PathCacheEntry g_pathCache[PATH_CACHE_MAX_ENTRIES];
static int g_pathCacheCount = 0;
static BOOL g_pathCacheLoaded = FALSE;
static BOOL g_pathCacheDirty = FALSE;
static ULONG g_pathCacheFingerprint = 0;

static ULONGLONG CacheNowTicks(void) {
    FILETIME ft;
    ULARGE_INTEGER v;

    GetSystemTimeAsFileTime(&ft);
    v.LowPart = ft.dwLowDateTime;
    v.HighPart = ft.dwHighDateTime;
    return v.QuadPart;
}

static ULONG PathCacheHashText(ULONG h, const WCHAR* text) {
    if (!text) return h;
    while (*text) {
        h ^= (ULONG)(unsigned short)(*text);
        h *= 16777619u;      /* FNV-1a */
        text++;
    }
    h ^= 0xFFu;
    h *= 16777619u;
    return h;
}

static ULONG PathCacheHashEnv(ULONG h, const WCHAR* name) {
    WCHAR value[512];      /* not "small": the old Windows headers define that as char */
    WCHAR* big;
    DWORD len = GetEnvironmentVariableW(name, value, 512);

    if (len == 0) return h;
    if (len < 512) return PathCacheHashText(h, value);

    big = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((size_t)len + 1) * sizeof(WCHAR));
    if (!big) return h;
    if (GetEnvironmentVariableW(name, big, len + 1) > 0) h = PathCacheHashText(h, big);
    HeapFree(GetProcessHeap(), 0, big);
    return h;
}

// Everything except the command text itself that can change what a bare name
// resolves to: PATH/PATHEXT, the program directory and the current directory
// are the places the search looks in, and the system directories follow the
// environment.
static ULONG PathCacheFingerprint(void) {
    ULONG h = 2166136261u;
    WCHAR buf[MAX_PATH];

    h = PathCacheHashEnv(h, L"PATH");
    h = PathCacheHashEnv(h, L"PATHEXT");
    h = PathCacheHashEnv(h, L"SystemRoot");

    GetModuleFileNameW(NULL, buf, MAX_PATH);
    h = PathCacheHashText(h, buf);
    if (GetCurrentDirectoryW(MAX_PATH, buf)) h = PathCacheHashText(h, buf);
    if (GetSystemDirectoryW(buf, MAX_PATH)) h = PathCacheHashText(h, buf);
    if (GetWindowsDirectoryW(buf, MAX_PATH)) h = PathCacheHashText(h, buf);
    return h;
}

static void PathCacheRelease(void) {
    g_pathCacheCount = 0;
}

static BOOL PathCacheReadString(IconCacheReader* r, WCHAR* dst, DWORD maxChars) {
    DWORD len = 0;

    if (!CacheReadU32(r, &len)) return FALSE;
    if (len == 0 || len > maxChars) return FALSE;
    if (!CacheRead(r, dst, len * sizeof(WCHAR))) return FALSE;
    dst[len - 1] = L'\0';    /* the writer stores the terminator as last char */
    return TRUE;
}

// A missing or stale cache file is not an error: the commands are resolved
// again and the file is rewritten at exit.
static void PathCacheLoad(void) {
    WCHAR path[MAX_PATH];
    HANDLE hFile;
    LARGE_INTEGER fileSize;
    BYTE* buf = NULL;
    DWORD size = 0, read = 0;
    IconCacheReader r;
    BYTE magic[8];
    DWORD version = 0, count = 0, i;
    ULONG fingerprint = 0;
    double t0 = TimingBegin();

    if (g_pathCacheLoaded) return;
    g_pathCacheLoaded = TRUE;
    g_pathCacheFingerprint = PathCacheFingerprint();

    GetPathCachePath(path, MAX_PATH);
    hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return;

    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 24 ||
        fileSize.QuadPart > PATH_CACHE_MAX_FILE) {
        CloseHandle(hFile);
        return;
    }
    size = (DWORD)fileSize.QuadPart;
    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf) { CloseHandle(hFile); return; }
    if (!ReadFile(hFile, buf, size, &read, NULL) || read != size) {
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(hFile);
        return;
    }
    CloseHandle(hFile);

    r.p = buf;
    r.end = buf + size;
    r.failed = FALSE;

    if (!CacheRead(&r, magic, sizeof magic) || memcmp(magic, PATH_CACHE_MAGIC, sizeof magic) != 0)
        goto bad;
    if (!CacheReadU32(&r, &version) || version != PATH_CACHE_VERSION) goto bad;
    if (!CacheReadU32(&r, &fingerprint)) goto bad;
    if (fingerprint != g_pathCacheFingerprint) {
        /* PATH/PATHEXT/directory context changed: start from scratch. */
        HeapFree(GetProcessHeap(), 0, buf);
        if (g_timingOn) TimingMark("paths: cache fingerprint changed, ignored");
        return;
    }
    if (!CacheReadU32(&r, &count) || count > PATH_CACHE_MAX_ENTRIES) goto bad;

    for (i = 0; i < count; i++) {
        PathCacheEntry e;
        DWORD existed = 0;

        ZeroMemory(&e, sizeof e);
        if (!PathCacheReadString(&r, e.envPath, MAX_COMMAND_LEN)) goto bad;
        if (!PathCacheReadString(&r, e.envIcon, MAX_PATH_LEN)) goto bad;
        if (!PathCacheReadString(&r, e.resProgram, MAX_PATH_LEN)) goto bad;
        if (!PathCacheReadString(&r, e.resArgs, MAX_PARAM_LEN)) goto bad;
        if (!PathCacheReadString(&r, e.resIcon, MAX_PATH_LEN)) goto bad;
        if (!CacheReadU32(&r, &existed)) goto bad;
        if (!CacheReadU64(&r, &e.stamp)) goto bad;
        e.existed = existed ? TRUE : FALSE;

        g_pathCache[g_pathCacheCount++] = e;
    }

    if (g_timingOn) {
        g_timing.pathCacheEntries = g_pathCacheCount;
        TimingMark("paths: cache loaded entries=%d bytes=%lu ms=%.3f",
                   g_pathCacheCount, (unsigned long)size, TimingNowMs() - t0);
    }

    HeapFree(GetProcessHeap(), 0, buf);
    return;

bad:
    PathCacheRelease();
    HeapFree(GetProcessHeap(), 0, buf);
    if (g_timingOn) TimingMark("paths: cache discarded (damaged)");
}

// Fill prog->resolved* from the cache when a matching, still fresh entry exists.
static BOOL PathCacheGet(const WCHAR* envPath, const WCHAR* envIcon, ProgramConfig* prog) {
    int i;
    ULONGLONG now;

    PathCacheLoad();
    now = CacheNowTicks();

    for (i = 0; i < g_pathCacheCount; i++) {
        const PathCacheEntry* e = &g_pathCache[i];
        ULONGLONG ttl;

        if (wcscmp(e->envPath, envPath) != 0 || wcscmp(e->envIcon, envIcon) != 0) continue;

        ttl = (e->existed ? PATH_CACHE_FOUND_TTL : PATH_CACHE_MISS_TTL) * TICKS_PER_MS;
        if (now < e->stamp || now - e->stamp > ttl) {
            /* stale: resolve again (and overwrite the entry) */
            if (g_timingOn) g_timing.pathCacheMisses++;
            return FALSE;
        }

        // A resolved value still holding "$(" was written by a version that
        // cached a failed substitution: treat it as a miss and resolve again
        if (wcsstr(e->resProgram, L"$(") || wcsstr(e->resIcon, L"$(")) continue;

        wcscpy_s(prog->resolvedProgram, MAX_PATH_LEN, e->resProgram);
        wcscpy_s(prog->resolvedArgs, MAX_PARAM_LEN, e->resArgs);
        wcscpy_s(prog->resolvedIcon, MAX_PATH_LEN, e->resIcon);
        prog->resolved = TRUE;
        if (g_timingOn) g_timing.pathCacheHits++;
        return TRUE;
    }

    if (g_timingOn) g_timing.pathCacheMisses++;
    return FALSE;
}

static void PathCachePut(const WCHAR* envPath, const WCHAR* envIcon, const ProgramConfig* prog) {
    PathCacheEntry entry;
    int i;

    PathCacheLoad();
    ZeroMemory(&entry, sizeof entry);
    wcscpy_s(entry.envPath, MAX_COMMAND_LEN, envPath);
    wcscpy_s(entry.envIcon, MAX_PATH_LEN, envIcon);
    wcscpy_s(entry.resProgram, MAX_PATH_LEN, prog->resolvedProgram);
    wcscpy_s(entry.resArgs, MAX_PARAM_LEN, prog->resolvedArgs);
    wcscpy_s(entry.resIcon, MAX_PATH_LEN, prog->resolvedIcon);
    entry.existed = (prog->resolvedProgram[0] && PathExists(prog->resolvedProgram));
    entry.stamp = CacheNowTicks();

    for (i = 0; i < g_pathCacheCount; i++) {
        if (wcscmp(g_pathCache[i].envPath, entry.envPath) != 0) continue;
        if (wcscmp(g_pathCache[i].envIcon, entry.envIcon) != 0) continue;
        g_pathCache[i] = entry;
        g_pathCacheDirty = TRUE;
        return;
    }

    if (g_pathCacheCount >= PATH_CACHE_MAX_ENTRIES) {
        /* Replace the oldest entry instead of growing without bound. */
        int oldest = 0;
        for (i = 1; i < g_pathCacheCount; i++) {
            if (g_pathCache[i].stamp < g_pathCache[oldest].stamp) oldest = i;
        }
        g_pathCache[oldest] = entry;
        g_pathCacheDirty = TRUE;
        return;
    }

    g_pathCache[g_pathCacheCount++] = entry;
    g_pathCacheDirty = TRUE;
}

// Called once on the way out; writes through a temporary file so a second
// instance or a crash can never leave a half written cache.
static void PathCacheSave(void) {
    WCHAR path[MAX_PATH];
    WCHAR tmpPath[MAX_PATH];
    BYTE* buf = NULL;
    size_t total = 20;
    int i;
    HANDLE hFile;
    DWORD written = 0;
    BOOL ok = FALSE;
    double t0 = TimingBegin();

    if (!g_pathCacheDirty || g_pathCacheCount == 0) return;
    g_pathCacheDirty = FALSE;

    g_pathCacheFingerprint = PathCacheFingerprint();

    for (i = 0; i < g_pathCacheCount; i++) {
        const PathCacheEntry* e = &g_pathCache[i];
        total += 5 * 4 + 4 + 8
               + (size_t)(wcslen(e->envPath) + 1) * sizeof(WCHAR)
               + (size_t)(wcslen(e->envIcon) + 1) * sizeof(WCHAR)
               + (size_t)(wcslen(e->resProgram) + 1) * sizeof(WCHAR)
               + (size_t)(wcslen(e->resArgs) + 1) * sizeof(WCHAR)
               + (size_t)(wcslen(e->resIcon) + 1) * sizeof(WCHAR);
    }
    if (total > PATH_CACHE_MAX_FILE) return;

    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, total);
    if (!buf) return;

    {
        IconCacheWriter w;
        w.p = buf;
        w.end = buf + total;
        w.failed = FALSE;

        ok = CacheWrite(&w, PATH_CACHE_MAGIC, 8)
          && CacheWriteU32(&w, PATH_CACHE_VERSION)
          && CacheWriteU32(&w, g_pathCacheFingerprint)
          && CacheWriteU32(&w, (DWORD)g_pathCacheCount);

        for (i = 0; ok && i < g_pathCacheCount; i++) {
            const PathCacheEntry* e = &g_pathCache[i];
            DWORD len;

            len = (DWORD)(wcslen(e->envPath) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->envPath, len * sizeof(WCHAR));
            if (!ok) break;
            len = (DWORD)(wcslen(e->envIcon) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->envIcon, len * sizeof(WCHAR));
            if (!ok) break;
            len = (DWORD)(wcslen(e->resProgram) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->resProgram, len * sizeof(WCHAR));
            if (!ok) break;
            len = (DWORD)(wcslen(e->resArgs) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->resArgs, len * sizeof(WCHAR));
            if (!ok) break;
            len = (DWORD)(wcslen(e->resIcon) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->resIcon, len * sizeof(WCHAR));
            if (!ok) break;
            ok = CacheWriteU32(&w, e->existed ? 1u : 0u)
              && CacheWriteU64(&w, e->stamp);
        }
        ok = ok && (w.p == w.end) && !w.failed;
    }
    if (!ok) {
        HeapFree(GetProcessHeap(), 0, buf);
        return;
    }

    GetPathCachePath(path, MAX_PATH);
    wcscpy_s(tmpPath, MAX_PATH, path);
    wcscat_s(tmpPath, MAX_PATH, L".tmp");

    hFile = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        BOOL wrote = WriteFile(hFile, buf, (DWORD)total, &written, NULL) && written == (DWORD)total;
        CloseHandle(hFile);
        if (wrote && MoveFileExW(tmpPath, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            /* cache is in place */
        } else {
            DeleteFileW(tmpPath);
        }
    }

    HeapFree(GetProcessHeap(), 0, buf);

    if (g_timingOn) {
        TimingMark("paths: cache saved entries=%d bytes=%lu ms=%.3f",
                   g_pathCacheCount, (unsigned long)total, TimingSpan(t0, NULL));
    }
}

// ---------------------------------------------------------------------------
// $(...) answer cache (F4Menu.subst.cache)
//
// A $(...) value starts cmd.exe and waits for it, which is the most expensive
// thing LoadPrograms can do.  The answer is stored on disk and reused for
// F4MENU_SUBST_TTL_MIN minutes (default 60, 0 disables the cache).  The raw
// command text is the key; a command that starts producing a different answer
// is picked up when the TTL expires.  The value is cached in memory as well
// (g_lastSub*) so Path and Icon sharing one command still run it once.
// ---------------------------------------------------------------------------

#define SUBST_CACHE_MAX_ENTRIES 128
#define SUBST_CACHE_MAX_FILE    (1u << 20)
#define SUBST_CACHE_MAGIC       "F4SUBC01"
#define SUBST_CACHE_VERSION     1u
#define SUBST_CACHE_MAX_OUTPUT  (MAX_PATH_LEN * 2)

typedef struct {
    WCHAR command[MAX_PATH_LEN];
    WCHAR output[SUBST_CACHE_MAX_OUTPUT];
    ULONGLONG stamp;
} SubstCacheEntry;

static SubstCacheEntry g_substCache[SUBST_CACHE_MAX_ENTRIES];
static int g_substCacheCount = 0;
static BOOL g_substCacheLoaded = FALSE;
static BOOL g_substCacheDirty = FALSE;
static ULONGLONG g_substTtlMs = 0;
static BOOL g_substTtlReady = FALSE;

static ULONGLONG SubstTtlMs(void) {
    WCHAR buf[64];
    DWORD len;
    int minutes;

    if (g_substTtlReady) return g_substTtlMs;
    g_substTtlReady = TRUE;
    g_substTtlMs = 60ull * 60 * 1000;          /* one hour by default */

    len = GetEnvironmentVariableW(L"F4MENU_SUBST_TTL_MIN", buf, 64);
    if (len > 0 && len < 64) {
        minutes = _wtoi(buf);
        if (minutes < 0) minutes = 0;
        g_substTtlMs = (ULONGLONG)minutes * 60ull * 1000;
    }
    return g_substTtlMs;
}

static BOOL SubstCacheReadString(IconCacheReader* r, WCHAR* dst, DWORD maxChars) {
    DWORD len = 0;

    if (!CacheReadU32(r, &len)) return FALSE;
    if (len == 0 || len > maxChars) return FALSE;
    if (!CacheRead(r, dst, len * sizeof(WCHAR))) return FALSE;
    dst[len - 1] = L'\0';
    return TRUE;
}

static void SubstCacheLoad(void) {
    WCHAR path[MAX_PATH];
    HANDLE hFile;
    LARGE_INTEGER fileSize;
    BYTE* buf = NULL;
    DWORD size = 0, read = 0;
    IconCacheReader r;
    BYTE magic[8];
    DWORD version = 0, count = 0, i;
    double t0 = TimingBegin();

    if (g_substCacheLoaded) return;
    g_substCacheLoaded = TRUE;

    GetSubstCachePath(path, MAX_PATH);
    hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return;

    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 20 ||
        fileSize.QuadPart > SUBST_CACHE_MAX_FILE) {
        CloseHandle(hFile);
        return;
    }
    size = (DWORD)fileSize.QuadPart;
    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf) { CloseHandle(hFile); return; }
    if (!ReadFile(hFile, buf, size, &read, NULL) || read != size) {
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(hFile);
        return;
    }
    CloseHandle(hFile);

    r.p = buf;
    r.end = buf + size;
    r.failed = FALSE;

    if (!CacheRead(&r, magic, sizeof magic) || memcmp(magic, SUBST_CACHE_MAGIC, sizeof magic) != 0)
        goto bad;
    if (!CacheReadU32(&r, &version) || version != SUBST_CACHE_VERSION) goto bad;
    if (!CacheReadU32(&r, &count) || count > SUBST_CACHE_MAX_ENTRIES) goto bad;

    for (i = 0; i < count; i++) {
        SubstCacheEntry e;

        ZeroMemory(&e, sizeof e);
        if (!SubstCacheReadString(&r, e.command, MAX_PATH_LEN)) goto bad;
        if (!SubstCacheReadString(&r, e.output, SUBST_CACHE_MAX_OUTPUT)) goto bad;
        if (!CacheReadU64(&r, &e.stamp)) goto bad;
        g_substCache[g_substCacheCount++] = e;
    }

    if (g_timingOn) {
        TimingMark("subst: cache loaded entries=%d bytes=%lu ms=%.3f",
                   g_substCacheCount, (unsigned long)size, TimingNowMs() - t0);
    }

    HeapFree(GetProcessHeap(), 0, buf);
    return;

bad:
    g_substCacheCount = 0;
    HeapFree(GetProcessHeap(), 0, buf);
    if (g_timingOn) TimingMark("subst: cache discarded (damaged)");
}

static BOOL SubstCacheGet(const WCHAR* command, WCHAR* out, DWORD outChars) {
    int i;
    ULONGLONG ttl = SubstTtlMs();
    ULONGLONG ttlTicks;
    ULONGLONG now;

    if (ttl == 0 || !command || !*command) return FALSE;

    SubstCacheLoad();
    ttlTicks = ttl * TICKS_PER_MS;
    now = CacheNowTicks();

    for (i = 0; i < g_substCacheCount; i++) {
        const SubstCacheEntry* e = &g_substCache[i];

        if (wcscmp(e->command, command) != 0) continue;
        if (now < e->stamp || now - e->stamp > ttlTicks) return FALSE;   /* stale */
        wcsncpy_s(out, outChars, e->output, _TRUNCATE);
        if (g_timingOn) g_timing.substPersistHits++;
        return TRUE;
    }
    return FALSE;
}

static void SubstCachePut(const WCHAR* command, const WCHAR* output) {
    SubstCacheEntry entry;
    int i;

    if (SubstTtlMs() == 0 || !command || !*command) return;

    SubstCacheLoad();
    ZeroMemory(&entry, sizeof entry);
    wcscpy_s(entry.command, MAX_PATH_LEN, command);
    wcsncpy_s(entry.output, SUBST_CACHE_MAX_OUTPUT, output, _TRUNCATE);
    entry.stamp = CacheNowTicks();

    for (i = 0; i < g_substCacheCount; i++) {
        if (wcscmp(g_substCache[i].command, entry.command) != 0) continue;
        g_substCache[i] = entry;
        g_substCacheDirty = TRUE;
        return;
    }

    if (g_substCacheCount >= SUBST_CACHE_MAX_ENTRIES) {
        int oldest = 0;
        for (i = 1; i < g_substCacheCount; i++) {
            if (g_substCache[i].stamp < g_substCache[oldest].stamp) oldest = i;
        }
        g_substCache[oldest] = entry;
        g_substCacheDirty = TRUE;
        return;
    }

    g_substCache[g_substCacheCount++] = entry;
    g_substCacheDirty = TRUE;
}

static void SubstCacheSave(void) {
    WCHAR path[MAX_PATH];
    WCHAR tmpPath[MAX_PATH];
    BYTE* buf = NULL;
    size_t total = 16;
    int i;
    HANDLE hFile;
    DWORD written = 0;
    BOOL ok = FALSE;
    double t0 = TimingBegin();

    if (!g_substCacheDirty || g_substCacheCount == 0) return;
    g_substCacheDirty = FALSE;

    for (i = 0; i < g_substCacheCount; i++) {
        const SubstCacheEntry* e = &g_substCache[i];
        total += 4 + 4 + 8
               + (size_t)(wcslen(e->command) + 1) * sizeof(WCHAR)
               + (size_t)(wcslen(e->output) + 1) * sizeof(WCHAR);
    }
    if (total > SUBST_CACHE_MAX_FILE) return;

    buf = (BYTE*)HeapAlloc(GetProcessHeap(), 0, total);
    if (!buf) return;

    {
        IconCacheWriter w;
        w.p = buf;
        w.end = buf + total;
        w.failed = FALSE;

        ok = CacheWrite(&w, SUBST_CACHE_MAGIC, 8)
          && CacheWriteU32(&w, SUBST_CACHE_VERSION)
          && CacheWriteU32(&w, (DWORD)g_substCacheCount);

        for (i = 0; ok && i < g_substCacheCount; i++) {
            const SubstCacheEntry* e = &g_substCache[i];
            DWORD len;

            len = (DWORD)(wcslen(e->command) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->command, len * sizeof(WCHAR));
            if (!ok) break;
            len = (DWORD)(wcslen(e->output) + 1);
            ok = CacheWriteU32(&w, len) && CacheWrite(&w, e->output, len * sizeof(WCHAR));
            if (!ok) break;
            ok = CacheWriteU64(&w, e->stamp);
        }
        ok = ok && (w.p == w.end) && !w.failed;
    }
    if (!ok) {
        HeapFree(GetProcessHeap(), 0, buf);
        return;
    }

    GetSubstCachePath(path, MAX_PATH);
    wcscpy_s(tmpPath, MAX_PATH, path);
    wcscat_s(tmpPath, MAX_PATH, L".tmp");

    hFile = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        BOOL wrote = WriteFile(hFile, buf, (DWORD)total, &written, NULL) && written == (DWORD)total;
        CloseHandle(hFile);
        if (wrote && MoveFileExW(tmpPath, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            /* cache is in place */
        } else {
            DeleteFileW(tmpPath);
        }
    }

    HeapFree(GetProcessHeap(), 0, buf);

    if (g_timingOn) {
        TimingMark("subst: cache saved entries=%d bytes=%lu ms=%.3f",
                   g_substCacheCount, (unsigned long)total, TimingSpan(t0, NULL));
    }
}

// Size and last write time of the icon source, or FALSE when the file cannot
// be examined - in that case the icon is never cached
static BOOL IconPersistStat(const WCHAR* filePath, ULONGLONG* size, ULONGLONG* time) {
    WIN32_FILE_ATTRIBUTE_DATA fad;

    ZeroMemory(&fad, sizeof fad);
    if (!GetFileAttributesExW(filePath, GetFileExInfoStandard, &fad)) return FALSE;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return FALSE;
    *size = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    *time = ((ULONGLONG)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
    return TRUE;
}

// Expand "<file>,<index>" into the canonical key, the source file and its
// stat.  The menu bitmap cache and the icon cache share this key.
static void ParseIconValue(const WCHAR* iconPath, WCHAR* filePath, int* iconIndex,
                           WCHAR* cacheKey, BOOL* srcKnown,
                           ULONGLONG* srcSize, ULONGLONG* srcTime) {
    WCHAR expandedPath[MAX_PATH_LEN];
    WCHAR* comma;

    ExpandEnvStrings(iconPath ? iconPath : L"", expandedPath, MAX_PATH_LEN);

    wcscpy_s(filePath, MAX_PATH_LEN, expandedPath);
    *iconIndex = 0;
    comma = wcsrchr(filePath, L',');
    if (comma) {
        *comma = L'\0';
        *iconIndex = _wtoi(comma + 1);
    }

    // Canonical key "<expanded source>,<index>" so "foo.exe" and "foo.exe,0"
    // share one cache entry
    swprintf(cacheKey, MAX_PATH_LEN, L"%ls,%d", filePath, *iconIndex);
    *srcSize = 0;
    *srcTime = 0;
    *srcKnown = IconPersistStat(filePath, srcSize, srcTime);
}

// The HICON behind a parsed icon value, served from the persistent icon cache
// when possible.
static HICON LoadIconFromParsed(const WCHAR* cacheKey, const WCHAR* filePath,
                                int iconIndex, BOOL srcKnown,
                                ULONGLONG srcSize, ULONGLONG srcTime) {
    HICON hIcon = NULL;
    double t0 = TimingBegin();

    // The picture behind an icon index only changes when the source file does,
    // so a hit here replaces the whole decode
    if (srcKnown && (hIcon = IconPersistGet(cacheKey, srcSize, srcTime)) != NULL) {
        if (g_timingOn) {
            g_timing.iconHits++;
            TimingIconDone(cacheKey, t0);
        }
        return hIcon;
    }
    if (!srcKnown) {
        // Nothing exists at that path, so ExtractIconExW could only fail - and
        // a failed extraction costs milliseconds.  Use the fallback icon right
        // away; the configuration-mode list pays this for every missing app.
        if (g_timingOn) {
            g_timing.iconStatFailed++;
            TimingMarkW("icon: source missing, using default", filePath);
            TimingIconDone(cacheKey, t0);
        }
        hIcon = LoadIcon(NULL, IDI_APPLICATION);
        return hIcon ? CopyIcon(hIcon) : NULL;
    }

    // Small icon only: every caller renders it at menu / ListView row size, so
    // decoding the large icon too (which the old code immediately threw away)
    // doubled the cost of the most expensive call on the launch path.
    {
        double tExtract = TimingBegin();
        BOOL extracted = ExtractIconExW(filePath, iconIndex, NULL, &hIcon, 1) > 0 && hIcon != NULL;

        if (g_timingOn) {
            g_timing.iconExtracts++;
            TimingSpan(tExtract, &g_timing.iconExtractMs);
        }

        if (extracted) {
            if (srcKnown) IconPersistPut(cacheKey, srcSize, srcTime, hIcon);
            if (g_timingOn) TimingIconDone(cacheKey, t0);
            return hIcon;
        }
    }

    // Fallback: use default application icon.  LoadIcon returns a shared
    // image, so copy it - callers DestroyIcon() what they get back.
    {
        HICON hDefault = LoadIcon(NULL, IDI_APPLICATION);

        if (g_timingOn) TimingIconDone(cacheKey, t0);
        return hDefault ? CopyIcon(hDefault) : NULL;
    }
}

// Load icon from path (format: "path,index")
HICON LoadIconFromPath(const WCHAR* iconPath) {
    WCHAR filePath[MAX_PATH_LEN];
    WCHAR cacheKey[MAX_PATH_LEN];
    int iconIndex = 0;
    ULONGLONG srcSize = 0, srcTime = 0;
    BOOL srcKnown = FALSE;

    // Callers pass an already resolved value (ProgramIcon); a plain path still
    // gets its %ENV% variables expanded here
    ParseIconValue(iconPath, filePath, &iconIndex, cacheKey, &srcKnown, &srcSize, &srcTime);
    return LoadIconFromParsed(cacheKey, filePath, iconIndex, srcKnown, srcSize, srcTime);
}

// Initialize ListView
void InitListView(HWND hwnd) {
    g_hListView = GetDlgItem(hwnd, IDC_LISTVIEW);
    
    // Apply font
    SendMessageW(g_hListView, WM_SETFONT, (WPARAM)g_hFont, TRUE);
    
    // Set extended styles
    DWORD exStyle = LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER;
    SendMessageW(g_hListView, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, exStyle);
    
    // Create image list for icons (DPI-scaled)
    int iconSize = DPI_SCALE(16);
    g_hImageList = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 10, 10);
    SendMessageW(g_hListView, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)g_hImageList);
    
    // Add columns
    LVCOLUMNW col = {0};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    col.fmt = LVCFMT_LEFT;
    
    const WCHAR* headers[] = {L"图标", L"名称", L"命令", L"启动路径",
                              L"打开方式", L"窗口模式", L"关联扩展名"};

    for (int i = 0; i < LISTVIEW_COLUMNS; i++) {
        col.pszText = (LPWSTR)headers[i];
        col.cx = g_settings.columnWidths[i];
        SendMessageW(g_hListView, LVM_INSERTCOLUMNW, i, (LPARAM)&col);
    }
}

// Refresh a single ListView row in place from the program list.
// Used when rows are reordered so the whole list (and all icons) does not have to be
// rebuilt - and, unlike the old code, the icon is moved together with its row.
void UpdateListViewRow(int row) {
    if (!g_hListView || row < 0 || row >= g_programCount) return;

    ProgramConfig* prog = &g_programs[row];

    // Keep the row icon in sync with its data (-1 removes the image)
    LVITEMW item = {0};
    item.mask = LVIF_IMAGE;
    item.iItem = row;
    item.iImage = g_rowImage[row];
    SendMessageW(g_hListView, LVM_SETITEMW, 0, (LPARAM)&item);

    ListView_SetItemText(g_hListView, row, 1, prog->name);
    ListView_SetItemText(g_hListView, row, 2, prog->path);
    ListView_SetItemText(g_hListView, row, 3, prog->start);

    int mode = ProgramMode(prog);
    ListView_SetItemText(g_hListView, row, 4, mode == MODE_MERGE ? L"合并" : L"独立");

    int window = ProgramWindow(prog);
    ListView_SetItemText(g_hListView, row, 5, window == WINDOW_NORMAL ? L"常规"
                        : (window == WINDOW_MAX ? L"最大化" : L"最小化"));

    ListView_SetItemText(g_hListView, row, 6, prog->type);
}

// Add a program row to the ListView without its icon.  Extracting the icon is
// the expensive part (one ExtractIconExW per program), so it is done in a
// second pass by FillListViewIcons once the window is on screen.
static void AddProgramToListView(int index) {
    if (index < 0 || index >= g_programCount) return;
    
    LVITEMW item = {0};
    item.mask = LVIF_TEXT | LVIF_IMAGE;
    item.iItem = index;
    item.iImage = -1;
    item.pszText = L"";
    SendMessageW(g_hListView, LVM_INSERTITEMW, 0, (LPARAM)&item);
    
    g_rowImage[index] = -1;
    UpdateListViewRow(index);
}

// One extracted icon from the icon worker
 typedef struct {
    int generation;
    int index;
    HICON hIcon;
} IconReady;

typedef struct {
    HWND hwnd;
    int generation;
    int count;
    int* index;              // ListView row of each snapshot entry
    ProgramConfig* progs;    // snapshot: the worker never touches g_programs
} IconFillJob;

static int g_iconGeneration = 0;          // bumped on every repopulate; stale results are dropped
static HANDLE g_iconFillThread = NULL;
static IconFillJob* g_iconFillJob = NULL;

// Put an extracted icon on row 'index' (the caller keeps ownership of hIcon)
static void ApplyRowIcon(int index, HICON hIcon) {
    int imageIndex;
    LVITEMW item = {0};
    RECT rc;

    if (!g_hListView || !g_hImageList || !hIcon) return;
    if (index < 0 || index >= g_programCount) return;
    if (g_rowImage[index] >= 0) return;          // already filled

    imageIndex = ImageList_AddIcon(g_hImageList, hIcon);
    if (imageIndex < 0) return;
    g_rowImage[index] = imageIndex;

    item.mask = LVIF_IMAGE;
    item.iItem = index;
    item.iImage = imageIndex;
    SendMessageW(g_hListView, LVM_SETITEMW, 0, (LPARAM)&item);

    // repaint just this row instead of the whole list
    if (ListView_GetItemRect(g_hListView, index, &rc, LVIR_BOUNDS)) {
        InvalidateRect(g_hListView, &rc, FALSE);
    }
}

// Resolve and extract the icons of the snapshot, posting one WM_APP_ICON_READY
// per row.  Runs off the UI thread: resolving an icon can execute a $(...)
// command ("scoopx binpath X" takes ~11 s), which used to freeze the config
// window until every program had been handled.
static DWORD WINAPI IconFillThreadProc(LPVOID param) {
    IconFillJob* job = (IconFillJob*)param;
    double t0 = TimingBegin();

    for (int i = 0; i < job->count; i++) {
        IconReady* ready;
        HICON hIcon;

        if (g_iconFillCancel) break;

        hIcon = LoadIconFromPath(ProgramIcon(&job->progs[i]));
        if (g_iconFillCancel) {
            if (hIcon) DestroyIcon(hIcon);
            break;
        }

        ready = (IconReady*)HeapAlloc(GetProcessHeap(), 0, sizeof(IconReady));
        if (!ready) {
            if (hIcon) DestroyIcon(hIcon);
            continue;
        }
        ready->generation = job->generation;
        ready->index = job->index[i];
        ready->hIcon = hIcon;

        if (!PostMessageW(job->hwnd, WM_APP_ICON_READY, 0, (LPARAM)ready)) {
            if (hIcon) DestroyIcon(hIcon);
            HeapFree(GetProcessHeap(), 0, ready);
        }
    }

    if (g_timingOn) {
        TimingMark("config: icon worker done rows=%d ms=%.3f", job->count, TimingSpan(t0, NULL));
    }
    return 0;
}

// Stop the icon worker (if any) and release its snapshot.  The command wait
// loop aborts on g_iconFillCancel, so this returns within a few milliseconds
// even when the worker is in the middle of a $(...) command.
static void StopIconFillThread(void) {
    if (!g_iconFillThread) return;

    InterlockedExchange(&g_iconFillCancel, 1);
    WaitForSingleObject(g_iconFillThread, INFINITE);
    CloseHandle(g_iconFillThread);
    g_iconFillThread = NULL;
    g_iconFillCancel = 0;

    if (g_iconFillJob) {
        if (g_iconFillJob->progs) HeapFree(GetProcessHeap(), 0, g_iconFillJob->progs);
        if (g_iconFillJob->index) HeapFree(GetProcessHeap(), 0, g_iconFillJob->index);
        HeapFree(GetProcessHeap(), 0, g_iconFillJob);
        g_iconFillJob = NULL;
    }
}

// Second pass of AddProgramToListView: the icons of the rows that do not have
// one yet, extracted by the icon worker.  Posted to the main window as
// WM_APP_FILLICONS so that the window is painted first instead of waiting for
// every icon.
static void FillListViewIcons(void) {
    IconFillJob* job;
    int needed = 0;

    if (!g_hListView || !g_hImageList) return;

    // A previous worker may still be running (the list was refreshed while a
    // slow command was resolving): stop it, its results are stale
    StopIconFillThread();

    for (int i = 0; i < g_programCount; i++) {
        if (g_rowImage[i] < 0) needed++;
    }
    if (needed == 0) return;

    job = (IconFillJob*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(IconFillJob));
    if (!job) return;
    job->progs = (ProgramConfig*)HeapAlloc(GetProcessHeap(), 0, (size_t)needed * sizeof(ProgramConfig));
    job->index = (int*)HeapAlloc(GetProcessHeap(), 0, (size_t)needed * sizeof(int));
    if (!job->progs || !job->index) {
        if (job->progs) HeapFree(GetProcessHeap(), 0, job->progs);
        if (job->index) HeapFree(GetProcessHeap(), 0, job->index);
        HeapFree(GetProcessHeap(), 0, job);
        return;
    }

    job->hwnd = GetParent(g_hListView);
    job->generation = g_iconGeneration;
    job->count = 0;
    for (int i = 0; i < g_programCount; i++) {
        if (g_rowImage[i] >= 0) continue;
        job->index[job->count] = i;
        job->progs[job->count] = g_programs[i];
        job->count++;
    }

    g_iconFillJob = job;
    g_iconFillCancel = 0;
    g_iconFillThread = CreateThread(NULL, 0, IconFillThreadProc, job, 0, NULL);
    if (!g_iconFillThread) {
        // No thread available: do the work here rather than leaving the rows blank
        for (int i = 0; i < job->count; i++) {
            HICON hIcon = LoadIconFromPath(ProgramIcon(&job->progs[i]));
            ApplyRowIcon(job->index[i], hIcon);
            if (hIcon) DestroyIcon(hIcon);
        }
        if (job->progs) HeapFree(GetProcessHeap(), 0, job->progs);
        if (job->index) HeapFree(GetProcessHeap(), 0, job->index);
        HeapFree(GetProcessHeap(), 0, job);
        g_iconFillJob = NULL;
    }

    if (g_timingOn) {
        TimingMark("config: icon fill started rows=%d gen=%d", needed, g_iconGeneration);
    }
}

// Populate ListView with all programs
void PopulateListView() {
    if (!g_hListView) return;
    HWND hwnd = GetParent(g_hListView);

    // Remember the first visible row so a refresh (edit dialog OK, delete) keeps
    // the list scrolled where the user left it instead of jumping back to the top
    int topIndex = ListView_GetTopIndex(g_hListView);

    // Rows first, without their icons: inserting all of them with the redraw
    // turned off and filling the images afterwards keeps the window from
    // stalling on one icon extraction per configured program.
    SendMessageW(g_hListView, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_hListView, LVM_DELETEALLITEMS, 0, 0);
    ImageList_RemoveAll(g_hImageList);
    
    for (int i = 0; i < MAX_PROGRAMS; i++) {
        g_rowImage[i] = -1;
    }
    
    for (int i = 0; i < g_programCount; i++) {
        AddProgramToListView(i);
    }

    // Back to the old scroll position: bring the row into view, then scroll by
    // the pixel gap between that row and the one now at the top (using two item
    // rects cancels out the header height, so the delta is row distance only)
    if (topIndex > 0 && topIndex < g_programCount) {
        ListView_EnsureVisible(g_hListView, topIndex, FALSE);
        int curTop = ListView_GetTopIndex(g_hListView);
        if (curTop != topIndex) {
            RECT rcCur, rcTarget;
            if (ListView_GetItemRect(g_hListView, curTop, &rcCur, LVIR_BOUNDS) &&
                ListView_GetItemRect(g_hListView, topIndex, &rcTarget, LVIR_BOUNDS)) {
                SendMessageW(g_hListView, LVM_SCROLL, 0, rcTarget.top - rcCur.top);
            }
        }
    }

    SendMessageW(g_hListView, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_hListView, NULL, FALSE);

    // Results of an older icon worker belong to rows that no longer exist
    g_iconGeneration++;
    if (hwnd) PostMessageW(hwnd, WM_APP_FILLICONS, 0, 0);
}

// Move one program from index 'from' to index 'to', shifting the rows in between.
// The icon index of each row moves with its data.
static void RotateProgramArray(int from, int to) {
    if (from == to) return;

    ProgramConfig tmpProg = g_programs[from];
    int tmpImage = g_rowImage[from];

    if (from < to) {
        for (int i = from; i < to; i++) {
            g_programs[i] = g_programs[i + 1];
            g_rowImage[i] = g_rowImage[i + 1];
        }
    } else {
        for (int i = from; i > to; i--) {
            g_programs[i] = g_programs[i - 1];
            g_rowImage[i] = g_rowImage[i - 1];
        }
    }

    g_programs[to] = tmpProg;
    g_rowImage[to] = tmpImage;
}

// Redraw only the rows in [from, to] (no full repopulation, no icon extraction)
static void RefreshListViewRows(int from, int to) {
    if (!g_hListView) return;
    if (from > to) { int t = from; from = to; to = t; }
    if (from < 0) from = 0;
    if (to >= g_programCount) to = g_programCount - 1;
    if (from > to) return;

    SendMessageW(g_hListView, WM_SETREDRAW, FALSE, 0);
    for (int i = from; i <= to; i++) {
        UpdateListViewRow(i);
    }
    SendMessageW(g_hListView, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_hListView, NULL, FALSE);
}

// Move the selected row up (delta = -1) or down (delta = +1) by one position
static void MoveSelectedProgram(int delta) {
    if (!g_hListView || g_programCount < 2) return;

    int sel = (int)SendMessageW(g_hListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
    if (sel < 0) return;

    int target = sel + delta;
    if (target < 0 || target >= g_programCount) return;

    RotateProgramArray(sel, target);
    RefreshListViewRows(sel, target);

    // Keep the moved row selected and visible
    ListView_SetItemState(g_hListView, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(g_hListView, target, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(g_hListView, target, FALSE);

    SavePrograms();
}

static BOOL CALLBACK SetFontEnumProc(HWND hwnd, LPARAM lParam) {
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)lParam, TRUE);
    return TRUE;
}

static void SetDialogFont(HWND hDlg, HFONT hFont) {
    EnumChildWindows(hDlg, SetFontEnumProc, (LPARAM)hFont);
}

// UI resources are created on demand instead of in wWinMain: the launch path
// (popup menu only) never uses the UI font or the common controls, and
// enumerating the font family costs a few milliseconds every right-click.
static void EnsureUiInit(void) {
    double t0 = TimingBegin();
    static BOOL controlsReady = FALSE;
    if (!controlsReady) {
        INITCOMMONCONTROLSEX icc = {0};
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_LISTVIEW_CLASSES;
        InitCommonControlsEx(&icc);
        controlsReady = TRUE;
    }

    if (g_hFont) return;

    g_hFont = CreateFontW(
        -DPI_SCALE(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
        L"Microsoft YaHei UI");
    if (!g_hFont) {
        g_hFont = CreateFontW(
            -DPI_SCALE(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
            L"Segoe UI");
    }

    if (g_timingOn) TimingMark("config: ui init (comctl32 + font) ms=%.3f", TimingSpan(t0, NULL));
}

// Convert HICON to HBITMAP for menu items
static HBITMAP IconToBitmap(HICON hIcon, int size) {
    if (!hIcon) return NULL;
    
    HDC hScreenDC = GetDC(NULL);
    HDC hMemDC = CreateCompatibleDC(hScreenDC);
    HBITMAP hBmp = CreateCompatibleBitmap(hScreenDC, size, size);
    HBITMAP hOldBmp = (HBITMAP)SelectObject(hMemDC, hBmp);
    
    // Fill with white background
    RECT rc = {0, 0, size, size};
    HBRUSH hBr = (HBRUSH)GetStockObject(WHITE_BRUSH);
    FillRect(hMemDC, &rc, hBr);
    
    // Draw icon centered
    int x = (size - GetSystemMetrics(SM_CXSMICON)) / 2;
    int y = (size - GetSystemMetrics(SM_CYSMICON)) / 2;
    DrawIconEx(hMemDC, x, y, hIcon, 0, 0, 0, NULL, DI_NORMAL);
    
    SelectObject(hMemDC, hOldBmp);
    DeleteDC(hMemDC);
    ReleaseDC(NULL, hScreenDC);
    
    return hBmp;
}

// File the icon preview list currently shows ("" when it is empty)
static WCHAR g_iconListSource[MAX_PATH_LEN] = {0};

// Set while the edit dialog fills its fields: the EN_CHANGE handler would
// otherwise resolve (and preview) the raw text that is being written, which for
// a $(...) value would run the command a second time straight away.
static BOOL g_iconPreviewSuppressed = FALSE;

// Extract icons from file and show in icon list view
static void ExtractAndShowIcons(HWND hDlg, const WCHAR* filePath) {
    HWND hIconList = GetDlgItem(hDlg, IDD_ICON_LIST);
    if (!hIconList) return;
    
    // A plain path is used as-is; only "$(" or "%" needs work.  Callers pass
    // either text typed into the icon field (raw, still holding the $(...))
    // or a value from the program state (already resolved).
    WCHAR expandedPath[MAX_PATH_LEN];
    ResolveFieldIfNeeded(filePath, expandedPath, MAX_PATH_LEN);

    // A bare name typed into the icon field is looked up like a Path value, so
    // the preview works before the full path is known
    if (expandedPath[0]) {
        ResolveBareCommand(expandedPath, expandedPath, MAX_PATH_LEN);
    }
    
    // Already showing this file: writing the icon field fires EN_CHANGE and
    // the callers then ask for the icons explicitly as well, so without this
    // guard every dialog open and every browse extracted the whole file twice
    // (up to 200 icons each).
    if (ListView_GetItemCount(hIconList) > 0 && g_iconListSource[0] &&
        _wcsicmp(g_iconListSource, expandedPath) == 0) {
        return;
    }
    
    // Clear existing
    ListView_DeleteAllItems(hIconList);
    HIMAGELIST hOld = (HIMAGELIST)SendMessageW(hIconList, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
    if (hOld) ImageList_Destroy(hOld);
    g_iconListSource[0] = L'\0';
    
    UINT iconCount = ExtractIconExW(expandedPath, -1, NULL, NULL, 0);
    if (iconCount == 0) return;
    if (iconCount > 200) iconCount = 200;
    
    int iconSize = DPI_SCALE(32);
    HIMAGELIST hImgList = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, iconCount, 4);
    SendMessageW(hIconList, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)hImgList);
    
    for (UINT i = 0; i < iconCount; i++) {
        HICON hIcon = NULL;
        if (ExtractIconExW(expandedPath, i, &hIcon, NULL, 1) > 0 && hIcon) {
            ImageList_AddIcon(hImgList, hIcon);
            DestroyIcon(hIcon);
            
            LVITEMW item = {0};
            item.mask = LVIF_IMAGE;
            item.iItem = i;
            item.iImage = i;
            SendMessageW(hIconList, LVM_INSERTITEMW, 0, (LPARAM)&item);
        }
    }
    
    wcscpy_s(g_iconListSource, MAX_PATH_LEN, expandedPath);
    
    // Select first icon by default
    if (iconCount > 0) {
        ListView_SetItemState(hIconList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        g_selectedIconIndex = 0;
    }
}

// A "word" character for the word-wise editing keys (Ctrl+Backspace, ...)
static BOOL IsWordChar(WCHAR c) {
    return iswalnum(c) || c == L'_';
}

// ---- readline-style keys in the dialog's EDIT fields -------------------------

static BOOL g_keySynthetic = FALSE;      // key sent to the control by us, not by the user
static BOOL g_altKeyHandled = FALSE;     // swallow the WM_SYSCHAR / WM_SYSKEYUP that follow
static HWND g_ctrlALastHwnd = NULL;      // Ctrl+A twice: select all, then line start
static DWORD g_ctrlALastTick = 0;
static BOOL g_ctrlASelectAll = FALSE;

static WCHAR* g_killBuf = NULL;          // text removed by Ctrl+K/U/W, Alt+D / Ctrl+Backspace
static int g_killLen = 0;

// Remember killed text so Ctrl+Y can put it back at the caret
static void KillStore(const WCHAR* text, int len) {
    if (len <= 0) return;
    WCHAR* buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((size_t)len + 1) * sizeof(WCHAR));
    if (!buf) return;
    wmemcpy(buf, text, (size_t)len);
    buf[len] = L'\0';
    if (g_killBuf) HeapFree(GetProcessHeap(), 0, g_killBuf);
    g_killBuf = buf;
    g_killLen = len;
}

// Whole control text into a heap buffer (caller frees); NULL when empty
static WCHAR* EditGetText(HWND hwnd, int* outLen) {
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        if (outLen) *outLen = 0;
        return NULL;
    }
    WCHAR* text = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((size_t)len + 1) * sizeof(WCHAR));
    if (!text) {
        if (outLen) *outLen = 0;
        return NULL;
    }
    int got = GetWindowTextW(hwnd, text, len + 1);
    if (outLen) *outLen = got > 0 ? got : 0;
    return text;
}

static void EditGetSel(HWND hwnd, int* start, int* end) {
    DWORD s = 0, e = 0;
    SendMessageW(hwnd, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
    *start = (int)s;
    *end = (int)e;
}

static void EditSetCaret(HWND hwnd, int pos) {
    SendMessageW(hwnd, EM_SETSEL, (WPARAM)pos, (LPARAM)pos);
}

// Char range of the line the caret is on; a single-line control is one line
static void EditLineBounds(HWND hwnd, int pos, int* lineStart, int* lineEnd) {
    if (!(GetWindowLongW(hwnd, GWL_STYLE) & ES_MULTILINE)) {
        *lineStart = 0;
        *lineEnd = GetWindowTextLengthW(hwnd);
        return;
    }
    int line = (int)SendMessageW(hwnd, EM_LINEFROMCHAR, (WPARAM)pos, 0);
    int start = (int)SendMessageW(hwnd, EM_LINEINDEX, (WPARAM)line, 0);
    if (start < 0) start = 0;
    int len = (int)SendMessageW(hwnd, EM_LINELENGTH, (WPARAM)start, 0);
    *lineStart = start;
    *lineEnd = start + (len > 0 ? len : 0);
}

// Motion boundaries: skip non-word chars, then the run of word chars
static int WordLeftPos(const WCHAR* text, int pos) {
    int i = pos;
    while (i > 0 && !IsWordChar(text[i - 1])) i--;
    while (i > 0 && IsWordChar(text[i - 1])) i--;
    return i;
}

static int WordRightPos(const WCHAR* text, int len, int pos) {
    int i = pos;
    while (i < len && !IsWordChar(text[i])) i++;
    while (i < len && IsWordChar(text[i])) i++;
    return i;
}

// Kill boundaries: skip whitespace, then the run of word chars or the run of
// punctuation (readline's backward-kill-word / kill-word)
static int KillLeftPos(const WCHAR* text, int pos) {
    int i = pos;
    while (i > 0 && iswspace(text[i - 1])) i--;
    if (i == 0) return 0;
    if (IsWordChar(text[i - 1])) {
        while (i > 0 && IsWordChar(text[i - 1])) i--;
    } else {
        while (i > 0 && !iswspace(text[i - 1]) && !IsWordChar(text[i - 1])) i--;
    }
    return i;
}

static int KillRightPos(const WCHAR* text, int len, int pos) {
    int i = pos;
    while (i < len && iswspace(text[i])) i++;
    if (i >= len) return len;
    if (IsWordChar(text[i])) {
        while (i < len && IsWordChar(text[i])) i++;
    } else {
        while (i < len && !iswspace(text[i]) && !IsWordChar(text[i])) i++;
    }
    return i;
}

// Kill [from, to): store the text for Ctrl+Y and remove it from the control
static void EditKillRange(HWND hwnd, int from, int to) {
    int textLen = 0;
    WCHAR* text = EditGetText(hwnd, &textLen);
    if (text) {
        if (from < 0) from = 0;
        if (to > textLen) to = textLen;
        if (from < to) KillStore(text + from, to - from);
        HeapFree(GetProcessHeap(), 0, text);
    }
    if (from < to) {
        SendMessageW(hwnd, EM_SETSEL, (WPARAM)from, (LPARAM)to);
        SendMessageW(hwnd, WM_CLEAR, 0, 0);
    }
}

// Ctrl+Backspace / Ctrl+W / Alt+Backspace: kill the word before the caret
static void EditKillWordBeforeCaret(HWND hwnd) {
    int selStart = 0, selEnd = 0, textLen = 0;
    EditGetSel(hwnd, &selStart, &selEnd);
    if (selStart != selEnd) {
        EditKillRange(hwnd, selStart, selEnd);
        return;
    }
    WCHAR* text = EditGetText(hwnd, &textLen);
    int from = selEnd;
    if (text) {
        from = KillLeftPos(text, selEnd);
        HeapFree(GetProcessHeap(), 0, text);
    }
    EditKillRange(hwnd, from, selEnd);
}

// Alt+D: kill the word after the caret
static void EditKillWordAfterCaret(HWND hwnd) {
    int selStart = 0, selEnd = 0, textLen = 0;
    EditGetSel(hwnd, &selStart, &selEnd);
    if (selStart != selEnd) {
        EditKillRange(hwnd, selStart, selEnd);
        return;
    }
    WCHAR* text = EditGetText(hwnd, &textLen);
    int to = selEnd;
    if (text) {
        to = KillRightPos(text, textLen, selEnd);
        HeapFree(GetProcessHeap(), 0, text);
    }
    EditKillRange(hwnd, selEnd, to);
}

// Alt+B / Alt+F / Ctrl+Left / Ctrl+Right: move by word
static void EditMoveWord(HWND hwnd, BOOL forward) {
    int selStart = 0, selEnd = 0, textLen = 0;
    EditGetSel(hwnd, &selStart, &selEnd);
    WCHAR* text = EditGetText(hwnd, &textLen);
    int pos = forward ? selEnd : (selStart != selEnd ? selStart : selEnd);
    if (text) {
        pos = forward ? WordRightPos(text, textLen, pos) : WordLeftPos(text, pos);
        HeapFree(GetProcessHeap(), 0, text);
    }
    EditSetCaret(hwnd, pos);
}

// Ctrl+T: swap the two chars around the caret (at the end of the text: the last two)
static void EditTransposeChars(HWND hwnd) {
    int selStart = 0, selEnd = 0, textLen = 0;
    EditGetSel(hwnd, &selStart, &selEnd);
    WCHAR* text = EditGetText(hwnd, &textLen);
    if (!text) return;

    int i, j;
    if (selEnd >= textLen) { i = textLen - 2; j = textLen - 1; }
    else { i = selEnd - 1; j = selEnd; }

    // Never swap across a line break or inside a surrogate pair
    if (i >= 0 && j < textLen && i < j) {
        WCHAR a = text[i], b = text[j];
        BOOL ok = a != L'\r' && a != L'\n' && b != L'\r' && b != L'\n' &&
                  !(a >= 0xD800 && a <= 0xDFFF) && !(b >= 0xD800 && b <= 0xDFFF);
        if (ok) {
            WCHAR pair[3] = { b, a, L'\0' };
            SendMessageW(hwnd, EM_SETSEL, (WPARAM)i, (LPARAM)(j + 1));
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)pair);
            EditSetCaret(hwnd, j + 1);
        }
    }
    HeapFree(GetProcessHeap(), 0, text);
}

// Ctrl+H / Ctrl+D: let the control itself do the Backspace / Delete (it also
// handles a selection and the \r\n pair at a line end)
static void EditSendKey(HWND hwnd, WPARAM vk) {
    g_keySynthetic = TRUE;
    SendMessageW(hwnd, WM_KEYDOWN, vk, 0);
    SendMessageW(hwnd, WM_KEYUP, vk, 0);
    g_keySynthetic = FALSE;
}

// Key dispatch; TRUE when the key is consumed and must not reach the control
static BOOL EditBoxHandleKey(HWND hwnd, WPARAM vk, BOOL ctrl, BOOL alt, BOOL shift) {
    int selStart = 0, selEnd = 0;
    int lineStart = 0, lineEnd = 0;

    if (ctrl && !alt) {
        switch (vk) {
            case 'A': {   // select all; pressed twice quickly: jump to the line start
                DWORD now = GetTickCount();
                if (g_ctrlASelectAll && g_ctrlALastHwnd == hwnd &&
                    now - g_ctrlALastTick <= (DWORD)GetDoubleClickTime()) {
                    EditGetSel(hwnd, &selStart, &selEnd);
                    EditLineBounds(hwnd, selStart, &lineStart, &lineEnd);
                    EditSetCaret(hwnd, lineStart);
                    g_ctrlASelectAll = FALSE;
                } else {
                    SendMessageW(hwnd, EM_SETSEL, 0, -1);
                    g_ctrlASelectAll = TRUE;
                    g_ctrlALastHwnd = hwnd;
                    g_ctrlALastTick = now;
                }
                return TRUE;
            }
            case 'E': {   // end of line
                EditGetSel(hwnd, &selStart, &selEnd);
                EditLineBounds(hwnd, selEnd, &lineStart, &lineEnd);
                EditSetCaret(hwnd, lineEnd);
                return TRUE;
            }
            case 'K': {   // kill to the end of the line
                EditGetSel(hwnd, &selStart, &selEnd);
                EditLineBounds(hwnd, selEnd, &lineStart, &lineEnd);
                EditKillRange(hwnd, selStart, lineEnd);
                return TRUE;
            }
            case 'U': {   // kill to the start of the line
                EditGetSel(hwnd, &selStart, &selEnd);
                EditLineBounds(hwnd, selStart, &lineStart, &lineEnd);
                EditKillRange(hwnd, lineStart, selEnd);
                return TRUE;
            }
            case 'W':      // kill the word before the caret
            case VK_BACK:  // Ctrl+Backspace, same as Ctrl+W
                EditKillWordBeforeCaret(hwnd);
                return TRUE;
            case 'Y':      // put the last killed text back at the caret
                if (g_killLen > 0 && g_killBuf)
                    SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)g_killBuf);
                return TRUE;
            case 'T':
                EditTransposeChars(hwnd);
                return TRUE;
            case 'H':
                EditSendKey(hwnd, VK_BACK);
                return TRUE;
            case 'D':
                EditSendKey(hwnd, VK_DELETE);
                return TRUE;
            case VK_LEFT:
                if (shift) return FALSE;   // Shift+Ctrl+Left keeps the native word selection
                EditMoveWord(hwnd, FALSE);
                return TRUE;
            case VK_RIGHT:
                if (shift) return FALSE;   // Shift+Ctrl+Right keeps the native word selection
                EditMoveWord(hwnd, TRUE);
                return TRUE;
        }
    } else if (alt && !ctrl) {
        switch (vk) {
            case 'B':
                EditMoveWord(hwnd, FALSE);
                return TRUE;
            case 'F':
                EditMoveWord(hwnd, TRUE);
                return TRUE;
            case 'D':
                EditKillWordAfterCaret(hwnd);
                return TRUE;
            case VK_BACK:
                EditKillWordBeforeCaret(hwnd);
                return TRUE;
        }
    }
    return FALSE;
}

// Subclass for the EDIT fields of the edit dialog: the readline-style keys above
// plus Ctrl+A, which a plain EDIT control does not implement either.  The
// WM_CHAR bytes TranslateMessage derives from them (0x01, 0x7F) are dropped,
// otherwise the control beeps.
LRESULT CALLBACK EditBoxSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (!g_keySynthetic) {
            BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            BOOL alt  = (GetKeyState(VK_MENU) & 0x8000) != 0;
            BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (EditBoxHandleKey(hwnd, wParam, ctrl, alt, shift)) {
                if (msg == WM_SYSKEYDOWN) g_altKeyHandled = TRUE;
                return 0;
            }
            // any other key ends the Ctrl+A double-press sequence
            g_ctrlASelectAll = FALSE;
        }
    } else if (msg == WM_CHAR) {
        if (wParam == 0x01 || wParam == 0x7F) return 0;
        g_ctrlASelectAll = FALSE;
    } else if (msg == WM_SYSCHAR || msg == WM_SYSKEYUP) {
        // Alt+letter was handled here: swallow the leftovers so DefWindowProc
        // does not beep (WM_SYSCHAR) or open the window menu (VK_MENU keyup)
        if (g_altKeyHandled) {
            if (msg == WM_SYSKEYUP && wParam == VK_MENU) g_altKeyHandled = FALSE;
            return 0;
        }
    } else if (msg == WM_LBUTTONDOWN) {
        g_ctrlASelectAll = FALSE;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// Edit dialog subclass procedure
LRESULT CALLBACK EditDialogSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    switch (msg) {
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDD_BTN_BROWSE_PATH: {
                    OPENFILENAMEW ofn = {0};
                    WCHAR fileName[MAX_PATH] = {0};
                    
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"可执行文件 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
                    ofn.lpstrFile = fileName;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    
                    if (GetOpenFileNameW(&ofn)) {
                        // The command field may already hold arguments: keep them
                        // and only swap the program part
                        WCHAR current[MAX_COMMAND_LEN];
                        WCHAR program[MAX_PATH_LEN];
                        WCHAR args[MAX_PARAM_LEN];
                        WCHAR joined[MAX_COMMAND_LEN];

                        GetDlgItemTextW(hwnd, IDD_EDIT_PATH, current, MAX_COMMAND_LEN);
                        SplitCommandLine(current, program, MAX_PATH_LEN, args, MAX_PARAM_LEN);
                        JoinCommandLine(fileName, args, joined, MAX_COMMAND_LEN);
                        SetDlgItemTextW(hwnd, IDD_EDIT_PATH, joined);

                        // Auto-fill icon file if empty
                        WCHAR iconFile[MAX_PATH_LEN];
                        GetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, iconFile, MAX_PATH_LEN);
                        if (wcslen(iconFile) == 0) {
                            SetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, fileName);
                            ExtractAndShowIcons(hwnd, fileName);
                        }
                    }
                    return 0;
                }
                
                case IDD_BTN_BROWSE_ICON_FILE: {
                    OPENFILENAMEW ofn = {0};
                    WCHAR fileName[MAX_PATH] = {0};
                    
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"图标文件 (*.exe;*.dll;*.ico)\0*.exe;*.dll;*.ico\0所有文件 (*.*)\0*.*\0";
                    ofn.lpstrFile = fileName;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    
                    if (GetOpenFileNameW(&ofn)) {
                        SetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, fileName);
                        ExtractAndShowIcons(hwnd, fileName);
                    }
                    return 0;
                }
                
                case IDD_EDIT_ICON_FILE: {
                    if (HIWORD(wParam) == EN_CHANGE) {
                        WCHAR iconFile[MAX_PATH_LEN];
                        if (g_iconPreviewSuppressed) return 0;
                        GetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, iconFile, MAX_PATH_LEN);

                        // While a $(...) expression is still half-typed there is
                        // nothing to resolve yet: leave the preview and the
                        // chosen icon index alone instead of running a command
                        // per keystroke
                        if (wcslen(iconFile) > 0 && !SubstitutionsBalanced(iconFile)) return 0;

                        if (wcslen(iconFile) > 0) {
                            ExtractAndShowIcons(hwnd, iconFile);
                        } else {
                            HWND hIconList = GetDlgItem(hwnd, IDD_ICON_LIST);
                            if (hIconList) {
                                ListView_DeleteAllItems(hIconList);
                                HIMAGELIST hOld = (HIMAGELIST)SendMessageW(hIconList, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
                                if (hOld) ImageList_Destroy(hOld);
                            }
                            g_iconListSource[0] = L'\0';
                            g_selectedIconIndex = 0;
                            SetDlgItemTextW(hwnd, IDD_ICON_INDEX, L"0");
                        }
                    }
                    return 0;
                }
                
                case IDD_BTN_OK: {
                    ProgramConfig prog = {0};
                    
                    GetDlgItemTextW(hwnd, IDD_EDIT_NAME, prog.name, MAX_NAME_LEN);
                    GetDlgItemTextW(hwnd, IDD_EDIT_PATH, prog.path, MAX_COMMAND_LEN);
                    GetDlgItemTextW(hwnd, IDD_EDIT_START, prog.start, MAX_PATH_LEN);
                    GetDlgItemTextW(hwnd, IDD_EDIT_TYPE, prog.type, MAX_TYPE_LEN);
                    
                    // Build icon string from icon file path and selected index
                    WCHAR iconFile[MAX_PATH_LEN];
                    GetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, iconFile, MAX_PATH_LEN);
                    if (wcslen(iconFile) > 0) {
                        swprintf(prog.icon, MAX_PATH_LEN, L"%s,%d", iconFile, g_selectedIconIndex);
                    }
                    
                    prog.mode = (int)SendDlgItemMessageW(hwnd, IDD_COMBO_MODE, CB_GETCURSEL, 0, 0);
                    prog.window = (int)SendDlgItemMessageW(hwnd, IDD_COMBO_WINDOW, CB_GETCURSEL, 0, 0);

                    if (wcslen(prog.path) == 0) {
                        MessageBoxW(hwnd, L"命令不能为空！", L"错误", MB_OK | MB_ICONERROR);
                        return 0;
                    }

                    // The name doubles as the section header of the program, so keep
                    // it usable as one, and unique among the other programs
                    SanitizeProgramName(prog.name);

                    // Re-resolve the edited fields on OK; the result is cached in
                    // the program state while the dialog and the INI keep the raw
                    // text with the $(...) expression.  The substitution cache is
                    // dropped first, so pressing OK again runs the command again.
                    ResetSubstitutionCache();
                    ResolveProgramPaths(&prog);
                    if (prog.name[0] == L'\0') ProgramNameFromPath(ProgramPath(&prog), prog.name, MAX_NAME_LEN);

                    if (g_editIndex >= 0 && g_editIndex < g_programCount) {
                        // The section keeps its comments and its foreign keys
                        wcscpy_s(prog.extra, MAX_EXTRA_LEN, g_programs[g_editIndex].extra);
                        wcscpy_s(prog.comments, MAX_COMMENT_LEN, g_programs[g_editIndex].comments);
                        g_programs[g_editIndex] = prog;
                        MakeProgramNameUnique(g_programs[g_editIndex].name, g_editIndex);
                    } else {
                        if (g_programCount < MAX_PROGRAMS) {
                            g_programs[g_programCount] = prog;
                            MakeProgramNameUnique(g_programs[g_programCount].name, -1);
                            g_programCount++;
                        } else {
                            MessageBoxW(hwnd, L"已达到最大程序数量限制！", L"错误", MB_OK | MB_ICONERROR);
                            return 0;
                        }
                    }
                    
                    SavePrograms();
                    
                    RemoveWindowSubclass(hwnd, EditDialogSubclassProc, subclassId);
                    DestroyWindow(hwnd);
                    return 0;
                }
                
                case IDD_BTN_CANCEL:
                    g_prefillPath[0] = L'\0';
                    g_prefillName[0] = L'\0';
                    g_prefillStart[0] = L'\0';
                    g_prefillType[0] = L'\0';
                    RemoveWindowSubclass(hwnd, EditDialogSubclassProc, subclassId);
                    DestroyWindow(hwnd);
                    return 0;
            }
            break;
        }
        
        case WM_NOTIFY: {
            LPNMHDR nmhdr = (LPNMHDR)lParam;
            if (nmhdr->idFrom == IDD_ICON_LIST) {
                if (nmhdr->code == LVN_ITEMCHANGED) {
                    LPNMLISTVIEW nmlv = (LPNMLISTVIEW)lParam;
                    if (nmlv->uNewState & LVIS_SELECTED) {
                        g_selectedIconIndex = nmlv->iItem;
                        WCHAR indexStr[16];
                        swprintf(indexStr, 16, L"%d", g_selectedIconIndex);
                        SetDlgItemTextW(hwnd, IDD_ICON_INDEX, indexStr);
                    }
                }
            }
            break;
        }
        
        case WM_CLOSE:
            g_prefillPath[0] = L'\0';
            g_prefillName[0] = L'\0';
            g_prefillStart[0] = L'\0';
            g_prefillType[0] = L'\0';
            RemoveWindowSubclass(hwnd, EditDialogSubclassProc, subclassId);
            DestroyWindow(hwnd);
            return 0;
    }
    
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// Show edit dialog
void ShowEditDialog(HWND parent, int index) {
    EnsureUiInit();
    // The dialog resolves icons itself (preview, OK): stop the background icon
    // worker so the two never touch the path / substitution caches at once
    StopIconFillThread();
    g_selectedIconIndex = 0;
    
    // Dialog size is derived from the actual control layout below:
    // - height: content rows accumulated, buttons anchored to the bottom edge
    // - width:  content (margin + label + edit + margin), corrected after
    //   creation by measuring the real frame, so the right margin mirrors
    //   the left one regardless of theme metrics
    int margin = DPI_SCALE(10);   // top/bottom/left/right content margin
    int labelWidth = DPI_SCALE(80);
    int editWidth = DPI_SCALE(350);
    int spacing = DPI_SCALE(30);  // single-line row height
    int editH = DPI_SCALE(22);
    int btnH = DPI_SCALE(25);
    // Icon preview list: one row of large (32px) icons plus the item label
    // underneath and the view's own padding, so the preview fits its content.
    int iconSize = DPI_SCALE(32);
    int iconListH = iconSize + DPI_SCALE(24);
    // Extension edit: 3-line multiline edit
    int typeH = editH * 3 + DPI_SCALE(8);
    // Dialog client height: 6 single-line rows (name, command, start, mode,
    // window, icon file), then the icon preview row, the extension edit, a
    // gap, the button row and the bottom margin.  The OK/Cancel buttons are
    // anchored to the bottom of the dialog below.
    int clientH = margin
                + spacing * 6
                + iconListH + DPI_SCALE(5)
                + typeH
                + DPI_SCALE(10)
                + btnH
                + margin;
    int clientW = margin + labelWidth + editWidth + margin;

    // Create with an initial guess, then measure the actual frame with
    // AdjustWindowRect and resize so the client area matches clientW x clientH
    // exactly (avoids theme/DPI frame-metric surprises).
    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"#32770",
        L"编辑程序",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, clientW + DPI_SCALE(20), clientH + DPI_SCALE(60),
        parent, NULL, g_hInst, NULL
    );
    if (!hwnd) return;

    RECT frameRc = { 0, 0, clientW, clientH };
    AdjustWindowRectEx(&frameRc, WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME,
                       FALSE, WS_EX_DLGMODALFRAME);
    SetWindowPos(hwnd, NULL, 0, 0,
                 frameRc.right - frameRc.left, frameRc.bottom - frameRc.top,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    
    if (!hwnd) return;
    
    int y = margin;
    int lx = margin;
    int browseW = DPI_SCALE(60);
    int comboW = DPI_SCALE(150);
    int comboH = DPI_SCALE(100);
    
    // 名称
    CreateWindowW(L"STATIC", L"名称:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        lx + labelWidth, y, editWidth, editH, hwnd, (HMENU)IDD_EDIT_NAME, g_hInst, NULL);
    y += spacing;
    
    // 命令（程序 + 参数写在同一行）
    CreateWindowW(L"STATIC", L"命令:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        lx + labelWidth, y, editWidth - browseW - DPI_SCALE(5), editH, hwnd, (HMENU)IDD_EDIT_PATH, g_hInst, NULL);
    CreateWindowW(L"BUTTON", L"浏览...", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        lx + labelWidth + editWidth - browseW, y, browseW, editH, hwnd, (HMENU)IDD_BTN_BROWSE_PATH, g_hInst, NULL);
    y += spacing;
    
    // 启动路径
    CreateWindowW(L"STATIC", L"启动路径:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        lx + labelWidth, y, editWidth, editH, hwnd, (HMENU)IDD_EDIT_START, g_hInst, NULL);
    y += spacing;
    
    // 打开方式
    CreateWindowW(L"STATIC", L"打开方式:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    HWND hComboMode = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        lx + labelWidth, y, comboW, comboH, hwnd, (HMENU)IDD_COMBO_MODE, g_hInst, NULL);
    SendMessageW(hComboMode, CB_ADDSTRING, 0, (LPARAM)L"独立");
    SendMessageW(hComboMode, CB_ADDSTRING, 0, (LPARAM)L"合并");
    y += spacing;
    
    // 窗口模式
    CreateWindowW(L"STATIC", L"窗口模式:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    HWND hComboWindow = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        lx + labelWidth, y, comboW, comboH, hwnd, (HMENU)IDD_COMBO_WINDOW, g_hInst, NULL);
    SendMessageW(hComboWindow, CB_ADDSTRING, 0, (LPARAM)L"常规");
    SendMessageW(hComboWindow, CB_ADDSTRING, 0, (LPARAM)L"最大化");
    SendMessageW(hComboWindow, CB_ADDSTRING, 0, (LPARAM)L"最小化");
    y += spacing;
    
    // 图标文件
    CreateWindowW(L"STATIC", L"图标文件:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        lx + labelWidth, y, editWidth - browseW - DPI_SCALE(5), editH, hwnd, (HMENU)IDD_EDIT_ICON_FILE, g_hInst, NULL);
    CreateWindowW(L"BUTTON", L"浏览...", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        lx + labelWidth + editWidth - browseW, y, browseW, editH, hwnd, (HMENU)IDD_BTN_BROWSE_ICON_FILE, g_hInst, NULL);
    y += spacing;
    
    // 图标 (index label + icon list)
    CreateWindowW(L"STATIC", L"图标:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowW(L"STATIC", L"0", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, lx + labelWidth, y, DPI_SCALE(30), editH, hwnd, (HMENU)IDD_ICON_INDEX, g_hInst, NULL);
    
    HWND hIconList = CreateWindowExW(0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_ICON | LVS_SHOWSELALWAYS | LVS_SINGLESEL | WS_BORDER,
        lx + labelWidth + DPI_SCALE(35), y, editWidth - DPI_SCALE(35), iconListH,
        hwnd, (HMENU)IDD_ICON_LIST, g_hInst, NULL);
    SendMessageW(hIconList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_DOUBLEBUFFER);
    y += iconListH + DPI_SCALE(5);
    
    // 扩展名 (multiline, 3 lines)
    CreateWindowW(L"STATIC", L"扩展名:", WS_CHILD | WS_VISIBLE, lx, y, labelWidth, editH, hwnd, NULL, g_hInst, NULL);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                    ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | ES_WANTRETURN,
                    lx + labelWidth, y, editWidth, typeH, hwnd, (HMENU)IDD_EDIT_TYPE, g_hInst, NULL);
    
    // 按钮 (anchored to the bottom edge of the client area, no dead space below;
    // right edge of Cancel aligns with the content's right edge)
    int btnRowY = clientH - margin - btnH;
    CreateWindowW(L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        lx + labelWidth + editWidth - DPI_SCALE(160), btnRowY, DPI_SCALE(70), btnH, hwnd, (HMENU)IDD_BTN_OK, g_hInst, NULL);
    CreateWindowW(L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        lx + labelWidth + editWidth - DPI_SCALE(80), btnRowY, DPI_SCALE(70), btnH, hwnd, (HMENU)IDD_BTN_CANCEL, g_hInst, NULL);
    
    SetDialogFont(hwnd, g_hFont);

    // Every EDIT field gets Ctrl+A (see EditBoxSubclassProc)
    {
        static const int editIds[] = {
            IDD_EDIT_NAME, IDD_EDIT_PATH, IDD_EDIT_START, IDD_EDIT_ICON_FILE, IDD_EDIT_TYPE
        };
        for (int i = 0; i < (int)(sizeof(editIds) / sizeof(editIds[0])); i++) {
            HWND hEdit = GetDlgItem(hwnd, editIds[i]);
            if (hEdit) SetWindowSubclass(hEdit, EditBoxSubclassProc, 1, 0);
        }
    }
    
    SetWindowSubclass(hwnd, EditDialogSubclassProc, 0, 0);
    
    if (index >= 0 && index < g_programCount) {
        ProgramConfig* prog = &g_programs[index];
        SetDlgItemTextW(hwnd, IDD_EDIT_NAME, prog->name);
        SetDlgItemTextW(hwnd, IDD_EDIT_PATH, prog->path);
        SetDlgItemTextW(hwnd, IDD_EDIT_START, prog->start);
        SetDlgItemTextW(hwnd, IDD_EDIT_TYPE, prog->type);
        SendDlgItemMessageW(hwnd, IDD_COMBO_MODE, CB_SETCURSEL, ProgramMode(prog), 0);
        SendDlgItemMessageW(hwnd, IDD_COMBO_WINDOW, CB_SETCURSEL, ProgramWindow(prog), 0);
        
        // The icon field shows the raw "path,index" text; the preview uses the
        // already resolved copy from the program state, so opening the dialog
        // does not run the $(...) command a second time
        WCHAR rawIcon[MAX_PATH_LEN];
        WCHAR resolvedIcon[MAX_PATH_LEN];
        wcscpy_s(rawIcon, MAX_PATH_LEN, prog->icon);
        wcscpy_s(resolvedIcon, MAX_PATH_LEN, ProgramIcon(prog));

        WCHAR* rawComma = wcsrchr(rawIcon, L',');
        if (rawComma) {
            WCHAR* resolvedComma = wcsrchr(resolvedIcon, L',');

            *rawComma = L'\0';
            g_selectedIconIndex = _wtoi(rawComma + 1);
            if (resolvedComma) *resolvedComma = L'\0';

            // Suppressed so the EN_CHANGE handler does not resolve the raw
            // value again while it is being written into the field
            g_iconPreviewSuppressed = TRUE;
            SetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, rawIcon);
            g_iconPreviewSuppressed = FALSE;

            WCHAR idxStr[16];
            swprintf(idxStr, 16, L"%d", g_selectedIconIndex);
            SetDlgItemTextW(hwnd, IDD_ICON_INDEX, idxStr);
            ExtractAndShowIcons(hwnd, resolvedIcon);
            
            // Select the correct icon
            if (g_selectedIconIndex >= 0) {
                ListView_SetItemState(hIconList, g_selectedIconIndex, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            }
        }
    } else if (wcslen(g_prefillPath) > 0) {
        SetDlgItemTextW(hwnd, IDD_EDIT_NAME, g_prefillName);
        SetDlgItemTextW(hwnd, IDD_EDIT_PATH, g_prefillPath);
        SetDlgItemTextW(hwnd, IDD_EDIT_START, g_prefillStart);
        SetDlgItemTextW(hwnd, IDD_EDIT_ICON_FILE, g_prefillPath);
        ExtractAndShowIcons(hwnd, g_prefillPath);
        if (wcslen(g_prefillType) > 0) {
            SetDlgItemTextW(hwnd, IDD_EDIT_TYPE, g_prefillType);
        }
        SendDlgItemMessageW(hwnd, IDD_COMBO_MODE, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(hwnd, IDD_COMBO_WINDOW, CB_SETCURSEL, 0, 0);
    } else {
        SendDlgItemMessageW(hwnd, IDD_COMBO_MODE, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(hwnd, IDD_COMBO_WINDOW, CB_SETCURSEL, 0, 0);
    }
    
    g_editIndex = index;
    
    EnableWindow(parent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    
    MSG msg;
    while (IsWindow(hwnd) && GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsWindow(hwnd)) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    PopulateListView();
}

// Delete selected programs
void DeleteSelectedPrograms(HWND hwnd) {
    int selectedCount = (int)SendMessageW(g_hListView, LVM_GETSELECTEDCOUNT, 0, 0);
    
    if (selectedCount == 0) {
        MessageBoxW(hwnd, L"请先选择要删除的程序！", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }
    
    WCHAR msg[256];
    swprintf(msg, 256, L"确定要删除选中的 %d 个程序吗？", selectedCount);
    
    if (MessageBoxW(hwnd, msg, L"确认删除", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    
    // Collect selected indices
    int indices[MAX_PROGRAMS];
    int count = 0;
    int idx = -1;
    while ((idx = (int)SendMessageW(g_hListView, LVM_GETNEXTITEM, idx, LVNI_SELECTED)) != -1) {
        indices[count++] = idx;
    }
    
    // Sort descending so we delete from end to beginning
    for (int i = 0; i < count - 1; i++) {
        for (int j = i + 1; j < count; j++) {
            if (indices[i] < indices[j]) {
                int tmp = indices[i];
                indices[i] = indices[j];
                indices[j] = tmp;
            }
        }
    }
    
    // Delete from highest index to lowest
    for (int i = 0; i < count; i++) {
        int delIdx = indices[i];
        if (delIdx >= 0 && delIdx < g_programCount) {
            for (int j = delIdx; j < g_programCount - 1; j++) {
                g_programs[j] = g_programs[j + 1];
            }
            g_programCount--;
        }
    }
    
    PopulateListView();
    SavePrograms();
}

// Show about dialog
void ShowAboutDialog(HWND parent) {
    WCHAR msg[512];
    // Extract year from compile date (e.g. "Jun 24 2026" -> "2026")
    const char* date = __DATE__;
    const char* yearStr = date + strlen(date) - 4;
    int year = atoi(yearStr);
    
    swprintf(msg, 512,
        L"F4Menu v%S\n\n"
        L"Windows 扩展名关联与文件打开工具\n\n"
        L"使用纯 Win32 API 开发\n"
        L"兼容 Windows XP 到 Windows 11\n\n"
        L"© %d",
        F4MENU_VERSION_A, year);
    
    MessageBoxW(parent, msg, L"关于 F4Menu", MB_OK | MB_ICONINFORMATION);
}

// Add program from exe file path (used by button and drag-and-drop)
void AddProgramFromFilePath(HWND hwnd, const WCHAR* exePath) {
    WCHAR* lastDot = wcsrchr(exePath, L'.');
    if (lastDot && _wcsicmp(lastDot, L".exe") == 0) {
        WCHAR prodName[MAX_NAME_LEN] = {0};
        if (GetExeProductName(exePath, prodName, MAX_NAME_LEN) && wcslen(prodName) > 0) {
            wcscpy_s(g_prefillName, MAX_NAME_LEN, prodName);
        } else {
            WCHAR* lastSlash = wcsrchr(exePath, L'\\');
            WCHAR* name = lastSlash ? lastSlash + 1 : exePath;
            wcscpy_s(g_prefillName, MAX_NAME_LEN, name);
            WCHAR* dot = wcsrchr(g_prefillName, L'.');
            if (dot) *dot = L'\0';
        }
    } else {
        WCHAR* lastSlash = wcsrchr(exePath, L'\\');
        WCHAR* name = lastSlash ? lastSlash + 1 : exePath;
        wcscpy_s(g_prefillName, MAX_NAME_LEN, name);
        WCHAR* dot = wcsrchr(g_prefillName, L'.');
        if (dot) *dot = L'\0';
    }

    wcscpy_s(g_prefillPath, MAX_PATH_LEN, exePath);
    g_prefillStart[0] = L'\0';
    g_prefillType[0] = L'\0';

    ShowEditDialog(hwnd, -1);

    g_prefillPath[0] = L'\0';
    g_prefillName[0] = L'\0';
    g_prefillType[0] = L'\0';
}

// Write time and size of the config file as F4Menu last read or wrote it.  A
// difference means the file was edited outside (the "编辑配置" button opens it in
// a text editor) and the list has to be reloaded before anything writes the
// in-memory programs back over those edits.
static ULONGLONG g_iniStamp = 0;
static DWORD g_iniStampSize = 0;

static void IniStampNow(void) {
    WIN32_FILE_ATTRIBUTE_DATA fad;

    g_iniStamp = 0;
    g_iniStampSize = 0;
    if (GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &fad)) {
        g_iniStamp = ((ULONGLONG)fad.ftLastWriteTime.dwHighDateTime << 32) |
                     fad.ftLastWriteTime.dwLowDateTime;
        g_iniStampSize = fad.nFileSizeLow;
    }
}

static BOOL IniFileChanged(void) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    ULONGLONG stamp;

    if (!GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &fad)) return FALSE;
    stamp = ((ULONGLONG)fad.ftLastWriteTime.dwHighDateTime << 32) |
            fad.ftLastWriteTime.dwLowDateTime;
    return stamp != g_iniStamp || fad.nFileSizeLow != g_iniStampSize;
}

// Open the configuration file in the text editor named by [General] TextEditor.
//
// The value is either the section name of one of the configured programs (its
// command line is used, with the file appended or placed at %1 / %*) or a
// command line of its own (path, arguments, %ENV%, $(...)).  With no value, or
// one that names no existing file, the shell opens the .ini with whatever is
// associated with it.
static void OpenConfigFileInEditor(HWND hwnd) {
    WCHAR iniPath[MAX_PATH];
    WCHAR* files[1];

    GetIniFilePath(iniPath, MAX_PATH);
    files[0] = iniPath;

    // The icon worker resolves paths too: stop it so nothing touches the caches
    // or the program list concurrently, and let the window restart it below
    StopIconFillThread();

    if (g_textEditor[0]) {
        for (int i = 0; i < g_programCount; i++) {
            if (_wcsicmp(g_programs[i].name, g_textEditor) == 0) {
                ExecuteProgram(&g_programs[i], files, 1);
                PostMessageW(hwnd, WM_APP_FILLICONS, 0, 0);
                return;
            }
        }

        // Not a section name: use it as a command line, through the same path a
        // program entry takes so %1 / %* and quoting behave the same way
        ProgramConfig tmp;

        memset(&tmp, 0, sizeof(tmp));
        wcscpy_s(tmp.name, MAX_NAME_LEN, L"文本编辑器");
        wcscpy_s(tmp.path, MAX_COMMAND_LEN, g_textEditor);
        tmp.mode = MODE_SEPARATE;
        tmp.window = WINDOW_INHERIT;

        if (PathExists(ProgramPath(&tmp))) {
            ExecuteProgram(&tmp, files, 1);
            PostMessageW(hwnd, WM_APP_FILLICONS, 0, 0);
            return;
        }
    }

    // Nothing configured, or it names nothing that exists
    ShellExecuteW(hwnd, L"open", iniPath, NULL, NULL, SW_SHOWNORMAL);
    PostMessageW(hwnd, WM_APP_FILLICONS, 0, 0);
}

// Main window procedure
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            // Create ListView
            HWND hListView = CreateWindowExW(
                WS_EX_CLIENTEDGE,
                WC_LISTVIEWW,
                L"",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | WS_BORDER,
                DPI_SCALE(10), DPI_SCALE(10), DPI_SCALE(760), DPI_SCALE(480),
                hwnd, (HMENU)IDC_LISTVIEW, g_hInst, NULL
            );
            
            InitListView(hwnd);
            PopulateListView();
            
            // Create buttons (initial position only; WM_SIZE re-anchors the row
            // to the bottom edge with the Exit button aligned to the list's right)
            int btnY = DPI_SCALE(500);
            int btnX = DPI_SCALE(10);
            int btnWidth = DPI_SCALE(72);
            int btnHeight = DPI_SCALE(30);
            int btnSpacing = DPI_SCALE(82);
            
            CreateWindowW(L"BUTTON", L"添加", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_ADD, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"编辑", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_EDIT, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"删除", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_DELETE, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"上移", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_UP, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"下移", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_DOWN, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"编辑配置", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_EDITINI, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"关于", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_ABOUT, g_hInst, NULL);
            btnX += btnSpacing;
            
            CreateWindowW(L"BUTTON", L"退出", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                btnX, btnY, btnWidth, btnHeight, hwnd, (HMENU)IDC_BTN_EXIT, g_hInst, NULL);
            
            SetDialogFont(hwnd, g_hFont);
            
            DragAcceptFiles(hwnd, TRUE);
            
            return 0;
        }
        
        case WM_SIZE: {
            int width = LOWORD(lParam);
            int height = HIWORD(lParam);

            // Button row metrics; a DPI_SCALE(10) gap separates the list from
            // the buttons (mirroring the DPI_SCALE(10) outer margins).
            int btnHeight = DPI_SCALE(30);
            int btnGap = DPI_SCALE(10);
            int btnRowReserve = btnGap + btnHeight + DPI_SCALE(10); // gap + row + bottom margin

            // Resize ListView so its bottom edge sits btnGap above the button row
            SetWindowPos(g_hListView, NULL, DPI_SCALE(10), DPI_SCALE(10),
                         width - DPI_SCALE(20), height - btnRowReserve - DPI_SCALE(10), SWP_NOZORDER);

            // Button row: Add anchors to the ListView's left edge, Exit to its
            // right edge; the middle buttons spread evenly in between.
            int btnY = height - btnRowReserve + btnGap;
            int btnLeft = DPI_SCALE(10);                   // matches ListView left edge
            int btnRight = width - DPI_SCALE(10);          // matches ListView right edge
            int btnW = DPI_SCALE(72);
            int btnCount = 8;

            // Even spacing: each button's left edge = left + i * step,
            // except the last which is flush right (step absorbed by widths).
            int span = btnRight - btnLeft - btnW;          // travel of the button's left edge
            int step = span / (btnCount - 1);

            const int btnIds[8] = {
                IDC_BTN_ADD, IDC_BTN_EDIT, IDC_BTN_DELETE, IDC_BTN_UP,
                IDC_BTN_DOWN, IDC_BTN_EDITINI, IDC_BTN_ABOUT, IDC_BTN_EXIT
            };
            for (int i = 0; i < btnCount; i++) {
                int bx = btnLeft + (i == btnCount - 1 ? span : step * i);
                SetWindowPos(GetDlgItem(hwnd, btnIds[i]), NULL, bx, btnY, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            }

            return 0;
        }
        
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDC_BTN_ADD: {
                    OPENFILENAMEW ofn = {0};
                    WCHAR fileName[MAX_PATH] = {0};
                    
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"可执行文件 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
                    ofn.lpstrFile = fileName;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.lpstrTitle = L"选择要添加的程序";
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    
                    if (GetOpenFileNameW(&ofn)) {
                        AddProgramFromFilePath(hwnd, fileName);
                    }
                    return 0;
                }
                
                case IDC_BTN_EDIT: {
                    int selected = (int)SendMessageW(g_hListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
                    if (selected >= 0) {
                        ShowEditDialog(hwnd, selected);
                    } else {
                        MessageBoxW(hwnd, L"请先选择要编辑的程序！", L"提示", MB_OK | MB_ICONINFORMATION);
                    }
                    return 0;
                }
                
                case IDC_BTN_DELETE:
                    DeleteSelectedPrograms(hwnd);
                    return 0;
                
                case IDC_BTN_UP: {
                    MoveSelectedProgram(-1);
                    return 0;
                }
                
                case IDC_BTN_DOWN: {
                    MoveSelectedProgram(1);
                    return 0;
                }

                case IDC_BTN_EDITINI:
                    OpenConfigFileInEditor(hwnd);
                    return 0;
                
                case IDC_BTN_ABOUT:
                    ShowAboutDialog(hwnd);
                    return 0;
                
                case IDC_BTN_EXIT:
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
            }
            break;
        }
        
        case WM_NOTIFY: {
            LPNMHDR nmhdr = (LPNMHDR)lParam;
            if (nmhdr->idFrom == IDC_LISTVIEW) {
                if (nmhdr->code == NM_DBLCLK) {
                    int selected = (int)SendMessageW(g_hListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
                    if (selected >= 0) {
                        ShowEditDialog(hwnd, selected);
                    }
                } else if (nmhdr->code == LVN_BEGINDRAG) {
                    LPNMLISTVIEW nmlv = (LPNMLISTVIEW)lParam;
                    g_dragging = TRUE;
                    g_dragIndex = nmlv->iItem;
                    g_dragTarget = -1;

                    g_dragImageList = (HIMAGELIST)SendMessageW(g_hListView, LVM_CREATEDRAGIMAGE, nmlv->iItem, 0);
                    POINT pt = {nmlv->ptAction.x, nmlv->ptAction.y};
                    ClientToScreen(g_hListView, &pt);
                    ImageList_DragEnter(GetDesktopWindow(), pt.x, pt.y);
                    ImageList_DragShowNolock(TRUE);
                    SetCapture(hwnd);
                }
            }
            return 0;
        }
        
        case WM_MOUSEMOVE: {
            if (g_dragging) {
                int x = GET_X_LPARAM(lParam);
                int y = GET_Y_LPARAM(lParam);
                ImageList_DragMove(x, y);

                POINT pt = {x, y};
                MapWindowPoints(hwnd, g_hListView, &pt, 1);

                int prevTarget = g_dragTarget;
                LVHITTESTINFO hit = {0};
                hit.pt = pt;
                g_dragTarget = (int)SendMessageW(g_hListView, LVM_HITTEST, 0, (LPARAM)&hit);

                if (g_dragTarget != prevTarget) {
                    if (prevTarget >= 0)
                        ListView_SetItemState(g_hListView, prevTarget, 0, LVIS_CUT);
                    if (g_dragTarget >= 0 && g_dragTarget != g_dragIndex)
                        ListView_SetItemState(g_hListView, g_dragTarget, LVIS_CUT, LVIS_CUT);
                }
            }
            return 0;
        }
        
        case WM_LBUTTONUP: {
            if (g_dragging) {
                g_dragging = FALSE;
                ImageList_DragLeave(GetDesktopWindow());
                ImageList_DragShowNolock(FALSE);
                if (g_dragImageList) {
                    ImageList_Destroy(g_dragImageList);
                    g_dragImageList = NULL;
                }
                ReleaseCapture();

                if (g_dragTarget >= 0 && g_dragTarget != g_dragIndex && g_dragTarget < g_programCount) {
                    // Reorder the data and refresh only the affected rows
                    RotateProgramArray(g_dragIndex, g_dragTarget);
                    RefreshListViewRows(g_dragIndex, g_dragTarget);

                    SavePrograms();
                    ListView_SetItemState(g_hListView, g_dragTarget, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                }

                // Clear the drag highlight
                ListView_SetItemState(g_hListView, -1, 0, LVIS_CUT);
                g_dragTarget = -1;
            }
            return 0;
        }
        
        case WM_GETMINMAXINFO: {
            // Keep the window large enough for the button row (about 640 px
            // wide for eight buttons) and the list plus button row vertically
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = DPI_SCALE(660);
            mmi->ptMinTrackSize.y = DPI_SCALE(350);
            return 0;
        }

        case WM_ACTIVATE:
            // Coming back from the external editor (the "编辑配置" button): if
            // the file changed, reload it before the in-memory list can write
            // its stale copy back over the edits
            if (LOWORD(wParam) != WA_INACTIVE && IniFileChanged()) {
                LoadPrograms();
                PopulateListView();
            }
            return 0;

        case WM_DROPFILES: {
            HDROP hDrop = (HDROP)wParam;
            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
            for (UINT i = 0; i < count; i++) {
                WCHAR filePath[MAX_PATH];
                DragQueryFileW(hDrop, i, filePath, MAX_PATH);
                WCHAR* ext = wcsrchr(filePath, L'.');
                if (ext && _wcsicmp(ext, L".exe") == 0) {
                    AddProgramFromFilePath(hwnd, filePath);
                }
            }
            DragFinish(hDrop);
            return 0;
        }
        
        case WM_APP_FILLICONS:
            // Posted by PopulateListView: rows are in place, the icon worker starts
            FillListViewIcons();
            return 0;

        case WM_APP_ICON_READY: {
            // One icon from the worker: put it on its row unless the list was
            // rebuilt in the meantime
            IconReady* ready = (IconReady*)lParam;
            if (ready) {
                if (ready->hIcon) {
                    if (ready->generation == g_iconGeneration) {
                        ApplyRowIcon(ready->index, ready->hIcon);
                    }
                    DestroyIcon(ready->hIcon);
                }
                HeapFree(GetProcessHeap(), 0, ready);
            }
            return 0;
        }
        
        case WM_CLOSE: {
            // Save window position and size
            RECT rc;
            GetWindowRect(hwnd, &rc);
            g_settings.winPosX = rc.left;
            g_settings.winPosY = rc.top;
            g_settings.winWidth = rc.right - rc.left;
            g_settings.winHeight = rc.bottom - rc.top;
            SaveSettings();
            
            DestroyWindow(hwnd);
            return 0;
        }
        
        case WM_DESTROY:
            StopIconFillThread();
            if (g_hImageList) {
                ImageList_Destroy(g_hImageList);
            }
            if (g_hFont) {
                DeleteObject(g_hFont);
                g_hFont = NULL;
            }
            PostQuitMessage(0);
            return 0;
    }
    
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Configuration mode
int ConfigMode() {
    double t0 = TimingBegin();

    if (g_timingOn) TimingMark("config: begin");
    EnsureUiInit();
    LoadSettings();
    LoadPrograms();
    
    // Register window class
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"F4MenuConfig";
    wc.hIcon = LoadIcon(g_hInst, MAKEINTRESOURCE(1));
    wc.hIconSm = LoadIcon(g_hInst, MAKEINTRESOURCE(1));
    
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"窗口类注册失败！", L"错误", MB_OK | MB_ICONERROR);
        return 1;
    }
    
    // Create main window
    // Clamp the saved window rectangle to the monitor containing its title
    // bar.  Without this, a saved position from a previous (larger) monitor
    // setup can leave the bottom button row off-screen.
    int cw = g_settings.winWidth;
    int ch = g_settings.winHeight;
    int cx = g_settings.winPosX;
    int cy = g_settings.winPosY;

    HMONITOR hMon = MonitorFromPoint(
        (POINT){ cx + 100, cy + 20 }, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        int workW = mi.rcWork.right - mi.rcWork.left;
        int workH = mi.rcWork.bottom - mi.rcWork.top;
        if (cw > workW) cw = workW;
        if (ch > workH) ch = workH;
        if (cw < DPI_SCALE(540)) cw = DPI_SCALE(540);
        if (ch < DPI_SCALE(350)) ch = DPI_SCALE(350);
        if (cx > mi.rcWork.right - cw) cx = mi.rcWork.right - cw;
        if (cy > mi.rcWork.bottom - ch) cy = mi.rcWork.bottom - ch;
        if (cx < mi.rcWork.left) cx = mi.rcWork.left;
        if (cy < mi.rcWork.top) cy = mi.rcWork.top;
    }

    HWND hwnd = CreateWindowExW(
        0,
        L"F4MenuConfig",
        L"F4Menu - 配置",
        WS_OVERLAPPEDWINDOW,
        cx, cy,
        cw, ch,
        NULL, NULL, g_hInst, NULL
    );
    
    if (!hwnd) {
        MessageBoxW(NULL, L"窗口创建失败！", L"错误", MB_OK | MB_ICONERROR);
        return 1;
    }
    
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    if (g_timingOn) {
        TimingMark("config: first window painted ms=%.3f", TimingSpan(t0, NULL));
    }
    
    // Message loop
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    
    return (int)msg.wParam;
}

// Match file extension with type list
BOOL MatchExtension(const WCHAR* fileExt, const WCHAR* typeList) {
    if (!fileExt || !typeList) return FALSE;
    
    // Check for wildcard
    if (wcschr(typeList, L'*')) return TRUE;
    
    // Walk the comma separated list in place instead of copying it into a
    // buffer and tokenising it: this runs once per program per file and the
    // lists run to several hundred characters (several thousand in total), so
    // the copy plus the write-backs showed up on every launch.
    size_t extLen = wcslen(fileExt);
    const WCHAR* p = typeList;

    while (*p) {
        // Trim whitespace (only spaces, like the copy-and-tokenise version)
        while (*p == L' ') p++;
        if (*p == L'\0') break;
        if (*p == L',') { p++; continue; }   // a run of commas is one separator

        const WCHAR* start = p;
        while (*p && *p != L',') p++;

        if ((size_t)(p - start) == extLen && _wcsnicmp(start, fileExt, extLen) == 0) {
            return TRUE;
        }

        if (*p == L',') p++;
    }

    return FALSE;
}

// Start a program for a prepared command line ("path" + parameters).
//
// A plain executable that exists is started with CreateProcessW: it skips the
// shell association machinery (file type lookup, App Paths, COM plumbing) that
// ShellExecuteExW runs on every call.  Everything else - a non-executable
// path, a missing file, a manifest that asks for elevation - falls back to the
// shell, so behaviour is unchanged whenever the fast path does not apply.
static BOOL LaunchProcess(const WCHAR* cmdLine, const WCHAR* path,
                          const WCHAR* startDir, int nShowCmd) {
    HANDLE hProcess = NULL;
    BOOL ok = FALSE;

    size_t pathLen = wcslen(path);
    if (pathLen >= 5) {
        const WCHAR* ext = path + pathLen - 4;
        if ((_wcsicmp(ext, L".exe") == 0 || _wcsicmp(ext, L".com") == 0) &&
            PathExists(path)) {
            // CreateProcessW may write into the command line buffer, so give
            // it a copy: the caller's string must stay intact for the shell
            // fallback below.
            WCHAR attempt[MAX_PATH_LEN * 4];
            wcscpy_s(attempt, MAX_PATH_LEN * 4, cmdLine);

            STARTUPINFOW si = {0};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = (WORD)nShowCmd;

            PROCESS_INFORMATION pi = {0};
            if (CreateProcessW(path, attempt, NULL, NULL, FALSE, 0, NULL,
                               (startDir && *startDir) ? startDir : NULL,
                               &si, &pi)) {
                CloseHandle(pi.hThread);
                hProcess = pi.hProcess;
                ok = TRUE;
            }
        }
    }

    if (!ok) {
        SHELLEXECUTEINFOW sei = {0};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpFile = path;
        sei.lpParameters = cmdLine + pathLen + 3;   // skip the quoted path
        sei.lpDirectory = (startDir && *startDir) ? startDir : NULL;
        sei.nShow = nShowCmd;

        ok = ShellExecuteExW(&sei);
        hProcess = sei.hProcess;
    }

    if (hProcess) CloseHandle(hProcess);
    return ok;
}

// ---------------------------------------------------------------------------
// %1, %2 ... and %* in Param
//
// The command line used to be "program" + Param + the file list, so a Param
// holding "%1" passed that text to the program instead of the file name.  A
// Param that mentions a placeholder is now filled from the files on the
// command line instead: %1 is the first file, %2 the second (... up to %9),
// and %* every file, quoted and separated by one space.  A literal percent
// sign is written as %%.  Only when no placeholder appears is the old
// behaviour kept and the file list appended at the end.
//
// The substituted values are quoted: the file names come from a shell command
// line and may well contain spaces.  %0 is left alone, so a .bat wrapper can
// still use the script name cmd.exe gives it.
// ---------------------------------------------------------------------------

// Append one string, reporting FALSE when it does not fit instead of
// truncating the command line silently.
static BOOL AppendText(WCHAR* dst, DWORD size, DWORD* pos, const WCHAR* text, DWORD count) {
    if (count == 0) return TRUE;
    if (*pos + count >= size) return FALSE;

    CopyMemory(dst + *pos, text, (size_t)count * sizeof(WCHAR));
    *pos += count;
    dst[*pos] = L'\0';
    return TRUE;
}

// Leading and trailing separator of one appended value: a plain space between
// two values, nothing at the very start and nothing after the last one.
static BOOL AppendSeparated(WCHAR* dst, DWORD size, DWORD* pos, BOOL* first) {
    if (*first) {
        *first = FALSE;
        return TRUE;
    }
    return AppendText(dst, size, pos, L" ", 1);
}

// One file, quoted.  Used for %1 ... %9 and for the entries of %*.
static BOOL AppendQuotedFile(WCHAR* dst, DWORD size, DWORD* pos, const WCHAR* file) {
    DWORD len;

    if (!file || !*file) return TRUE;

    len = (DWORD)wcslen(file);
    if (!AppendText(dst, size, pos, L"\"", 1)) return FALSE;
    if (!AppendText(dst, size, pos, file, len)) return FALSE;
    return AppendText(dst, size, pos, L"\"", 1);
}

// TRUE when Param places the files itself; the file list is then not appended
// a second time at the end of the command line.
BOOL ParamUsesPlaceholders(const WCHAR* param) {
    const WCHAR* p;

    for (p = param; p && *p; p++) {
        if (*p != L'%') continue;
        if (p[1] == L'%' || p[1] == L'\0') { p++; continue; }   // escaped percent
        if (p[1] == L'*' || (p[1] >= L'1' && p[1] <= L'9')) return TRUE;
    }

    return FALSE;
}

// Fill one Param value from the file list.  FALSE when the result does not
// fit, so the caller reports an error instead of starting the program with a
// command line that lost its tail.
static BOOL ExpandParamPlaceholders(const WCHAR* param, WCHAR** files, int fileCount,
                                    WCHAR* out, DWORD outSize) {
    DWORD pos = 0;
    BOOL firstFile = TRUE;
    const WCHAR* p;

    out[0] = L'\0';

    for (p = param; *p; p++) {
        if (*p != L'%') {
            if (!AppendText(out, outSize, &pos, p, 1)) return FALSE;
            continue;
        }

        if (p[1] == L'%') {                         // %% is one percent sign
            if (!AppendText(out, outSize, &pos, L"%", 1)) return FALSE;
            p++;
            continue;
        }

        if (p[1] == L'\0') {                        // a lone percent at the end
            if (!AppendText(out, outSize, &pos, p, 1)) return FALSE;
            continue;
        }

        if (p[1] == L'*') {
            for (int i = 0; i < fileCount; i++) {
                if (!files[i] || !*files[i]) continue;
                if (!AppendSeparated(out, outSize, &pos, &firstFile)) return FALSE;
                if (!AppendQuotedFile(out, outSize, &pos, files[i])) return FALSE;
            }
            firstFile = TRUE;       // the next value starts a new group
            p++;
            continue;
        }

        if (p[1] >= L'1' && p[1] <= L'9') {
            int index = p[1] - L'0';

            // A file that was not passed (%3 with two files) leaves nothing
            if (index <= fileCount && !AppendQuotedFile(out, outSize, &pos, files[index - 1])) {
                return FALSE;
            }
            p++;
            continue;
        }

        // A percent sign that starts nothing known is kept as written (%0 too)
        if (!AppendText(out, outSize, &pos, p, 1)) return FALSE;
    }

    out[pos] = L'\0';
    return TRUE;
}

// Execute program with files
void ExecuteProgram(ProgramConfig* prog, WCHAR** files, int fileCount) {
    WCHAR expandedPath[MAX_PATH_LEN];
    WCHAR expandedStart[MAX_PATH_LEN];
    WCHAR baseArgs[MAX_PARAM_LEN];
    WCHAR argsLine[MAX_PATH_LEN * 4];
    BOOL usesPlaceholders;
    double t0 = TimingBegin();
    
    wcscpy_s(expandedPath, MAX_PATH_LEN, ProgramPath(prog));
    ExpandEnvStrings(prog->start, expandedStart, MAX_PATH_LEN);

    // The arguments of the command line; %ENV% and $(...) are already expanded
    // by ResolveProgramPaths, so this is the plain text the placeholders see
    ExpandEnvStrings(ProgramArgs(prog), baseArgs, MAX_PARAM_LEN);

    usesPlaceholders = ParamUsesPlaceholders(baseArgs);
    
    // Determine window state
    int nShowCmd = SW_SHOWNORMAL;
    int windowMode = ProgramWindow(prog);
    if (windowMode == WINDOW_MAX) nShowCmd = SW_SHOWMAXIMIZED;
    else if (windowMode == WINDOW_MIN) nShowCmd = SW_SHOWMINIMIZED;
    
    if (ProgramMode(prog) == MODE_SEPARATE) {
        // Independent mode - launch for each file
        for (int i = 0; i < fileCount; i++) {
            WCHAR cmdLine[MAX_PATH_LEN * 4];
            WCHAR* oneFile[1];

            oneFile[0] = files[i];

            if (usesPlaceholders) {
                if (!ExpandParamPlaceholders(baseArgs, oneFile, 1,
                                             argsLine, MAX_PATH_LEN * 4)) {
                    MessageBoxW(NULL, L"启动参数太长，无法生成命令行！", L"错误", MB_OK | MB_ICONERROR);
                    return;
                }
                swprintf(cmdLine, MAX_PATH_LEN * 4, L"\"%s\" %s", expandedPath, argsLine);
            } else {
                swprintf(cmdLine, MAX_PATH_LEN * 4, L"\"%s\" %s \"%s\"", 
                    expandedPath, baseArgs, files[i]);
            }
            
            if (!LaunchProcess(cmdLine, expandedPath, expandedStart, nShowCmd)) {
                WCHAR errMsg[512];
                swprintf(errMsg, 512, L"无法启动程序：%s\n文件：%s", prog->name, files[i]);
                MessageBoxW(NULL, errMsg, L"错误", MB_OK | MB_ICONERROR);
            }
        }
    } else {
        // Merged mode - launch once with all files
        WCHAR cmdLine[MAX_PATH_LEN * 4] = {0};
        
        if (usesPlaceholders) {
            if (!ExpandParamPlaceholders(baseArgs, files, fileCount,
                                         argsLine, MAX_PATH_LEN * 4)) {
                MessageBoxW(NULL, L"启动参数太长，无法生成命令行！", L"错误", MB_OK | MB_ICONERROR);
                return;
            }
            swprintf(cmdLine, MAX_PATH_LEN * 4, L"\"%s\" %s", expandedPath, argsLine);
        } else {
            swprintf(cmdLine, MAX_PATH_LEN * 4, L"\"%s\" %s", expandedPath, baseArgs);

            for (int i = 0; i < fileCount; i++) {
                wcscat_s(cmdLine, MAX_PATH_LEN * 4, L" \"");
                wcscat_s(cmdLine, MAX_PATH_LEN * 4, files[i]);
                wcscat_s(cmdLine, MAX_PATH_LEN * 4, L"\"");
            }
        }
        
        if (!LaunchProcess(cmdLine, expandedPath, expandedStart, nShowCmd)) {
            WCHAR errMsg[512];
            swprintf(errMsg, 512, L"无法启动程序：%s", prog->name);
            MessageBoxW(NULL, errMsg, L"错误", MB_OK | MB_ICONERROR);
        }
    }

    if (g_timingOn) {
        TimingMark("execute: started, %d file(s) ms=%.3f", fileCount, TimingSpan(t0, NULL));
        TimingMarkW("execute: program", prog->name);
    }
}

// Icon bitmap cache for LaunchMode menu (avoids duplicate ExtractIconExW calls)
#define ICON_CACHE_SIZE 256

typedef struct {
    WCHAR path[MAX_PATH_LEN];
    int size;
    HBITMAP hBitmap;
} IconCacheEntry;

static IconCacheEntry g_iconCache[ICON_CACHE_SIZE];
static int g_iconCacheCount = 0;

static HBITMAP GetCachedIconBitmap(const WCHAR* iconPath, int size) {
    WCHAR filePath[MAX_PATH_LEN];
    WCHAR cacheKey[MAX_PATH_LEN];
    int iconIndex = 0;
    ULONGLONG srcSize = 0, srcTime = 0;
    BOOL srcKnown = FALSE;
    HICON hIcon;
    HBITMAP hBitmap;
    double t0 = TimingBegin();

    for (int i = 0; i < g_iconCacheCount; i++) {
        if (g_iconCache[i].size == size && _wcsicmp(g_iconCache[i].path, iconPath) == 0) {
            if (g_timingOn) {
                g_timing.iconBitmaps++;
                TimingSpan(t0, &g_timing.iconBitmapMs);
            }
            return g_iconCache[i].hBitmap;
        }
    }

    ParseIconValue(iconPath, filePath, &iconIndex, cacheKey, &srcKnown, &srcSize, &srcTime);

    // The rendered menu bitmap is the product, so try its cache before touching
    // the icon cache at all: a hit means no HICON decode and no drawing.
    hBitmap = srcKnown
        ? MenuCacheGet(cacheKey, srcSize, srcTime, (DWORD)size, (DWORD)size)
        : NULL;

    if (!hBitmap) {
        hIcon = LoadIconFromParsed(cacheKey, filePath, iconIndex, srcKnown, srcSize, srcTime);
        hBitmap = IconToBitmap(hIcon, size);
        if (hIcon) DestroyIcon(hIcon);
        if (srcKnown && hBitmap) {
            MenuCachePut(cacheKey, srcSize, srcTime, (DWORD)size, (DWORD)size, hBitmap);
        }
    }

    if (g_iconCacheCount < ICON_CACHE_SIZE) {
        wcscpy_s(g_iconCache[g_iconCacheCount].path, MAX_PATH_LEN, iconPath);
        g_iconCache[g_iconCacheCount].size = size;
        g_iconCache[g_iconCacheCount].hBitmap = hBitmap;
        g_iconCacheCount++;
    }

    if (g_timingOn) {
        double ms = TimingSpan(t0, &g_timing.iconBitmapMs);

        g_timing.iconBitmaps++;
        if (ms >= 8.0) {
            TimingMark("icon: slow menu bitmap ms=%.3f", ms);
            TimingMarkW("icon: menu source", iconPath);
        }
    }

    return hBitmap;
}

static void FreeIconCache() {
    for (int i = 0; i < g_iconCacheCount; i++) {
        if (g_iconCache[i].hBitmap) DeleteObject(g_iconCache[i].hBitmap);
        g_iconCache[i].path[0] = L'\0';
    }
    g_iconCacheCount = 0;
}

// "更多程序" submenu state.  Its items carry one icon extraction and one
// GetFileAttributesW per configured program, and the submenu is opened in a
// minority of launches, so both are filled in lazily when the submenu is
// about to be displayed instead of while the menu is being built.
static HMENU g_hSubMenuAll = NULL;
static int g_menuIconSize = 0;
static BOOL g_submenuFilled = FALSE;

static void FillProgramsSubmenu(void) {
    double t0 = TimingBegin();

    if (!g_hSubMenuAll || g_submenuFilled) return;
    g_submenuFilled = TRUE;

    for (int i = 0; i < g_programCount; i++) {
        MENUITEMINFOW mii = {0};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_BITMAP | MIIM_STATE;

        WCHAR expandedPath[MAX_PATH_LEN];
        wcscpy_s(expandedPath, MAX_PATH_LEN, ProgramPath(&g_programs[i]));
        mii.fState = PathExists(expandedPath) ? 0 : (MFS_DISABLED | MFS_GRAYED);
        mii.hbmpItem = GetCachedIconBitmap(ProgramIcon(&g_programs[i]), g_menuIconSize);

        SetMenuItemInfoW(g_hSubMenuAll, i, TRUE, &mii);
    }

    if (g_timingOn) {
        TimingMark("launch: 'more programs' submenu filled programs=%d ms=%.3f",
                   g_programCount, TimingSpan(t0, NULL));
    }
}

// The popup menu is tracked in a nested message loop.  Explicitly end that
// loop when its owner is deactivated; otherwise a click in another application
// can leave the menu on screen after the owner has lost the foreground.
static LRESULT CALLBACK PopupHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) EndMenu();
            break;

        case WM_ACTIVATEAPP:
            if (!wParam) EndMenu();
            break;

        case WM_CANCELMODE:
        case WM_KILLFOCUS:
            EndMenu();
            break;

        // Sent for a popup right before it is displayed - the submenu's items
        // are measured after this, so adding their bitmaps here is safe.
        case WM_INITMENUPOPUP:
            if ((HMENU)wParam == g_hSubMenuAll) FillProgramsSubmenu();
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Launch mode
void LaunchMode(int argc, WCHAR** argv) {
    double tLaunch = TimingBegin();

    LoadPrograms();
    
    if (argc < 1) return;
    
    // Files are directly in argv
    WCHAR** files = argv;
    int fileCount = argc;
    
    // Find matching programs
    int matchedPrograms[MAX_PROGRAMS];
    int matchCount = 0;
    
    for (int i = 0; i < g_programCount; i++) {
        BOOL matches = FALSE;
        
        for (int j = 0; j < fileCount; j++) {
            WCHAR* ext = wcsrchr(files[j], L'.');
            if (ext) {
                ext++; // Skip the dot
                if (MatchExtension(ext, g_programs[i].type)) {
                    matches = TRUE;
                    break;
                }
            } else if (MatchExtension(L"", g_programs[i].type)) {
                matches = TRUE;
                break;
            }
        }
        
        if (matches) {
            matchedPrograms[matchCount++] = i;
        }
    }
    
    if (matchCount == 0) {
        MessageBoxW(NULL, L"没有找到匹配的程序！", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }

    if (g_timingOn) {
        TimingMark("launch: scan done programs=%d matched=%d files=%d ms=%.3f",
                   g_programCount, matchCount, fileCount, TimingSpan(tLaunch, NULL));
    }
    
    // Create popup menu
    HMENU hMenu = CreatePopupMenu();
    HMENU hSubMenuAll = CreatePopupMenu();
    int menuIconSize = DPI_SCALE(16);
    
    for (int i = 0; i < matchCount; i++) {
        int progIdx = matchedPrograms[i];
        
        MENUITEMINFOW mii = {0};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_STRING | MIIM_ID | MIIM_BITMAP;
        mii.wID = progIdx + 1;
        mii.dwTypeData = g_programs[progIdx].name;
        
        mii.hbmpItem = GetCachedIconBitmap(ProgramIcon(&g_programs[progIdx]), menuIconSize);
        
        WCHAR expandedPath[MAX_PATH_LEN];
        wcscpy_s(expandedPath, MAX_PATH_LEN, ProgramPath(&g_programs[progIdx]));
        if (!PathExists(expandedPath)) {
            mii.fMask |= MIIM_STATE;
            mii.fState = MFS_DISABLED | MFS_GRAYED;
        }
        
        InsertMenuItemW(hMenu, i, TRUE, &mii);
    }
    
    // Add separator
    MENUITEMINFOW sep = {0};
    sep.cbSize = sizeof(sep);
    sep.fMask = MIIM_TYPE;
    sep.fType = MFT_SEPARATOR;
    InsertMenuItemW(hMenu, matchCount, TRUE, &sep);
    
    // "更多程序" submenu - list all programs.  Only the label and the id are
    // added here; icons and existence checks are deferred until the submenu is
    // actually opened (WM_INITMENUPOPUP), which keeps them off the critical
    // path of every launch.
    for (int i = 0; i < g_programCount; i++) {
        MENUITEMINFOW mii = {0};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_STRING | MIIM_ID;
        mii.wID = 10000 + i;
        mii.dwTypeData = g_programs[i].name;
        InsertMenuItemW(hSubMenuAll, i, TRUE, &mii);
    }
    g_hSubMenuAll = hSubMenuAll;
    g_menuIconSize = menuIconSize;
    g_submenuFilled = FALSE;
    
    MENUITEMINFOW miiMore = {0};
    miiMore.cbSize = sizeof(miiMore);
    miiMore.fMask = MIIM_STRING | MIIM_SUBMENU;
    miiMore.hSubMenu = hSubMenuAll;
    miiMore.dwTypeData = L"更多程序";
    InsertMenuItemW(hMenu, matchCount + 1, TRUE, &miiMore);
    
    // Add separator
    InsertMenuItemW(hMenu, matchCount + 2, TRUE, &sep);
    
    // "其它程序..." item
    MENUITEMINFOW miiOther = {0};
    miiOther.cbSize = sizeof(miiOther);
    miiOther.fMask = MIIM_STRING | MIIM_ID;
    miiOther.wID = 9001;
    miiOther.dwTypeData = L"其它程序...";
    InsertMenuItemW(hMenu, matchCount + 3, TRUE, &miiOther);

    // Add separator
    InsertMenuItemW(hMenu, matchCount + 4, TRUE, &sep);

    // "设置" item
    MENUITEMINFOW miiSettings = {0};
    miiSettings.cbSize = sizeof(miiSettings);
    miiSettings.fMask = MIIM_STRING | MIIM_ID;
    miiSettings.wID = 9002;
    miiSettings.dwTypeData = L"设置";
    InsertMenuItemW(hMenu, matchCount + 5, TRUE, &miiSettings);

    // Get cursor position
    POINT pt;
    GetCursorPos(&pt);

    if (g_timingOn) {
        TimingMark("launch: menu built items=%d incl icons ms=%.3f",
                   matchCount, TimingNowMs() - tLaunch);
        TimingMark("launch: popup about to show");
    }
    
    // Create a real, activatable top-level window as the menu owner.  A
    // WS_EX_NOACTIVATE owner cannot reliably become foreground, which leaves
    // TrackPopupMenuEx's menu loop running after focus moves elsewhere.
    WNDCLASSEXW wcMenu = {0};
    wcMenu.cbSize = sizeof(WNDCLASSEXW);
    wcMenu.lpfnWndProc = PopupHostWndProc;
    wcMenu.hInstance = g_hInst;
    wcMenu.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcMenu.lpszClassName = L"F4MenuPopupHost";
    RegisterClassExW(&wcMenu);

    HWND hHost = CreateWindowExW(WS_EX_TOOLWINDOW,
        L"F4MenuPopupHost", L"", WS_POPUP,
        0, 0, 0, 0, NULL, NULL, g_hInst, NULL);

    int selected = 0;
    if (hHost) {
        // A popup menu owner must be the foreground window so Windows will
        // cancel menu tracking when the user switches to another application.
        SetForegroundWindow(hHost);
        if (g_timingOn) TimingMark("launch: menu on screen (TrackPopupMenuEx entered)");
        selected = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_LEFTBUTTON,
            pt.x, pt.y, hHost, NULL);
        PostMessageW(hHost, WM_NULL, 0, 0);
        DestroyWindow(hHost);
    }
    UnregisterClassW(L"F4MenuPopupHost", g_hInst);

    if (g_timingOn) TimingMark("launch: popup closed, selected=%d", selected);
    
    // Destroy the menu first: it still references the cached bitmaps, so they
    // may only be deleted once nothing can paint with them any more.
    g_hSubMenuAll = NULL;
    DestroyMenu(hMenu);
    FreeIconCache();
    
    if (selected > 0 && selected <= g_programCount) {
        ExecuteProgram(&g_programs[selected - 1], files, fileCount);
    } else if (selected >= 10000 && selected < 10000 + g_programCount) {
        ExecuteProgram(&g_programs[selected - 10000], files, fileCount);
    } else if (selected == 9002) {
        // "设置" - open config mode
        ConfigMode();
    } else if (selected == 9001) {
        // "其它程序..." - like main window "Add" button: select exe first, then show edit dialog
        OPENFILENAMEW ofn = {0};
        WCHAR exePath[MAX_PATH] = {0};
        
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = NULL;
        ofn.lpstrFilter = L"可执行文件 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = exePath;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = L"选择要添加的程序";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        
        if (GetOpenFileNameW(&ofn)) {
            // Extract name: try PE version info for .exe, fallback to filename
            WCHAR* lastDot = wcsrchr(exePath, L'.');
            if (lastDot && _wcsicmp(lastDot, L".exe") == 0) {
                WCHAR prodName[MAX_NAME_LEN] = {0};
                if (GetExeProductName(exePath, prodName, MAX_NAME_LEN) && wcslen(prodName) > 0) {
                    wcscpy_s(g_prefillName, MAX_NAME_LEN, prodName);
                } else {
                    WCHAR* lastSlash = wcsrchr(exePath, L'\\');
                    WCHAR* name = lastSlash ? lastSlash + 1 : exePath;
                    wcscpy_s(g_prefillName, MAX_NAME_LEN, name);
                    WCHAR* dot = wcsrchr(g_prefillName, L'.');
                    if (dot) *dot = L'\0';
                }
            } else {
                WCHAR* lastSlash = wcsrchr(exePath, L'\\');
                WCHAR* name = lastSlash ? lastSlash + 1 : exePath;
                wcscpy_s(g_prefillName, MAX_NAME_LEN, name);
                WCHAR* dot = wcsrchr(g_prefillName, L'.');
                if (dot) *dot = L'\0';
            }
            
            // Store full path for icon extraction
            wcscpy_s(g_prefillPath, MAX_PATH_LEN, exePath);
            g_prefillStart[0] = L'\0';
            
            // Pre-fill type with the file extension being opened
            WCHAR ext[MAX_TYPE_LEN] = {0};
            if (fileCount > 0) {
                WCHAR* dot = wcsrchr(files[0], L'.');
                if (dot) {
                    dot++;
                    wcscpy_s(ext, MAX_TYPE_LEN, dot);
                }
            }
            wcscpy_s(g_prefillType, MAX_TYPE_LEN, ext);
            
            // Create hidden host window for the edit dialog
            LoadSettings();
            
            WNDCLASSEXW wc = {0};
            wc.cbSize = sizeof(WNDCLASSEXW);
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = g_hInst;
            wc.hCursor = LoadCursor(NULL, IDC_ARROW);
            wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
            wc.lpszClassName = L"F4MenuConfigLaunch";
            
            if (RegisterClassExW(&wc)) {
                HWND hwnd = CreateWindowExW(0, L"F4MenuConfigLaunch", L"F4Menu",
                    WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1, 1,
                    NULL, NULL, g_hInst, NULL);
                
                if (hwnd) {
                    ShowEditDialog(hwnd, -1);
                    DestroyWindow(hwnd);
                    UnregisterClassW(L"F4MenuConfigLaunch", g_hInst);
                }
            }
            
            g_prefillPath[0] = L'\0';
            g_prefillName[0] = L'\0';
            g_prefillStart[0] = L'\0';
            g_prefillType[0] = L'\0';
        }
    }
}

// Entry point
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    TimingInit();
    TimingMark("start");

    // Developer diagnostic: "F4Menu.exe /timing-selftest" writes one block to
    // the timing log and exits without opening any window.  It proves that this
    // binary carries the instrumentation and that the log file can be written.
    if (wcsstr(GetCommandLineW(), L"/timing-selftest")) {
        if (g_timingOn) {
            WCHAR msg[MAX_PATH * 3];
            WCHAR exe[MAX_PATH];

            GetModuleFileNameW(NULL, exe, MAX_PATH);
            TimingMarkW("selftest: exe", exe);
            TimingMark("selftest: instrumentation is present");
            TimingClose();
            swprintf(msg, MAX_PATH * 3,
                L"Timing log written to:\n%ls\n\n"
                L"Run again without /timing-selftest to take measurements.",
                g_timingLogPath);
            MessageBoxW(NULL, msg, L"F4Menu timing selftest", MB_OK | MB_ICONINFORMATION);
        } else if (!g_timingRequested) {
            MessageBoxW(NULL,
                L"/timing-selftest needs the timing switch:\n\n"
                L"    set F4MENU_TIMING=1\n\n"
                L"or run run-timing.bat, which sets it for you.",
                L"F4Menu timing selftest", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
    }

    g_hInst = hInstance;
    
    // Enable DPI awareness (Vista+)
    {
        typedef BOOL (WINAPI *PFN_SetProcessDPIAware)(void);
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            PFN_SetProcessDPIAware pfn = (PFN_SetProcessDPIAware)GetProcAddress(hUser32, "SetProcessDPIAware");
            if (pfn) pfn();
        }
    }
    
    // Get system DPI
    {
        HDC hScreenDC = GetDC(NULL);
        if (hScreenDC) {
            g_dpi = GetDeviceCaps(hScreenDC, LOGPIXELSY);
            ReleaseDC(NULL, hScreenDC);
        }
    }

    TimingMark("dpi aware, dpi=%d", g_dpi);
    
    // UI font and common controls are created on demand by EnsureUiInit():
    // the launch path never draws text with the UI font and never creates a
    // ListView, so enumerating the font and initializing comctl32 here would
    // only slow down every right-click.
    
    // Parse command line.  The CRT already produced __wargv, and using it
    // avoids calling CommandLineToArgvW, whose shell32 import would load that
    // DLL (plus shcore/combase/Windows.Storage) before the menu is shown.
    int argc = __argc;
    WCHAR** argv = __wargv;
    if (!argv) argc = 0;
    
    // Scan for /ini parameter and collect file arguments
    WCHAR* fileArgs[256];
    int fileArgCount = 0;
    BOOL precache = FALSE;
    
    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"/ini") == 0 && i + 1 < argc) {
            wcscpy_s(g_customIniPath, MAX_PATH, argv[++i]);
        } else if (_wcsicmp(argv[i], L"/precache") == 0) {
            precache = TRUE;
        } else if (argv[i][0] != L'/') {
            fileArgs[fileArgCount++] = argv[i];
        }
    }
    
    if (g_timingOn) {
        TimingMark("args: files=%d", fileArgCount);
        TimingMarkW("ini: requested", g_customIniPath[0] ? g_customIniPath : L"(next to the exe)");
    }

    // "/precache" fills the side caches without opening a window: every
    // program's Path/Icon is resolved (running its $(...) command once) and its
    // icon is decoded into the icon and menu caches, so the next right-click
    // has nothing left to run.  Handy after an install or update:
    //     F4Menu.exe /precache [/ini <path>]
    if (precache) {
        double t0 = TimingBegin();
        int iconSize = DPI_SCALE(16);
        int unresolved = 0;

        TimingMark("precache: start");
        LoadPrograms();

        for (int i = 0; i < g_programCount; i++) {
            ProgramConfig* prog = &g_programs[i];

            // ProgramPath / ProgramIcon resolve on first use; an unevaluated
            // $(...) is left in place and simply not cached
            ProgramPath(prog);
            GetCachedIconBitmap(ProgramIcon(prog), iconSize);
            if (wcsstr(prog->resolvedProgram, L"$(") || wcsstr(prog->resolvedIcon, L"$(")) unresolved++;
        }
        FreeIconCache();

        IconPersistSave();
        MenuCacheSave();
        PathCacheSave();
        SubstCacheSave();
        TimingMark("precache: done programs=%d unresolved=%d ms=%.3f",
                   g_programCount, unresolved, TimingSpan(t0, NULL));
        TimingClose();
        return 0;
    }

    if (fileArgCount == 0) {
        // Configuration mode
        int result = ConfigMode();
        TimingMark("exit config mode");
        IconPersistSave();
        MenuCacheSave();
        PathCacheSave();
        SubstCacheSave();
        TimingMark("side caches written");
        TimingClose();
        return result;
    } else {
        // Launch mode
        LaunchMode(fileArgCount, fileArgs);
        TimingMark("exit launch mode");
        IconPersistSave();
        MenuCacheSave();
        PathCacheSave();
        SubstCacheSave();
        TimingMark("side caches written");
        TimingClose();
        return 0;
    }
}
