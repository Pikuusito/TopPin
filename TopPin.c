#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <strsafe.h>
#include <windowsx.h>
#include <wchar.h>
#include "resource.h"

#define TRAY_MESSAGE (WM_APP + 1)
#define SHOW_STATUS (WM_APP + 2)
#define UPDATE_BORDER (WM_APP + 3)
#define MENU_SETTINGS 201
#define MENU_EXIT 202
#define DEFAULT_HOTKEY MAKEWORD('T', HOTKEYF_CONTROL | HOTKEYF_ALT)

static const wchar_t windowClass[] = L"TopPin.MessageWindow";
static wchar_t settingsDirectory[MAX_PATH];
static wchar_t settingsPath[MAX_PATH];
static wchar_t pinProperty[80];
static NOTIFYICONDATAW tray;
static UINT taskbarCreated;
static WORD shortcut = DEFAULT_HOTKEY;
static int hotkeyId;
static BOOL settingsOpen;

typedef struct PinBorder {
    HWND target;
    HWND overlay;
    SIZE size;
    int thickness;
    BOOL pending;
    struct PinBorder *next;
} PinBorder;

static const wchar_t borderClass[] = L"TopPin.Border";
static PinBorder *borders;
static HWND borderHost;
static HWINEVENTHOOK borderHooks[5];

static LRESULT CALLBACK BorderProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        SetDCBrushColor(dc, RGB(66, 111, 255));
        FillRect(dc, &paint.rcPaint, (HBRUSH)GetStockObject(DC_BRUSH));
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

static void RemoveBorder(HWND target)
{
    PinBorder **entry = &borders;
    while (*entry && (*entry)->target != target) entry = &(*entry)->next;
    if (!*entry) return;

    PinBorder *border = *entry;
    *entry = border->next;
    DestroyWindow(border->overlay);
    HeapFree(GetProcessHeap(), 0, border);
    if (!borders) {
        for (UINT i = 0; i < ARRAYSIZE(borderHooks); ++i) {
            if (borderHooks[i]) UnhookWinEvent(borderHooks[i]);
            borderHooks[i] = NULL;
        }
    }
}

static BOOL ResizeBorder(PinBorder *border, LONG width, LONG height, int thickness)
{
    HRGN ring = CreateRectRgn(0, 0, width, height);
    HRGN inside = CreateRectRgn(thickness, thickness, width - thickness, height - thickness);
    BOOL success = ring && inside && CombineRgn(ring, ring, inside, RGN_DIFF) != ERROR &&
        SetWindowRgn(border->overlay, ring, FALSE);
    if (inside) DeleteObject(inside);
    if (!success) {
        if (ring) DeleteObject(ring);
        return FALSE;
    }
    border->size.cx = width;
    border->size.cy = height;
    border->thickness = thickness;
    return TRUE;
}

static void UpdateBorder(PinBorder *border)
{
    HWND target = border->target;
    border->pending = FALSE;
    if (!GetPropW(target, pinProperty) ||
        !(GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        RemovePropW(target, pinProperty);
        RemoveBorder(target);
        return;
    }

    DWORD cloaked = 0;
    DwmGetWindowAttribute(target, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (!IsWindowVisible(target) || IsIconic(target) || cloaked) {
        ShowWindow(border->overlay, SW_HIDE);
        return;
    }

    RECT frame;
    if (FAILED(DwmGetWindowAttribute(target, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) &&
        !GetWindowRect(target, &frame)) return;
    LONG width = frame.right - frame.left;
    LONG height = frame.bottom - frame.top;
    int thickness = MulDiv(3, (int)GetDpiForWindow(border->overlay), USER_DEFAULT_SCREEN_DPI);
    if (thickness < 1) thickness = 1;
    BOOL shapeChanged = border->size.cx != width || border->size.cy != height ||
        border->thickness != thickness;
    if (width <= 2 * thickness || height <= 2 * thickness ||
        (shapeChanged && !ResizeBorder(border, width, height, thickness))) {
        ShowWindow(border->overlay, SW_HIDE);
        return;
    }

    // Keep the outline directly above its target so overlapping windows cover it.
    HWND above = GetWindow(target, GW_HWNDPREV);
    RECT current;
    BOOL sameBounds = GetWindowRect(border->overlay, &current) && EqualRect(&frame, &current);
    BOOL visible = IsWindowVisible(border->overlay);
    if (above == border->overlay && sameBounds && visible && !shapeChanged) return;

    UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (above == border->overlay) flags |= SWP_NOZORDER;
    if (sameBounds) flags |= SWP_NOMOVE | SWP_NOSIZE;
    if (!visible) flags |= SWP_SHOWWINDOW;
    SetWindowPos(border->overlay, above ? above : HWND_TOPMOST,
        frame.left, frame.top, width, height, flags);
    if (shapeChanged || !visible) RedrawWindow(border->overlay, NULL, NULL, RDW_INVALIDATE);
}

static void CALLBACK BorderEvent(HWINEVENTHOOK hook, DWORD event, HWND window,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook;
    (void)thread;
    (void)time;
    BOOL desktopReordered = event == EVENT_OBJECT_REORDER && window == GetDesktopWindow();
    if (!desktopReordered && (object != OBJID_WINDOW || child != CHILDID_SELF)) return;
    for (PinBorder *border = borders; border; border = border->next) {
        if (border->target == window && event == EVENT_OBJECT_DESTROY) {
            PostMessageW(borderHost, UPDATE_BORDER, TRUE, (LPARAM)window);
            return;
        }
        if ((border->target == window || event == EVENT_SYSTEM_FOREGROUND || desktopReordered) &&
            !border->pending) {
            border->pending = PostMessageW(borderHost, UPDATE_BORDER, 0, (LPARAM)border->target);
        }
    }
}

static BOOL AddBorder(HWND host, HWND target)
{
    PinBorder *border = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*border));
    if (!border) return FALSE;
    border->target = target;
    border->overlay = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
        WS_EX_TRANSPARENT | WS_EX_TOPMOST, borderClass, NULL, WS_POPUP,
        0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
    BOOL ready = border->overlay && SetLayeredWindowAttributes(border->overlay, 0, 255, LWA_ALPHA);
    borderHost = host;
    BOOL first = borders == NULL;
    border->next = borders;
    borders = border;
    if (ready && first) {
        static const DWORD events[][2] = {
            {EVENT_OBJECT_DESTROY, EVENT_OBJECT_REORDER},
            {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
            {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
            {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
            {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND}
        };
        for (UINT i = 0; i < ARRAYSIZE(events); ++i) {
            borderHooks[i] = SetWinEventHook(events[i][0], events[i][1], NULL, BorderEvent,
                0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            if (!borderHooks[i]) {
                ready = FALSE;
                break;
            }
        }
    }
    if (!ready) {
        RemoveBorder(target);
        return FALSE;
    }
    UpdateBorder(border);
    return TRUE;
}

static void Warn(HWND owner, const wchar_t *message)
{
    MessageBoxW(owner, message, L"TopPin", MB_OK | MB_ICONWARNING);
}

static BOOL ValidShortcut(WORD value)
{
    BYTE modifiers = HIBYTE(value);
    return LOBYTE(value) && LOBYTE(value) != VK_F12 &&
        (modifiers & (HOTKEYF_CONTROL | HOTKEYF_ALT | HOTKEYF_SHIFT)) &&
        !(modifiers & ~(HOTKEYF_CONTROL | HOTKEYF_ALT | HOTKEYF_SHIFT | HOTKEYF_EXT));
}

static BOOL RegisterShortcut(HWND window, int id, WORD value)
{
    UINT modifiers = MOD_NOREPEAT;
    if (HIBYTE(value) & HOTKEYF_CONTROL) modifiers |= MOD_CONTROL;
    if (HIBYTE(value) & HOTKEYF_ALT) modifiers |= MOD_ALT;
    if (HIBYTE(value) & HOTKEYF_SHIFT) modifiers |= MOD_SHIFT;
    return RegisterHotKey(window, id, modifiers, LOBYTE(value));
}

static void LoadSettings(void)
{
    wchar_t local[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, local))) return;
    if (FAILED(StringCchPrintfW(settingsDirectory, MAX_PATH, L"%ls\\TopPin", local)) ||
        FAILED(StringCchPrintfW(settingsPath, MAX_PATH, L"%ls\\settings.ini", settingsDirectory))) {
        settingsPath[0] = L'\0';
        return;
    }

    UINT saved = GetPrivateProfileIntW(L"TopPin", L"Hotkey", DEFAULT_HOTKEY, settingsPath);
    if (saved <= MAXWORD && ValidShortcut((WORD)saved)) shortcut = (WORD)saved;
}

static BOOL SaveSettings(WORD value)
{
    wchar_t digits[8];
    if (!settingsPath[0]) return FALSE;
    if (!CreateDirectoryW(settingsDirectory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    swprintf_s(digits, ARRAYSIZE(digits), L"%u", (unsigned)value);
    return WritePrivateProfileStringW(L"TopPin", L"Hotkey", digits, settingsPath);
}

static void Notify(const wchar_t *message, DWORD icon)
{
    tray.uFlags = NIF_INFO;
    tray.dwInfoFlags = icon;
    wcscpy_s(tray.szInfoTitle, ARRAYSIZE(tray.szInfoTitle), L"TopPin");
    wcscpy_s(tray.szInfo, ARRAYSIZE(tray.szInfo), message);
    Shell_NotifyIconW(NIM_MODIFY, &tray);
}

static BOOL AddTrayIcon(void)
{
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    if (!Shell_NotifyIconW(NIM_ADD, &tray)) return FALSE;
    tray.uVersion = NOTIFYICON_VERSION_4;
    if (Shell_NotifyIconW(NIM_SETVERSION, &tray)) return TRUE;
    Shell_NotifyIconW(NIM_DELETE, &tray);
    return FALSE;
}

static void ShowStatus(void)
{
    if (!hotkeyId) {
        Notify(L"TopPin está abierto. El atajo está ocupado o no está disponible. Usa Cambiar atajo en el icono de la bandeja.", NIIF_WARNING);
        return;
    }

    wchar_t key[32];
    UINT scan = MapVirtualKeyW(LOBYTE(shortcut), MAPVK_VK_TO_VSC_EX);
    LONG keyData = (LONG)((scan & 0xff) << 16);
    if ((scan & 0xff00) || (HIBYTE(shortcut) & HOTKEYF_EXT)) keyData |= 1L << 24;
    if (!GetKeyNameTextW(keyData, key, ARRAYSIZE(key))) {
        swprintf_s(key, ARRAYSIZE(key), L"0x%02X", (unsigned)LOBYTE(shortcut));
    }

    wchar_t message[160];
    BYTE modifiers = HIBYTE(shortcut);
    swprintf_s(message, ARRAYSIZE(message), L"TopPin está abierto. Pulsa %ls%ls%ls%ls para anclar o desanclar la ventana activa.",
        modifiers & HOTKEYF_CONTROL ? L"Ctrl + " : L"",
        modifiers & HOTKEYF_ALT ? L"Alt + " : L"",
        modifiers & HOTKEYF_SHIFT ? L"Mayús + " : L"", key);
    Notify(message, NIIF_INFO);
}

static BOOL SetTopmost(HWND window, BOOL topmost)
{
    return SetWindowPos(window, topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

static void ToggleWindow(HWND ownWindow)
{
    HWND active = GetForegroundWindow();
    DWORD processId = 0;
    if (!active || !GetWindowThreadProcessId(active, &processId) ||
        processId == GetCurrentProcessId() || active == GetShellWindow()) return;

    SetLastError(ERROR_SUCCESS);
    LONG_PTR style = GetWindowLongPtrW(active, GWL_EXSTYLE);
    if (style == 0 && GetLastError() != ERROR_SUCCESS) goto failed;
    if (style & WS_EX_TOPMOST) {
        if (!SetTopmost(active, FALSE)) goto failed;
        RemovePropW(active, pinProperty);
        RemoveBorder(active);
        return;
    }

    // Register ownership before changing the window so exit can undo our pin.
    if (!SetPropW(active, pinProperty, ownWindow)) goto failed;
    if (SetTopmost(active, TRUE)) {
        RemoveBorder(active);
        if (!AddBorder(ownWindow, active)) {
            Notify(L"La ventana está anclada. No se pudo mostrar el borde.", NIIF_WARNING);
        }
        return;
    }
    RemovePropW(active, pinProperty);

failed:
    Notify(L"Windows no permitió cambiar el anclaje de esta ventana.", NIIF_WARNING);
}

static BOOL CALLBACK UnpinWindow(HWND window, LPARAM failures)
{
    if (!GetPropW(window, pinProperty)) return TRUE;
    if (!SetTopmost(window, FALSE) && IsWindow(window)) *(BOOL *)failures = TRUE;
    RemovePropW(window, pinProperty);
    return TRUE;
}

static INT_PTR CALLBACK SettingsDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    if (message == WM_INITDIALOG) {
        SendDlgItemMessageW(dialog, IDC_HOTKEY, HKM_SETHOTKEY, shortcut, 0);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(wParam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(wParam) != IDOK) return FALSE;

    WORD candidate = (WORD)SendDlgItemMessageW(dialog, IDC_HOTKEY, HKM_GETHOTKEY, 0, 0);
    if (!ValidShortcut(candidate)) {
        Warn(dialog, L"Elige una tecla con Ctrl, Alt o Mayús. Windows reserva F12.");
        return TRUE;
    }
    const WORD extended = MAKEWORD(0, HOTKEYF_EXT);
    if (hotkeyId && (candidate & ~extended) == (shortcut & ~extended)) {
        EndDialog(dialog, IDOK);
        return TRUE;
    }

    HWND owner = GetWindow(dialog, GW_OWNER);
    int newId = hotkeyId == 1 ? 2 : 1;
    if (!RegisterShortcut(owner, newId, candidate)) {
        Warn(dialog, L"Windows no pudo registrar ese atajo. Elige otra combinación.");
        return TRUE;
    }
    if (!SaveSettings(candidate)) {
        UnregisterHotKey(owner, newId);
        Warn(dialog, L"No se pudo guardar el atajo. Se conserva la configuración anterior.");
        return TRUE;
    }
    if (hotkeyId) UnregisterHotKey(owner, hotkeyId);
    hotkeyId = newId;
    shortcut = candidate;
    EndDialog(dialog, IDOK);
    return TRUE;
}

static void OpenSettings(HWND window)
{
    if (settingsOpen) return;
    settingsOpen = TRUE;
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_SETTINGS),
        window, SettingsDialog, 0);
    settingsOpen = FALSE;
    if (result == IDOK) ShowStatus();
    if (result == -1) Warn(window, L"No se pudo abrir la configuración del atajo.");
}

static void TrayMenu(HWND window, LPARAM anchor)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, MENU_SETTINGS, L"Cambiar atajo…");
    AppendMenuW(menu, MF_STRING, MENU_EXIT, L"Salir");

    POINT cursor = {GET_X_LPARAM(anchor), GET_Y_LPARAM(anchor)};
    if (cursor.x == -1 && cursor.y == -1) GetCursorPos(&cursor);
    SetForegroundWindow(window);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        cursor.x, cursor.y, 0, window, NULL);
    PostMessageW(window, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (command == MENU_SETTINGS) OpenSettings(window);
    if (command == MENU_EXIT) PostMessageW(window, WM_CLOSE, 0, 0);
}

static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (taskbarCreated && message == taskbarCreated) {
        AddTrayIcon();
        return 0;
    }
    switch (message) {
    case WM_HOTKEY:
        if (!settingsOpen && hotkeyId && wParam == (WPARAM)hotkeyId) ToggleWindow(window);
        return 0;
    case TRAY_MESSAGE:
        if (LOWORD(lParam) == WM_CONTEXTMENU) TrayMenu(window, wParam);
        if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT) ShowStatus();
        return 0;
    case SHOW_STATUS:
        ShowStatus();
        return 0;
    case UPDATE_BORDER:
        if (wParam) {
            RemoveBorder((HWND)lParam);
            return 0;
        }
        for (PinBorder *border = borders; border; border = border->next) {
            if (border->target == (HWND)lParam) {
                UpdateBorder(border);
                break;
            }
        }
        return 0;
    case WM_CLOSE:
        if (!settingsOpen) DestroyWindow(window);
        return 0;
    case WM_DESTROY: {
        BOOL failures = FALSE;
        while (borders) RemoveBorder(borders->target);
        if (hotkeyId) UnregisterHotKey(window, hotkeyId);
        Shell_NotifyIconW(NIM_DELETE, &tray);
        if (!EnumWindows(UnpinWindow, (LPARAM)&failures) || failures) {
            Warn(NULL, L"TopPin se cerrará. Windows no permitió quitar todos los anclajes.");
        }
        PostQuitMessage(0);
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR commandLine, int show)
{
    (void)previous;
    (void)commandLine;
    (void)show;
    HANDLE singleton = CreateMutexW(NULL, FALSE, L"Local\\TopPin.SingleInstance");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(windowClass, NULL);
        if (existing) PostMessageW(existing, SHOW_STATUS, 0, 0);
        CloseHandle(singleton);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LoadSettings();
    swprintf_s(pinProperty, ARRAYSIZE(pinProperty), L"TopPin.Pin.%lu.%llu",
        GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_HOTKEY_CLASS};
    WNDCLASSW cls = {0};
    cls.hInstance = instance;
    cls.lpfnWndProc = WindowProc;
    cls.lpszClassName = windowClass;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_TOPPIN));
    WNDCLASSW outline = {0};
    outline.hInstance = instance;
    outline.lpfnWndProc = BorderProc;
    outline.lpszClassName = borderClass;
    if (!InitCommonControlsEx(&controls) || !RegisterClassW(&cls) || !RegisterClassW(&outline)) {
        Warn(NULL, L"No se pudo iniciar TopPin.");
        CloseHandle(singleton);
        return 1;
    }
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, L"TopPin", WS_POPUP,
        0, 0, 0, 0, NULL, NULL, instance, NULL);
    if (!window) {
        Warn(NULL, L"No se pudo iniciar TopPin.");
        CloseHandle(singleton);
        return 1;
    }

    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uCallbackMessage = TRAY_MESSAGE;
    tray.hIcon = cls.hIcon;
    wcscpy_s(tray.szTip, ARRAYSIZE(tray.szTip), L"TopPin");
    if (!AddTrayIcon()) {
        Warn(NULL, L"No se pudo agregar el icono de TopPin al área de notificación.");
        DestroyWindow(window);
        CloseHandle(singleton);
        return 1;
    }
    if (RegisterShortcut(window, 1, shortcut)) hotkeyId = 1;
    ShowStatus();

    MSG message;
    BOOL result;
    while ((result = GetMessageW(&message, NULL, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (result == -1) DestroyWindow(window);
    CloseHandle(singleton);
    return result == -1 ? 1 : 0;
}
