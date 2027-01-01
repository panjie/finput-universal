if(NOT FINPUT_FULL_DATA OR NOT TARGET finput-settings OR NOT TARGET finput-candidates)
  message(FATAL_ERROR "Distribution packages require full data and Qt 6 Widgets")
endif()

set(CPACK_GENERATOR "${FINPUT_PACKAGE_FORMAT}")
set(CPACK_PACKAGE_NAME fcitx5-finput)
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "Pan Jie <panjie@gmail.com>")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/panjie/finput-universal")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Chinese and Japanese input method for Fcitx5 with local language models")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_PACKAGE_RELOCATABLE OFF)
set(CPACK_STRIP_FILES ON)

if(FINPUT_PACKAGE_FORMAT STREQUAL "DEB")
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_RELEASE "1")
  set(CPACK_DEBIAN_PACKAGE_SECTION utils)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "fcitx5, librime-plugin-lua, python3")
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "pipewire-bin, qt6-wayland")
elseif(FINPUT_PACKAGE_FORMAT STREQUAL "RPM")
  install(PROGRAMS packaging/linux/finput-gnome DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(DIRECTORY platforms/linux/fcitx5/themes/finput
          DESTINATION ${CMAKE_INSTALL_DATADIR}/fcitx5/themes)
  install(DIRECTORY platforms/linux/gnome/finput-position@finput
          DESTINATION ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions)
  set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
  set(CPACK_RPM_SPEC_MORE_DEFINE "%define _binary_payload w7.zstdio")
  set(CPACK_RPM_PACKAGE_RELEASE "2")
  set(CPACK_RPM_PACKAGE_RELEASE_DIST ON)
  set(CPACK_RPM_PACKAGE_LICENSE "Apache-2.0 AND LicenseRef-Finput-Resources")
  set(CPACK_RPM_PACKAGE_REQUIRES "fcitx5, librime-lua, python3, /usr/bin/busctl")
  # Fedora splits the input method frontends per toolkit; without one of them
  # Qt and GTK applications never hand keystrokes to Fcitx5. Qt5 stays a
  # suggestion because it would pull a second Qt stack onto Qt 6 only systems.
  set(CPACK_RPM_PACKAGE_RECOMMENDS "fcitx5-qt6, fcitx5-gtk3, fcitx5-gtk4, fcitx5-autostart, fcitx5-configtool")
  set(CPACK_RPM_PACKAGE_SUGGESTS "fcitx5-qt5")
  set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
      /usr/share/gnome-shell /usr/share/gnome-shell/extensions
      /usr/lib64/fcitx5 /usr/share/fcitx5 /usr/share/fcitx5/addon
      /usr/share/fcitx5/inputmethod /usr/share/fcitx5/themes /usr/share/applications
      /usr/share/mime /usr/share/mime/packages /usr/share/licenses)
else()
  message(FATAL_ERROR "Expected FINPUT_PACKAGE_FORMAT=DEB or RPM")
endif()
include(CPack)
