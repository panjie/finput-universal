#include "common.hpp"
#include <iostream>
#include <msctf.h>
static const GUID tray = {0x25504fb4,
                          0x7bab,
                          0x4bc1,
                          {0x9c, 0x69, 0xcf, 0x81, 0x89, 0x0f, 0x0e, 0xf5}};
// MinGW does not declare these category GUIDs.
static const GUID displayAttributeProvider = {
    0x046b8c80, 0x1647, 0x40f7, {0x9b, 0x21, 0xb9, 0x3b, 0x81, 0xaa, 0xbc, 0x1b}};
static const GUID immersiveSupport = {
    0x13a016df, 0x560b, 0x46cd, {0x94, 0x7a, 0x4c, 0x3a, 0xf1, 0xe0, 0xe3, 0x5d}};
static const GUID secureMode = {
    0x49d2f9ce, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
static const GUID uiElementEnabled = {
    0x49d2f9cf, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
static const GUID comless = {
    0x364215d9, 0x75bc, 0x11d7, {0xa6, 0xef, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
static std::wstring layouts() {
  wchar_t clsid[39], profile[39], entry[90];
  StringFromGUID2(tipId, clsid, 39);
  std::wstring list;
  for (auto lang : {chineseLanguage, japaneseLanguage}) {
    StringFromGUID2(profileFor(lang), profile, 39);
    swprintf_s(entry, L"%04x:%ls%ls", lang, clsid, profile);
    if (!list.empty())
      list += L';';
    list += entry;
  }
  return list;
}
static void check(HRESULT hr) {
  if (FAILED(hr)) {
    std::wcerr << L"HRESULT 0x" << std::hex << hr << std::endl;
    throw hr;
  }
}
int wmain(int argc, wchar_t **argv) {
  if (argc != 2)
    return 1;
  try {
    check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    std::wstring mode = argv[1];
    if (mode == L"--enable" || mode == L"--disable") {
      auto dll =
          LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      auto install = (BOOL(WINAPI *)(LPCWSTR, DWORD))GetProcAddress(
          dll, "InstallLayoutOrTip");
      if (!install || !install(layouts().c_str(), mode == L"--enable" ? 0 : 1))
        return 2;
      if (mode == L"--enable") {
        Ptr<ITfInputProcessorProfiles> profiles;
        check(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                               CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfiles,
                               (void **)profiles.out()));
        for (auto lang : {chineseLanguage, japaneseLanguage}) {
          BOOL enabled = FALSE;
          check(profiles->IsEnabledLanguageProfile(tipId, lang, profileFor(lang), &enabled));
          if (!enabled)
            return 2;
        }
      }
    } else if (mode == L"--register" || mode == L"--unregister") {
      Ptr<ITfInputProcessorProfileMgr> profiles;
      check(CoCreateInstance(
          CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
          IID_ITfInputProcessorProfileMgr, (void **)profiles.out()));
      Ptr<ITfCategoryMgr> categories;
      check(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
                             CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                             (void **)categories.out()));
      auto icon = (moduleDir() / L"finput.ico").wstring();
      const wchar_t name[] = L"Finput";
      const GUID tipCategories[] = {GUID_TFCAT_TIP_KEYBOARD, tray, immersiveSupport,
                                    secureMode, uiElementEnabled, comless, displayAttributeProvider};
      if (mode == L"--register") {
        for (auto lang : {chineseLanguage, japaneseLanguage})
          check(profiles->RegisterProfile(tipId, lang, profileFor(lang), name,
                                          wcslen(name), icon.c_str(), icon.size(),
                                          0, nullptr, 0, FALSE, 0));
        for (const auto &category : tipCategories)
          check(categories->RegisterCategory(tipId, category, tipId));
      } else {
        for (const auto &category : tipCategories)
          categories->UnregisterCategory(tipId, category, tipId);
        for (auto lang : {chineseLanguage, japaneseLanguage})
          check(profiles->UnregisterProfile(tipId, lang, profileFor(lang), 0));
      }
    } else
      return 1;
    return 0;
  } catch (HRESULT hr) {
    return hr == E_ACCESSDENIED ? 5 : 3;
  }
}
