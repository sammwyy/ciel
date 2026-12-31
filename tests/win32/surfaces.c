#include <windows.h>
#include <ddraw.h>
#include <stdio.h>

int main(void)
{
    LPDIRECTDRAW dd;
    LPDIRECTDRAWSURFACE src, dst;
    DDSURFACEDESC desc = {0};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_CAPS;
    desc.dwWidth = 32;
    desc.dwHeight = 24;
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    if (DirectDrawCreate(NULL, &dd, NULL) ||
        IDirectDraw_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL) ||
        IDirectDraw_CreateSurface(dd, &desc, &src, NULL) ||
        IDirectDraw_CreateSurface(dd, &desc, &dst, NULL)) return 1;
    DDBLTFX fx = {0};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x223344;
    if (IDirectDrawSurface_Blt(src, NULL, NULL, NULL, DDBLT_COLORFILL, &fx) ||
        IDirectDrawSurface_Lock(src, NULL, &desc, DDLOCK_WAIT, NULL) || desc.lPitch != 128)
        return 2;
    ((DWORD *)desc.lpSurface)[3] = 0xffaa11;
    if (IDirectDrawSurface_Unlock(src, NULL) ||
        IDirectDrawSurface_BltFast(dst, 0, 0, src, NULL, DDBLTFAST_WAIT) ||
        IDirectDrawSurface_Lock(dst, NULL, &desc, 0, NULL)) return 3;
    DWORD *pixels = desc.lpSurface;
    if (pixels[3] != 0xffaa11 || pixels[767] != fx.dwFillColor ||
        IDirectDrawSurface_Unlock(dst, NULL)) return 4;
    IDirectDrawSurface_Release(src);
    IDirectDrawSurface_Release(dst);
    IDirectDraw_Release(dd);
    puts("DirectDraw: surface copy OK");
    return 30;
}
