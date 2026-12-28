#include <windows.h>

#include <shellapi.h>

#include "app.h"

// zmora [file] | --selftest directory | --drive directory
int APIENTRY wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  int count = 0;
  LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
  std::wstring selftest;
  std::wstring drive;
  std::wstring open;
  for (int i = 1; i < count; ++i) {
    if (wcscmp(arguments[i], L"--selftest") == 0 && i + 1 < count) {
      selftest = arguments[++i];
    } else if (wcscmp(arguments[i], L"--drive") == 0 && i + 1 < count) {
      drive = arguments[++i];
    } else if (arguments[i][0] != L'-') {
      open = arguments[i];
    }
  }
  LocalFree(arguments);

  zmora::App app;
  const int code = !drive.empty() ? app.drive(drive) : selftest.empty() ? app.run(open) : app.selftest(selftest);
  if (SUCCEEDED(com)) CoUninitialize();
  return code;
}
