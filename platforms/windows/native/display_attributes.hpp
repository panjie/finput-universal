#pragma once
#include "state_wire.hpp"
#include <msctf.h>

// MinGW's msctf.h omits the provider interface and libuuid lacks GUID_PROP_ATTRIBUTE.
#ifndef __ITfDisplayAttributeProvider_INTERFACE_DEFINED__
struct ITfDisplayAttributeProvider : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDisplayAttributeInfo(REFGUID, ITfDisplayAttributeInfo **) = 0;
};
inline const GUID IID_ITfDisplayAttributeProvider = {
    0xfee47777, 0x163c, 0x4769, {0x99, 0x6a, 0x6e, 0x9c, 0x50, 0xad, 0x8f, 0x54}};
#endif

namespace preedit {
inline constexpr GUID propertyId = {
    0x34b45670, 0x7526, 0x11d2, {0xa1, 0x47, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};
inline constexpr GUID inputId = {
    0xef1f6882, 0x20a3, 0x45d8, {0xad, 0x1e, 0x27, 0x5d, 0x6c, 0xd2, 0x24, 0x27}};
inline constexpr GUID targetId = {
    0xc6d5ad26, 0x08fd, 0x48c3, {0xaa, 0xcb, 0x30, 0xdf, 0xb9, 0x78, 0x42, 0x1e}};

template<class Interface> class AttributeObject : public Interface {
  std::atomic<ULONG> refs{1};
protected:
  virtual ~AttributeObject() = default;
public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (id != IID_IUnknown && id != __uuidof(Interface)) return E_NOINTERFACE;
    *out = static_cast<Interface *>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG left = --refs;
    if (!left) delete this;
    return left;
  }
};

class Info final : public AttributeObject<ITfDisplayAttributeInfo> {
  bool target;
public:
  explicit Info(bool active) : target(active) {}
  HRESULT STDMETHODCALLTYPE GetGUID(GUID *out) override {
    if (!out) return E_POINTER;
    *out = target ? targetId : inputId;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDescription(BSTR *out) override {
    if (!out) return E_POINTER;
    *out = SysAllocString(target ? L"Finput - Active segment" : L"Finput - Input");
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetAttributeInfo(TF_DISPLAYATTRIBUTE *out) override {
    if (!out) return E_POINTER;
    // TF_CT_NONE inherits the editor's colors, including high contrast themes.
    *out = {};
    out->lsStyle = target ? TF_LS_SOLID : TF_LS_DOT;
    out->bAttr = target ? TF_ATTR_TARGET_CONVERTED : TF_ATTR_INPUT;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetAttributeInfo(const TF_DISPLAYATTRIBUTE *) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Reset() override { return S_OK; }
};

class Enumerator final : public AttributeObject<IEnumTfDisplayAttributeInfo> {
  ULONG position = 0;
  static constexpr ULONG count = 2;
public:
  HRESULT STDMETHODCALLTYPE Clone(IEnumTfDisplayAttributeInfo **out) override {
    if (!out) return E_POINTER;
    auto copy = new (std::nothrow) Enumerator;
    *out = copy;
    if (!copy) return E_OUTOFMEMORY;
    copy->position = position;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Next(ULONG requested, ITfDisplayAttributeInfo **out, ULONG *fetched) override {
    if (fetched) *fetched = 0;
    if (!out || (!fetched && requested != 1)) return E_POINTER;
    const ULONG n = std::min(requested, count - position);
    for (ULONG i = 0; i < n; ++i) {
      out[i] = new (std::nothrow) Info(position + i == 1);
      if (!out[i]) {
        while (i) out[--i]->Release();
        return E_OUTOFMEMORY;
      }
    }
    position += n;
    if (fetched) *fetched = n;
    return n == requested ? S_OK : S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE Reset() override {
    position = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Skip(ULONG requested) override {
    ULONG n = std::min(requested, count - position);
    position += n;
    return n == requested ? S_OK : S_FALSE;
  }
};

class Attributes {
  TfGuidAtom input = 0, target = 0;
  bool registerAtoms() {
    if (input && target) return true;
    Ptr<ITfCategoryMgr> categories;
    return SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_ITfCategoryMgr, (void **)categories.out())) &&
           categories->RegisterGUID(inputId, &input) == S_OK &&
           categories->RegisterGUID(targetId, &target) == S_OK;
  }
public:
  void apply(ITfContext *ctx, TfEditCookie ec, ITfRange *range, const Snapshot &s) {
    Ptr<ITfProperty> property;
    if (!registerAtoms() || ctx->GetProperty(propertyId, property.out()) != S_OK || !property)
      return;
    VARIANT value{};
    value.vt = VT_I4;
    value.lVal = input;
    // Reset the whole range first, including when only the active segment changed.
    if (property->SetValue(ec, range, &value) != S_OK) return;
    LONG offset = 0;
    for (const auto &part : s.parts) {
      if (part.kind == L'?') break;
      const LONG length = static_cast<LONG>(part.text.size());
      if (part.kind == L'*' && length) {
        Ptr<ITfRange> segment;
        LONG moved = 0;
        LONG trim = static_cast<LONG>(s.reading.size()) - offset - length;
        if (trim < 0 || range->Clone(segment.out()) != S_OK || !segment ||
            segment->ShiftStart(ec, offset, &moved, nullptr) != S_OK || moved != offset ||
            segment->ShiftEnd(ec, -trim, &moved, nullptr) != S_OK || moved != -trim)
          return;
        value.lVal = target;
        property->SetValue(ec, segment, &value);
      }
      offset += length;
    }
  }
};

inline void clear(ITfContext *ctx, TfEditCookie ec, ITfRange *range) {
  Ptr<ITfProperty> property;
  if (ctx->GetProperty(propertyId, property.out()) == S_OK && property)
    property->Clear(ec, range);
}

inline HRESULT finish(ITfContext *ctx, TfEditCookie ec, ITfComposition *composition) {
  Ptr<ITfRange> range;
  if (composition->GetRange(range.out()) == S_OK && range)
    clear(ctx, ec, range);
  return composition->EndComposition(ec);
}
} // namespace preedit
