#pragma once
#include "common.hpp"
#include <msctf.h>

struct InputKey {
  WPARAM vk;
  LPARAM lp;
  int sym, mask;
};

struct PendingKeys {
  std::shared_ptr<ITfContext> context;
  HWND focus = nullptr;
  std::vector<InputKey> keys;
};

template <class TipType> struct ProfileHandoff {
  ITfThreadMgr *manager;
  PendingKeys &queued;
  Ptr<TipType> replacement;
};

template <class TipType> class ProfileSwitcher {
public:
  LANGID profileLanguage = chineseLanguage, pendingLanguage = 0;
  ULONGLONG pendingSince = 0;
  static constexpr ULONGLONG pendingTimeoutMs = 1500;
  PendingKeys pendingKeys;

  static inline thread_local ProfileHandoff<TipType> *handoff = nullptr;
  static inline thread_local LANGID lastProfileLanguage = 0;

  static HRESULT getProfiles(ITfInputProcessorProfiles **out) {
    auto msctf = GetModuleHandleW(L"msctf.dll");
    auto create = msctf ? reinterpret_cast<decltype(&TF_CreateInputProcessorProfiles)>(
                              GetProcAddress(msctf, "TF_CreateInputProcessorProfiles"))
                        : nullptr;
    return create ? create(out) : E_NOINTERFACE;
  }

  static LANGID activeProfileLanguage() {
    Ptr<ITfInputProcessorProfiles> legacyProfiles;
    Ptr<ITfInputProcessorProfileMgr> profiles;
    TF_INPUTPROCESSORPROFILE profile{};
    if (SUCCEEDED(getProfiles(legacyProfiles.out())) &&
        SUCCEEDED(legacyProfiles->QueryInterface(IID_ITfInputProcessorProfileMgr,
                                                 (void **)profiles.out())) &&
        profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &profile) == S_OK &&
        profile.clsid == tipId)
      return profile.guidProfile == japaneseProfileId ? japaneseLanguage : chineseLanguage;
    return 0;
  }

  // ChangeCurrentLanguage can deactivate this TIP and load the default IME
  // for the new language. Finish by selecting Finput on that same thread.
  static HRESULT activateProfile(LANGID lang, LANGID previous) {
    Ptr<ITfInputProcessorProfiles> profiles;
    HRESULT hr = getProfiles(profiles.out());
    if (FAILED(hr))
      return hr;
    Ptr<ITfInputProcessorProfileMgr> mgr;
    hr = profiles->QueryInterface(IID_ITfInputProcessorProfileMgr, (void **)mgr.out());
    if (FAILED(hr))
      return hr;
    TF_INPUTPROCESSORPROFILE target{};
    hr = mgr->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR, lang, tipId,
                         profileFor(lang), nullptr, &target);
    constexpr DWORD enabled = 2; // TF_IPP_FLAG_ENABLED (missing in MinGW).
    if (hr != S_OK)
      return hr;
    if (!(target.dwFlags & enabled))
      return S_FALSE;
    hr = profiles->ChangeCurrentLanguage(lang);
    if (hr != S_OK)
      return hr;
    hr = mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, lang, tipId,
                              profileFor(lang), nullptr, 0);
    if (hr != S_OK && profiles->ChangeCurrentLanguage(previous) == S_OK)
      mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, previous, tipId,
                           profileFor(previous), nullptr, 0);
    return hr;
  }

  void registerHandoff(ITfThreadMgr *manager, TipType *tip) {
    if (handoff && handoff->manager == manager)
      handoff->replacement.keep(tip);
  }

  void clearPending() { pendingKeys = {}; }

  void onPushContext(ITfContext *ctx) {
    if (pendingKeys.context && pendingKeys.context.get() != ctx)
      pendingKeys = {};
  }

  void onPopContext(ITfContext *ctx) {
    if (pendingKeys.context.get() == ctx)
      pendingKeys = {};
  }
};
