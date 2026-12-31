#pragma once
#include "engine.hpp"
#include "input_pipe.hpp"
#include <array>

namespace inputPipe {
// Overlapped I/O never waits on a client. All librime calls, whether from
// COM or from the pipe, still run on the broker's existing STA.
class Server {
  struct Connection {
    enum Phase { Connect, Read, Write };
    static constexpr ULONGLONG unauthenticatedTimeoutMs = 2000;
    Handle pipe, event;
    OVERLAPPED io{};
    Phase phase = Connect;
    bool pending = false, complete = false;
    bool sandboxed = true;
    ULONGLONG connectedAt = 0;
    DWORD bytes = 0;
    alignas(Request) uint8_t requestBuffer[maxRequestBytes]{};
    std::wstring response;
    Ptr<IDispatch> engine;

    ~Connection() {
      if (pending) {
        CancelIoEx(pipe, &io);
        GetOverlappedResult(pipe, &io, &bytes, TRUE);
      }
    }
    void start(Phase next) {
      phase = next;
      io = {};
      io.hEvent = event;
      ResetEvent(event);
      bytes = 0;
      DWORD error = ERROR_SUCCESS;
      switch (phase) {
      case Connect:
        if (!ConnectNamedPipe(pipe, &io)) error = GetLastError();
        break;
      case Read:
        if (!ReadFile(pipe, requestBuffer, sizeof(requestBuffer), &bytes, &io)) error = GetLastError();
        break;
      case Write:
        if (!WriteFile(pipe, response.data(), response.size() * sizeof(wchar_t), &bytes, &io))
          error = GetLastError();
        break;
      }
      pending = error == ERROR_IO_PENDING;
      complete = error == ERROR_SUCCESS || (phase == Connect && error == ERROR_PIPE_CONNECTED);
      if (!pending)
        SetEvent(event);
    }
    void reconnect() {
      if (pending) {
        CancelIoEx(pipe, &io);
        GetOverlappedResult(pipe, &io, &bytes, TRUE);
        pending = false;
      }
      engine.reset();
      sandboxed = true;
      connectedAt = 0;
      DisconnectNamedPipe(pipe);
      start(Connect);
    }
    bool sameSession(const Address &address) {
      ULONG session;
      return GetNamedPipeClientSessionId(pipe, &session) && session == address.session;
    }
    bool sameClient(const Address &address) {
      if (!sameSession(address) || !ImpersonateNamedPipeClient(pipe))
        return false;
      Handle token;
      bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token.value);
      if (!RevertToSelf())
        std::terminate();
      if (!opened || userSid(token) != address.sid)
        return false;
      DWORD appContainer = 0, infoBytes = 0;
      if (!GetTokenInformation(token, TokenIsAppContainer, &appContainer, sizeof(appContainer), &infoBytes))
        return false;
      sandboxed = appContainer != 0;
      return true;
    }
    bool unauthenticatedIdle() const {
      return phase == Read && pending && !engine && connectedAt != 0;
    }
    void ready(const Address &address) {
      if (pending)
        complete = GetOverlappedResult(pipe, &io, &bytes, FALSE);
      pending = false;
      bool validRead = false;
      if (phase == Read && complete && bytes >= sizeof(Request)) {
        Request header{};
        memcpy(&header, requestBuffer, sizeof(header));
        validRead = validMessageSize(header, bytes);
      }
      if (!complete || (phase == Read && !validRead)) {
        reconnect();
      } else if (phase == Connect) {
        if (!sameSession(address)) {
          reconnect();
          return;
        }
        connectedAt = GetTickCount64();
        start(Read);
      } else if (phase == Write) {
        start(Read);
      } else {
        if (!engine) {
          if (!sameClient(address)) {
            reconnect();
            return;
          }
          *engine.out() = new Engine;
        }
        response = reply(engine, requestBuffer, bytes, !sandboxed);
        start(Write);
      }
    }
  };
  Address address;
  static constexpr size_t capacity = 32;
  std::array<Connection, capacity> clients;
  std::array<HANDLE, capacity> events{};
  DWORD count = 0;

public:
  explicit Server(const Address &endpoint) : address(endpoint) {}
  bool start() {
    if (address.name.empty())
      return false;
    wchar_t access[11];
    swprintf_s(access, L"0x%lx", static_cast<unsigned long>(clientAccess));
    auto sddl = L"O:" + address.sid + L"D:(A;;GA;;;" + address.sid +
        L")(A;;" + access + L";;;AC)(A;;" + access + L";;;S-1-15-2-2)S:(ML;;NW;;;LW)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
      return false;
    SECURITY_ATTRIBUTES security{sizeof(security), sd, FALSE};
    for (auto &client : clients) {
      client.event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
      if (!client.event)
        break;
      client.pipe.reset(CreateNamedPipeW(address.name.c_str(),
          PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (count ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE),
          PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS,
          clients.size(), replyLimit, 4096, 0, &security));
      if (!client.pipe)
        break;
      events[count++] = client.event;
      client.start(Connection::Connect);
    }
    LocalFree(sd);
    return count != 0;
  }
  void run() {
    for (;;) {
      DWORD timeout = INFINITE;
      ULONGLONG now = GetTickCount64();
      for (DWORD i = 0; i < count; ++i) {
        if (!clients[i].unauthenticatedIdle())
          continue;
        ULONGLONG elapsed = now - clients[i].connectedAt;
        if (elapsed >= Connection::unauthenticatedTimeoutMs) {
          clients[i].reconnect();
        } else {
          DWORD remaining = static_cast<DWORD>(Connection::unauthenticatedTimeoutMs - elapsed);
          if (timeout == INFINITE || remaining < timeout)
            timeout = remaining;
        }
      }
      DWORD reapTimeout = Engine::reapIdleSessions();
      if (reapTimeout != INFINITE && (timeout == INFINITE || reapTimeout < timeout))
        timeout = reapTimeout;
      DWORD ready = MsgWaitForMultipleObjectsEx(count, events.data(), timeout, QS_ALLINPUT,
                                               MWMO_INPUTAVAILABLE);
      if (ready == WAIT_FAILED)
        return;
      // Service messages and all ready connections; one busy client can't
      // starve COM or other clients by keeping the first event signalled.
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT)
          return;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      for (DWORD i = 0; i < count; ++i)
        if (WaitForSingleObject(events[i], 0) == WAIT_OBJECT_0)
          clients[i].ready(address);
    }
  }
};
} // namespace inputPipe
