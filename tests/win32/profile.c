#include <windows.h>
#include <shlobj.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    (void)argv;
    char home[MAX_PATH];
    HKEY key;
    DWORD type, size = 0, value = 0xc1e1;
    if (SHGetFolderPathA(NULL, CSIDL_PROFILE, NULL, 0, home) || !*home)
        return 1;
    if (argc == 1) {
        if (RegCreateKeyA(HKEY_CURRENT_USER, "Software\\Ciel", &key) ||
            RegSetValueExA(key, "Count", 0, REG_DWORD, (BYTE *)&value, sizeof(value)) || RegCloseKey(key))
            return 2;
        puts("HKCU: saved");
        return 27;
    }
    value = 0;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "software\\CIEL", 0, KEY_ALL_ACCESS, &key) ||
        RegQueryValueExA(key, "count", NULL, &type, (BYTE *)&value, &size) != ERROR_MORE_DATA ||
        size != 4 || RegQueryValueExA(key, "count", NULL, &type, (BYTE *)&value, &size) ||
        type != REG_DWORD || value != 0xc1e1 || RegDeleteValueA(key, "Count") ||
        RegQueryValueExA(key, "count", NULL, &type, NULL, &size) != ERROR_FILE_NOT_FOUND || RegCloseKey(key))
        return 3;
    puts("HKCU: read and removed");
    return 28;
}
