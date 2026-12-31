#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    WCHAR name[64];
    char path[128], data[8] = {0};
    DWORD count;
    const char *sample = "C:\\tmp\\caf\xc3\xa9-\xf0\x9f\x8c\x8d.txt";
    if (argc != 2 || strcmp(argv[1], "two words"))
        return 1;
    if (!MultiByteToWideChar(CP_UTF8, 0, sample, -1, name, 64) ||
        !WideCharToMultiByte(CP_UTF8, 0, name, -1, path, sizeof(path), NULL, NULL) ||
        strcmp(path, sample))
        return 2;
    HANDLE file = CreateFileW(name, GENERIC_WRITE | GENERIC_READ, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE || !WriteFile(file, "Ciel", 4, &count, NULL) || count != 4 ||
        SetFilePointer(file, 0, NULL, FILE_BEGIN) != 0 || !ReadFile(file, data, 4, &count, NULL) ||
        count != 4 || strcmp(data, "Ciel") || !CloseHandle(file) || !DeleteFileW(name))
        return 3;
    printf("MinGW CRT: %s, %s\n", data, argv[1]);
    return 23;
}
