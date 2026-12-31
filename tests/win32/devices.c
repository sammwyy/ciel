#include <winsock2.h>
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws) || ws.wVersion != 0x202) return 1;
    SOCKET server = socket(AF_INET, SOCK_STREAM, 0), client = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(addr);
    if (bind(server, (struct sockaddr *)&addr, length) ||
        getsockname(server, (struct sockaddr *)&addr, &length) || !addr.sin_port ||
        listen(server, 1) || connect(client, (struct sockaddr *)&addr, length))
        return 2;
    SOCKET peer = accept(server, NULL, NULL);
    char text[4];
    if (peer == INVALID_SOCKET || send(client, "Ciel", 4, 0) != 4 ||
        recv(peer, text, 4, 0) != 4 || memcmp(text, "Ciel", 4) ||
        closesocket(peer) || closesocket(server) || closesocket(client) || WSACleanup())
        return 3;
    puts("Winsock: TCP loopback OK");

    HWAVEOUT out;
    WAVEFORMATEX format = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
    short samples[2048];
    for (int i = 0; i < 2048; i++)
        samples[i] = (i & 16) ? 2048 : -2048;
    WAVEHDR hdr = {0};
    hdr.lpData = (char *)samples;
    hdr.dwBufferLength = sizeof(samples);
    if (waveOutOpen(&out, WAVE_MAPPER, &format, 0, 0, 0) ||
        waveOutPrepareHeader(out, &hdr, sizeof(hdr)) ||
        waveOutWrite(out, &hdr, sizeof(hdr)) || !(hdr.dwFlags & WHDR_DONE) ||
        waveOutUnprepareHeader(out, &hdr, sizeof(hdr)) || waveOutClose(out))
        return 4;
    puts("WinMM: PCM drained");
    return 29;
}
