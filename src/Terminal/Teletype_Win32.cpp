#include "Doctor/Doctor.hpp"
#include "Basics/Types.hpp"
#include "Basics/Box.hpp"
#include <codecvt>
#include <cstddef>
#include <locale>
#include <windows.h>

/* https://devblogs.microsoft.com/commandline/windows-command-line-introducing-the-windows-pseudo-console-conpty/ */
HRESULT _InitStartupInfoEx(
  STARTUPINFOEXW *siex,
  ArrayBox<BYTE> &attr_list,
  HPCON conpty
)
{
  HRESULT hr = E_UNEXPECTED;
  UZ size;

  siex->StartupInfo.cb = sizeof(STARTUPINFOEXW);
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  attr_list = ArrayBox<BYTE>::Make(size);
  siex->lpAttributeList = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attr_list.ptr);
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

  PROCESS_INFORMATION pif;
  HPCON conpty;
  STARTUPINFOEXW siex={};
  
  ArrayBox<BYTE> attr_list;

  TeletypeImpl(const std::vector<std::string> &args, const std::string &cwd, I16 w, I16 h)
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

    std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>> converter;

    std::string cmdline_s;
    for (auto arg : args) {
      cmdline_s += arg+" ";
    }

    std::wstring cmdline = converter.from_bytes(cmdline_s);

    if (args.size() == 0) {
      cmdline = L"C:\\Windows\\System32\\cmd.exe";
    }

    bool is_success = CreateProcessW(
      nullptr,
      cmdline.data(),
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
    // Only the process handle is used (exit code, terminate).
    CloseHandle(pif.hThread);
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
    if (!conpty) return;
    if (FAILED(ResizePseudoConsole(conpty, {x, y}))) {
      Doctor::LogError("TeletypeImpl[Win32]: Failed to resize PTY\n");
    }
  }

  auto HasExited(int *out_exit_code) -> bool
  {
    DWORD exit_c = 0;
    if (GetExitCodeProcess(pif.hProcess, &exit_c) && exit_c != STILL_ACTIVE) {
      if (out_exit_code) *out_exit_code = (int)exit_c;
      return true;
    }
    return false;
  }

  auto Restart() -> void {}

  ~TeletypeImpl()
  {
    if (TerminateProcess(pif.hProcess, 0) == FALSE) {
      Doctor::LogWarning("TeletypeImpl[Win32]: Failed to terminate the process.");
    }
    CloseHandle(pif.hProcess);
    CloseHandle(in_pty);
    CloseHandle(out_pty);
    CloseHandle(in_my);
    CloseHandle(out_my);
    DeleteProcThreadAttributeList(siex.lpAttributeList);
    ClosePseudoConsole(conpty);
  }
};