#include <windows.h>
#include <string.h>

static int clicked, painted, closing;

static LRESULT CALLBACK event(HWND window, UINT id, WPARAM wp, LPARAM lp)
{
    if (id == WM_COMMAND && wp == 35)
        clicked++;
    if (id == WM_CLOSE) {
        /* The native surface must still be live during the close request. */
        HDC dc = GetDC(window);
        closing = dc && ReleaseDC(window, dc);
    }
    if (id == WM_DESTROY)
        PostQuitMessage(0);
    if (id == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        HICON icon = LoadIconA(NULL, MAKEINTRESOURCEA(12));
        if (dc && icon && DrawIcon(dc, 10, 30, icon) && GetPixel(dc, 10, 30) == RGB(0, 0, 255) &&
            TextOutA(dc, 20, 28, "Win32 on Ciel", 13) && EndPaint(window, &ps))
            painted++;
        DestroyIcon(icon);
        return 0;
    }
    return DefWindowProcA(window, id, wp, lp);
}

static INT_PTR CALLBACK dialog(HWND window, UINT id, WPARAM wp, LPARAM lp)
{
    if (id == WM_INITDIALOG && lp == 123 && GetDlgItem(window, IDOK))
        SendMessageA(GetDlgItem(window, IDOK), BM_CLICK, 0, 0);
    if (id == WM_COMMAND && wp == IDOK)
        EndDialog(window, 67);
    return TRUE;
}

int main(void)
{
    HINSTANCE app = GetModuleHandleA(NULL);
    WNDCLASSA wc = {0};
    wc.lpszClassName = "Sample";
    wc.lpfnWndProc = event;
    char title[64];
    HMENU menu = LoadMenuA(app, MAKEINTRESOURCEA(7));
    if (!menu || !RegisterClassA(&wc) || !LoadStringA(app, 42, title, sizeof(title)) ||
        strcmp(title, "Resource test"))
        return 1;
    HWND window = CreateWindowA("Sample", title, WS_VISIBLE, 0, 0, 240, 154, NULL, menu, app, NULL);
    HWND button = CreateWindowA("BUTTON", "OK", WS_CHILD | WS_VISIBLE, 12, 62, 80, 28,
                                window, (HMENU)35, app, NULL);
    if (!window || !button || !UpdateWindow(window) || !painted) return 2;
    SendMessageA(button, BM_CLICK, 0, 0);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (!clicked || !closing || !DestroyMenu(menu)) return 3;
    return DialogBoxParamA(app, MAKEINTRESOURCEA(8), NULL, dialog, 123) == 67 ? 26 : 4;
}
