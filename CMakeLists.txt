cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" FINPUT_VERSION LIMIT_COUNT 1)
string(STRIP "${FINPUT_VERSION}" FINPUT_VERSION)
project(finput VERSION ${FINPUT_VERSION} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(GNUInstallDirs)
include(CTest)
set(FINPUT_SETTINGS_SOURCES
    ${PROJECT_SOURCE_DIR}/settings/CandidateCard.cpp
    ${PROJECT_SOURCE_DIR}/settings/SeasonalEffect.cpp
    ${PROJECT_SOURCE_DIR}/settings/Theme.cpp
    ${PROJECT_SOURCE_DIR}/settings/Theme.hpp
    ${PROJECT_SOURCE_DIR}/settings/ThemeLua.cpp
    ${PROJECT_SOURCE_DIR}/settings/ThemePlugin.cpp
    ${PROJECT_SOURCE_DIR}/settings/Widgets.cpp
    ${PROJECT_SOURCE_DIR}/settings/Widgets.hpp
    ${PROJECT_SOURCE_DIR}/settings/SettingsWindow.cpp
    ${PROJECT_SOURCE_DIR}/settings/SettingsWindow.hpp)
if(BUILD_TESTING)
  add_executable(composition-test tests/composition.cpp)
  target_include_directories(composition-test PRIVATE core)
  if(WIN32)
    target_include_directories(composition-test PRIVATE platforms/windows/third_party)
    target_link_options(composition-test PRIVATE -static)
  endif()
  if(NOT CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR)
    add_test(NAME composition COMMAND composition-test)
  endif()
endif()
if(WIN32)
  enable_language(C RC)
  add_subdirectory(platforms/windows)
  return()
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(RIME REQUIRED IMPORTED_TARGET rime>=1.11)
pkg_check_modules(OPENCC REQUIRED IMPORTED_TARGET opencc)
set(FINPUT_LUA "lua" CACHE STRING "Lua pkg-config module matching librime-lua")
pkg_check_modules(LUA REQUIRED IMPORTED_TARGET ${FINPUT_LUA}>=5.4)
if(BUILD_TESTING)
  target_link_libraries(composition-test PRIVATE PkgConfig::RIME)
endif()
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
add_library(finput-config STATIC core/settings.cpp)
set_target_properties(finput-config PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(finput-config PUBLIC core)
add_library(finput-core core/engine.cpp)
target_include_directories(finput-core PUBLIC core)
target_link_libraries(finput-core PUBLIC finput-config PRIVATE PkgConfig::RIME)
add_executable(finput-cli platforms/linux/main.cpp)
# dladdr(&model::start) must resolve the model library, not a PLT stub in the CLI.
target_compile_options(finput-cli PRIVATE -fPIC)
target_compile_definitions(finput-cli PRIVATE FINPUT_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/finput")
target_link_libraries(finput-cli PRIVATE finput-core)
target_sources(finput-cli PRIVATE platforms/linux/worker.cpp)
add_library(finput-channel STATIC platforms/linux/channel.cpp)
set_target_properties(finput-channel PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(finput-channel PUBLIC core platforms/linux)
target_compile_definitions(finput-channel PRIVATE FINPUT_ENGINE_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-engine")
find_package(Fcitx5Core 5.1 REQUIRED)
add_library(finput MODULE platforms/linux/fcitx5/addon.cpp)
target_compile_definitions(finput PRIVATE
  FINPUT_VOICE_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-voice"
  FINPUT_ASR_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-asr")
install(PROGRAMS scripts/auto-update.py DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME finput-update COMPONENT candidate-update)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/finput-version" "v${PROJECT_VERSION}\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/finput-version" DESTINATION ${CMAKE_INSTALL_DATADIR}/finput COMPONENT candidate-update)
add_executable(finput-asr platforms/linux/asr.cpp)
target_include_directories(finput-asr PRIVATE core platforms/linux third_party/sherpa-onnx)
target_compile_definitions(finput-asr PRIVATE
  FINPUT_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/finput"
  FINPUT_POPUP_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-candidates")
target_link_libraries(finput-asr PRIVATE finput-config PkgConfig::OPENCC PkgConfig::LUA ${CMAKE_DL_LIBS})
install(TARGETS finput-asr RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT candidate-update)
install(FILES resources/dicts/finput_zh_it.dict.yaml resources/voice_models.json DESTINATION ${CMAKE_INSTALL_DATADIR}/finput COMPONENT candidate-update)
configure_file(platforms/linux/finput-voice finput-voice COPYONLY)
configure_file(resources/voice_models.json voice_models.json COPYONLY)
install(PROGRAMS platforms/linux/finput-voice DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT candidate-update)
target_link_libraries(finput PRIVATE Fcitx5::Core finput-channel finput-config)
set(CONF platforms/linux/fcitx5)
foreach(kind addon inputmethod)
  configure_file(${CONF}/${kind}.conf share/fcitx5/${kind}/finput.conf @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/share/fcitx5/${kind}/finput.conf DESTINATION ${CMAKE_INSTALL_DATADIR}/fcitx5/${kind})
endforeach()
foreach(lang ja en)
  configure_file(${CONF}/inputmethod-${lang}.conf share/fcitx5/inputmethod/finput-${lang}.conf COPYONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/share/fcitx5/inputmethod/finput-${lang}.conf DESTINATION ${CMAKE_INSTALL_DATADIR}/fcitx5/inputmethod)
endforeach()
if(BUILD_TESTING)
  add_test(NAME auto-update COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/auto_update.py)
  add_test(NAME omarchy-theme COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/omarchy_theme.py)
  add_test(NAME rollback COMMAND bash ${CMAKE_SOURCE_DIR}/tests/rollback.sh)
  add_test(NAME quality-corpora COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/quality/check_splits.py)
  add_executable(fcitx-test tests/fcitx.cpp)
  target_link_libraries(fcitx-test PRIVATE Fcitx5::Core)
  target_include_directories(fcitx-test PRIVATE core platforms/linux)
  add_executable(voice-core-test tests/voice_core.cpp)
  target_include_directories(voice-core-test PRIVATE core platforms/linux)
  target_compile_definitions(voice-core-test PRIVATE FINPUT_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/finput")
  target_link_libraries(voice-core-test PRIVATE finput-config PkgConfig::OPENCC)
  add_test(NAME voice-core COMMAND voice-core-test)
  add_test(NAME voice COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/voice.py $<TARGET_FILE:fcitx-test>
    ${CMAKE_SOURCE_DIR}/platforms/linux/finput-voice)
  add_test(NAME fcitx COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test>)
endif()

set(FINPUT_RIME_DIR "/usr/share/rime-data" CACHE PATH "Rime prelude and rime-ice data")
set(FINPUT_FULL_DATA "" CACHE PATH "Optional original prepared Finput data")
if(FINPUT_FULL_DATA)
  file(GLOB full_inputs CONFIGURE_DEPENDS "${FINPUT_FULL_DATA}/*")
  set(full_options --full "${FINPUT_FULL_DATA}")
endif()
file(GLOB_RECURSE inputs CONFIGURE_DEPENDS resources/lua/*.lua resources/schemas/*.yaml resources/dicts/*)
add_custom_command(OUTPUT data.stamp
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/prepare.py"
    --out "${CMAKE_BINARY_DIR}/data" --system "${FINPUT_RIME_DIR}" ${full_options}
  COMMAND ${CMAKE_COMMAND} -E touch data.stamp
  DEPENDS tools/prepare.py tools/full.py tools/sources.json ${full_inputs} resources/finput_options.yaml ${inputs} CMakeCache.txt
  VERBATIM)
add_custom_target(finput-data ALL DEPENDS data.stamp)
add_dependencies(finput-cli finput-data)
add_dependencies(finput finput-cli)
install(TARGETS finput LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/fcitx5 COMPONENT candidate-update)
install(TARGETS finput-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT candidate-update)
install(FILES
  resources/lua/finput_context.lua resources/lua/finput_memory.lua resources/lua/finput_user.lua
  resources/lua/finput_words.lua
  resources/lua/finput_ja_mixed.lua resources/lua/finput_zh_mixed.lua
  resources/lua/finput_japanese.lua resources/lua/finput_raw.lua
  resources/lua/finput_segments.lua resources/lua/finput_studio_decode.lua
  resources/lua/finput_zh_lm.lua resources/lua/finput_zh_correction.lua
  resources/lua/finput_ja_lm.lua
  resources/lua/finput_punctuation.lua
  DESTINATION ${CMAKE_INSTALL_DATADIR}/finput/lua COMPONENT candidate-update)
file(CREATE_LINK finput-cli "${CMAKE_BINARY_DIR}/finput-engine" SYMBOLIC)
install(FILES "${CMAKE_BINARY_DIR}/finput-engine" DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${CMAKE_BINARY_DIR}/data/ DESTINATION ${CMAKE_INSTALL_DATADIR}/finput
  PATTERN "*.dict.yaml" EXCLUDE PATTERN "user.yaml" EXCLUDE)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finput)
install(DIRECTORY resources/ DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finput
        FILES_MATCHING PATTERN "*LICENSE*" PATTERN "*NOTICE*")
if(BUILD_TESTING)
  add_dependencies(fcitx-test finput)
  add_test(NAME cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/cli.py $<TARGET_FILE:finput-cli>)
endif()
if(BUILD_TESTING)
  add_test(NAME management COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/management.py $<TARGET_FILE:finput-cli>)
  add_executable(worker-test tests/worker.cpp)
  target_link_libraries(worker-test PRIVATE finput-channel)
  add_dependencies(worker-test finput-cli)
  add_test(NAME worker COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:worker-test>)
  add_executable(latency-test tests/latency.cpp)
  target_link_libraries(latency-test PRIVATE finput-channel)
  add_dependencies(latency-test finput-cli)
  add_test(NAME latency COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:latency-test>)
endif()

add_library(finput-model SHARED core/model/ja_lm.cpp)
target_link_libraries(finput-model PRIVATE PkgConfig::LUA)
target_link_libraries(finput-cli PRIVATE finput-model)
set_target_properties(finput-cli PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/finput")
install(TARGETS finput-model LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/finput)
if(BUILD_TESTING)
  add_executable(model-test tests/model.cpp)
  target_include_directories(model-test PRIVATE core)
  target_link_libraries(model-test PRIVATE finput-model PkgConfig::LUA)
  add_test(NAME models COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/model.py
    $<TARGET_FILE:model-test> $<TARGET_FILE:finput-model> $<TARGET_FILE:finput-cli>)
endif()
if(BUILD_TESTING)
  add_test(NAME resources COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/resources.py "${FINPUT_RIME_DIR}")
endif()

find_package(Qt6 COMPONENTS Widgets QUIET)
pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
if(Qt6Widgets_FOUND)
  find_package(Qt6 REQUIRED COMPONENTS DBus)
  list(APPEND FINPUT_SETTINGS_SOURCES
    platforms/linux/GnomeAppearance.hpp
    settings/ImmersiveWindow.cpp
    settings/ImmersiveWindow.hpp
    platforms/linux/settings_backend.cpp)
  add_executable(finput-settings
    settings/main.cpp
    ${FINPUT_SETTINGS_SOURCES})
  set_target_properties(finput-settings PROPERTIES AUTOMOC ON)
  target_include_directories(finput-settings PRIVATE settings)
  target_compile_definitions(finput-settings PRIVATE FINPUT_VERSION="${PROJECT_VERSION}")
  target_link_libraries(finput-settings PRIVATE finput-config Qt6::DBus Qt6::Widgets PkgConfig::LUA PkgConfig::LIBZIP)
  install(TARGETS finput-settings RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT candidate-update)
  install(FILES platforms/linux/finput-settings.desktop
          DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
          COMPONENT candidate-update)
  install(FILES platforms/linux/finput-theme.xml
          DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages
          COMPONENT candidate-update)
  if(BUILD_TESTING)
    add_executable(settings-test
      tests/settings.cpp
      ${FINPUT_SETTINGS_SOURCES})
    set_target_properties(settings-test PROPERTIES AUTOMOC ON)
    target_compile_definitions(settings-test PRIVATE FINPUT_VERSION="${PROJECT_VERSION}")
    target_include_directories(settings-test PRIVATE settings)
    target_link_libraries(settings-test PRIVATE finput-core finput-config Qt6::DBus Qt6::Widgets PkgConfig::LUA PkgConfig::LIBZIP)
    add_dependencies(settings-test finput-data finput-cli)
    add_test(NAME immersive-addon COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> immersive)
    add_test(NAME settings COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
      $<TARGET_FILE:settings-test>)
  endif()
endif()

if(BUILD_TESTING AND FINPUT_FULL_DATA
    AND EXISTS "${FINPUT_FULL_DATA}/finput-zh-v1.safetensors"
    AND EXISTS "${FINPUT_FULL_DATA}/finput-zh-rerank-v1.safetensors"
    AND EXISTS "${FINPUT_FULL_DATA}/finput-ja-v1.bin"
    AND EXISTS "${FINPUT_FULL_DATA}/finput-ja-s9.bin")
  add_executable(ranking-test tests/quality/ranking.cpp)
  target_link_libraries(ranking-test PRIVATE finput-core finput-model PkgConfig::RIME)
  add_dependencies(ranking-test finput-data)
  set(quality_dir "${CMAKE_SOURCE_DIR}/tests/quality")
  set(isolated_python ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py ${Python3_EXECUTABLE})
  add_test(NAME learning COMMAND ${isolated_python} ${quality_dir}/learning.py $<TARGET_FILE:finput-cli>)
  add_test(NAME segmentation COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    $<TARGET_FILE:ranking-test> $<TARGET_FILE:finput-model> segmentation)
  add_test(NAME sentences COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    $<TARGET_FILE:ranking-test> $<TARGET_FILE:finput-model> sentences)
  set(replay ${isolated_python} ${quality_dir}/ranking.py $<TARGET_FILE:ranking-test> $<TARGET_FILE:finput-model>)
  add_test(NAME ranking COMMAND ${replay} ranking)
  set_tests_properties(ranking PROPERTIES TIMEOUT 90 ENVIRONMENT "FINPUT_TEST_TIMEOUT=80")
  foreach(split development validation blind)
    add_custom_target(quality-${split}
      COMMAND ${CMAKE_COMMAND} -E env FINPUT_TEST_TIMEOUT=1200 ${replay} ${split}
      DEPENDS ranking-test USES_TERMINAL VERBATIM)
  endforeach()
endif()

if(Qt6Widgets_FOUND)
  qt6_add_resources(mode_icons resources/modes/icons.qrc)
  add_executable(finput-candidates ${mode_icons} platforms/linux/candidate.cpp settings/CandidateCard.cpp settings/SeasonalEffect.cpp settings/Theme.cpp settings/ThemeLua.cpp settings/ThemePlugin.cpp)
  set_target_properties(finput-candidates PROPERTIES AUTOMOC ON)
  target_sources(finput-candidates PRIVATE platforms/linux/ShellPanel.hpp platforms/linux/GnomeAppearance.hpp)
  target_include_directories(finput-candidates PRIVATE settings)
  target_link_libraries(finput-candidates PRIVATE Qt6::DBus finput-config Qt6::Widgets PkgConfig::LUA PkgConfig::LIBZIP)
  find_package(LayerShellQt QUIET)
  if(LayerShellQt_FOUND)
    target_compile_definitions(finput-candidates PRIVATE FINPUT_LAYER)
    target_link_libraries(finput-candidates PRIVATE LayerShellQt::Interface)
  endif()
  target_compile_definitions(finput PRIVATE
    FINPUT_POPUP_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-candidates"
    FINPUT_SETTINGS_PATH="${CMAKE_INSTALL_FULL_BINDIR}/finput-settings")
  add_dependencies(finput finput-candidates)
  install(TARGETS finput-candidates RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT candidate-update)
endif()
if(BUILD_TESTING AND Qt6Widgets_FOUND)
  add_executable(popup-test ${mode_icons} tests/popup.cpp settings/CandidateCard.cpp settings/SeasonalEffect.cpp settings/Theme.cpp settings/ThemeLua.cpp settings/ThemePlugin.cpp)
  set_target_properties(popup-test PROPERTIES AUTOMOC ON)
  target_sources(popup-test PRIVATE platforms/linux/ShellPanel.hpp platforms/linux/GnomeAppearance.hpp)
  target_include_directories(popup-test PRIVATE settings platforms/linux)
  target_link_libraries(popup-test PRIVATE Qt6::DBus finput-core Qt6::Widgets PkgConfig::LUA PkgConfig::LIBZIP)
  if(LayerShellQt_FOUND)
    target_compile_definitions(popup-test PRIVATE FINPUT_LAYER)
    target_link_libraries(popup-test PRIVATE LayerShellQt::Interface)
  endif()
  add_dependencies(popup-test finput-data)
  add_test(NAME mode-icons COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> modes)
  add_test(NAME gnome-panel COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> gnome)
  add_test(NAME gnome-custom COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> gnome-custom)
  add_test(NAME gnome-client COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> gnome-client)
  add_test(NAME gnome-xwayland COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> gnome-xwayland)
  add_test(NAME popup-addon COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:fcitx-test> popup)
  find_program(DBUS_RUN_SESSION dbus-run-session)
  if(DBUS_RUN_SESSION)
    add_test(NAME gnome-position COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
      ${DBUS_RUN_SESSION} -- $<TARGET_FILE:popup-test> --gnome-position)
  endif()
  add_test(NAME popup COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py $<TARGET_FILE:popup-test>)
  add_test(NAME candidates-display COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/isolated.py
    ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/candidates_display.py $<TARGET_FILE:finput-candidates>)
endif()

# Fcitx exposes its input-method object via a version-specific C++ wrapper.
# On other versions leave native Wayland positioning to ClassicUI.
if(Qt6Widgets_FOUND AND Fcitx5Core_VERSION VERSION_EQUAL "5.1.24")
  pkg_check_modules(WL IMPORTED_TARGET wayland-client>=1.23)
  find_program(WL_SCANNER wayland-scanner)
  find_package(Fcitx5ModuleWayland QUIET)
  if(WL_FOUND AND WL_SCANNER AND Fcitx5ModuleWayland_FOUND)
    enable_language(C)
    set(im_dir "${CMAKE_SOURCE_DIR}/third_party/fcitx-wayland")
    set(xml "${im_dir}/input-method-unstable-v2.xml")
    set(header "${CMAKE_BINARY_DIR}/wayland-input-method-unstable-v2-client-protocol.h")
    set(protocol "${CMAKE_BINARY_DIR}/input-method-v2.c")
    add_custom_command(OUTPUT "${header}" "${protocol}"
      COMMAND "${WL_SCANNER}" client-header "${xml}" "${header}"
      COMMAND "${WL_SCANNER}" private-code "${xml}" "${protocol}"
      DEPENDS "${xml}" VERBATIM)
    target_sources(finput PRIVATE "${header}" "${protocol}" platforms/linux/fcitx5/nativepopup.cpp)
    target_include_directories(finput PRIVATE "${CMAKE_BINARY_DIR}" "${im_dir}")
    target_link_libraries(finput PRIVATE PkgConfig::WL Fcitx5::Module::Wayland)
    target_compile_definitions(finput PRIVATE FINPUT_NATIVE_POPUP)
    install(DIRECTORY "${im_dir}/" DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finput/fcitx-wayland)
  endif()
endif()

if(FINPUT_PACKAGE_FORMAT)
  include(packaging/linux/package.cmake)
endif()
