#include <windows.h>
#include <stdio.h>

int main(void)
{
    HDC a = CreateCompatibleDC(NULL), b = CreateCompatibleDC(NULL);
    HBITMAP aa = CreateCompatibleBitmap(a, 100, 80), bb = CreateCompatibleBitmap(b, 100, 80);
    HBRUSH brush = CreateSolidBrush(RGB(7, 55, 123));
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(246, 16, 42));
    HFONT font = CreateFontA(16, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, "System");
    if (!a || !b || !aa || !bb || !brush || !pen || !font)
        return 1;
    SelectObject(a, aa);
    SelectObject(b, bb);
    SelectObject(a, brush);
    SelectObject(a, pen);
    SelectObject(a, font);
    Rectangle(a, 1, 1, 90, 64);
    MoveToEx(a, 0, 0, NULL);
    LineTo(a, 60, 60);
    SetTextColor(a, RGB(0, 0, 255));
    TextOutA(a, 40, 6, "Ciel", 4);
    if (!BitBlt(b, 0, 0, 90, 64, a, 0, 0, SRCCOPY) ||
        GetPixel(b, 5, 6) != RGB(7, 55, 123) || GetPixel(b, 32, 32) != RGB(246, 16, 42))
        return 2;
    int pixels = 0;
    for (int y = 6; y < 22; y++)
        for (int x = 40; x < 72; x++)
            pixels += GetPixel(b, x, y) == RGB(0, 0, 255);
    if (!pixels || !DeleteDC(a) || !DeleteDC(b) || !DeleteObject(aa) || !DeleteObject(bb) ||
        !DeleteObject(font) || !DeleteObject(brush) || !DeleteObject(pen))
        return 3;
    puts("GDI: drawing and bitmap copy OK");
    return 25;
}
