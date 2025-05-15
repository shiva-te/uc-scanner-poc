#include <windows.h>
#include <iostream>

typedef DWORD (__stdcall *PFN_START)(const char*, const char*);
typedef void  (__stdcall *PFN_STOP)();

int main() {
    // 1) Load your DLL
    HMODULE h = LoadLibraryA("scannerservice.dll");
    if (!h) { std::cerr<<"LoadLibrary failed\n"; return 1; }

    // 2) Resolve functions
    auto Start = (PFN_START)GetProcAddress(h, "StartServiceModule");
    if (!Start) {
        std::cerr<<"GetProcAddress start failed\n";
        return 1;
    }

    auto Stop  = (PFN_STOP )GetProcAddress(h, "StopServiceModule");
    if (!Start ) {
        std::cerr<<"GetProcAddress stop failed\n";
        return 1;
    }

    // 3) Start the pipe server
    DWORD result = Start("C:\\Users\\himanshuy.nisg\\Desktop\\ScannerGit\\uc_scanner_poc\\Backend\\dlls\\twain32\\TWAINDSM.dll", "C:\\Users\\himanshuy.nisg\\Desktop\\ScannerGit\\uc_scanner_poc\\logs\\scanner.log");
    if (result != ERROR_SUCCESS) {
        std::cerr<<"StartServiceModule returned "<<result<<"\n";
        return 1;
    }
    std::cout<<"Service started; press Enter to stop...\n";
    std::cin.get();

    // 4) Stop the pipe server
    Stop();
    std::cout<<"Service stopped.\n";

    FreeLibrary(h);
    return 0;
}