#pragma once
#include "common.hpp"
#include <functional>
#include <msctf.h>
#if __has_include(<ctffunc.h>)
#include <ctffunc.h>
#endif

// Candidate UI interfaces that older MinGW SDKs omit.
#ifndef __ITfCandidateListUIElement_INTERFACE_DEFINED__
struct ITfCandidateListUIElement : ITfUIElement {
  virtual HRESULT STDMETHODCALLTYPE GetUpdatedFlags(DWORD *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDocumentMgr(ITfDocumentMgr **) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCount(UINT *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetSelection(UINT *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetString(UINT, BSTR *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPageIndex(UINT *, UINT, UINT *) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetPageIndex(UINT *, UINT) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentPage(UINT *) = 0;
};
inline const GUID IID_ITfCandidateListUIElement = {
    0xea1ea138, 0x19df, 0x11d7, {0xa6, 0xd2, 0, 6, 0x5b, 0x84, 0x43, 0x5c}};
#endif
#ifndef __ITfCandidateListUIElementBehavior_INTERFACE_DEFINED__
struct ITfCandidateListUIElementBehavior : ITfCandidateListUIElement {
  virtual HRESULT STDMETHODCALLTYPE SetSelection(UINT) = 0;
  virtual HRESULT STDMETHODCALLTYPE Finalize() = 0;
  virtual HRESULT STDMETHODCALLTYPE Abort() = 0;
};
inline const GUID IID_ITfCandidateListUIElementBehavior = {
    0x85fad185, 0x58ce, 0x497a, {0x94, 0x60, 0x35, 0x53, 0x66, 0xb6, 0x4b, 0x9a}};
#endif
#ifndef __ITfIntegratableCandidateListUIElement_INTERFACE_DEFINED__
enum TfIntegratableCandidateListSelectionStyle { STYLE_ACTIVE_SELECTION, STYLE_IMPLIED_SELECTION };
struct ITfIntegratableCandidateListUIElement : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE SetIntegrationStyle(GUID) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetSelectionStyle(TfIntegratableCandidateListSelectionStyle *) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnKeyDown(WPARAM, LPARAM, BOOL *) = 0;
  virtual HRESULT STDMETHODCALLTYPE ShowCandidateNumbers(BOOL *) = 0;
  virtual HRESULT STDMETHODCALLTYPE FinalizeExactCompositionString() = 0;
};
inline const GUID IID_ITfIntegratableCandidateListUIElement = {
    0xc7a6f54f, 0xb180, 0x416f, {0xb2, 0xbf, 0x7b, 0xf2, 0xe4, 0x68, 0x3d, 0x7b}};
#endif

class CandidateElement final : public ITfCandidateListUIElementBehavior,
                               public ITfIntegratableCandidateListUIElement {
  std::atomic<ULONG> refs{1};
  bool wantsPopup = false, shown = false;
  UINT selection = 0;
  std::vector<std::wstring> words;
  Ptr<ITfContext> context;

public:
  std::function<bool(bool)> visibility;
  std::function<void(int)> choose;
  std::function<void()> cancel;
  std::function<HRESULT(WPARAM, LPARAM, BOOL *)> probeKey;
  bool numbers = true;
  void update(ITfContext *ctx, const std::vector<std::wstring> &list, int index) {
    context.keep(ctx);
    words = list;
    selection = index >= 0 && size_t(index) < words.size() ? index : 0;
  }
  void detach() {
    visibility = {};
    choose = {};
    cancel = {};
    probeKey = {};
    context.reset();
    wantsPopup = shown = false;
  }
  void refreshPopup() {
    auto action = visibility;
    shown = action && action(wantsPopup);
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id == IID_IUnknown || id == IID_ITfUIElement ||
        id == IID_ITfCandidateListUIElement || id == IID_ITfCandidateListUIElementBehavior)
      *out = static_cast<ITfCandidateListUIElementBehavior *>(this);
    else if (id == IID_ITfIntegratableCandidateListUIElement)
      *out = static_cast<ITfIntegratableCandidateListUIElement *>(this);
    else
      return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE GetDescription(BSTR *out) override {
    *out = SysAllocString(L"Finput Candidates");
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetGUID(GUID *out) override {
    static const GUID candidateUi = {
        0x5bcbebbf, 0x38c4, 0x4486, {0x8d, 0x66, 0x9a, 0x26, 0x56, 0xb0, 0x4b, 0xb7}};
    *out = candidateUi;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Show(BOOL show) override {
    wantsPopup = show;
    refreshPopup();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE IsShown(BOOL *out) override {
    *out = shown;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetUpdatedFlags(DWORD *out) override {
    *out = 0x3f; // TF_CLUIE_DOCUMENTMGR through TF_CLUIE_CURRENTPAGE.
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDocumentMgr(ITfDocumentMgr **out) override {
    *out = nullptr;
    return context ? context->GetDocumentMgr(out) : S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE GetCount(UINT *out) override {
    *out = static_cast<UINT>(words.size());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetSelection(UINT *out) override {
    *out = selection;
    return words.empty() ? S_FALSE : S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetString(UINT index, BSTR *out) override {
    *out = nullptr;
    if (index >= words.size())
      return E_INVALIDARG;
    *out = SysAllocStringLen(words[index].data(), static_cast<UINT>(words[index].size()));
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  // The engine sends the current page, not the entire dictionary menu.
  HRESULT STDMETHODCALLTYPE GetPageIndex(UINT *indices, UINT capacity, UINT *count) override {
    *count = words.empty() ? 0 : 1;
    if (capacity && indices && *count)
      indices[0] = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetPageIndex(UINT *indices, UINT count) override {
    return count == 1 && indices && !indices[0] ? S_OK : E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentPage(UINT *out) override {
    *out = 0;
    return words.empty() ? S_FALSE : S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetSelection(UINT index) override {
    if (index >= words.size())
      return E_INVALIDARG;
    selection = index;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Finalize() override {
    auto action = choose;
    if (!action || words.empty())
      return S_FALSE;
    action(selection);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Abort() override {
    auto action = cancel;
    if (!action)
      return S_FALSE;
    action();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetIntegrationStyle(GUID style) override {
    static const GUID searchBox = {
        0xe6d1bd11, 0x82f7, 0x4903, {0xae, 0x21, 0x1a, 0x63, 0x97, 0xcd, 0xe2, 0xeb}};
    return style == searchBox ? S_OK : E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetSelectionStyle(TfIntegratableCandidateListSelectionStyle *out) override {
    *out = STYLE_ACTIVE_SELECTION;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnKeyDown(WPARAM key, LPARAM flags, BOOL *eaten) override {
    *eaten = FALSE;
    // Integration hosts call OnKeyDown to ask whether the IME will claim the key
    // before TSF dispatches it through ITfKeyEventSink. Probe without mutating Rime.
    auto action = probeKey;
    return action ? action(key, flags, eaten) : S_OK;
  }
  HRESULT STDMETHODCALLTYPE ShowCandidateNumbers(BOOL *out) override {
    *out = numbers;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE FinalizeExactCompositionString() override { return E_NOTIMPL; }
};
