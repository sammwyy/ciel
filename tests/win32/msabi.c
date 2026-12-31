/* Cross-compile a 32-bit MSVC ABI object without Microsoft SDK headers. */
__declspec(dllimport) unsigned __stdcall GetCurrentProcessId(void);
__declspec(dllimport) int __cdecl puts(const char *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);

void mainCRTStartup(void)
{
    puts("MS ABI: stdcall and cdecl");
    ExitProcess(GetCurrentProcessId() ? 24 : 1);
}
