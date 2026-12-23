#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00

#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cwctype>
#include "resource.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT HOTKEY_ID_1 = 0x1001;
constexpr UINT HOTKEY_ID_2 = 0x1002;
constexpr UINT HOTKEY_PROBE_ID = 0x1003;

constexpr UINT CMD_SAVE = 2001;
constexpr UINT CMD_EDIT_HOTKEY = 2002;
constexpr UINT CMD_OPEN_FOLDER = 2003;
constexpr UINT CMD_STARTUP = 2004;
constexpr UINT CMD_EXIT = 2005;
constexpr UINT CMD_CHANGE_DIR = 2006;

constexpr int BTN_APPLY = 3001;
constexpr int BTN_RESET = 3002;
constexpr int BTN_CANCEL = 3003;

const wchar_t* kAppName = L"ClipboardFirstSaverNative";
const wchar_t* kDefaultSaveDirectory = L"D:\\downloads";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kDialogClass = L"ClipboardFirstSaverHotkeyDialog";
const wchar_t* kMainClass = L"ClipboardFirstSaverNativeMain";

HINSTANCE g_instance = nullptr;
HWND g_mainWnd = nullptr;
UINT g_dpi = 96;
UINT g_modifiers = MOD_ALT;
UINT g_vk = 'S';
std::wstring g_saveDirectory;
bool g_hotkeyRegistered = false;
UINT g_activeHotkeyId = HOTKEY_ID_1;
NOTIFYICONDATAW g_nid{};
HICON g_trayIcon = nullptr;
bool g_trayIconOwned = false;

int Scale(int value) {
    return MulDiv(value, static_cast<int>(g_dpi), 96);
}

std::wstring NormalizeSaveDirectory(std::wstring directory) {
    while (directory.size() > 3 && (directory.back() == L'\\' || directory.back() == L'/')) {
        directory.pop_back();
    }
    return directory;
}

std::wstring GetSettingsPath() {
    wchar_t appData[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        return L"";
    }
    std::wstring dir = std::wstring(appData) + L"\\ClipboardFirstSaver";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

void LoadSettings() {
    g_saveDirectory = kDefaultSaveDirectory;
    std::wstring path = GetSettingsPath();
    if (path.empty()) {
        return;
    }
    UINT mods = static_cast<UINT>(GetPrivateProfileIntW(L"Hotkey", L"Modifiers", MOD_ALT, path.c_str()));
    UINT vk = static_cast<UINT>(GetPrivateProfileIntW(L"Hotkey", L"Vk", 'S', path.c_str()));
    mods &= (MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN);
    if (mods == 0 || vk == 0 || vk > 0xFE) {
        mods = MOD_ALT;
        vk = 'S';
    }
    g_modifiers = mods;
    g_vk = vk;

    wchar_t directory[1024] = {};
    GetPrivateProfileStringW(L"Save", L"Directory", kDefaultSaveDirectory, directory,
                             static_cast<DWORD>(sizeof(directory) / sizeof(directory[0])), path.c_str());
    std::wstring loadedDirectory = NormalizeSaveDirectory(directory);
    if (loadedDirectory.empty()) {
        loadedDirectory = kDefaultSaveDirectory;
    }
    g_saveDirectory = loadedDirectory;
}

void SaveSettings() {
    std::wstring path = GetSettingsPath();
    if (path.empty()) {
        return;
    }
    WritePrivateProfileStringW(L"Hotkey", L"Modifiers", std::to_wstring(g_modifiers).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Hotkey", L"Vk", std::to_wstring(g_vk).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Save", L"Directory", g_saveDirectory.c_str(), path.c_str());
}

std::wstring KeyName(UINT vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    }
    wchar_t name[64] = {};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16;
    if (vk == VK_LEFT || vk == VK_UP || vk == VK_RIGHT || vk == VK_DOWN ||
        vk == VK_PRIOR || vk == VK_NEXT || vk == VK_END || vk == VK_HOME ||
        vk == VK_INSERT || vk == VK_DELETE || vk == VK_DIVIDE || vk == VK_NUMLOCK) {
        scan |= (1u << 24);
    }
    int len = GetKeyNameTextW(static_cast<LONG>(scan), name, 64);
    if (len > 0) {
        return name;
    }
    return L"VK_" + std::to_wstring(vk);
}

std::wstring HotkeyToString(UINT mods, UINT vk) {
    std::wstring text;
    if (mods & MOD_CONTROL) text += L"Ctrl+";
    if (mods & MOD_ALT) text += L"Alt+";
    if (mods & MOD_SHIFT) text += L"Shift+";
    if (mods & MOD_WIN) text += L"Win+";
    text += KeyName(vk);
    return text;
}

void UpdateTrayTip() {
    if (g_mainWnd == nullptr) {
        return;
    }
    std::wstring tip = L"剪切板保存器 (" + HotkeyToString(g_modifiers, g_vk) + L")";
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void ShowBalloon(const wchar_t* title, const wchar_t* text, DWORD flags) {
    if (g_mainWnd == nullptr) {
        return;
    }
    g_nid.uFlags = NIF_INFO;
    g_nid.dwInfoFlags = flags;
    wcsncpy_s(g_nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(g_nid.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
}

HICON LoadAppIconSmall() {
    HICON icon = nullptr;
    if (SUCCEEDED(LoadIconMetric(g_instance, MAKEINTRESOURCEW(IDI_APP_ICON), LIM_SMALL, &icon)) && icon != nullptr) {
        return icon;
    }
    return static_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                         LR_DEFAULTCOLOR));
}

bool AddTrayIcon() {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_mainWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_trayIcon = LoadAppIconSmall();
    if (g_trayIcon != nullptr) {
        g_trayIconOwned = true;
    } else {
        g_trayIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    g_nid.hIcon = g_trayIcon;
    wcsncpy_s(g_nid.szTip, L"剪切板保存器", _TRUNCATE);
    return Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
}

bool IsStartupEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[MAX_PATH * 2] = {};
    DWORD size = sizeof(value);
    DWORD type = 0;
    bool exists = RegQueryValueExW(key, kAppName, nullptr, &type, reinterpret_cast<LPBYTE>(value), &size) == ERROR_SUCCESS &&
                  type == REG_SZ;
    RegCloseKey(key);
    return exists;
}

void SetStartup(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        MessageBoxW(nullptr, L"无法写入开机启动设置，请检查当前用户注册表权限。", L"设置失败", MB_OK | MB_ICONERROR);
        return;
    }
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(exePath) + L"\"";
        RegSetValueExW(key, kAppName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                       static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kAppName);
    }
    RegCloseKey(key);
}

void ToggleStartup() {
    bool next = !IsStartupEnabled();
    SetStartup(next);
    ShowBalloon(L"开机启动", next ? L"已开启开机启动。" : L"已关闭开机启动。", NIIF_INFO);
}

std::wstring GetSaveDirectory() {
    if (g_saveDirectory.empty()) {
        return kDefaultSaveDirectory;
    }
    return g_saveDirectory;
}

bool GetClipboardText(std::wstring& out) {
    out.clear();
    bool opened = false;
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(20);
    }
    if (!opened) {
        return false;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (handle == nullptr) {
        CloseClipboard();
        return false;
    }
    const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(handle));
    if (text != nullptr) {
        out = text;
        GlobalUnlock(handle);
    }
    CloseClipboard();
    return true;
}

bool IsBlank(const std::wstring& text) {
    for (wchar_t ch : text) {
        if (!iswspace(ch)) {
            return false;
        }
    }
    return true;
}

bool IsInvalidFileNameChar(wchar_t ch) {
    if (ch < 32) {
        return true;
    }
    switch (ch) {
        case L'<':
        case L'>':
        case L':':
        case L'"':
        case L'/':
        case L'\\':
        case L'|':
        case L'?':
        case L'*':
            return true;
        default:
            return false;
    }
}

std::wstring BuildSafeBaseName(const std::wstring& text) {
    size_t end = text.find_first_of(L"\r\n");
    std::wstring firstLine = (end == std::wstring::npos) ? text : text.substr(0, end);

    std::wstring clean;
    bool lastWasSpace = false;
    for (wchar_t ch : firstLine) {
        if (IsInvalidFileNameChar(ch)) {
            clean.push_back(L'_');
            lastWasSpace = false;
            continue;
        }
        if (iswspace(ch)) {
            if (!lastWasSpace && !clean.empty()) {
                clean.push_back(L' ');
                lastWasSpace = true;
            }
            continue;
        }
        clean.push_back(ch);
        lastWasSpace = false;
    }

    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) {
        clean.pop_back();
    }
    if (clean.size() > 70) {
        clean.resize(70);
    }
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) {
        clean.pop_back();
    }
    if (clean.empty()) {
        clean = L"clipboard";
    }
    return clean;
}

std::wstring BuildTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"%04u%02u%02u-%02u%02u%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buffer;
}

bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& text) {
    int utf8Size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
    if (utf8Size < 0) {
        return false;
    }
    std::string utf8(static_cast<size_t>(utf8Size), '\0');
    if (utf8Size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            utf8.data(), utf8Size, nullptr, nullptr);
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    const char* data = utf8.data();
    size_t remaining = utf8.size();
    while (remaining > 0) {
        DWORD chunk = remaining > 0x100000 ? 0x100000 : static_cast<DWORD>(remaining);
        DWORD written = 0;
        if (!WriteFile(file, data, chunk, &written, nullptr) || written == 0) {
            CloseHandle(file);
            DeleteFileW(path.c_str());
            return false;
        }
        data += written;
        remaining -= written;
    }
    CloseHandle(file);
    return true;
}

bool SaveClipboardFile(const std::wstring& dir, const std::wstring& text, std::wstring& outPath) {
    std::wstring base = BuildSafeBaseName(text);
    std::wstring stamp = BuildTimestamp();
    std::wstring prefix = dir + L"\\" + base + L"-" + stamp;

    for (int index = 1; index <= 10000; ++index) {
        std::wstring candidate = prefix;
        if (index > 1) {
            candidate += L"-" + std::to_wstring(index);
        }
        candidate += L".txt";
        if (FileExists(candidate)) {
            continue;
        }
        if (WriteUtf8File(candidate, text)) {
            outPath = candidate;
            return true;
        }
        if (GetLastError() == ERROR_FILE_EXISTS) {
            continue;
        }
        return false;
    }
    return false;
}

void SaveClipboard() {
    std::wstring text;
    if (!GetClipboardText(text)) {
        ShowBalloon(L"保存失败", L"无法读取剪切板中的文本内容。", NIIF_ERROR);
        return;
    }
    if (IsBlank(text)) {
        ShowBalloon(L"没有可保存内容", L"剪切板中没有文本内容。", NIIF_WARNING);
        return;
    }

    std::wstring dir = GetSaveDirectory();
    if (dir.empty()) {
        ShowBalloon(L"保存失败", L"无法定位桌面目录。", NIIF_ERROR);
        return;
    }
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        ShowBalloon(L"保存失败", L"无法创建保存目录。", NIIF_ERROR);
        return;
    }

    std::wstring path;
    if (!SaveClipboardFile(dir, text, path)) {
        ShowBalloon(L"保存失败", L"写入文件失败，请检查桌面写入权限。", NIIF_ERROR);
        return;
    }

    size_t pos = path.find_last_of(L"\\/");
    std::wstring fileName = (pos == std::wstring::npos) ? path : path.substr(pos + 1);
    ShowBalloon(L"已保存", fileName.c_str(), NIIF_INFO);
}

enum class PickFolderResult {
    Ok,
    Cancelled,
    Failed
};

PickFolderResult PickSaveDirectory(const std::wstring& initialDirectory, std::wstring& result) {
    IFileDialog* dialog = nullptr;
    HRESULT createResult = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&dialog));
    if (FAILED(createResult) || dialog == nullptr) {
        return PickFolderResult::Failed;
    }

    DWORD options = 0;
    if (FAILED(dialog->GetOptions(&options))) {
        dialog->Release();
        return PickFolderResult::Failed;
    }
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"选择保存目录");

    if (!initialDirectory.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initialDirectory.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }

    HRESULT showResult = dialog->Show(nullptr);
    if (FAILED(showResult)) {
        dialog->Release();
        if (showResult == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            return PickFolderResult::Cancelled;
        }
        return PickFolderResult::Failed;
    }

    IShellItem* item = nullptr;
    HRESULT itemResult = dialog->GetResult(&item);
    dialog->Release();
    if (FAILED(itemResult) || item == nullptr) {
        return PickFolderResult::Failed;
    }

    PWSTR path = nullptr;
    HRESULT pathResult = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    item->Release();
    if (FAILED(pathResult) || path == nullptr) {
        return PickFolderResult::Failed;
    }
    result = path;
    CoTaskMemFree(path);
    return PickFolderResult::Ok;
}

void ChangeSaveDirectory() {
    std::wstring picked;
    PickFolderResult result = PickSaveDirectory(GetSaveDirectory(), picked);
    if (result == PickFolderResult::Cancelled) {
        return;
    }
    if (result == PickFolderResult::Failed) {
        MessageBoxW(nullptr, L"无法打开目录选择窗口，请稍后重试。", L"修改保存目录", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring normalized = NormalizeSaveDirectory(picked);
    if (normalized.empty()) {
        return;
    }
    g_saveDirectory = normalized;
    SaveSettings();
    ShowBalloon(L"保存目录已修改", g_saveDirectory.c_str(), NIIF_INFO);
}

void OpenSaveFolder() {
    std::wstring dir = GetSaveDirectory();
    if (dir.empty()) {
        ShowBalloon(L"打开失败", L"无法定位桌面目录。", NIIF_ERROR);
        return;
    }
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        ShowBalloon(L"打开失败", L"无法创建保存目录。", NIIF_ERROR);
        return;
    }
    HINSTANCE result = ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        ShowBalloon(L"打开失败", L"无法打开保存目录。", NIIF_ERROR);
    }
}

bool RegisterInitialHotkey() {
    if (RegisterHotKey(g_mainWnd, HOTKEY_ID_1, g_modifiers | MOD_NOREPEAT, g_vk)) {
        g_activeHotkeyId = HOTKEY_ID_1;
        g_hotkeyRegistered = true;
        return true;
    }
    g_hotkeyRegistered = false;
    return false;
}

bool IsHotkeyAvailable(HWND hwnd, UINT mods, UINT vk, bool allowCurrent) {
    if (allowCurrent && g_hotkeyRegistered && mods == g_modifiers && vk == g_vk) {
        return true;
    }
    if (RegisterHotKey(hwnd, HOTKEY_PROBE_ID, mods | MOD_NOREPEAT, vk)) {
        UnregisterHotKey(hwnd, HOTKEY_PROBE_ID);
        return true;
    }
    return false;
}

bool ApplyHotkey(UINT mods, UINT vk, DWORD& errorCode) {
    errorCode = 0;
    if (g_hotkeyRegistered && mods == g_modifiers && vk == g_vk) {
        return true;
    }
    UINT newId = (g_activeHotkeyId == HOTKEY_ID_1) ? HOTKEY_ID_2 : HOTKEY_ID_1;
    if (!RegisterHotKey(g_mainWnd, newId, mods | MOD_NOREPEAT, vk)) {
        errorCode = GetLastError();
        return false;
    }
    if (g_hotkeyRegistered) {
        UnregisterHotKey(g_mainWnd, g_activeHotkeyId);
    }
    g_activeHotkeyId = newId;
    g_modifiers = mods;
    g_vk = vk;
    g_hotkeyRegistered = true;
    SaveSettings();
    UpdateTrayTip();
    return true;
}

struct HotkeyDialogState {
    HWND hwnd = nullptr;
    HWND comboLabel = nullptr;
    HWND statusLabel = nullptr;
    HFONT font = nullptr;
    HFONT comboFont = nullptr;
    UINT candidateMods = 0;
    UINT candidateVk = 0;
    bool hasCandidate = false;
    bool available = false;
    bool applied = false;
    COLORREF statusColor = RGB(95, 99, 104);
    std::wstring appliedCombo;
    std::wstring currentCombo;
};

UINT GetCurrentModifiers() {
    UINT mods = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
    return mods;
}

void SetDialogStatus(HotkeyDialogState* state, const std::wstring& text, COLORREF color) {
    state->statusColor = color;
    SetWindowTextW(state->statusLabel, text.c_str());
    InvalidateRect(state->statusLabel, nullptr, TRUE);
}

HWND CreateControl(HWND parent, const wchar_t* className, const wchar_t* text, DWORD style,
                   int x, int y, int width, int height, HFONT font, int id = 0) {
    HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style,
                                   Scale(x), Scale(y), Scale(width), Scale(height),
                                   parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   g_instance, nullptr);
    if (control != nullptr && font != nullptr) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    return control;
}

void UpdateCandidate(HotkeyDialogState* state, UINT mods, UINT vk) {
    state->candidateMods = mods;
    state->candidateVk = vk;
    state->hasCandidate = true;
    std::wstring combo = HotkeyToString(mods, vk);
    SetWindowTextW(state->comboLabel, combo.c_str());
    if (IsHotkeyAvailable(state->hwnd, mods, vk, true)) {
        state->available = true;
        SetDialogStatus(state, L"✓ 可用", RGB(24, 128, 56));
    } else {
        state->available = false;
        SetDialogStatus(state, L"✗ 冲突：该组合已被其他程序占用或系统保留", RGB(198, 40, 40));
    }
}

void TryApplyHotkey(HotkeyDialogState* state) {
    if (!state->hasCandidate) {
        SetDialogStatus(state, L"请先按下新的快捷键组合", RGB(198, 40, 40));
        return;
    }
    std::wstring combo = HotkeyToString(state->candidateMods, state->candidateVk);
    if (!state->available) {
        std::wstring message = L"快捷键冲突：\n" + combo +
                               L"\n\n该组合已被其他程序占用或系统保留，未应用修改。\n请换一个组合后重试。";
        MessageBoxW(state->hwnd, message.c_str(), L"快捷键冲突", MB_OK | MB_ICONWARNING);
        return;
    }

    DWORD errorCode = 0;
    if (!ApplyHotkey(state->candidateMods, state->candidateVk, errorCode)) {
        state->available = false;
        SetDialogStatus(state, L"✗ 冲突：该组合已被其他程序占用或系统保留", RGB(198, 40, 40));
        std::wstring message = L"快捷键冲突：\n" + combo + L"\n\n注册失败";
        if (errorCode == ERROR_HOTKEY_ALREADY_REGISTERED) {
            message += L"（已被其他程序占用）";
        } else if (errorCode != 0) {
            message += L"（错误码 " + std::to_wstring(errorCode) + L"）";
        }
        message += L"，未应用修改。\n请换一个组合后重试。";
        MessageBoxW(state->hwnd, message.c_str(), L"快捷键冲突", MB_OK | MB_ICONWARNING);
        return;
    }

    state->applied = true;
    state->appliedCombo = combo;
    DestroyWindow(state->hwnd);
}

void HandleDialogKey(HotkeyDialogState* state, UINT vk) {
    if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) {
        return;
    }
    UINT mods = GetCurrentModifiers();
    if (mods == 0 && vk == VK_ESCAPE) {
        DestroyWindow(state->hwnd);
        return;
    }
    if (mods == 0 && vk == VK_RETURN) {
        TryApplyHotkey(state);
        return;
    }
    if (mods == 0) {
        state->hasCandidate = false;
        state->available = false;
        SetWindowTextW(state->comboLabel, KeyName(vk).c_str());
        SetDialogStatus(state, L"无效：请至少包含 Ctrl / Alt / Shift / Win 中的一个修饰键", RGB(198, 40, 40));
        return;
    }
    UpdateCandidate(state, mods, vk);
}

void CreateDialogControls(HotkeyDialogState* state) {
    CreateControl(state->hwnd, L"STATIC",
                  L"按下新的快捷键组合\n（需包含 Ctrl / Alt / Shift / Win 中至少一个修饰键）",
                  SS_LEFT, 24, 12, 392, 38, state->font);

    state->comboLabel = CreateControl(state->hwnd, L"STATIC", state->currentCombo.c_str(),
                                      SS_CENTER | SS_CENTERIMAGE | WS_BORDER,
                                      24, 52, 392, 52, state->comboFont);
    state->statusLabel = CreateControl(state->hwnd, L"STATIC", L"", SS_LEFT,
                                       24, 114, 392, 24, state->font);

    CreateControl(state->hwnd, L"STATIC", L"例如：Ctrl + Alt + S；按 Esc 取消，Enter 应用",
                  SS_LEFT, 24, 144, 392, 22, state->font);

    CreateControl(state->hwnd, L"BUTTON", L"恢复默认", BS_PUSHBUTTON,
                  24, 188, 120, 32, state->font, BTN_RESET);
    CreateControl(state->hwnd, L"BUTTON", L"应用", BS_DEFPUSHBUTTON,
                  196, 188, 100, 32, state->font, BTN_APPLY);
    CreateControl(state->hwnd, L"BUTTON", L"取消", BS_PUSHBUTTON,
                  306, 188, 100, 32, state->font, BTN_CANCEL);

    if (g_hotkeyRegistered) {
        SetDialogStatus(state, L"当前快捷键，请按下新的组合", RGB(95, 99, 104));
    } else {
        SetDialogStatus(state, L"✗ 冲突：当前快捷键已被其他程序占用或系统保留", RGB(198, 40, 40));
    }
}

LRESULT CALLBACK HotkeyDialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HotkeyDialogState* state = reinterpret_cast<HotkeyDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<HotkeyDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        state->hwnd = hwnd;
        return TRUE;
    }
    if (state == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
        case WM_CREATE:
            CreateDialogControls(state);
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case BTN_APPLY:
                    TryApplyHotkey(state);
                    return 0;
                case BTN_RESET:
                    UpdateCandidate(state, MOD_ALT, 'S');
                    return 0;
                case BTN_CANCEL:
                    DestroyWindow(hwnd);
                    return 0;
                default:
                    break;
            }
            break;
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND control = reinterpret_cast<HWND>(lParam);
            SetBkMode(hdc, TRANSPARENT);
            if (control == state->statusLabel) {
                SetTextColor(hdc, state->statusColor);
            } else {
                SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            }
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (state->font != nullptr) {
                DeleteObject(state->font);
                state->font = nullptr;
            }
            if (state->comboFont != nullptr) {
                DeleteObject(state->comboFont);
                state->comboFont = nullptr;
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ShowHotkeyDialog() {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HotkeyDialogProc;
        wc.hInstance = g_instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kDialogClass;
        if (RegisterClassExW(&wc) == 0) {
            return;
        }
        classRegistered = true;
    }

    HotkeyDialogState state;
    state.currentCombo = HotkeyToString(g_modifiers, g_vk);

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    state.font = CreateFontIndirectW(&metrics.lfMessageFont);
    LOGFONTW comboLogFont = metrics.lfMessageFont;
    comboLogFont.lfHeight = -MulDiv(16, static_cast<int>(g_dpi), 72);
    comboLogFont.lfWeight = FW_SEMIBOLD;
    wcscpy_s(comboLogFont.lfFaceName, L"Microsoft YaHei UI");
    state.comboFont = CreateFontIndirectW(&comboLogFont);

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT rect{0, 0, Scale(440), Scale(238)};
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    GetMonitorInfoW(monitor, &monitorInfo);
    RECT work = monitorInfo.rcWork;
    int x = work.left + ((work.right - work.left) - width) / 2;
    int y = work.top + ((work.bottom - work.top) - height) / 2;

    HWND hwnd = CreateWindowExW(exStyle, kDialogClass, L"修改快捷键", style,
                                x, y, width, height, nullptr, nullptr, g_instance, &state);
    if (hwnd == nullptr) {
        return;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    MSG msg{};
    while (IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) &&
            (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
            HandleDialogKey(&state, static_cast<UINT>(msg.wParam));
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (state.applied) {
        std::wstring message = L"当前快捷键：" + state.appliedCombo;
        ShowBalloon(L"快捷键已修改", message.c_str(), NIIF_INFO);
    }
}

void HandleCommand(UINT command) {
    switch (command) {
        case CMD_SAVE:
            SaveClipboard();
            break;
        case CMD_EDIT_HOTKEY:
            ShowHotkeyDialog();
            break;
        case CMD_CHANGE_DIR:
            ChangeSaveDirectory();
            break;
        case CMD_OPEN_FOLDER:
            OpenSaveFolder();
            break;
        case CMD_STARTUP:
            ToggleStartup();
            break;
        case CMD_EXIT:
            DestroyWindow(g_mainWnd);
            break;
        default:
            break;
    }
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    std::wstring saveLabel = L"保存剪切板 (" + HotkeyToString(g_modifiers, g_vk) + L")";
    AppendMenuW(menu, MF_STRING, CMD_SAVE, saveLabel.c_str());
    AppendMenuW(menu, MF_STRING, CMD_EDIT_HOTKEY, L"修改快捷键...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_CHANGE_DIR, L"修改保存目录...");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_FOLDER, L"打开保存目录");
    UINT startupFlags = MF_STRING | (IsStartupEnabled() ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(menu, startupFlags, CMD_STARTUP, L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"退出");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(g_mainWnd);
    UINT command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                  point.x, point.y, 0, g_mainWnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(g_mainWnd, WM_NULL, 0, 0);

    if (command != 0) {
        HandleCommand(command);
    }
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_HOTKEY:
            if (g_hotkeyRegistered && static_cast<UINT>(wParam) == g_activeHotkeyId) {
                SaveClipboard();
            }
            return 0;
        case WM_COMMAND:
            HandleCommand(LOWORD(wParam));
            return 0;
        case WM_TRAYICON: {
            UINT event = LOWORD(lParam);
            if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
                ShowTrayMenu();
            } else if (event == WM_LBUTTONDBLCLK) {
                SaveClipboard();
            }
            return 0;
        }
        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            if (g_trayIcon != nullptr && g_trayIconOwned) {
                DestroyIcon(g_trayIcon);
            }
            g_trayIcon = nullptr;
            g_trayIconOwned = false;
            if (g_hotkeyRegistered) {
                UnregisterHotKey(hwnd, g_activeHotkeyId);
                g_hotkeyRegistered = false;
            }
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    HANDLE singleInstance = CreateMutexW(nullptr, TRUE, L"Local\\ClipboardFirstSaverNative_SingleInstance");
    if (singleInstance != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"剪切板保存器已经在运行，请查看系统托盘图标。", L"提示", MB_OK | MB_ICONINFORMATION);
        CloseHandle(singleInstance);
        return 0;
    }

    g_instance = instance;
    SetProcessDPIAware();
    g_dpi = GetDpiForSystem();
    if (g_dpi == 0) {
        g_dpi = 96;
    }

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&commonControls);

    WNDCLASSEXW mainClass{};
    mainClass.cbSize = sizeof(mainClass);
    mainClass.lpfnWndProc = MainWndProc;
    mainClass.hInstance = instance;
    mainClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                                    LR_DEFAULTCOLOR));
    mainClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                      LR_DEFAULTCOLOR));
    mainClass.lpszClassName = kMainClass;
    if (RegisterClassExW(&mainClass) == 0) {
        if (singleInstance != nullptr) {
            CloseHandle(singleInstance);
        }
        return 1;
    }

    g_mainWnd = CreateWindowExW(0, kMainClass, L"ClipboardFirstSaver", WS_OVERLAPPED,
                                0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g_mainWnd == nullptr) {
        if (singleInstance != nullptr) {
            CloseHandle(singleInstance);
        }
        return 1;
    }

    HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool comInitialized = SUCCEEDED(comResult);

    LoadSettings();
    AddTrayIcon();

    if (!RegisterInitialHotkey()) {
        std::wstring combo = HotkeyToString(g_modifiers, g_vk);
        std::wstring message = L"快捷键 " + combo +
                               L" 注册失败，已被其他程序占用或系统保留。\n\n"
                               L"程序会继续在托盘运行，但该快捷键暂不可用。\n"
                               L"请右键托盘图标，选择“修改快捷键”更换组合。";
        MessageBoxW(nullptr, message.c_str(), L"快捷键冲突", MB_OK | MB_ICONWARNING);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (comInitialized) {
        CoUninitialize();
    }
    if (singleInstance != nullptr) {
        CloseHandle(singleInstance);
    }
    return 0;
}
