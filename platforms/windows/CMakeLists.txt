if(NOT MINGW OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use 64-bit MinGW-w64 (x64 or ARM64) to build Finput for Windows")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
  set(FINPUT_WIN_ARM64 TRUE)
  set(FINPUT_WIN_ARCH "arm64")
  set(FINPUT_TIP_TARGET tip64-arm64)
  # The native ARM64 loader rejects the TIP with the low 0x10000000 image base.
  set(FINPUT_IMAGE_BASE 0x180000000)
else()
  set(FINPUT_WIN_ARM64 FALSE)
  set(FINPUT_WIN_ARCH "x64")
  set(FINPUT_TIP_TARGET tip64-x64)
  set(FINPUT_IMAGE_BASE 0x10000000)
endif()
set(model "${PROJECT_SOURCE_DIR}/core/model")
configure_file(native/finput_version.h.in generated/finput_version.h @ONLY)
add_library(theme-lua STATIC third_party/lua/lua_core.c)
add_library(${FINPUT_TIP_TARGET} SHARED native/tip.cpp)
add_library(FinputTheme SHARED native/theme_dll.cpp)
add_executable(FinputEngine WIN32 native/engine.cpp native/finput.rc "${model}/ja_lm.cpp")
add_executable(finput-register native/register.cpp)
set_target_properties(finput-register PROPERTIES OUTPUT_NAME register)
set_target_properties(${FINPUT_TIP_TARGET} FinputTheme PROPERTIES PREFIX "")
foreach(target ${FINPUT_TIP_TARGET} FinputTheme FinputEngine finput-register)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 17)
  target_compile_definitions(${target} PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_include_directories(${target} PRIVATE "${model}" "${PROJECT_SOURCE_DIR}/core" "${PROJECT_SOURCE_DIR}/third_party/sherpa-onnx" third_party assets)
  target_link_options(${target} PRIVATE -static -Wl,--no-insert-timestamp "-Wl,--image-base=${FINPUT_IMAGE_BASE}")
  target_link_libraries(${target} PRIVATE ole32 oleaut32 uuid gdi32 advapi32)
  if(NOT target STREQUAL "finput-register")
    target_link_libraries(${target} PRIVATE theme-lua d2d1 dwrite)
  endif()
endforeach()
target_link_options(FinputEngine PRIVATE -municode)
target_link_options(finput-register PRIVATE -municode)
target_link_libraries(FinputEngine PRIVATE winmm)
target_include_directories(FinputEngine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Optional 32-bit TSF text service so Finput works inside 32-bit Windows apps.
set(FINPUT_WINDOWS_TIP32 "AUTO" CACHE STRING "Build 32-bit tip32.dll (AUTO, ON, OFF)")
set_property(CACHE FINPUT_WINDOWS_TIP32 PROPERTY STRINGS AUTO ON OFF)
set(FINPUT_HAS_TIP32 FALSE)
set(tip32_target "")
if(NOT FINPUT_WINDOWS_TIP32 STREQUAL "OFF")
  set(_mingw32_hints "")
  if(DEFINED ENV{MSYSTEM_PREFIX})
    get_filename_component(_msys_root "$ENV{MSYSTEM_PREFIX}" DIRECTORY)
    list(APPEND _mingw32_hints "${_msys_root}/mingw32/bin")
  endif()
  list(APPEND _mingw32_hints "/mingw32/bin" "C:/msys64/mingw32/bin")
  find_program(FINPUT_MINGW32_CXX
    NAMES i686-w64-mingw32-g++ i686-w64-mingw32-clang++
    HINTS ${_mingw32_hints})
  if(FINPUT_MINGW32_CXX)
    execute_process(COMMAND "${FINPUT_MINGW32_CXX}" -dumpmachine
      RESULT_VARIABLE _tip32_rc OUTPUT_VARIABLE _tip32_machine OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _tip32_rc EQUAL 0 OR NOT _tip32_machine MATCHES "^i[3-6]86-.*(mingw32|windows-gnu)$")
      message(FATAL_ERROR "FINPUT_MINGW32_CXX (${FINPUT_MINGW32_CXX}) is not an x86 MinGW-w64 compiler: ${_tip32_machine}")
    endif()
    set(FINPUT_HAS_TIP32 TRUE)
    get_filename_component(_tip32_bin_dir "${FINPUT_MINGW32_CXX}" DIRECTORY)
    find_program(FINPUT_MINGW32_OBJDUMP
      NAMES i686-w64-mingw32-objdump objdump llvm-objdump
      HINTS "${_tip32_bin_dir}" NO_DEFAULT_PATH)
    if(NOT FINPUT_MINGW32_OBJDUMP)
      set(FINPUT_MINGW32_OBJDUMP "${CMAKE_OBJDUMP}")
    endif()
    set(_tip32_lua "${CMAKE_CURRENT_BINARY_DIR}/tip32_lua_core.o")
    set(_tip32_dll "${CMAKE_CURRENT_BINARY_DIR}/tip32.dll")
    file(GLOB _tip32_headers CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/native/*.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/*.h"
      "${PROJECT_SOURCE_DIR}/core/composition.hpp"
      "${PROJECT_SOURCE_DIR}/core/theme/shader.hpp")
    if(CMAKE_HOST_WIN32)
      set(_tip32_env "${CMAKE_COMMAND}" -E env --modify "PATH=path_list_prepend:${_tip32_bin_dir}")
    else()
      set(_tip32_env "")
    endif()
    add_custom_command(OUTPUT "${_tip32_lua}"
      COMMAND ${_tip32_env} "${FINPUT_MINGW32_CXX}" -O2 -x c -c
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/lua_core.c" -o "${_tip32_lua}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/lua_core.c" ${_tip32_headers}
      COMMENT "Building 32-bit Lua core for tip32.dll" VERBATIM)
    # x86 COM looks up DllGetClassObject by its undecorated name; --kill-at strips @N.
    add_custom_command(OUTPUT "${_tip32_dll}"
      COMMAND ${_tip32_env} "${FINPUT_MINGW32_CXX}" -std=c++17 -O2 -static -D_WIN32_WINNT=0x0A00 -DNOMINMAX
        "-I${model}" "-I${PROJECT_SOURCE_DIR}/core"
        "-I${CMAKE_CURRENT_SOURCE_DIR}/third_party" "-I${CMAKE_CURRENT_SOURCE_DIR}/assets"
        -Wl,--no-insert-timestamp -Wl,--image-base=0x10000000 -shared -Wl,--kill-at
        "${CMAKE_CURRENT_SOURCE_DIR}/native/tip.cpp" "${_tip32_lua}"
        -o "${_tip32_dll}" -lole32 -loleaut32 -luuid -lgdi32 -ladvapi32 -ld2d1 -ldwrite
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/tip.cpp" "${_tip32_lua}" ${_tip32_headers}
      COMMENT "Linking 32-bit tip32.dll" VERBATIM)
    add_custom_target(tip32 ALL DEPENDS "${_tip32_dll}")
    set(tip32_target tip32)
  elseif(FINPUT_WINDOWS_TIP32 STREQUAL "ON")
    message(FATAL_ERROR "FINPUT_WINDOWS_TIP32=ON requires an i686 MinGW-w64 C++ compiler (install mingw-w64-i686-gcc or pass -DFINPUT_MINGW32_CXX=...)")
  else()
    message(STATUS "32-bit MinGW-w64 compiler not found; skipping tip32.dll")
  endif()
endif()

# Recreate the layout expected by the Windows dictionary and packaging scripts.
# Only the build directory receives generated files and downloaded models.
set(stage "${CMAKE_CURRENT_BINARY_DIR}/package")
function(stage_tree source destination)
  file(GLOB_RECURSE sources CONFIGURE_DEPENDS RELATIVE "${source}" "${source}/*")
  foreach(path IN LISTS sources)
    configure_file("${source}/${path}" "${stage}/${destination}/${path}" COPYONLY)
  endforeach()
endfunction()
foreach(dir assets scripts settings installer themes)
  stage_tree("${CMAKE_CURRENT_SOURCE_DIR}/${dir}" "${dir}")
endforeach()
foreach(dir lua schemas dicts)
  stage_tree("${PROJECT_SOURCE_DIR}/resources/${dir}" "${dir}")
endforeach()
stage_tree("${PROJECT_SOURCE_DIR}/tools/builders" tools)
foreach(name JapanesePhrases.tsv JapaneseExpressions.tsv)
  configure_file("${PROJECT_SOURCE_DIR}/resources/dicts/${name}" "${stage}/tools/${name}" COPYONLY)
endforeach()
foreach(name zh en finput_ja)
  configure_file("${PROJECT_SOURCE_DIR}/resources/modes/${name}.ico" "${stage}/assets/${name}.ico" COPYONLY)
endforeach()
configure_file(AssemblyVersion.cs.in "${stage}/AssemblyVersion.cs" @ONLY)
configure_file("${PROJECT_SOURCE_DIR}/LICENSE" "${stage}/LICENSE" COPYONLY)
configure_file(third_party/KANJIDIC2-DTD.html "${stage}/third_party/KANJIDIC2-DTD.html" COPYONLY)
file(GLOB notices CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/*LICENSE*" "${PROJECT_SOURCE_DIR}/resources/*NOTICE*")
foreach(notice IN LISTS notices)
  get_filename_component(name "${notice}" NAME)
  configure_file("${notice}" "${stage}/third_party/${name}" COPYONLY)
endforeach()

option(FINPUT_WINDOWS_QT "Build the shared Qt settings frontend" ${CMAKE_HOST_WIN32})
if(FINPUT_WINDOWS_QT)
  set(ui "${PROJECT_SOURCE_DIR}/settings")
  add_executable(finput-settings WIN32 "${ui}/main.cpp" "${PROJECT_SOURCE_DIR}/core/settings.cpp"
    "${ui}/ImmersiveWindow.cpp" "${ui}/ImmersiveWindow.hpp"
    settings_backend.cpp maintenance_ui.cpp native/settings.rc ${FINPUT_SETTINGS_SOURCES})
  target_include_directories(finput-settings PRIVATE "${PROJECT_SOURCE_DIR}/core" "${ui}" assets
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_compile_definitions(finput-settings PRIVATE NOMINMAX FINPUT_VERSION="${PROJECT_VERSION}")
  if(CMAKE_CROSSCOMPILING)
    set(FINPUT_QT_SYSROOT "" CACHE PATH "Extracted MSYS2 UCRT64 prefix")
    find_program(MOC_EXECUTABLE moc HINTS /usr/lib/qt6 REQUIRED)
    foreach(name SettingsWindow Widgets ImmersiveWindow)
      set(moc "${CMAKE_CURRENT_BINARY_DIR}/moc_${name}.cpp")
      add_custom_command(OUTPUT "${moc}" COMMAND "${MOC_EXECUTABLE}" -D_WIN32
        "${ui}/${name}.hpp" -o "${moc}" DEPENDS "${ui}/${name}.hpp" VERBATIM)
      target_sources(finput-settings PRIVATE "${moc}")
    endforeach()
    set(inc "${FINPUT_QT_SYSROOT}/include")
    target_include_directories(finput-settings SYSTEM PRIVATE "${inc}" "${inc}/qt6"
      "${inc}/qt6/QtCore" "${inc}/qt6/QtGui" "${inc}/qt6/QtWidgets")
    target_link_directories(finput-settings PRIVATE "${FINPUT_QT_SYSROOT}/lib")
    target_link_libraries(finput-settings PRIVATE Qt6Widgets Qt6Gui Qt6Core lua zip)
  else()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua>=5.4)
    pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
    set_target_properties(finput-settings PROPERTIES AUTOMOC ON)
    target_link_libraries(finput-settings PRIVATE Qt6::Widgets PkgConfig::LUA PkgConfig::LIBZIP)
  endif()
endif()

if(CMAKE_HOST_WIN32)
  set(installer_args "")
  if(FINPUT_WINDOWS_QT)
    if(CMAKE_CROSSCOMPILING)
      set(prefix "${FINPUT_QT_SYSROOT}")
    else()
      get_filename_component(bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
      get_filename_component(prefix "${bin}" DIRECTORY)
    endif()
    list(APPEND installer_args -QtPrefix "${prefix}")
    set(qt_target finput-settings)
    if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
      set(test_settings_args -NativeDir "$<TARGET_FILE_DIR:FinputEngine>" -QtPrefix "${prefix}"
        -ExpectedVersion "${PROJECT_VERSION}")
      if(FINPUT_WIN_ARM64)
        list(APPEND test_settings_args -Arm64)
      endif()
      add_test(NAME windows-settings COMMAND powershell.exe -NoProfile -NonInteractive
        -ExecutionPolicy Bypass -File "${stage}/scripts/Test-Settings.ps1" ${test_settings_args})
      set_tests_properties(windows-settings PROPERTIES TIMEOUT 180)
    endif()
  endif()
  if(FINPUT_HAS_TIP32)
    list(APPEND installer_args -RequireTip32)
  endif()
  if(FINPUT_WIN_ARM64)
    set(FINPUT_WINDOWS_X64_DIR "" CACHE PATH "Directory containing x64 tip64-x64.dll for ARM64X packaging")
    set(FINPUT_WINDOWS_X64_CXX "" CACHE FILEPATH "Optional x64 compiler for ARM64X wrapper")
    list(APPEND installer_args -Arm64 -CompilerArm64 "${CMAKE_CXX_COMPILER}")
    if(FINPUT_WINDOWS_X64_DIR)
      list(APPEND installer_args -X64NativeDir "${FINPUT_WINDOWS_X64_DIR}")
    endif()
    if(FINPUT_WINDOWS_X64_CXX)
      list(APPEND installer_args -Compiler64 "${FINPUT_WINDOWS_X64_CXX}")
    endif()
  endif()
  if(FINPUT_WINDOWS_QT)
    add_custom_target(windows-installer
      COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
        -File "${stage}/scripts/Build-Installer.ps1"
        ${installer_args} -NativeDir "$<TARGET_FILE_DIR:FinputEngine>" -Output "${PROJECT_BINARY_DIR}/FinputSetup.exe"
      DEPENDS ${qt_target} ${tip32_target} ${FINPUT_TIP_TARGET} FinputTheme FinputEngine finput-register
      BYPRODUCTS "${PROJECT_BINARY_DIR}/FinputSetup.exe"
      VERBATIM USES_TERMINAL)
  endif()
endif()

if(BUILD_TESTING)
  add_test(NAME windows-components COMMAND "${CMAKE_COMMAND}"
    "-DOBJDUMP=${CMAKE_OBJDUMP}" "-DTIP32_OBJDUMP=${FINPUT_MINGW32_OBJDUMP}"
    "-DBIN=$<TARGET_FILE_DIR:FinputEngine>"
    "-DSTAGE=${stage}" "-DRES=${PROJECT_SOURCE_DIR}/resources"
    "-DARCH=${FINPUT_WIN_ARCH}" "-DWITH_QT=${FINPUT_WINDOWS_QT}"
    "-DWITH_TIP32=${FINPUT_HAS_TIP32}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-build.cmake")
endif()
