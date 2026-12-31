#pragma once
#include "common.hpp"
#include <aclapi.h>
#include <sddl.h>

// One versioned, local endpoint per user and Windows session. Desktop callers
// keep using COM; this endpoint never exposes its maintenance operations.
namespace inputPipe {
struct Handle {
  HANDLE value = nullptr;
  Handle() = default;
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
  ~Handle() { reset(); }
  void reset(HANDLE h = nullptr) {
    if (value)
      CloseHandle(value);
    value = h == INVALID_HANDLE_VALUE ? nullptr : h;
  }
  operator HANDLE() const { return value; }
};

inline std::wstring userSid(HANDLE token) {
  DWORD bytes = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
  std::vector<BYTE> storage(bytes);
  if (!bytes || !GetTokenInformation(token, TokenUser, storage.data(), bytes, &bytes))
    return {};
  PWSTR sid = nullptr;
  if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(storage.data())->User.Sid, &sid))
    return {};
  std::wstring result(sid);
  LocalFree(sid);
  return result;
}

struct Address {
  std::wstring sid, name;
  DWORD session = 0;
  explicit Address(const wchar_t *prefix = L"Finput.Input.v1.") {
    Handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &session))
      return;
    sid = userSid(token);
    if (!sid.empty())
      name = std::wstring(L"\\\\.\\pipe\\") + prefix + sid + L"." + std::to_wstring(session);
  }
};

inline std::wstring brokerMutexName(const std::wstring &sid) {
  return sid.empty() ? std::wstring{} : L"Local\\Finput.Broker." + sid;
}

inline std::wstring brokerReadyEventName(const std::wstring &sid) {
  return sid.empty() ? std::wstring{} : L"Local\\Finput.Broker.Ready." + sid;
}

inline std::wstring logonTaskName(const std::wstring &sid) {
  return sid.empty() ? std::wstring{} : L"Finput-" + sid;
}

inline bool inAppContainer() {
  Handle token;
  DWORD sandboxed = 0, bytes;
  return OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) &&
         GetTokenInformation(token, TokenIsAppContainer, &sandboxed, sizeof(sandboxed), &bytes) &&
         sandboxed;
}

inline bool isElevated() {
  Handle token;
  TOKEN_ELEVATION elevation{};
  DWORD bytes = 0;
  return OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) &&
         GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes) &&
         elevation.TokenIsElevated != 0;
}

inline bool hasPackageIdentity() {
  // Packaged apps (such as SystemSettings.exe) can run outside AppContainer
  // while still isolating per-user COM classes from unpackaged LocalServer32.
  auto kernel = GetModuleHandleW(L"kernel32.dll");
  using GetPackageFn = LONG(WINAPI *)(UINT32 *, PWSTR);
  auto getPackage = kernel ? reinterpret_cast<GetPackageFn>(
      GetProcAddress(kernel, "GetCurrentPackageFullName")) : nullptr;
  if (!getPackage)
    return false;
  constexpr LONG noPackage = 15700; // APPMODEL_ERROR_NO_PACKAGE
  UINT32 length = 0;
  return getPackage(&length, nullptr) != noPackage;
}

struct Request { LONG operation, a, b; };
constexpr size_t maxContextChars = maxLeftChars;
constexpr size_t maxRequestBytes = sizeof(Request) + maxEditorChars * sizeof(wchar_t);
constexpr DWORD replyLimit = 128 * 1024;
// No FILE_CREATE_PIPE_INSTANCE (included in GENERIC_WRITE).
constexpr DWORD clientAccess = READ_CONTROL | SYNCHRONIZE |
    FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES;

inline bool valid(Request r, bool allowSettings = false) {
  switch (r.operation) {
  case Cancel:
    return (r.a == 0 || r.a == 1) && !r.b;
  case State:
  case UiSettings:
  case LeaveEnglish:
    return !r.a && !r.b;
  case UiTheme:
    return r.a >= 0 && r.a <= 64 && !r.b;
  case EnableCommitCaret:
    return r.a == 1 && !(r.b & ~supportsCommitCaret);
  case SetEditorContext:
    return r.a >= 0 && r.a <= static_cast<LONG>(maxEditorChars) && !r.b;
  case SetContext:
    return r.a >= 0 && r.a <= static_cast<LONG>(maxContextChars) && !r.b;
  case OpenSettings:
    return allowSettings && !r.a && !r.b;
  case OpenImmersive:
    return allowSettings;
  case SetLanguage:
    return (r.a == chineseLanguage || r.a == japaneseLanguage) && (r.b == 0 || r.b == 1);
  case Key:
  case GridKey:
    return r.a >= 0 && r.a <= 0xffff && !(r.b & ~0x40000007);
  case Choose:
  case ChooseAbsolute:
  case MovePinyinCaret:
    return r.a >= 0 && r.a <= 65535 && !r.b;
  case SegmentHit:
    return !r.b && ((r.a >= 0 && r.a <= 65535) ||
                    (r.a <= -1000 && r.a >= -1999) ||
                    (r.a <= -2001 && r.a >= -2004));
  case Grid:
    return r.a >= -1 && r.a <= 65535 && r.b >= 0 && r.b <= 64;
  default:
    return false;
  }
}

inline bool validMessageSize(Request r, DWORD bytes) {
  if (r.operation == SetContext || r.operation == SetEditorContext)
    return valid(r) &&
           bytes == sizeof(Request) + static_cast<size_t>(r.a) * sizeof(wchar_t);
  return bytes == sizeof(Request);
}

inline std::wstring reply(IDispatch *engine, const void *messageData, DWORD bytes,
                          bool allowSettings = false) {
  Request r{};
  std::wstring_view text;
  HRESULT hr = E_ACCESSDENIED;
  VARIANT result{};
  if (bytes >= sizeof(Request)) {
    memcpy(&r, messageData, sizeof(Request));
    if (validMessageSize(r, bytes) && valid(r, allowSettings)) {
      if (r.operation == SetContext || r.operation == SetEditorContext) {
        if (r.a > 0)
          text = std::wstring_view(
              reinterpret_cast<const wchar_t *>(static_cast<const uint8_t *>(messageData) + sizeof(Request)),
              static_cast<size_t>(r.a));
        hr = callString(engine, static_cast<Operation>(r.operation), &result, text);
      } else {
        hr = call(engine, static_cast<Operation>(r.operation), &result, r.a, r.b);
      }
    }
  }
  static_assert(sizeof(hr) == 2 * sizeof(wchar_t));
  std::wstring message(2, L'\0');
  BSTR *strings = nullptr;
  if (SUCCEEDED(hr) &&
      (r.operation == OpenSettings || r.operation == OpenImmersive || r.operation == SetContext || r.operation == SetEditorContext) &&
      result.vt == VT_EMPTY) {
    message.append(6, L'\0');
  } else if (SUCCEEDED(hr) && result.vt == (VT_ARRAY | VT_BSTR) &&
      SUCCEEDED(SafeArrayAccessData(result.parray, reinterpret_cast<void **>(&strings)))) {
    for (ULONG i = 0; i < result.parray->rgsabound[0].cElements; ++i) {
      if (message.size() + SysStringLen(strings[i]) + 1 > replyLimit / sizeof(wchar_t)) {
        hr = E_FAIL;
        break;
      }
      message.append(strings[i], SysStringLen(strings[i]));
      message.push_back(L'\0');
    }
    SafeArrayUnaccessData(result.parray);
  } else if (SUCCEEDED(hr)) {
    hr = E_FAIL;
  }
  VariantClear(&result);
  if (FAILED(hr))
    message.resize(2);
  memcpy(message.data(), &hr, sizeof(hr));
  return message;
}

inline std::wstring reply(IDispatch *engine, Request r, bool allowSettings = false) {
  return reply(engine, &r, sizeof(r), allowSettings);
}

inline HRESULT decode(wchar_t *buffer, DWORD bytes, VARIANT *out) {
  HRESULT hr;
  if (bytes < sizeof(hr) || bytes % sizeof(wchar_t))
    return E_FAIL;
  memcpy(&hr, buffer, sizeof(hr));
  if (FAILED(hr))
    return hr;
  auto begin = buffer + sizeof(hr) / sizeof(wchar_t);
  auto end = buffer + bytes / sizeof(wchar_t);
  if (begin == end || end[-1])
    return E_FAIL;
  ULONG fields = 0;
  for (auto p = begin; p != end; ++p)
    fields += *p == 0;
  if (fields < 6 || fields > 256)
    return E_FAIL;
  auto arr = SafeArrayCreateVector(VT_BSTR, 0, fields);
  if (!arr)
    return E_OUTOFMEMORY;
  BSTR *strings = nullptr;
  hr = SafeArrayAccessData(arr, reinterpret_cast<void **>(&strings));
  if (SUCCEEDED(hr)) {
    for (ULONG i = 0; i < fields; ++i) {
      auto len = wcslen(begin);
      strings[i] = SysAllocStringLen(begin, static_cast<UINT>(len));
      if (!strings[i]) {
        hr = E_OUTOFMEMORY;
        break;
      }
      begin += len + 1;
    }
    SafeArrayUnaccessData(arr);
  }
  if (FAILED(hr)) {
    SafeArrayDestroy(arr);
    return hr;
  }
  out->vt = VT_ARRAY | VT_BSTR;
  out->parray = arr;
  return S_OK;
}

class Client {
  Handle pipe;
  Handle event;
  std::vector<wchar_t> buffer;
  ULONGLONG lastInputTick = 0;

  // Keep steady-state typing tightly bounded, while giving a newly connected
  // pipe or one idle long enough for session reaping / paging full headroom.
  static constexpr ULONGLONG warmIdleTimeoutMs = 60000;
  static constexpr DWORD coldTimeoutMs = 2500;
  static constexpr DWORD warmTimeoutMs = 750;
  static constexpr DWORD busyWaitMs = 150;

  static bool warmsConnection(Operation op) {
    return op == Key || op == GridKey || op == Choose || op == ChooseAbsolute ||
           op == Grid || op == SegmentHit || op == MovePinyinCaret;
  }
  bool isWarm() const {
    if (!lastInputTick)
      return false;
    const ULONGLONG now = GetTickCount64();
    return now >= lastInputTick && now - lastInputTick < warmIdleTimeoutMs;
  }

public:
  bool connected() const { return pipe.value != nullptr; }
  bool warm() const { return isWarm(); }
  void reset() {
    pipe.reset();
    lastInputTick = 0;
  }
  HRESULT connect(const Address &address, DWORD busyBudget = busyWaitMs) {
    lastInputTick = 0;
    if (address.name.empty())
      return E_ACCESSDENIED;
    for (int attempt = 0; attempt < 2; ++attempt) {
      pipe.reset(CreateFileW(address.name.c_str(), clientAccess, 0, nullptr, OPEN_EXISTING,
          FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
      if (pipe)
        break;
      DWORD error = GetLastError();
      if (error != ERROR_PIPE_BUSY || attempt != 0)
        return HRESULT_FROM_WIN32(error);
      if (!busyBudget)
        return HRESULT_FROM_WIN32(ERROR_PIPE_BUSY);
      if (!WaitNamedPipeW(address.name.c_str(), std::min(busyWaitMs, busyBudget)))
        return HRESULT_FROM_WIN32(GetLastError());
    }
    ULONG session;
    PSID owner = nullptr, expected = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    // Don't send keys to a pipe created by another account or session.
    bool sameServer = GetNamedPipeServerSessionId(pipe, &session) && session == address.session &&
        GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                        nullptr, nullptr, nullptr, &sd) == ERROR_SUCCESS && owner &&
        ConvertStringSidToSidW(address.sid.c_str(), &expected) && EqualSid(owner, expected);
    LocalFree(expected);
    LocalFree(sd);
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!sameServer || !SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
      reset();
      return E_ACCESSDENIED;
    }
    return S_OK;
  }
  HRESULT invoke(Operation op, LONG a, LONG b, VARIANT *out, DWORD budgetMs = INFINITE) {
    Request request{static_cast<LONG>(op), a, b};
    return transact(op, &request, sizeof(request), out, budgetMs);
  }
  HRESULT invokeString(Operation op, std::wstring_view text, VARIANT *out) {
    if (text.size() > maxEditorChars) return E_INVALIDARG;
    if (op == SetContext && text.size() > maxContextChars)
      text = text.substr(text.size() - maxContextChars);
    alignas(Request) uint8_t payload[maxRequestBytes]{};
    Request header{static_cast<LONG>(op), static_cast<LONG>(text.size()), 0};
    memcpy(payload, &header, sizeof(header));
    if (!text.empty())
      memcpy(payload + sizeof(header), text.data(), text.size() * sizeof(wchar_t));
    return transact(op, payload, static_cast<DWORD>(sizeof(header) + text.size() * sizeof(wchar_t)), out);
  }

private:
  HRESULT transact(Operation op, void *payload, DWORD payloadBytes, VARIANT *out, DWORD budgetMs = INFINITE) {
    if (!pipe)
      return E_FAIL;
    if (!event)
      event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event)
      return E_FAIL;
    buffer.resize(replyLimit / sizeof(wchar_t));
    OVERLAPPED io{};
    io.hEvent = event;
    ResetEvent(event);
    DWORD bytes = 0;
    BOOL ok = TransactNamedPipe(pipe, payload, payloadBytes, buffer.data(), replyLimit, &bytes, &io);
    bool timedOut = false;
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
      // Allow extra headroom on the first input after connecting or after an
      // idle stretch while Rime recreates a session or pages dictionaries in,
      // then keep steady-state UI latency tightly bounded.
      const DWORD timeoutMs = std::min(budgetMs, isWarm() ? warmTimeoutMs : coldTimeoutMs);
      if (WaitForSingleObject(event, timeoutMs) != WAIT_OBJECT_0) {
        timedOut = true;
        CancelIoEx(pipe, &io);
      }
      // Even a cancelled request must complete before its buffers go away.
      ok = GetOverlappedResult(pipe, &io, &bytes, TRUE);
    }
    if (!ok) {
      reset();
      return timedOut ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_FAIL;
    }
    HRESULT hr = decode(buffer.data(), bytes, out);
    if (SUCCEEDED(hr) && warmsConnection(op))
      lastInputTick = GetTickCount64();
    return hr;
  }
};
} // namespace inputPipe
