#define UNICODE
#define _UNICODE
#include <winsock2.h>
#include <windows.h>
#include <gdiplus.h>
#include <twain.h>
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <ctime>
#include <iomanip>
#include <direct.h>
#include <cstdlib>
#include <chrono>
#include <dbghelp.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <atomic>
#include <thread>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "dbghelp.lib")
#define SCAN_TIMEOUT 90000  // Increased to 90 seconds

#define BUFFER_SIZE 1024
#define PIPE_NAME "\\\\.\\pipe\\ScannerPipe"

using namespace std;
using namespace Gdiplus;

std::atomic<bool> g_bRunning{false};
HANDLE g_hStopEvent = nullptr;
HANDLE g_hPipe = INVALID_HANDLE_VALUE;
ULONG_PTR g_gdiplusToken = 0;
void ServiceLoop();
std::string dllPath = ".\\dlls\\twain32\\TWAINDSM.dll";
std::string logFilePath = "scan.log";

// Exported API
extern "C" __declspec(dllexport)
DWORD __stdcall StartServiceModule(const char* dllPath, const char* logPath);

extern "C" __declspec(dllexport)
void __stdcall StopServiceModule();

// Logging levels
enum LogLevel { LL_INFO, LL_WARN, LL_ERROR, LL_DEBUG };

// Get current timestamp in ISO 8601 format
std::string currentTimestamp() {
    using namespace std::chrono;
    auto now = system_clock::now();
    std::time_t now_time = system_clock::to_time_t(now);
    std::tm tm_now;
    localtime_s(&tm_now, &now_time);
    char buffer[64];
    strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &tm_now);
    auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    std::ostringstream oss;
    oss << buffer << "." << std::setfill('0') << std::setw(3) << ms.count();
    return oss.str();
}

std::string twainReturnCodeMap[] = {
    "TWRC_SUCCESS",          // 0
    "TWRC_FAILURE",          // 1
    "TWRC_CHECKSTATUS",      // 2
    "TWRC_CANCEL",           // 3
    "TWRC_DSEVENT",          // 4
    "TWRC_NOTDSEVENT",       // 5
    "TWRC_XFERDONE",         // 6
    "TWRC_ENDOFLIST",        // 7
    "TWRC_INFONOTSUPPORTED", // 8
    "TWRC_DATANOTAVAILABLE", // 9
    "TWRC_BUSY",             // 10
    "TWRC_SCANNERLOCKED"     // 11
};

// Capture stack trace using Windows API
std::string getStackTrace() {
    const int maxFrames = 62;
    void* stack[maxFrames];
    unsigned short frames = CaptureStackBackTrace(0, maxFrames, stack, NULL);
    SYMBOL_INFO* symbol = (SYMBOL_INFO*)calloc(sizeof(SYMBOL_INFO) + 256 * sizeof(char), 1);
    if (!symbol) return "";
    symbol->MaxNameLen = 255;
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    std::ostringstream trace_buf;
    for (unsigned int i = 0; i < frames; i++) {
        if (SymFromAddr(GetCurrentProcess(), (DWORD64)(stack[i]), 0, symbol)) {
            trace_buf << symbol->Name << " (0x" << std::hex << symbol->Address << std::dec << ")\\n";
        }
    }
    free(symbol);
    return trace_buf.str();
}

// JSON logging function that outputs metadata (and includes a stack trace for errors)
// It also returns the log string so that we can bubble errors upward.

string logJson(LogLevel level, const std::string &msg, const std::string &file = "", int line = 0) {
    std::ostringstream oss;
    oss << "{\"timestamp\": \"" << currentTimestamp() << "\", ";
    oss << "\"level\": \"";
    switch(level) {
      case LL_INFO:  oss << "LL_INFO"; break;
      case LL_WARN:  oss << "LL_WARN"; break;
      case LL_ERROR: oss << "LL_ERROR"; break;
      case LL_DEBUG: oss << "LL_DEBUG"; break;
    }
    oss << "\", ";
    oss << "\"message\": \"" << msg << "\"";
    if (!file.empty()) {
        oss << ", \"file\": \"" << file << "\", \"line\": " << to_string(line);
    }
    if (level == LL_ERROR) {
        std::string stack = getStackTrace();
        oss << ", \"stack\": \"" << stack << "\"";
    }
    oss << "}";
    std::ofstream logFile(logFilePath, std::ios::app);
    if (logFile.is_open()) {
        logFile << oss.str() << std::endl;
        logFile.close();
    }
    std::cout << oss.str() << std::endl;
    return oss.str();
}

// Helper: trim whitespace from both ends
std::string trim(const std::string &s) {
    size_t start = s.find_first_not_of(" \r\n\t");
    size_t end = s.find_last_not_of(" \r\n\t");
    return (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
}

// ---------- TWAIN/GDI+ Helper Functions (unchanged declarations) ----------
void cleanupTwain(bool fullCleanup);
bool initializeTwain();

// ---------- TWAIN Hidden Window ----------
HWND g_hHiddenWnd = NULL;
LRESULT CALLBACK HiddenWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}
HWND CreateHiddenWindow() {
   const wchar_t CLASS_NAME[] = L"HiddenTWAINWindow";
    WNDCLASSW wc = {0};
    HINSTANCE hInstance = GetModuleHandleW(NULL);
    
    // Check if class exists first
    if (!GetClassInfoW(hInstance, CLASS_NAME, &wc)) {
        wc.lpfnWndProc   = HiddenWndProc;
        wc.hInstance     = hInstance;
        wc.lpszClassName = CLASS_NAME;
        
        if (!RegisterClassW(&wc)) {
            DWORD err = GetLastError();
            logJson(LL_ERROR, "Window class registration failed. Error: " + 
                to_string(err), __FILE__, __LINE__);
            return NULL;
        }
    }

    // Create invisible window with minimal footprint
    HWND hwnd = CreateWindowExW(
        0,
        CLASS_NAME,
        L"HiddenTWAIN",
        WS_OVERLAPPEDWINDOW,  // No visible elements
        0, 0, 0, 0,  // Zero size
        NULL,
        NULL,
        hInstance,
        NULL
    );

    if (!hwnd) {
        DWORD err = GetLastError();
        logJson(LL_ERROR, "Window creation failed. Error: " + 
            to_string(err), __FILE__, __LINE__);
    }
    return hwnd;
}

int GetEncoderClsid(const WCHAR *format, CLSID *pClsid) {
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (size == 0)
        return -1;
    ImageCodecInfo *pCodecInfo = (ImageCodecInfo *)malloc(size);
    GetImageEncoders(num, size, pCodecInfo);
    for (UINT i = 0; i < num; i++) {
        if (wcscmp(pCodecInfo[i].MimeType, format) == 0) {
            *pClsid = pCodecInfo[i].Clsid;
            free(pCodecInfo);
            return i;
        }
    }
    free(pCodecInfo);
    return -1;
}

typedef TW_UINT16 (TW_CALLINGSTYLE *pDSM_Entry)(
    pTW_IDENTITY origin, pTW_IDENTITY dest,
    TW_UINT32 dg, TW_UINT16 dat, TW_UINT16 msg, TW_MEMREF data);

HINSTANCE hTwainDLL = nullptr;
pDSM_Entry pDSMEntry = nullptr;
TW_IDENTITY appID;
TW_IDENTITY sourceID;

// ---------- Base64 Encoding Function ----------
static const string base64_chars =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    "abcdefghijklmnopqrstuvwxyz"
    "0123456789+/";
inline bool is_base64(unsigned char c) {
    return (isalnum(c) || (c == '+') || (c == '/'));
}
string base64_encode(const unsigned char *bytes_to_encode, size_t in_len) {
    string ret;
    int i = 0, j = 0;
    unsigned char char_array_3[3], char_array_4[4];
    while (in_len--) {
        char_array_3[i++] = *(bytes_to_encode++);
        if (i == 3) {
            char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
            char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
            char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
            char_array_4[3] = char_array_3[2] & 0x3f;
            for (i = 0; i < 4; i++)
                ret += base64_chars[char_array_4[i]];
            i = 0;
        }
    }
    if (i) {
        for (j = i; j < 3; j++)
            char_array_3[j] = '\0';
        char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
        char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
        char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
        char_array_4[3] = char_array_3[2] & 0x3f;
        for (j = 0; j < i + 1; j++)
            ret += base64_chars[char_array_4[j]];
        while ((i++ < 3))
            ret += '=';
    }
    return ret;
}

bool setCapability(TW_UINT16 cap, TW_UINT16 valueType, TW_UINT32 value) {
    TW_CAPABILITY twCap = {0};
    twCap.Cap = cap;
    twCap.ConType = TWON_ONEVALUE;
    twCap.hContainer = GlobalAlloc(GHND, sizeof(TW_ONEVALUE));
    if (!twCap.hContainer)
        return false;
    TW_ONEVALUE* pVal = (TW_ONEVALUE*)GlobalLock(twCap.hContainer);
    pVal->ItemType = valueType;
    pVal->Item = value;
    GlobalUnlock(twCap.hContainer);
    TW_UINT16 rc = pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_CAPABILITY, MSG_SET, &twCap);
    GlobalFree(twCap.hContainer);
    return rc == TWRC_SUCCESS;
}

// ---------- In-Memory Scan Function ----------
// Modified to include an out parameter for error logs for end-to-end tracing.
bool performScan(string &base64Data, int dpiValue, string &errorLog) {
    logJson(LL_INFO, "performScan started with DPI=" + to_string(dpiValue), __FILE__, __LINE__);    
    bool bSuccess = false;
    TW_UINT16 rc = 0;
    bool transferReady = false;
    DWORD startTime = GetTickCount();
    TW_IMAGEINFO imageInfo = {0};
  
    // Declare variables used in cleanup at the top
    TW_MEMREF hDib = nullptr;
    TW_USERINTERFACE ui = {0};

    string scannerNameLower(sourceID.ProductName);
    transform(scannerNameLower.begin(), scannerNameLower.end(), scannerNameLower.begin(), ::tolower);

    // 1. Scanner Initialization with Retry Logic
    if ((rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_OPENDS, &sourceID)) != TWRC_SUCCESS) {
        errorLog = logJson(LL_ERROR, "OpenDS failed: " + twainReturnCodeMap[rc], __FILE__, __LINE__);
        cleanupTwain(true);
        Sleep(3000);
        if (!initializeTwain())
            return false;
        rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_OPENDS, &sourceID);
        if (rc != TWRC_SUCCESS)
            return false;
    }

    // 2. Enhanced Capability Setting
    vector<pair<TW_UINT16, pair<TW_UINT16, TW_UINT32>>> capabilities = {
        {CAP_INDICATORS,         {TWTY_BOOL,  FALSE}},
        {ICAP_PIXELTYPE,         {TWTY_UINT16, TWPT_RGB}},
        {ICAP_XRESOLUTION,       {TWTY_UINT32, static_cast<TW_UINT32>(dpiValue)}},
        {ICAP_YRESOLUTION,       {TWTY_UINT32, static_cast<TW_UINT32>(dpiValue)}},
        {CAP_FEEDERENABLED,      {TWTY_BOOL,  FALSE}}
    };

    if (scannerNameLower.find("epson") != string::npos) {
        capabilities.insert(capabilities.end(), {
            {ICAP_UNITS,                 {TWTY_UINT16, TWUN_PIXELS}},
            {ICAP_AUTOMATICCOLORENABLED, {TWTY_BOOL,   TRUE}},
            {ICAP_PLANARCHUNKY,          {TWTY_UINT16, TWPC_CHUNKY}},
            {ICAP_AUTOBRIGHT,            {TWTY_BOOL,   FALSE}}
        });
    }

    for (const auto &cap : capabilities) {
        if (!setCapability(cap.first, cap.second.first, cap.second.second)) {
            logJson(LL_WARN, "Failed to set capability: " + to_string(cap.first), __FILE__, __LINE__);
        }
    }

    // 3. Transfer Ready Handling with Epson Workaround
    ui.ShowUI = FALSE;
    if ((rc = pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_USERINTERFACE, MSG_ENABLEDS, &ui)) != TWRC_SUCCESS) {
        errorLog = logJson(LL_ERROR, "EnableDS failed: " + twainReturnCodeMap[rc], __FILE__, __LINE__);
        goto cleanup;
    }

    while (GetTickCount() - startTime < SCAN_TIMEOUT) {
        MSG msg;
        if (PeekMessage(&msg, g_hHiddenWnd, 0, 0, PM_REMOVE)) {
            TW_EVENT twEvent = {0};
            twEvent.pEvent = (TW_MEMREF)&msg;
            rc = pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_EVENT, MSG_PROCESSEVENT, &twEvent);
            if (twEvent.TWMessage == MSG_XFERREADY) {
                // Epson-specific transfer validation
                if (scannerNameLower.find("epson") != string::npos) {
                    TW_PENDINGXFERS pending = {0};
                    pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_PENDINGXFERS, MSG_GET, &pending);
                    if (pending.Count == 0) {
                        logJson(LL_WARN, "Ignoring premature XFERREADY from Epson", __FILE__, __LINE__);
                        continue;
                    }
                    Sleep(500); // Additional delay for Epson to finish scanning
                }
                transferReady = true;
                break;
            }
            DispatchMessage(&msg);
        }
        Sleep(10);
    }

    if (!transferReady) {
        errorLog = logJson(LL_WARN, "Scan timeout occurred", __FILE__, __LINE__);
        goto cleanup;
    }

    // 4. Image Transfer Handling with Fallback
    rc = pDSMEntry(&appID, &sourceID, DG_IMAGE, DAT_IMAGENATIVEXFER, MSG_GET, &hDib);

    if (rc == TWRC_XFERDONE && hDib) {
        LPVOID pDib = GlobalLock(hDib);
        if (pDib) {
            BITMAPINFO *pBmi = (BITMAPINFO *)pDib;
            // Validate image dimensions
            if (pBmi->bmiHeader.biWidth <= 0 || pBmi->bmiHeader.biHeight <= 0) {
                logJson(LL_ERROR, "Invalid image dimensions received", __FILE__, __LINE__);
                GlobalUnlock(hDib);
                GlobalFree(hDib);
                goto cleanup;
            }
            void *pBits = (BYTE *)pDib + pBmi->bmiHeader.biSize +
                          (pBmi->bmiHeader.biClrUsed * sizeof(RGBQUAD));

            // 5. Bitmap Conversion for Epson or other devices
            Bitmap* pBitmap = nullptr;
            try {
                pBitmap = new Bitmap(pBmi, pBits);
                if (pBitmap->GetLastStatus() != Ok) {
                    throw runtime_error("Bitmap creation failed");
                }
                // Convert to 24bpp RGB if needed
                if (pBitmap->GetPixelFormat() != PixelFormat24bppRGB) {
                    Bitmap* converted = new Bitmap(pBitmap->GetWidth(), pBitmap->GetHeight(), PixelFormat24bppRGB);
                    Graphics g(converted);
                    g.DrawImage(pBitmap, 0, 0, pBitmap->GetWidth(), pBitmap->GetHeight());
                    delete pBitmap;
                    pBitmap = converted;
                }

                IStream *pStream = nullptr;
                if (SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &pStream))) {
                    CLSID jpegClsid;
                    if (GetEncoderClsid(L"image/jpeg", &jpegClsid) != -1) {
                        if (SUCCEEDED(pBitmap->Save(pStream, &jpegClsid, NULL))) {
                            STATSTG statstg;
                            if (SUCCEEDED(pStream->Stat(&statstg, STATFLAG_DEFAULT))) {
                                HGLOBAL hMem = NULL;
                                if (SUCCEEDED(GetHGlobalFromStream(pStream, &hMem))) {
                                    LPVOID pImageData = GlobalLock(hMem);
                                    if (pImageData) {
                                        string imageData((char *)pImageData, statstg.cbSize.LowPart);
                                        base64Data = base64_encode(reinterpret_cast<const unsigned char *>(imageData.data()),
                                                                   imageData.size());
                                        GlobalUnlock(hMem);
                                        bSuccess = true;
                                    }
                                }
                            }
                        }
                    }
                    pStream->Release();
                }
                delete pBitmap;
            } catch (...) {
                logJson(LL_ERROR, "Bitmap processing failed", __FILE__, __LINE__);
                if (pBitmap)
                    delete pBitmap;
                GlobalUnlock(hDib);
                GlobalFree(hDib);
                goto cleanup;
            }
            GlobalUnlock(hDib);
            GlobalFree(hDib);
        }
    } else {
        // 6. Memory Transfer Fallback for devices that do not support native transfer
        TW_IMAGEMEMXFER memXfer = {0};
        memXfer.Compression = static_cast<TW_UINT16>(TWON_DONTCARE32); // Cast to avoid overflow warning
        rc = pDSMEntry(&appID, &sourceID, DG_IMAGE, DAT_IMAGEMEMXFER, MSG_GET, &memXfer);
        if (rc == TWRC_XFERDONE && memXfer.BytesWritten > 0) {
            try {
                string imageData((char*)memXfer.Memory.TheMem, memXfer.BytesWritten);
                base64Data = base64_encode(reinterpret_cast<const unsigned char*>(imageData.data()),
                                           imageData.size());
                bSuccess = true;
            } catch (...) {
                logJson(LL_ERROR, "Memory transfer processing failed", __FILE__, __LINE__);
            }
            GlobalFree(memXfer.Memory.TheMem);
        }
    }

cleanup:
    {
        TW_PENDINGXFERS pending = {0};
        pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_PENDINGXFERS, MSG_RESET, &pending);
        pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_USERINTERFACE, MSG_DISABLEDS, &ui);
        pDSMEntry(&appID, &sourceID, DG_CONTROL, DAT_IDENTITY, MSG_CLOSEDS, &sourceID);
    }

    cleanupTwain(true);
    Sleep(500);

    if (!initializeTwain()) {
        logJson(LL_ERROR, "TWAIN reinitialization failed", __FILE__, __LINE__);
    }

    return bSuccess;
}



void cleanupTwain(bool fullCleanup = false) {
     if (hTwainDLL) {
        TW_MEMREF hwnd = (TW_MEMREF)g_hHiddenWnd;
        if (fullCleanup) {
            pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_PARENT, MSG_CLOSEDSM, (TW_MEMREF)&hwnd);
            if (g_hHiddenWnd) {
                DestroyWindow(g_hHiddenWnd);
                g_hHiddenWnd = NULL;
                logJson(LL_DEBUG, "Window destroyed successfully", __FILE__, __LINE__);
            }
        }
        FreeLibrary(hTwainDLL);
        hTwainDLL = nullptr;
    }
}

bool initializeTwain() {
    logJson(LL_INFO, "TWAIN initialization started", __FILE__, __LINE__);

    // Only create window if it doesn't exist
    if (!g_hHiddenWnd) {
        g_hHiddenWnd = CreateHiddenWindow();
        if (!g_hHiddenWnd) {
            // Log detailed error from CreateHiddenWindow
            return false;
        }
        logJson(LL_DEBUG, "Window created: 0x" + 
            to_string(reinterpret_cast<uintptr_t>(g_hHiddenWnd)), __FILE__, __LINE__);
    }
    logJson(LL_DEBUG,"Dll path is "+dllPath, __FILE__,__LINE__);
    hTwainDLL = LoadLibraryA(dllPath.c_str());
    if (!hTwainDLL) {
        logJson(LL_ERROR, "Failed to load TWAIN DSM", __FILE__, __LINE__);
        return false;
    }
    pDSMEntry = (pDSM_Entry)GetProcAddress(hTwainDLL, "DSM_Entry");
    if (!pDSMEntry) {
        logJson(LL_ERROR, "Failed to get DSM_Entry", __FILE__, __LINE__);
        FreeLibrary(hTwainDLL);
        return false;
    }
    memset(&appID, 0, sizeof(appID));
    appID.Id = 0;
    appID.Version.MajorNum = 1;
    appID.Version.MinorNum = 0;
    appID.Version.Language = TWLG_ENGLISH;
    appID.Version.Country = TWCY_USA;
#if defined(_MSC_VER)
    strcpy_s(appID.Version.Info, "TWAIN Helper");
    strcpy_s(appID.Manufacturer, "Open Source");
    strcpy_s(appID.ProductFamily, "Scanner");
    strcpy_s(appID.ProductName, "TWAIN Helper");
#else
    strncpy(appID.Version.Info, "TWAIN Helper", sizeof(appID.Version.Info));
    appID.Version.Info[sizeof(appID.Version.Info) - 1] = '\0';
    strncpy(appID.Manufacturer, "Open Source", sizeof(appID.Manufacturer));
    appID.Manufacturer[sizeof(appID.Manufacturer) - 1] = '\0';
    strncpy(appID.ProductFamily, "Scanner", sizeof(appID.ProductFamily));
    appID.ProductFamily[sizeof(appID.ProductFamily) - 1] = '\0';
    strncpy(appID.ProductName, "TWAIN Helper", sizeof(appID.ProductName));
    appID.ProductName[sizeof(appID.ProductName) - 1] = '\0';
#endif
    appID.ProtocolMajor = TWON_PROTOCOLMAJOR;
    appID.ProtocolMinor = TWON_PROTOCOLMINOR;
    appID.SupportedGroups = DG_CONTROL | DG_IMAGE;
    TW_MEMREF hwnd = (TW_MEMREF)g_hHiddenWnd;
    TW_UINT16 rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_PARENT, MSG_OPENDSM, (TW_MEMREF)&hwnd);
    if (rc != TWRC_SUCCESS) {
        logJson(LL_ERROR, "OpenDSM failed: " + twainReturnCodeMap[rc], __FILE__, __LINE__);
        FreeLibrary(hTwainDLL);
        return false;
    }
    logJson(LL_INFO, "TWAIN initialization completed", __FILE__, __LINE__);
    return true;
}

vector<string> listScanners() {
    vector<string> scanners;
    TW_IDENTITY scannerID = {0};
    TW_UINT16 rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_GETFIRST, &scannerID);
    while (rc == TWRC_SUCCESS) {
        scanners.push_back(scannerID.ProductName);
        rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_GETNEXT, &scannerID);
    }
    return scanners;
}

bool selectScanner(const string &scannerName) {
    logJson(LL_INFO, "Scanner selection started for: " + scannerName, __FILE__, __LINE__);
    TW_IDENTITY scannerID = {0};
    TW_UINT16 rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_GETFIRST, &scannerID);
    logJson(LL_INFO, "MSG_GETFIRST result: " + twainReturnCodeMap[rc], __FILE__, __LINE__);
    if (rc != TWRC_SUCCESS) {
        logJson(LL_ERROR, "Failed to get first scanner.", __FILE__, __LINE__);
        return false;
    }
    while (rc == TWRC_SUCCESS) {
        string currentName(scannerID.ProductName);
        logJson(LL_INFO, "Checking scanner: " + currentName, __FILE__, __LINE__);
        transform(currentName.begin(), currentName.end(), currentName.begin(), ::tolower);
        string searchName = scannerName;
        transform(searchName.begin(), searchName.end(), searchName.begin(), ::tolower);
        if (currentName.find(searchName) != string::npos) {
            sourceID = scannerID;
            return true;
        }
        rc = pDSMEntry(&appID, nullptr, DG_CONTROL, DAT_IDENTITY, MSG_GETNEXT, &scannerID);
        logJson(LL_INFO, "MSG_GETNEXT result: " + twainReturnCodeMap[rc], __FILE__, __LINE__);
    }
    return false;
}

// Helper function to send responses over the pipe.
void sendResponse(HANDLE hPipe, const std::string &response, DWORD &bytesWritten) {
    uint32_t dataLength = static_cast<uint32_t>(response.size());
    uint32_t networkDataLength = htonl(dataLength);
    WriteFile(hPipe, &networkDataLength, sizeof(networkDataLength), &bytesWritten, NULL);
    WriteFile(hPipe, response.c_str(), static_cast<DWORD>(response.size()), &bytesWritten, NULL);
}

// ---------- Process Client Commands via Named Pipe ----------
bool processClient(HANDLE hPipe) {
    char buffer[BUFFER_SIZE];
    DWORD bytesRead, bytesWritten;
    bool exitServer = false;
    while (g_bRunning) {
        if (!ReadFile(hPipe, buffer, BUFFER_SIZE - 1, &bytesRead, nullptr)) {
            if (GetLastError() == ERROR_BROKEN_PIPE) {
                logJson(LL_INFO, "Client disconnected", __FILE__, __LINE__);
            } else {
                logJson(LL_ERROR, "ReadFile failed", __FILE__, __LINE__);
            }
            break;
        }
        buffer[bytesRead] = '\0';
        std::string commandLine = trim(std::string(buffer));
        logJson(LL_INFO, "Received command: " + commandLine, __FILE__, __LINE__);
        std::istringstream iss(commandLine);
        std::string command;
        iss >> command;
        
        // SCAN Command: "SCAN:<scanner name>:dpi=<value>"
        if (command.find("SCAN:") == 0) {
            size_t dpiPos = commandLine.find(":dpi=");
            if (dpiPos == std::string::npos) {
                string errorLog = logJson(LL_ERROR, "SCAN command missing dpi parameter.", __FILE__, __LINE__);
                std::string response = "SCAN FAILED: " + errorLog + "\n";
                sendResponse(hPipe, response, bytesWritten);
                continue;
            }
            std::string scannerName = commandLine.substr(5, dpiPos - 5);
            scannerName = trim(scannerName);
            std::string dpiStr = commandLine.substr(dpiPos + 5);
            int dpiValue = 300;
            try {
                dpiValue = std::stoi(dpiStr);
            } catch (...) {
                dpiValue = 300;
            }
            logJson(LL_INFO, "SCAN command for scanner: " + scannerName + " with DPI=" + to_string(dpiValue), __FILE__, __LINE__);
            if (scannerName.empty()) {
                string errorLog = logJson(LL_ERROR, "Invalid parameters for SCAN. Usage: SCAN:<scanner_name>:dpi=<value>", __FILE__, __LINE__);
                std::string response = "SCAN FAILED: " + errorLog + "\n";
                sendResponse(hPipe, response, bytesWritten);
            } else {
                if (!selectScanner(scannerName)) {
                    string errorLog = logJson(LL_ERROR, "Scanner not found: " + scannerName, __FILE__, __LINE__);
                    std::string response = "SCAN FAILED: " + errorLog + "\n";
                    sendResponse(hPipe, response, bytesWritten);
                } else {
                    std::string encodedData;
                    std::string scanErrorLog;
                    bool scanResult = performScan(encodedData, dpiValue, scanErrorLog);
                    if (scanResult) {
                        std::string response = "SCAN SUCCESS: " + encodedData + "\n";
                        sendResponse(hPipe, response, bytesWritten);
                    } else {
                        std::string response = "SCAN FAILED: " + scanErrorLog + "\n";
                        sendResponse(hPipe, response, bytesWritten);
                    }
                }
            }
        }
        // LIST Command
        else if (command == "LIST") {
            vector<string> scanners = listScanners();
            if (scanners.empty()) {
                string errorLog = logJson(LL_ERROR, "LIST command failed: no scanners found.", __FILE__, __LINE__);
                std::string response = "LIST FAILED: " + errorLog + "\n";
                sendResponse(hPipe, response, bytesWritten);
            } else {
                ostringstream oss;
                for (const auto &name : scanners)
                    oss << name << "\n";
                std::string response = "LIST SUCCESS:" + oss.str();
                sendResponse(hPipe, response, bytesWritten);
            }
        }
        // CANCEL Command
        else if (command == "CANCEL") {
            std::string response = "CANCEL SUCCESS: Command processed\n";
            sendResponse(hPipe, response, bytesWritten);
            logJson(LL_INFO, "CANCEL command processed.", __FILE__, __LINE__);
        }
        // EXIT Command
        else if (command == "EXIT") {
            std::string response = "EXIT SUCCESS: Goodbye!\n";
            sendResponse(hPipe, response, bytesWritten);
            exitServer = true;
            break;
        }
        // Unknown Command
        else {
            string errorLog = logJson(LL_ERROR, "Unknown command received: " + command, __FILE__, __LINE__);
            std::string response = "COMMAND FAILED: Unknown command : " + errorLog + "\n";
            sendResponse(hPipe, response, bytesWritten);
        }
    }
    return exitServer;
}

int main() {
    return 0;
}



DWORD __stdcall StartServiceModule(const char* inDllPath, const char* inLogPath) {
    try {
        if (!inDllPath || !*inDllPath) {
            logJson(LL_ERROR, "DLL path is empty or null", __FILE__, __LINE__);
            return ERROR_INVALID_PARAMETER;
        }
        if (!inLogPath || !*inLogPath) {
            logJson(LL_ERROR, "Log path is empty or null", __FILE__, __LINE__);
            return ERROR_INVALID_PARAMETER;
        }
        if (g_bRunning) return ERROR_SERVICE_ALREADY_RUNNING;
    
        dllPath = std::string(inDllPath);
        logFilePath = std::string(inLogPath);
        
        g_hStopEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);
        if (!g_hStopEvent){
            logJson(LL_ERROR, "Failed to create stop event", __FILE__, __LINE__);
            return GetLastError();
        } 

        g_bRunning = true;
        ServiceLoop();
        return ERROR_SUCCESS;

    } catch (const std::exception &e) {
        logJson(LL_ERROR, std::string("Exception in StartServiceModule: ") + e.what(), __FILE__, __LINE__);
        return ERROR_SERVICE_REQUEST_TIMEOUT;
    } catch (...) {
        logJson(LL_ERROR, "Unknown exception in StartServiceModule", __FILE__, __LINE__);
        return ERROR_SERVICE_REQUEST_TIMEOUT;
    }
}

void __stdcall StopServiceModule() {
    if (!g_bRunning) return;
    
    g_bRunning = false;
    SetEvent(g_hStopEvent);

    if (g_hStopEvent) {
        CloseHandle(g_hStopEvent);
        g_hStopEvent = nullptr;
    }
}

// -----------------------------------------------------------------------------
// Service Loop
// -----------------------------------------------------------------------------

void ServiceLoop() {
    GdiplusStartupInput gdiplusStartupInput;
    ULONG_PTR gdiplusToken;
    if (GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL) != Ok) {
        logJson(LL_ERROR, "GDI+ initialization failed.", __FILE__, __LINE__);
        return;
    }
    // Create hidden window for TWAIN message pump
    g_hHiddenWnd = CreateHiddenWindow();
    if (!g_hHiddenWnd) {
        logJson(LL_ERROR, "Failed to create hidden window.", __FILE__, __LINE__);
        GdiplusShutdown(gdiplusToken);
        return;
    }
    // Initialize symbol handler for stack traces
    if (!SymInitialize(GetCurrentProcess(), NULL, TRUE)) {
        logJson(LL_WARN, "SymInitialize failed.", __FILE__, __LINE__);
    }
    // Initialize TWAIN
    if (!initializeTwain()) {
        logJson(LL_ERROR, "TWAIN initialization failed.", __FILE__, __LINE__);
        DestroyWindow(g_hHiddenWnd);
        GdiplusShutdown(gdiplusToken);
        return;
    }

    SECURITY_ATTRIBUTES sa;
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);
    
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    logJson(LL_INFO, "Connected to scanner service", __FILE__, __LINE__);
    logJson(LL_INFO, "Named Pipe Server starting on " PIPE_NAME, __FILE__, __LINE__);

    while (g_bRunning) {
        HANDLE g_hPipe = CreateNamedPipeA(
            PIPE_NAME,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            1,
            BUFFER_SIZE,
            BUFFER_SIZE,
            0,
            NULL);
        if (g_hPipe == INVALID_HANDLE_VALUE) {
            logJson(LL_ERROR, "CreateNamedPipe failed", __FILE__, __LINE__);
            break;
        }
        logJson(LL_INFO, "Waiting for client connection...", __FILE__, __LINE__);
        BOOL connected = ConnectNamedPipe(g_hPipe, NULL) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (connected) {
            logJson(LL_INFO, "Client connected.", __FILE__, __LINE__);
             processClient(g_hPipe);
        } else {
            logJson(LL_WARN, "Failed to connect to client.", __FILE__, __LINE__);
        }
        DisconnectNamedPipe(g_hPipe);
        CloseHandle(g_hPipe);
    }
    
    cleanupTwain(true);
    
    if (g_hHiddenWnd) {
        DestroyWindow(g_hHiddenWnd);
        g_hHiddenWnd = nullptr;
    }
    
    if (g_gdiplusToken) {
        GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
    }
    
    if (g_hPipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_hPipe);
        g_hPipe = INVALID_HANDLE_VALUE;
    }
    logJson(LL_INFO, "Service stopped cleanly", __FILE__, __LINE__);
    SymCleanup(GetCurrentProcess());
    return;
}