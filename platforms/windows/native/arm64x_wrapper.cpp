// ARM64X text-service wrapper. It is compiled twice, once as native ARM64 and
// once as ARM64EC, and linked into one hybrid image with /machine:arm64x.
// Each side loads its own architecture-specific tip64 DLL by absolute path.
// Using code instead of export forwarders is important: forwarded exports are
// resolved through the host application's search path on x64, which does not
// include the Finput installation directory.
#include <windows.h>

#ifndef TARGET_NAME
#error TARGET_NAME must name the architecture-specific tip64 DLL
#endif

typedef HRESULT(WINAPI *GetClassObjectFn)(REFCLSID, REFIID, void **);
typedef HRESULT(WINAPI *CanUnloadNowFn)(void);

static INIT_ONCE targetOnce = INIT_ONCE_STATIC_INIT;
static GetClassObjectFn getClassObject;
static CanUnloadNowFn canUnloadNow;

static BOOL CALLBACK LoadTarget(PINIT_ONCE once, PVOID parameter, PVOID *context) {
  // Keep the long module path off the stack. This is called only once, after
  // an absolute-path target has already been chosen, so a single static buffer
  // is safe.
  static wchar_t path[32768];
  HMODULE module;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)(void *)&targetOnce, &module))
    return FALSE;
  DWORD length = GetModuleFileNameW(module, path, 32768);
  if (!length || length >= 32768)
    return FALSE;
  int directory = (int)length;
  while (directory > 0 && path[directory - 1] != L'\\')
    --directory;
  if (!directory)
    return FALSE;
  path[directory] = 0;
  if (directory + lstrlenW(TARGET_NAME) + 1 >= 32768)
    return FALSE;
  lstrcatW(path, TARGET_NAME);
  HMODULE target = LoadLibraryExW(
      path, nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!target)
    return FALSE;
  getClassObject = (GetClassObjectFn)GetProcAddress(target, "DllGetClassObject");
  canUnloadNow = (CanUnloadNowFn)GetProcAddress(target, "DllCanUnloadNow");
  return getClassObject && canUnloadNow;
}

// Exported via tip.def so both views share the exact same export names without
// conflicting with combaseapi.h declarations.
extern "C" HRESULT WINAPI
DllGetClassObject(REFCLSID clsid, REFIID iid, void **out) {
  InitOnceExecuteOnce(&targetOnce, LoadTarget, nullptr, nullptr);
  if (!getClassObject)
    return CLASS_E_CLASSNOTAVAILABLE;
  return getClassObject(clsid, iid, out);
}

extern "C" HRESULT WINAPI DllCanUnloadNow() {
  InitOnceExecuteOnce(&targetOnce, LoadTarget, nullptr, nullptr);
  return canUnloadNow ? canUnloadNow() : S_FALSE;
}
