#include "Doctor/Doctor.hpp"
#include <cstddef>
#include <memory>
#include <utility>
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

  auto Read(UZ n, U8 *buf) -> std::pair<bool, UZ>
  {
    DWORD number_of_bytes_read;
    DWORD number_of_bytes_avail;
    DWORD number_of_bytes_remaining;
    bool read_ok = PeekNamedPipe(
      out_my, buf, n,
      &number_of_bytes_read,
      &number_of_bytes_avail,
      &number_of_bytes_remaining
    );
    if (read_ok && number_of_bytes_read>0) {
      read_ok = ReadFile(out_my, buf, n, &number_of_bytes_read, NULL);
    }
    return {read_ok, number_of_bytes_read};
  }

  auto Write(UZ n, U8 *buf) -> std::pair<bool, UZ>
  {
    DWORD number_of_bytes_written;
    bool read_ok = WriteFile(in_my, buf, n, &number_of_bytes_written, NULL);
 
    return {read_ok, number_of_bytes_written};
  }
  
  void Resize(I16 x, I16 y)
  {
    Doctor::LogInfo("Resize pty: %d %d", x, y);
    if (FAILED(ResizePseudoConsole(conpty, {x, y}))) {
      Doctor::Fatal("TeletypeImpl[Win32]: Failed to resize PTY\n");
    }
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