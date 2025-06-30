#include "Doctor/Doctor.hpp"
#include <memory>
#include <windows.h>

/* https://devblogs.microsoft.com/commandline/windows-command-line-introducing-the-windows-pseudo-console-conpty/ */
HRESULT _InitStartupInfoEx(
  STARTUPINFOEXW *siex,
  std::unique_ptr<BYTE[]> &attr_list,
  HPCON conpty
)
{
  HRESULT hr = E_UNEXPECTED;
  UZ size;

  siex->StartupInfo.cb = sizeof(STARTUPINFOEXW);
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  attr_list = std::make_unique<BYTE[]>(size);
  siex->lpAttributeList = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attr_list.get());
  bool is_success = InitializeProcThreadAttributeList(siex->lpAttributeList, 1, 0, (PSIZE_T)&size);

  if (is_success) {
    is_success = UpdateProcThreadAttribute(
      siex->lpAttributeList,
      0,
      PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
      conpty,
      sizeof(HPCON),
      NULL,
      NULL
    );

    hr = is_success ? S_OK : HRESULT_FROM_WIN32(GetLastError());
  } else {
    hr = HRESULT_FROM_WIN32(GetLastError());
  }

  return hr;
}

struct TeletypeImpl
{
  HANDLE in_pty;
  HANDLE out_pty;
  HANDLE in_my;
  HANDLE out_my;

  HPCON conpty;
  STARTUPINFOEXW siex={};
  
  std::unique_ptr<BYTE[]> attr_list;

  TeletypeImpl(I16 w, I16 h)
  {
    if (!CreatePipe(&in_pty, &in_my, NULL, 0)) {
      Doctor::Fatal("TeletypeImpl[Win32]: Failed to open IN pipe");
    }
    if (!CreatePipe(&out_my, &out_pty, NULL, 0)) {
      Doctor::Fatal("TeletypeImpl[Win32]: Failed to open OUT pipe");
    }

    if (FAILED(CreatePseudoConsole({w, h}, in_pty, out_pty, 0, &conpty))) {
      Doctor::Fatal("TeletypeImpl[Win32]: Failed to open PTY");
    }

    _InitStartupInfoEx(&siex, attr_list, conpty);

    wchar_t cmdline[] = L"C:\\windows\\system32\\cmd.exe";
    PROCESS_INFORMATION pif;
    bool is_success = CreateProcessW(
      nullptr,
      cmdline,
      nullptr,
      nullptr,
      FALSE,
      EXTENDED_STARTUPINFO_PRESENT,
      nullptr,
      nullptr,
      &siex.StartupInfo,
      &pif
    );

    if (!is_success) {
      Doctor::Fatal("TeletypeImpl[Win32]: Failed creating CMD process\n");
    }
  }

  void Resize(I16 x, I16 y)
  {
    ResizePseudoConsole(conpty, {x, y});
  }

  ~TeletypeImpl()
  {
    CloseHandle(in_pty);
    CloseHandle(out_pty);
    CloseHandle(in_my);
    CloseHandle(out_my);
    DeleteProcThreadAttributeList(siex.lpAttributeList);
    ClosePseudoConsole(conpty);
  }
};