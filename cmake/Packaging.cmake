if(NOT NOTAKER_GUI)
  return()
endif()

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/notaker")
install(FILES "${PROJECT_SOURCE_DIR}/vendor/rummage/LICENSE"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/notaker" RENAME Rummage-LICENSE)
install(FILES "${PROJECT_SOURCE_DIR}/THIRD_PARTY.md"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/notaker")

set(CPACK_PACKAGE_NAME "notaker")
set(CPACK_PACKAGE_VENDOR "barrulus")
set(CPACK_PACKAGE_CONTACT "barrulus <b@rry.im>")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native local-first notebook and journal for Linux/Wayland")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/barrulus/notaker")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_PACKAGE_RELOCATABLE OFF)
set(CPACK_GENERATOR "TGZ")

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "editors")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "fonts-dejavu-core")

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE "MIT")
set(CPACK_RPM_PACKAGE_AUTOREQPROV ON)
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
  "/usr/share/applications" "/usr/share/icons" "/usr/share/icons/hicolor"
  "/usr/share/icons/hicolor/scalable" "/usr/share/icons/hicolor/scalable/apps"
  "/usr/share/licenses")

configure_file("${PROJECT_SOURCE_DIR}/packaging/arch/PKGBUILD.in"
  "${PROJECT_BINARY_DIR}/arch/PKGBUILD" @ONLY)
include(CPack)
