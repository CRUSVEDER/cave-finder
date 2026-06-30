#undef UNICODE
#undef _UNICODE

// clang-format off
#include <Windows.h>
// clang-format on
#include <CommCtrl.h>
#include <Commdlg.h>
#include <Uxtheme.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dwmapi.h>
#include <shellapi.h>
#include <string>
#include <thread>
#include <vector>

// Force modern visual styles for buttons and checkboxes
#pragma comment(                                                               \
    linker,                                                                    \
    "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#pragma comment(lib, "User32.lib")
#pragma comment(lib, "Gdi32.lib")
#pragma comment(lib, "Comctl32.lib")
#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Dwmapi.lib")
#pragma comment(lib, "Uxtheme.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// UI Element IDs
#define ID_BTN_BROWSE 101
#define ID_BTN_SCAN 102
#define ID_TXT_FILE 104
#define ID_TXT_SIZE 105
#define ID_LST_RESULT 106
#define ID_CHK_EXEC 107
#define ID_TXT_SEARCH 108
#define ID_STATUSBAR 109

// Menu IDs
#define IDM_FILE_OPEN 1001
#define IDM_EXIT 1002
#define IDM_FILE_EXPORT 1003
#define IDM_PREFS 2001
#define IDM_HELP 3001
#define ID_RAD_DARK 4001
#define ID_RAD_LIGHT 4002

// Global HWNDs & State
HWND hMainWindow, hTxtFile, hTxtSize, hLstResult, hChkExec, hTxtSearch,
    hStatusBar, hProgressBar;
HBRUSH hbrBg = NULL, hbrEdit = NULL;
bool isDarkMode = true;
bool isExecOnly = false;
std::atomic<bool> isScanning(false);

#define WM_SCAN_COMPLETE (WM_USER + 1)
#define WM_SCAN_PROGRESS (WM_USER + 2)

// --- High-Contrast Stripe Colors ---
// Dark Mode
COLORREF darkBg = RGB(30, 30, 30);      // Main background
COLORREF darkEdit = RGB(45, 45, 45);    // Input boxes and Headers
COLORREF darkText = RGB(190, 190, 190); // Light gray instead of white
COLORREF darkRowEven = RGB(35, 35, 35); // Darker stripe
COLORREF darkRowOdd = RGB(45, 45, 45);  // Lighter stripe
COLORREF darkSelBg = RGB(90, 90, 90);   // Selection highlight
COLORREF darkSelText = RGB(255, 255, 255);

// Light Mode
COLORREF lightBg = RGB(255, 255, 255);
COLORREF lightEdit = RGB(245, 245, 245);
COLORREF lightText = RGB(30, 30, 30);
COLORREF lightRowEven = RGB(255, 255, 255); // White stripe
COLORREF lightRowOdd = RGB(235, 235, 235);  // Light grey stripe
COLORREF lightSelBg = RGB(200, 200, 200);   // Grey selection
COLORREF lightSelText = RGB(30, 30, 30);

COLORREF lightMenuStatus = RGB(225, 225, 225);

// Data Structures
struct CaveData {
  std::string sectionName;
  std::string byteType;
  DWORD size;
  DWORD rawOffset;
  DWORD rva;
  DWORD distToOEP;
  std::string permissions;
  bool isExecutable;
  double entropy;
};

std::vector<CaveData> allCaves;
std::vector<CaveData> displayCaves;

int currentSortCol = -1;
bool sortAscending = true;
long long lastScanTime = 0;

char hexEditorPath[MAX_PATH] = "";

void GetIniPath(char *path) {
  GetModuleFileNameA(NULL, path, MAX_PATH);
  char *lastSlash = strrchr(path, '\\');
  if (lastSlash) {
    strcpy_s(lastSlash + 1, MAX_PATH - (lastSlash - path) - 1, "config.ini");
  }
}

void LoadSettings() {
  char iniPath[MAX_PATH];
  GetIniPath(iniPath);

  isDarkMode = GetPrivateProfileIntA("Settings", "DarkMode", 1, iniPath) != 0;
  isExecOnly = GetPrivateProfileIntA("Settings", "ExecOnly", 0, iniPath) != 0;
  GetPrivateProfileStringA("Settings", "HexEditor", "", hexEditorPath, MAX_PATH,
                           iniPath);
}

void SaveSettings() {
  char iniPath[MAX_PATH];
  GetIniPath(iniPath);

  WritePrivateProfileStringA("Settings", "DarkMode", isDarkMode ? "1" : "0",
                             iniPath);
  WritePrivateProfileStringA("Settings", "ExecOnly", isExecOnly ? "1" : "0",
                             iniPath);
  WritePrivateProfileStringA("Settings", "HexEditor", hexEditorPath, iniPath);

  if (hTxtSize) {
    char sizeBuf[32];
    GetWindowTextA(hTxtSize, sizeBuf, 32);
    WritePrivateProfileStringA("Settings", "MinSize", sizeBuf, iniPath);
  }
}

// --- UTILITY & MATH ---
double CalculateEntropy(BYTE *data, DWORD size) {
  if (size == 0)
    return 0.0;
  int counts[256] = {0};
  for (DWORD i = 0; i < size; i++)
    counts[data[i]]++;
  double entropy = 0.0;
  for (int i = 0; i < 256; i++) {
    if (counts[i] > 0) {
      double p = (double)counts[i] / size;
      entropy -= p * log2(p);
    }
  }
  return entropy;
}

void CopyToClipboard(HWND hwnd, const std::string &text) {
  if (OpenClipboard(hwnd)) {
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, text.length() + 1);
    if (hMem) {
      memcpy(GlobalLock(hMem), text.c_str(), text.length() + 1);
      GlobalUnlock(hMem);
      SetClipboardData(CF_TEXT, hMem);
    }
    CloseClipboard();
  }
}

void ExportToCSV(HWND hwnd) {
  OPENFILENAMEA ofn;
  char szFileName[MAX_PATH] = "caves.csv";
  ZeroMemory(&ofn, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter = "CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = szFileName;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags =
      OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
  ofn.lpstrDefExt = "csv";

  if (GetSaveFileNameA(&ofn)) {
    FILE *fp = NULL;
    fopen_s(&fp, szFileName, "w");
    if (fp) {
      fprintf(fp, "Section,Byte,Size,Raw Offset,RVA,Distance to "
                  "OEP,Permissions,Entropy\n");
      for (const auto &cave : displayCaves) {
        fprintf(fp, "\"%s\",\"%s\",%lu,0x%lX,0x%lX,0x%lX,\"%s\",%.3f\n",
                cave.sectionName.c_str(), cave.byteType.c_str(), cave.size,
                cave.rawOffset, cave.rva, cave.distToOEP,
                cave.permissions.c_str(), cave.entropy);
      }
      fclose(fp);
      MessageBoxA(hwnd, "Export successful!", "Success",
                  MB_OK | MB_ICONINFORMATION);
    } else {
      MessageBoxA(hwnd, "Failed to write file.", "Error", MB_OK | MB_ICONERROR);
    }
  }
}

// --- CORE MINER LOGIC ---
std::string GetSectionProtection(const DWORD dCharacteristics, bool &isExec) {
  std::string protection = "";
  isExec = false;
  bool bRead = false;
  if (dCharacteristics & IMAGE_SCN_MEM_EXECUTE) {
    isExec = true;
    protection += "EXECUTE";
  }
  if (dCharacteristics & IMAGE_SCN_MEM_READ) {
    if (isExec)
      protection += " | ";
    bRead = true;
    protection += "READ";
  }
  if (dCharacteristics & IMAGE_SCN_MEM_WRITE) {
    if (isExec || bRead)
      protection += " | ";
    protection += "WRITE";
  }
  return protection.empty() ? "NONE" : protection;
}

void ScanMemoryBlock(BYTE *data, DWORD size, DWORD rawBase, DWORD rvaBase,
                     const char *secName, std::string perms, bool isExec,
                     double entropy, DWORD_PTR minSize, DWORD oep) {
  for (DWORD i = 0; i < size; i++) {
    BYTE b = data[i];
    if (b == 0x00 || b == 0x90 || b == 0xCC) {
      DWORD offset = 0;
      while (i + offset < size && data[i + offset] == b)
        offset++;

      if (offset >= minSize) {
        CaveData cave;
        cave.sectionName = secName;
        char typeBuf[8];
        sprintf_s(typeBuf, "0x%02X", b);
        cave.byteType = typeBuf;
        cave.size = offset;
        cave.rawOffset = rawBase + i;
        cave.rva = (rvaBase != 0) ? rvaBase + i : 0;

        if (cave.rva != 0 && oep != 0) {
          cave.distToOEP =
              (cave.rva > oep) ? (cave.rva - oep) : (oep - cave.rva);
        } else {
          cave.distToOEP = 0xFFFFFFFF;
        }

        cave.permissions = perms;
        cave.isExecutable = isExec;
        cave.entropy = entropy;
        allCaves.push_back(cave);
      }
      i += offset;
    }
  }
}

void UpdateStatusBar(const char *stateMsg) {
  char status[256];
  if (allCaves.empty() && lastScanTime == 0) {
    sprintf_s(status, " %s", stateMsg);
  } else {
    sprintf_s(status,
              " %s | Caves found: %zu | Shown: %zu | Time: 00:00:%02lld.%03lld",
              stateMsg, allCaves.size(), displayCaves.size(),
              (lastScanTime / 1000) % 60, lastScanTime % 1000);
  }
  // Using WM_SETTEXT because our custom status bar is now a STATIC control
  SendMessageA(hStatusBar, WM_SETTEXT, 0, (LPARAM)status);
}

void RefreshListView() {
  SendMessage(hLstResult, LVM_DELETEALLITEMS, 0, 0);
  char buf[64];

  for (size_t i = 0; i < displayCaves.size(); i++) {
    LVITEMA lvi = {0};
    lvi.mask = LVIF_TEXT;
    lvi.iItem = (int)i;
    lvi.pszText = (LPSTR)displayCaves[i].sectionName.c_str();
    ListView_InsertItem(hLstResult, &lvi);

    ListView_SetItemText(hLstResult, (int)i, 1,
                         (LPSTR)displayCaves[i].byteType.c_str());

    sprintf_s(buf, "%lu", displayCaves[i].size);
    ListView_SetItemText(hLstResult, (int)i, 2, buf);

    sprintf_s(buf, "0x%X", displayCaves[i].rawOffset);
    ListView_SetItemText(hLstResult, (int)i, 3, buf);

    if (displayCaves[i].rva != 0)
      sprintf_s(buf, "0x%X", displayCaves[i].rva);
    else
      sprintf_s(buf, "N/A");
    ListView_SetItemText(hLstResult, (int)i, 4, buf);

    if (displayCaves[i].distToOEP != 0xFFFFFFFF)
      sprintf_s(buf, "0x%X", displayCaves[i].distToOEP);
    else
      sprintf_s(buf, "N/A");
    ListView_SetItemText(hLstResult, (int)i, 5, buf);

    ListView_SetItemText(hLstResult, (int)i, 6,
                         (LPSTR)displayCaves[i].permissions.c_str());

    sprintf_s(buf, "%.3f", displayCaves[i].entropy);
    ListView_SetItemText(hLstResult, (int)i, 7, buf);
  }
  UpdateStatusBar("Ready.");
}

void ApplyFilters() {
  displayCaves.clear();
  bool execOnly = isExecOnly;
  char searchBuf[64] = {0};
  GetWindowTextA(hTxtSearch, searchBuf, 64);
  std::string searchQuery(searchBuf);
  std::transform(searchQuery.begin(), searchQuery.end(), searchQuery.begin(),
                 ::tolower);

  for (const auto &cave : allCaves) {
    if (execOnly && !cave.isExecutable)
      continue;
    if (!searchQuery.empty()) {
      std::string secLower = cave.sectionName;
      std::transform(secLower.begin(), secLower.end(), secLower.begin(),
                     ::tolower);

      std::string permLower = cave.permissions;
      std::transform(permLower.begin(), permLower.end(), permLower.begin(),
                     ::tolower);

      std::string byteLower = cave.byteType;
      std::transform(byteLower.begin(), byteLower.end(), byteLower.begin(),
                     ::tolower);

      char numBuf[64];
      sprintf_s(numBuf, "%lu", cave.size);
      std::string sizeStr = numBuf;

      sprintf_s(numBuf, "0x%x", cave.rawOffset);
      std::string rawStr = numBuf;

      sprintf_s(numBuf, "0x%x", cave.rva);
      std::string rvaStr = numBuf;

      if (secLower.find(searchQuery) == std::string::npos &&
          permLower.find(searchQuery) == std::string::npos &&
          byteLower.find(searchQuery) == std::string::npos &&
          sizeStr.find(searchQuery) == std::string::npos &&
          rawStr.find(searchQuery) == std::string::npos &&
          rvaStr.find(searchQuery) == std::string::npos) {
        continue;
      }
    }
    displayCaves.push_back(cave);
  }
  RefreshListView();
}

void ProcessPEFile(const char *lpFilePath, DWORD_PTR dwCaveSize) {
  if (isScanning)
    return;
  isScanning = true;
  EnableWindow(GetDlgItem(hMainWindow, ID_BTN_SCAN), FALSE);
  SendMessage(hProgressBar, PBM_SETPOS, 0, 0);
  UpdateStatusBar("Scanning...");

  std::string filePath(lpFilePath);

  std::thread([filePath, dwCaveSize]() {
    allCaves.clear();
    auto start_time = std::chrono::high_resolution_clock::now();

    const HANDLE hFile =
        CreateFileA(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                    OPEN_EXISTING, 0, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
      MessageBoxA(NULL, "Could not open file.", "Error", MB_ICONERROR);
      isScanning = false;
      PostMessage(hMainWindow, WM_SCAN_COMPLETE, 0, 0);
      return;
    }

    const DWORD dFileSize = GetFileSize(hFile, nullptr);
    const HANDLE hFileContent =
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dFileSize);
    if (hFileContent) {
      DWORD bytesRead;
      ReadFile(hFile, hFileContent, dFileSize, &bytesRead, nullptr);
    }
    CloseHandle(hFile);

    if (!hFileContent) {
      isScanning = false;
      PostMessage(hMainWindow, WM_SCAN_COMPLETE, 0, 0);
      return;
    }

    const auto lpImageDOSHeader = (PIMAGE_DOS_HEADER)hFileContent;
    if (lpImageDOSHeader->e_magic != IMAGE_DOS_SIGNATURE) {
      HeapFree(GetProcessHeap(), 0, hFileContent);
      MessageBoxA(NULL, "Not a valid PE file.", "Error", MB_ICONERROR);
      isScanning = false;
      PostMessage(hMainWindow, WM_SCAN_COMPLETE, 0, 0);
      return;
    }

    const auto lpImageNTHeader32 =
        (PIMAGE_NT_HEADERS32)((DWORD_PTR)lpImageDOSHeader +
                              lpImageDOSHeader->e_lfanew);
    bool is64 = (lpImageNTHeader32->OptionalHeader.Magic ==
                 IMAGE_NT_OPTIONAL_HDR64_MAGIC);
    PIMAGE_SECTION_HEADER lpImageSectionHeader = nullptr;
    int numSections = 0;
    DWORD oep = 0;

    if (is64) {
      const auto lpImageNTHeader64 = (PIMAGE_NT_HEADERS64)lpImageNTHeader32;
      lpImageSectionHeader = IMAGE_FIRST_SECTION(lpImageNTHeader64);
      numSections = lpImageNTHeader64->FileHeader.NumberOfSections;
      oep = lpImageNTHeader64->OptionalHeader.AddressOfEntryPoint;
    } else {
      lpImageSectionHeader = IMAGE_FIRST_SECTION(lpImageNTHeader32);
      numSections = lpImageNTHeader32->FileHeader.NumberOfSections;
      oep = lpImageNTHeader32->OptionalHeader.AddressOfEntryPoint;
    }

    DWORD maxSectionEnd = 0;

    for (int i = 0; i < numSections; i++) {
      BYTE *sectionData = (BYTE *)((DWORD_PTR)hFileContent +
                                   lpImageSectionHeader->PointerToRawData);
      double entropy =
          CalculateEntropy(sectionData, lpImageSectionHeader->SizeOfRawData);
      bool isExec = false;
      std::string perms =
          GetSectionProtection(lpImageSectionHeader->Characteristics, isExec);

      char secName[9] = {0};
      memcpy(secName, lpImageSectionHeader->Name, 8);

      ScanMemoryBlock(sectionData, lpImageSectionHeader->SizeOfRawData,
                      lpImageSectionHeader->PointerToRawData,
                      lpImageSectionHeader->VirtualAddress, secName, perms,
                      isExec, entropy, dwCaveSize, oep);

      DWORD sectionEnd = lpImageSectionHeader->PointerToRawData +
                         lpImageSectionHeader->SizeOfRawData;
      if (sectionEnd > maxSectionEnd)
        maxSectionEnd = sectionEnd;

      lpImageSectionHeader++;

      int progress = (int)(((float)(i + 1) / (float)numSections) * 100.0f);
      PostMessage(hMainWindow, WM_SCAN_PROGRESS, progress, 0);
    }

    if (maxSectionEnd < dFileSize) {
      DWORD overlaySize = dFileSize - maxSectionEnd;
      BYTE *overlayData = (BYTE *)((DWORD_PTR)hFileContent + maxSectionEnd);
      double entropy = CalculateEntropy(overlayData, overlaySize);

      ScanMemoryBlock(overlayData, overlaySize, maxSectionEnd, 0, "[OVERLAY]",
                      "DISK ONLY (N/A)", false, entropy, dwCaveSize, oep);
    }

    HeapFree(GetProcessHeap(), 0, hFileContent);
    auto end_time = std::chrono::high_resolution_clock::now();
    lastScanTime = std::chrono::duration_cast<std::chrono::milliseconds>(
                       end_time - start_time)
                       .count();

    isScanning = false;
    PostMessage(hMainWindow, WM_SCAN_COMPLETE, 0, 0);
  }).detach();
}

void SortData(int col) {
  if (currentSortCol == col)
    sortAscending = !sortAscending;
  else {
    currentSortCol = col;
    sortAscending = true;
  }

  std::sort(displayCaves.begin(), displayCaves.end(),
            [col](const CaveData &a, const CaveData &b) {
              bool res = false;
              switch (col) {
              case 0:
                res = a.sectionName < b.sectionName;
                break;
              case 1:
                res = a.byteType < b.byteType;
                break;
              case 2:
                res = a.size < b.size;
                break;
              case 3:
                res = a.rawOffset < b.rawOffset;
                break;
              case 4:
                res = a.rva < b.rva;
                break;
              case 5:
                res = a.distToOEP < b.distToOEP;
                break;
              case 6:
                res = a.permissions < b.permissions;
                break;
              case 7:
                res = a.entropy < b.entropy;
                break;
              }
              return sortAscending ? res : !res;
            });
  RefreshListView();
}

void SetupListView(HWND hwndList) {
  LVCOLUMNA lvc = {0};
  lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
  lvc.fmt = LVCFMT_LEFT;

  const char *cols[] = {"Section",     "Byte",   "Size (bytes)",
                        "Raw Offset",  "RVA",    "Distance to OEP",
                        "Permissions", "Entropy"};
  int widths[] = {70, 60, 85, 90, 90, 100, 180, 70};

  for (int i = 0; i < 8; i++) {
    lvc.iSubItem = i;
    lvc.pszText = (LPSTR)cols[i];
    lvc.cx = widths[i];
    ListView_InsertColumn(hwndList, i, &lvc);
  }

  ListView_SetExtendedListViewStyle(hwndList,
                                    LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
}

void UpdateTheme() {
  if (hbrBg)
    DeleteObject(hbrBg);
  if (hbrEdit)
    DeleteObject(hbrEdit);

  hbrBg = CreateSolidBrush(isDarkMode ? darkBg : lightBg);
  hbrEdit = CreateSolidBrush(isDarkMode ? darkEdit : lightEdit);

  SetClassLongPtr(hMainWindow, GCLP_HBRBACKGROUND, (LONG_PTR)hbrBg);

  // Title Bar
  BOOL dark = isDarkMode ? TRUE : FALSE;
  DwmSetWindowAttribute(hMainWindow, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                        sizeof(dark));

  // List View body colors
  ListView_SetBkColor(hLstResult, isDarkMode ? darkBg : lightBg);
  ListView_SetTextBkColor(hLstResult, isDarkMode ? darkBg : lightBg);
  ListView_SetTextColor(hLstResult, isDarkMode ? darkText : lightText);

  RedrawWindow(hMainWindow, NULL, NULL,
               RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
  DrawMenuBar(hMainWindow);
}

void OpenFileBrowser(HWND hwnd) {
  char filename[MAX_PATH] = "";
  OPENFILENAMEA ofn = {sizeof(ofn)};
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter =
      "Executables (*.exe;*.dll)\0*.exe;*.dll\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = filename;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
  if (GetOpenFileNameA(&ofn)) {
    SetWindowTextA(hTxtFile, filename);
  }
}

// --- WINDOW PROCEDURE ---
LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                            LPARAM lParam) {
  static HFONT hFont = NULL;

  switch (uMsg) {
  case WM_MEASUREITEM: {
    LPMEASUREITEMSTRUCT pmis = (LPMEASUREITEMSTRUCT)lParam;
    if (pmis->CtlType == ODT_MENU) {
      if (pmis->itemID == 0 && pmis->itemData == 0) {
        pmis->itemWidth = 100;
        pmis->itemHeight = 5;
      } else {
        const char *text = (const char *)pmis->itemData;
        if (text) {
          HDC hdc = GetDC(hwnd);
          SIZE size;
          GetTextExtentPoint32A(hdc, text, strlen(text), &size);
          ReleaseDC(hwnd, hdc);
          bool isTopLevel =
              (strcmp(text, "File") == 0 || strcmp(text, "Options") == 0 ||
               strcmp(text, "Help") == 0);
          pmis->itemWidth = size.cx + (isTopLevel ? 16 : 60);
          pmis->itemHeight = 24;
        }
      }
      return TRUE;
    }
    break;
  }
  case WM_DRAWITEM: {
    LPDRAWITEMSTRUCT pdis = (LPDRAWITEMSTRUCT)lParam;
    if (pdis->CtlType == ODT_MENU) {
      HDC hdc = pdis->hDC;
      RECT rc = pdis->rcItem;
      bool isSeparator = (pdis->itemID == 0 && pdis->itemData == 0);
      bool isSelected = !isSeparator && (pdis->itemState & ODS_SELECTED);
      bool isChecked = (pdis->itemState & ODS_CHECKED);

      COLORREF bg = isDarkMode ? (isSelected ? RGB(70, 70, 70) : darkBg)
                               : (isSelected ? RGB(200, 200, 200) : lightBg);
      COLORREF textCol = isDarkMode ? darkText : lightText;

      HBRUSH hBg = CreateSolidBrush(bg);
      FillRect(hdc, &rc, hBg);
      DeleteObject(hBg);

      if (pdis->itemID == 0 && pdis->itemData == 0) {
        HPEN hPen = CreatePen(
            PS_SOLID, 1, isDarkMode ? RGB(80, 80, 80) : RGB(200, 200, 200));
        HPEN hOld = (HPEN)SelectObject(hdc, hPen);
        MoveToEx(hdc, rc.left + 10, rc.top + 2, NULL);
        LineTo(hdc, rc.right - 10, rc.top + 2);
        SelectObject(hdc, hOld);
        DeleteObject(hPen);
      } else {
        const char *text = (const char *)pdis->itemData;
        if (text) {
          SetBkMode(hdc, TRANSPARENT);
          SetTextColor(hdc, textCol);

          RECT textRc = rc;
          bool isTopLevel =
              (strcmp(text, "File") == 0 || strcmp(text, "Options") == 0 ||
               strcmp(text, "Help") == 0);
          textRc.left += (isTopLevel ? 8 : 30);
          DrawTextA(hdc, text, -1, &textRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);

          if (isChecked) {
            RECT chkRc = {rc.left + 12, rc.top + (rc.bottom - rc.top - 6) / 2,
                          rc.left + 18, rc.top + (rc.bottom - rc.top + 6) / 2};
            HBRUSH hChk = CreateSolidBrush(textCol);
            FillRect(hdc, &chkRc, hChk);
            DeleteObject(hChk);
          }
        }
      }
      return TRUE;
    }
    if (pdis->CtlID == ID_BTN_BROWSE || pdis->CtlID == ID_BTN_SCAN) {
      HDC hdc = pdis->hDC;
      RECT rc = pdis->rcItem;
      bool isPressed = (pdis->itemState & ODS_SELECTED);

      COLORREF btnBg =
          isDarkMode ? (isPressed ? RGB(70, 70, 70) : RGB(50, 50, 50))
                     : (isPressed ? RGB(200, 200, 200) : RGB(225, 225, 225));
      COLORREF btnText = isDarkMode ? RGB(255, 255, 255) : RGB(0, 0, 0);

      HBRUSH hBrush = CreateSolidBrush(btnBg);
      FillRect(hdc, &rc, hBrush);
      DeleteObject(hBrush);

      HPEN hPen = CreatePen(
          PS_SOLID, 1, isDarkMode ? RGB(100, 100, 100) : RGB(180, 180, 180));
      HPEN hOldPen = (HPEN)SelectObject(hdc, hPen);
      MoveToEx(hdc, rc.left, rc.top, NULL);
      LineTo(hdc, rc.right - 1, rc.top);
      LineTo(hdc, rc.right - 1, rc.bottom - 1);
      LineTo(hdc, rc.left, rc.bottom - 1);
      LineTo(hdc, rc.left, rc.top);
      SelectObject(hdc, hOldPen);
      DeleteObject(hPen);

      char text[64];
      GetWindowTextA(pdis->hwndItem, text, 64);
      SetBkMode(hdc, TRANSPARENT);
      SetTextColor(hdc, btnText);
      DrawTextA(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      return TRUE;
    } else if (pdis->CtlID == ID_CHK_EXEC) {
      HDC hdc = pdis->hDC;
      RECT rc = pdis->rcItem;

      FillRect(hdc, &rc, isDarkMode ? hbrBg : hbrBg);

      int boxSize = 14;
      int boxY = rc.top + (rc.bottom - rc.top - boxSize) / 2;
      RECT boxRc = {rc.left, boxY, rc.left + boxSize, boxY + boxSize};

      COLORREF boxBg = isDarkMode ? RGB(45, 45, 45) : RGB(255, 255, 255);
      if (isExecOnly)
        boxBg = RGB(0, 120, 215);

      HBRUSH hBoxBg = CreateSolidBrush(boxBg);
      HPEN hPen = CreatePen(
          PS_SOLID, 1, isDarkMode ? RGB(100, 100, 100) : RGB(150, 150, 150));
      HPEN hOldPen = (HPEN)SelectObject(hdc, hPen);
      HBRUSH hOldBrush = (HBRUSH)SelectObject(hdc, hBoxBg);

      Rectangle(hdc, boxRc.left, boxRc.top, boxRc.right, boxRc.bottom);

      if (isExecOnly) {
        HPEN hCheckPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        SelectObject(hdc, hCheckPen);
        MoveToEx(hdc, boxRc.left + 3, boxRc.top + 7, NULL);
        LineTo(hdc, boxRc.left + 6, boxRc.bottom - 3);
        LineTo(hdc, boxRc.right - 2, boxRc.top + 3);
        SelectObject(hdc, hPen);
        DeleteObject(hCheckPen);
      }

      SelectObject(hdc, hOldBrush);
      SelectObject(hdc, hOldPen);
      DeleteObject(hBoxBg);
      DeleteObject(hPen);

      char text[64];
      GetWindowTextA(pdis->hwndItem, text, 64);
      SetBkMode(hdc, TRANSPARENT);
      SetTextColor(hdc, isDarkMode ? darkText : lightText);

      RECT textRc = rc;
      textRc.left += 22;
      DrawTextA(hdc, text, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

      return TRUE;
    }
    break;
  }
  case WM_CREATE: {
    hMainWindow = hwnd;
    LoadSettings();
    DragAcceptFiles(hwnd, TRUE);

    hFont =
        CreateFontA(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");

    INITCOMMONCONTROLSEX icex = {sizeof(INITCOMMONCONTROLSEX),
                                 ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icex);

    // --- MENU BAR CREATION ---
    HMENU hMenuBar = CreateMenu();

    HMENU hFile = CreatePopupMenu();
    AppendMenuA(hFile, MF_OWNERDRAW, IDM_FILE_OPEN, "Open...");
    AppendMenuA(hFile, MF_OWNERDRAW, IDM_FILE_EXPORT, "Export to CSV...");
    AppendMenuA(hFile, MF_OWNERDRAW, 0, NULL);
    AppendMenuA(hFile, MF_OWNERDRAW, IDM_EXIT, "Exit");

    HMENU hTheme = CreatePopupMenu();
    AppendMenuA(hTheme, MF_OWNERDRAW | (isDarkMode ? MF_CHECKED : MF_UNCHECKED),
                ID_RAD_DARK, "Dark");
    AppendMenuA(hTheme,
                MF_OWNERDRAW | (!isDarkMode ? MF_CHECKED : MF_UNCHECKED),
                ID_RAD_LIGHT, "Light");

    HMENU hOptions = CreatePopupMenu();
    AppendMenuA(hOptions, MF_OWNERDRAW, IDM_PREFS, "Preferences");
    AppendMenuA(hOptions, MF_OWNERDRAW, 0, NULL);
    AppendMenuA(hOptions, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)hTheme, "Theme");

    AppendMenuA(hMenuBar, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)hFile, "File");
    AppendMenuA(hMenuBar, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)hOptions,
                "Options");
    AppendMenuA(hMenuBar, MF_OWNERDRAW, IDM_HELP, "Help");

    SetMenu(hwnd, hMenuBar);

    // --- CONTROLS CREATION ---
    CreateWindowA("STATIC", "File:", WS_VISIBLE | WS_CHILD, 10, 15, 40, 20,
                  hwnd, NULL, NULL, NULL);
    hTxtFile =
        CreateWindowExA(0, "EDIT", "", WS_VISIBLE | WS_CHILD | ES_AUTOHSCROLL,
                        52, 14, 196, 20, hwnd, (HMENU)ID_TXT_FILE, NULL, NULL);
    CreateWindowA("BUTTON", "Browse", WS_VISIBLE | WS_CHILD | BS_OWNERDRAW, 255,
                  12, 60, 24, hwnd, (HMENU)ID_BTN_BROWSE, NULL, NULL);

    char iniPath[MAX_PATH];
    GetIniPath(iniPath);
    char sizeBuf[32];
    GetPrivateProfileStringA("Settings", "MinSize", "32", sizeBuf, 32, iniPath);

    CreateWindowA("STATIC", "Min size (bytes):", WS_VISIBLE | WS_CHILD, 325, 15,
                  110, 20, hwnd, NULL, NULL, NULL);
    hTxtSize =
        CreateWindowExA(0, "EDIT", sizeBuf, WS_VISIBLE | WS_CHILD | ES_NUMBER,
                        437, 14, 46, 20, hwnd, (HMENU)ID_TXT_SIZE, NULL, NULL);

    CreateWindowA("BUTTON", "Scan", WS_VISIBLE | WS_CHILD | BS_OWNERDRAW, 490,
                  12, 60, 24, hwnd, (HMENU)ID_BTN_SCAN, NULL, NULL);

    hChkExec = CreateWindowA("BUTTON", "Executable only",
                             WS_VISIBLE | WS_CHILD | BS_OWNERDRAW, 560, 12, 145,
                             24, hwnd, (HMENU)ID_CHK_EXEC, NULL, NULL);

    CreateWindowA("STATIC", "Search:", WS_VISIBLE | WS_CHILD, 710, 15, 55, 20,
                  hwnd, (HMENU)10010, NULL, NULL);
    hTxtSearch = CreateWindowExA(
        0, "EDIT", "", WS_VISIBLE | WS_CHILD | ES_AUTOHSCROLL, 767, 14, 96, 20,
        hwnd, (HMENU)ID_TXT_SEARCH, NULL, NULL);

    hLstResult = CreateWindowExA(
        0, WC_LISTVIEW, "",
        WS_VISIBLE | WS_CHILD | LVS_REPORT | LVS_SHOWSELALWAYS, 10, 45, 835,
        380, hwnd, (HMENU)ID_LST_RESULT, NULL, NULL);
    SetupListView(hLstResult);

    // Use STATIC instead of native Status Bar to enforce perfect theme coloring
    hStatusBar =
        CreateWindowA("STATIC", " Ready.", WS_VISIBLE | WS_CHILD | SS_LEFT, 0,
                      0, 0, 0, hwnd, (HMENU)ID_STATUSBAR, NULL, NULL);

    hProgressBar = CreateWindowExA(
        0, PROGRESS_CLASS, NULL, WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 2, 150,
        16, hStatusBar, NULL, ((LPCREATESTRUCT)lParam)->hInstance, NULL);
    SendMessage(hProgressBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessage(hProgressBar, PBM_SETPOS, 0, 0);

    EnumChildWindows(
        hwnd,
        [](HWND child, LPARAM font) -> BOOL {
          SendMessage(child, WM_SETFONT, font, TRUE);
          return TRUE;
        },
        (LPARAM)hFont);

    UpdateTheme();
    break;
  }

  case WM_SCAN_COMPLETE:
    EnableWindow(GetDlgItem(hwnd, ID_BTN_SCAN), TRUE);
    SendMessage(hProgressBar, PBM_SETPOS, 100, 0);
    ApplyFilters();
    break;

  case WM_SCAN_PROGRESS:
    SendMessage(hProgressBar, PBM_SETPOS, wParam, 0);
    break;

  // Handles the transparency for Labels, Checkboxes, and our custom Status Bar
  case WM_CTLCOLORSTATIC: {
    SetTextColor((HDC)wParam, isDarkMode ? darkText : lightText);
    SetBkColor((HDC)wParam, isDarkMode ? darkBg : lightBg);
    SetBkMode((HDC)wParam, OPAQUE);
    return (LRESULT)hbrBg;
  }

  // Handles text boxes
  case WM_CTLCOLOREDIT: {
    SetTextColor((HDC)wParam, isDarkMode ? darkText : lightText);
    SetBkColor((HDC)wParam, isDarkMode ? darkEdit : lightEdit);
    return (LRESULT)hbrEdit;
  }

  // Button text colors to match flat look
  case WM_CTLCOLORBTN: {
    SetTextColor((HDC)wParam, isDarkMode ? darkText : lightText);
    SetBkColor((HDC)wParam, isDarkMode ? darkBg : lightBg);
    return (LRESULT)hbrBg;
  }

  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    HPEN hPen = CreatePen(PS_SOLID, 1,
                          isDarkMode ? RGB(100, 100, 100) : RGB(180, 180, 180));
    HBRUSH hNull = (HBRUSH)GetStockObject(NULL_BRUSH);
    HPEN hOldPen = (HPEN)SelectObject(hdc, hPen);
    HBRUSH hOldBrush = (HBRUSH)SelectObject(hdc, hNull);

    auto drawBorder = [&](HWND child) {
      if (!child)
        return;
      RECT rc;
      GetWindowRect(child, &rc);
      MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&rc, 2);
      InflateRect(&rc, 1, 1);
      Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
    };

    drawBorder(hTxtFile);
    drawBorder(hTxtSize);
    drawBorder(hTxtSearch);
    drawBorder(hLstResult);

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
    EndPaint(hwnd, &ps);
    return 0;
  }

  // Forces a clean repaint of the entire form
  case WM_ERASEBKGND: {
    HDC hdc = (HDC)wParam;
    RECT rc;
    GetClientRect(hwnd, &rc);
    FillRect(hdc, &rc, hbrBg);
    return 1;
  }

  case WM_NOTIFY: {
    LPNMHDR lpnmh = (LPNMHDR)lParam;

    if (lpnmh->idFrom == ID_LST_RESULT && lpnmh->code == NM_CUSTOMDRAW) {
      LPNMLVCUSTOMDRAW lplvcd = (LPNMLVCUSTOMDRAW)lParam;

      // --- Custom Draw for the Header Row (Fixes invisible text) ---
      HWND hHeader = (HWND)SendMessage(hLstResult, LVM_GETHEADER, 0, 0);
      if (lplvcd->nmcd.hdr.hwndFrom == hHeader) {
        if (lplvcd->nmcd.dwDrawStage == CDDS_PREPAINT)
          return CDRF_NOTIFYITEMDRAW;
        if (lplvcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
          HDC hdc = lplvcd->nmcd.hdc;
          FillRect(hdc, &lplvcd->nmcd.rc,
                   isDarkMode ? hbrEdit : CreateSolidBrush(lightRowOdd));
          SetTextColor(hdc, isDarkMode ? darkText : lightText);
          SetBkMode(hdc, TRANSPARENT);

          char buf[64];
          HDITEMA hdi = {HDI_TEXT};
          hdi.pszText = buf;
          hdi.cchTextMax = 64;
          SendMessageA(hHeader, HDM_GETITEMA, lplvcd->nmcd.dwItemSpec,
                       (LPARAM)&hdi);

          RECT textRc = lplvcd->nmcd.rc;
          textRc.left += 5; // padding
          DrawTextA(hdc, buf, -1, &textRc,
                    DT_VCENTER | DT_SINGLELINE | DT_LEFT);

          // Draw separator lines between columns
          HPEN hPen = CreatePen(
              PS_SOLID, 1, isDarkMode ? RGB(70, 70, 70) : RGB(200, 200, 200));
          HPEN hOldPen = (HPEN)SelectObject(hdc, hPen);
          MoveToEx(hdc, lplvcd->nmcd.rc.right - 1, lplvcd->nmcd.rc.top, NULL);
          LineTo(hdc, lplvcd->nmcd.rc.right - 1, lplvcd->nmcd.rc.bottom);
          SelectObject(hdc, hOldPen);
          DeleteObject(hPen);

          return CDRF_SKIPDEFAULT; // Skip the default Windows drawing
        }
      }

      // --- Custom Draw for the Body Rows (Stripes) ---
      switch (lplvcd->nmcd.dwDrawStage) {
      case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
      case CDDS_ITEMPREPAINT:
        return CDRF_NOTIFYSUBITEMDRAW;
      case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
        bool even = (lplvcd->nmcd.dwItemSpec % 2 == 0);

        if (lplvcd->nmcd.uItemState & CDIS_SELECTED) {
          lplvcd->clrText = isDarkMode ? darkSelText : lightSelText;
          lplvcd->clrTextBk = isDarkMode ? darkSelBg : lightSelBg;
          return CDRF_NEWFONT;
        }

        if (isDarkMode) {
          lplvcd->clrText = darkText;
          lplvcd->clrTextBk = even ? darkRowEven : darkRowOdd;
        } else {
          lplvcd->clrText = lightText;
          lplvcd->clrTextBk = even ? lightRowEven : lightRowOdd;
        }
        return CDRF_NEWFONT;
      }
      }
    }

    if (lpnmh->idFrom == ID_LST_RESULT) {
      if (lpnmh->code == LVN_COLUMNCLICK)
        SortData(((LPNMLISTVIEW)lParam)->iSubItem);
      if (lpnmh->code == NM_DBLCLK) {
        LPNMITEMACTIVATE pnmia = (LPNMITEMACTIVATE)lParam;
        if (pnmia->iItem >= 0 && pnmia->iItem < displayCaves.size()) {
          char buf[32];
          if (displayCaves[pnmia->iItem].rva != 0) {
            sprintf_s(buf, "0x%X", displayCaves[pnmia->iItem].rva);
          } else {
            sprintf_s(buf, "0x%X", displayCaves[pnmia->iItem].rawOffset);
          }
          CopyToClipboard(hwnd, buf);
        }
      }
      if (lpnmh->code == NM_RCLICK) {
        LPNMITEMACTIVATE pnmia = (LPNMITEMACTIVATE)lParam;
        if (pnmia->iItem >= 0 && pnmia->iItem < displayCaves.size()) {
          HMENU hMenu = CreatePopupMenu();
          AppendMenuA(hMenu, MF_STRING, 5001, "Copy RVA");
          AppendMenuA(hMenu, MF_STRING, 5002, "Copy Raw Offset");
          AppendMenuA(hMenu, MF_STRING, 5003, "Copy Size");
          AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
          AppendMenuA(hMenu, MF_STRING, 5004, "Open in Hex Editor");

          POINT pt;
          GetCursorPos(&pt);
          int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x,
                                   pt.y, 0, hwnd, NULL);
          DestroyMenu(hMenu);

          char buf[128];
          if (cmd == 5001) {
            if (displayCaves[pnmia->iItem].rva != 0)
              sprintf_s(buf, "0x%X", displayCaves[pnmia->iItem].rva);
            else
              sprintf_s(buf, "N/A");
            CopyToClipboard(hwnd, buf);
          } else if (cmd == 5002) {
            sprintf_s(buf, "0x%X", displayCaves[pnmia->iItem].rawOffset);
            CopyToClipboard(hwnd, buf);
          } else if (cmd == 5003) {
            sprintf_s(buf, "%lu", displayCaves[pnmia->iItem].size);
            CopyToClipboard(hwnd, buf);
          } else if (cmd == 5004) {
            char filepath[MAX_PATH];
            GetWindowTextA(hTxtFile, filepath, MAX_PATH);
            if (strlen(filepath) > 0) {
              if (strlen(hexEditorPath) == 0 ||
                  GetFileAttributesA(hexEditorPath) ==
                      INVALID_FILE_ATTRIBUTES) {
                MessageBoxA(hwnd,
                            "Please locate your Hex Editor executable (e.g. "
                            "HxD.exe, 010Editor.exe).",
                            "Hex Editor Configuration",
                            MB_OK | MB_ICONINFORMATION);
                OPENFILENAMEA ofn;
                ZeroMemory(&ofn, sizeof(ofn));
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter =
                    "Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
                ofn.lpstrFile = hexEditorPath;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
                if (GetOpenFileNameA(&ofn)) {
                  SaveSettings();
                } else {
                  hexEditorPath[0] = '\0';
                }
              }
              if (strlen(hexEditorPath) > 0) {
                char args[MAX_PATH * 2];
                // Most hex editors accept the file path as the first argument
                sprintf_s(args, "\"%s\"", filepath);
                ShellExecuteA(hwnd, "open", hexEditorPath, args, NULL,
                              SW_SHOWNORMAL);
              }
            }
          }
        }
      }
    }
    break;
  }

  case WM_COMMAND:
    switch (LOWORD(wParam)) {
    case IDM_FILE_OPEN:
    case ID_BTN_BROWSE:
      OpenFileBrowser(hwnd);
      break;
    case IDM_FILE_EXPORT:
      ExportToCSV(hwnd);
      break;
    case IDM_HELP:
      MessageBoxA(
          hwnd,
          "PE Cave Finder - Usage Instructions\n\n"
          "1. Click 'Browse' or 'File -> Open' to select a PE executable.\n"
          "2. Set 'Min size (bytes)' for the minimum cave size to search for.\n"
          "3. Check 'Executable only' to restrict search to executable "
          "sections.\n"
          "4. Click 'Scan' to find available code caves.\n"
          "5. Double-click a row to copy the RVA/Offset to your clipboard.\n\n"
          "Credits: crusveder\n"
          "GitHub: github.com/crusveder",
          "Help & About", MB_OK | MB_ICONINFORMATION);
      break;
    case IDM_EXIT:
      PostQuitMessage(0);
      break;
    case ID_RAD_DARK:
      isDarkMode = true;
      UpdateTheme();
      CheckMenuRadioItem(GetMenu(hwnd), ID_RAD_DARK, ID_RAD_LIGHT, ID_RAD_DARK,
                         MF_BYCOMMAND);
      break;
    case ID_RAD_LIGHT:
      isDarkMode = false;
      UpdateTheme();
      CheckMenuRadioItem(GetMenu(hwnd), ID_RAD_DARK, ID_RAD_LIGHT, ID_RAD_LIGHT,
                         MF_BYCOMMAND);
      break;

    case ID_BTN_SCAN: {
      char filepath[MAX_PATH], sizeText[32];
      GetWindowTextA(hTxtFile, filepath, MAX_PATH);
      GetWindowTextA(hTxtSize, sizeText, 32);
      if (strlen(filepath) > 0) {
        ProcessPEFile(filepath, strtol(sizeText, nullptr, 10));
      }
      break;
    }
    case ID_CHK_EXEC:
      isExecOnly = !isExecOnly;
      InvalidateRect(hChkExec, NULL, TRUE);
      ApplyFilters();
      break;
    default:
      if (HIWORD(wParam) == EN_CHANGE && LOWORD(wParam) == ID_TXT_SEARCH) {
        ApplyFilters();
      }
      break;
    }
    break;

  case WM_DROPFILES: {
    char filename[MAX_PATH];
    if (DragQueryFileA((HDROP)wParam, 0, filename, MAX_PATH)) {
      SetWindowTextA(hTxtFile, filename);
      SendMessage(hwnd, WM_COMMAND, ID_BTN_SCAN, 0);
    }
    DragFinish((HDROP)wParam);
    break;
  }

  case WM_SIZE: {
    int width = LOWORD(lParam);
    int height = HIWORD(lParam);
    // Position custom status bar at the absolute bottom
    MoveWindow(hStatusBar, 5, height - 20, width - 10, 20, TRUE);
    MoveWindow(hProgressBar, (width - 10) - 155, 2, 150, 16, TRUE);
    MoveWindow(hLstResult, 10, 45, width - 20, height - 70, TRUE);

    // Anchor search bar to the right
    int searchBoxW = 120;
    int searchLabelW = 55;
    int spacing = 5;
    int rightMargin = 15;

    int searchBoxX = width - rightMargin - searchBoxW;
    int searchLabelX = searchBoxX - spacing - searchLabelW;

    // Ensure it doesn't overlap the executable checkbox (rough estimate of min
    // X)
    if (searchLabelX < 710) {
      searchLabelX = 710;
      searchBoxX = 770;
    }

    MoveWindow(GetDlgItem(hwnd, 10010), searchLabelX, 15, searchLabelW, 20,
               TRUE);
    MoveWindow(hTxtSearch, searchBoxX, 14, searchBoxW, 20, TRUE);

    InvalidateRect(hwnd, NULL, TRUE);
    break;
  }

  case WM_DESTROY:
    SaveSettings();
    if (hFont)
      DeleteObject(hFont);
    if (hbrBg)
      DeleteObject(hbrBg);
    if (hbrEdit)
      DeleteObject(hbrEdit);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  WNDCLASSA wc = {0};
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = hInstance;
  wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
  wc.lpszClassName = "MasterMiner";
  wc.hCursor = LoadCursor(NULL, IDC_ARROW);
  RegisterClassA(&wc);

  HWND hwnd = CreateWindowA("MasterMiner", "PE Cave Finder",
                            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                            950, 550, NULL, NULL, hInstance, NULL);

  if (!hwnd)
    return 0;
  ShowWindow(hwnd, nCmdShow);
  UpdateWindow(hwnd);

  MSG msg = {0};
  while (GetMessage(&msg, NULL, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessage(&msg);
  }
  return 0;
}