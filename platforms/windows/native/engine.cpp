#include "input_pipe_server.hpp"
#include "ja_lm.hpp"
#include "voice_input.hpp"

struct StartupTasks {
  static constexpr UINT_PTR warmupTimerId = 1;
  voice::ControllerThread<voice::VoiceController> *voice = nullptr;
  bool started = false;
  void runDeferred(HWND window) {
    if (started)
      return;
    started = true;
    jaLm::startLoad(home / L"data");
    if (voice)
      voice->start();
    if (window)
      // WM_TIMER is low priority: let queued input go first, then prepare
      // a single session at the earliest idle opportunity.
      SetTimer(window, warmupTimerId, USER_TIMER_MINIMUM, nullptr);
  }
};

static LRESULT CALLBACK lifetimeProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_ENDSESSION && wp) {
    PostQuitMessage(0);
    return 0;
  }
  if (msg == WM_APP) {
    if (auto *tasks = reinterpret_cast<StartupTasks *>(GetWindowLongPtrW(window, GWLP_USERDATA)))
      tasks->runDeferred(window);
    return 0;
  }
  if (msg == WM_TIMER && wp == StartupTasks::warmupTimerId) {
    KillTimer(window, StartupTasks::warmupTimerId);
    warmDefaultSession();
    return 0;
  }
  return DefWindowProcW(window, msg, wp, lp);
}

static HRESULT rebuildIndexes(IDispatch *remote) {
  VARIANT result{};
  auto hr = call(remote, PrepareRebuild, &result);
  if (hr == DISP_E_MEMBERNOTFOUND)
    return call(remote, Rebuild, &result, 1); // pre-staging broker during an upgrade
  if (FAILED(hr)) return hr;
  if (result.vt != VT_I4) {
    VariantClear(&result);
    return E_FAIL;
  }
  const LONG version = result.lVal;
  const DWORD pid = GetCurrentProcessId();
  const auto stage = indexStage(pid);
  std::error_code ec;
  if (!fs::create_directory(stage, ec)) return E_FAIL;
  bool prepared = false;
  try { prepared = initialize(true, stage); } catch (...) {}
  if (api) api->finalize();
  hr = prepared ? call(remote, PublishRebuild, &result, static_cast<LONG>(pid), version) : E_FAIL;
  VariantClear(&result);
  // Leave recovery files in place if the broker could not restore a backup.
  const auto previous = stage / L"previous";
  if (SUCCEEDED(hr) || !fs::exists(previous, ec) || fs::is_empty(previous, ec))
    fs::remove_all(stage, ec);
  return hr;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR cmd, int) {
  voice::enablePerMonitorV2Dpi();
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    return 1;
  SetCurrentDirectoryW(home.c_str());
  if (wcsstr(cmd, L"--apply")) {
    bool full = wcsstr(cmd, L"--apply-config") == nullptr;
    Ptr<IDispatch> remote;
    auto hr = CoCreateInstance(engineId, nullptr, CLSCTX_LOCAL_SERVER,
                               IID_IDispatch, (void **)remote.out());
    VARIANT result{};
    if (SUCCEEDED(hr))
      hr = full ? rebuildIndexes(remote) : call(remote, Rebuild, &result, 0);
    VariantClear(&result);
    if (hr == HRESULT_FROM_WIN32(ERROR_BUSY))
      return 4; // IndexCache distinguishes a rejected rebuild from a failed one.
    return FAILED(hr);
  }
  bool build = wcsstr(cmd, L"--initialize") != nullptr;
  bool embedding = wcsstr(cmd, L"-Embedding") != nullptr || wcsstr(cmd, L"/Embedding") != nullptr;
  inputPipe::Address endpoint;
  inputPipe::Handle singleton, readyEvent;
  if (!build && !endpoint.sid.empty()) {
    auto name = inputPipe::brokerMutexName(endpoint.sid);
    auto readyName = inputPipe::brokerReadyEventName(endpoint.sid);
    singleton.reset(CreateMutexW(nullptr, FALSE, name.c_str()));
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
      // If COM SCM spawned this process while the primary engine is still
      // initializing, stay alive until the primary registers its COM class
      // object and signals ready so CoCreateInstance does not abort early.
      if (embedding && !readyName.empty()) {
        inputPipe::Handle ready;
        ready.reset(CreateEventW(nullptr, TRUE, FALSE, readyName.c_str()));
        if (ready)
          WaitForSingleObject(ready, 5000);
      }
      return 0;
    }
    if (!singleton)
      return 3;
    if (!readyName.empty()) {
      readyEvent.reset(CreateEventW(nullptr, TRUE, FALSE, readyName.c_str()));
      if (readyEvent)
        ResetEvent(readyEvent);
    }
  }
  struct ReadyGuard {
    HANDLE event = nullptr;
    ~ReadyGuard() {
      if (event)
        SetEvent(event);
    }
  } readyGuard{readyEvent};
  onReloadJapaneseModel = [](const fs::path &dir) { jaLm::startLoad(dir); };
  onShutdownJapaneseModel = []() { jaLm::shutdown(); };
  MSG msg;
  PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
  if (!initialize(build))
    return 2;
  struct RuntimeGuard {
    ~RuntimeGuard() {
      shutdownRime(true);
      CoUninitialize();
    }
  } runtimeGuard;
  if (!build) {
    DWORD cookie;
    auto factory = new Factory<Engine>;
    HRESULT hr = CoRegisterClassObject(engineId, factory, CLSCTX_LOCAL_SERVER,
                                       REGCLS_MULTIPLEUSE, &cookie);
    factory->Release();
    if (FAILED(hr))
      return 3;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = lifetimeProc;
    wc.lpszClassName = L"Finput.Broker.Lifetime";
    RegisterClassW(&wc);
    auto window = CreateWindowExW(0, wc.lpszClassName, nullptr, WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    {
      inputPipe::Server pipe(endpoint);
      bool listening = pipe.start();
      // AppContainer clients can't launch the COM server after it idles out.
      if (listening)
        CoAddRefServerProcess();
      if (readyEvent)
        SetEvent(readyEvent);
      voice::VoiceController voiceController(
          home, data, []() { return lastActiveJapanese.load(std::memory_order_relaxed); },
          [](const std::string &ctx, const std::vector<std::string> &cands) {
            return zhLm::scoreVoice(ctx, cands);
          });
      voice::ControllerThread<voice::VoiceController> voiceThread(voiceController);
      StartupTasks startup{&voiceThread};
      if (window) {
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&startup));
        PostMessageW(window, WM_APP, 0, 0);
      } else {
        startup.runDeferred(nullptr);
      }
      pipe.run();
      if (window) {
        KillTimer(window, StartupTasks::warmupTimerId);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
      }
      voiceThread.stop();
      CoRevokeClassObject(cookie);
    }
    if (window)
      DestroyWindow(window);
  }
  return 0;
}
