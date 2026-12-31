#include "tip_loader.hpp"

extern "C" __declspec(dllexport) HRESULT WINAPI FinputCreateTipV1(TipV1 **out) {
  if (!out) return E_POINTER;
  *out = nullptr;
  try { *out = new Tip; return S_OK; }
  catch (...) { return E_OUTOFMEMORY; }
}

extern "C" __declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID cls,
                                                                  REFIID id,
                                                                  void **out) {
  if (cls != tipId)
    return CLASS_E_CLASSNOTAVAILABLE;
  auto f = new Factory<TipLoader>;
  auto hr = f->QueryInterface(id, out);
  f->Release();
  return hr;
}
extern "C" __declspec(dllexport) HRESULT WINAPI DllCanUnloadNow() {
  return S_FALSE;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, void *) {
  if (reason == DLL_PROCESS_ATTACH) {
    module = h;
    DisableThreadLibraryCalls(h);
  }
  return TRUE;
}
