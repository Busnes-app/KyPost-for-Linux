# The build's brand: KY_BRAND=krotri (hosted, the default) or ky (self-hosted).
#
# brand.json (Ky) and brand-krotri.json are verbatim copies from ky-ui a24f350.
# Refresh both together:
#   git -C <ky-ui> show origin/main:src/brand.json > packaging/brand/brand.json
#   git -C <ky-ui> show origin/main:src/brand-krotri.json > packaging/brand/brand-krotri.json
#
# The brand picks display text, the default theme pair (Heather or Busnes), the
# icon, the legal links and the built-in host. The app ID, D-Bus name, binary,
# desktop-entry ID, the KyPost.notifyrc filename and setApplicationName() are
# identifiers and never change with it (ctest BrandIdentity,
# tests/BrandIdentity.cmake, pins them).
#
# include()d by the top-level CMakeLists.txt. Also runs as a script, so CI can
# validate the configured metadata without building:
#   cmake -DKY_BRAND_OUT=<dir> [-DKY_BRAND=ky] -P packaging/brand/brand.cmake
# With -DPAGES_URL=... -DREPOSITORY=... it also writes the Flatpak channel page.
if(NOT CMAKE_SCRIPT_MODE_FILE)
  set(KY_BRAND krotri CACHE STRING "Product brand: krotri (hosted) or ky (self-hosted)")
  set_property(CACHE KY_BRAND PROPERTY STRINGS krotri ky)
elseif(NOT DEFINED KY_BRAND)
  set(KY_BRAND krotri)
endif()
if(KY_BRAND STREQUAL "krotri")
  set(KY_BRAND_KROTRI 1)
  set(_ky_brand_file "${CMAKE_CURRENT_LIST_DIR}/brand-krotri.json")
elseif(KY_BRAND STREQUAL "ky")
  set(KY_BRAND_KROTRI 0)
  set(_ky_brand_file "${CMAKE_CURRENT_LIST_DIR}/brand.json")
else()
  message(FATAL_ERROR "KY_BRAND must be krotri or ky, not '${KY_BRAND}'")
endif()
if(NOT CMAKE_SCRIPT_MODE_FILE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ky_brand_file}")
endif()

file(READ "${_ky_brand_file}" _ky_brand)
string(JSON KY_BRAND_NAME GET "${_ky_brand}" products kypost name)
string(JSON KY_BRAND_LAUNCHER_LABEL GET "${_ky_brand}" products kypost launcherLabel)
string(JSON KY_BRAND_ACCOUNT_NAME GET "${_ky_brand}" products kyidentity name)
string(JSON KY_BRAND_CALENDAR_NAME GET "${_ky_brand}" products kycalendar name)
string(JSON KY_BRAND_ENCRYPTED_SUBJECT GET "${_ky_brand}" strings encryptedMailSubject)
string(JSON KY_BRAND_OPERATOR_LINE GET "${_ky_brand}" strings operatorLine)
string(JSON KY_BRAND_OPERATOR GET "${_ky_brand}" operator)
if(KY_BRAND_OPERATOR STREQUAL "")
  # Self-hosted builds have no operator; AppStream still needs a developer name.
  string(JSON KY_BRAND_OPERATOR GET "${_ky_brand}" technology)
endif()
# Ky has no legal block: the links are empty and the footer shows the line alone.
string(JSON KY_BRAND_EULA_URL ERROR_VARIABLE _ky_no_eula GET "${_ky_brand}" legal eula)
string(JSON KY_BRAND_PRIVACY_URL ERROR_VARIABLE _ky_no_privacy GET "${_ky_brand}" legal privacy)
if(_ky_no_eula)
  set(KY_BRAND_EULA_URL "")
endif()
if(_ky_no_privacy)
  set(KY_BRAND_PRIVACY_URL "")
endif()

# The icon set, one per brand, installed under the same names.
if(KY_BRAND_KROTRI)
  set(KY_BRAND_ICON_DIR "${CMAKE_CURRENT_LIST_DIR}/../flatpak/icons-krotri")
else()
  set(KY_BRAND_ICON_DIR "${CMAKE_CURRENT_LIST_DIR}/../flatpak/icons")
endif()

set(_ky_flatpak "${CMAKE_CURRENT_LIST_DIR}/../flatpak")
function(ky_brand_configure out)
  configure_file("${_ky_flatpak}/com.kysecurity.mail.desktop.in" "${out}/com.kysecurity.mail.desktop" @ONLY)
  configure_file("${_ky_flatpak}/com.kysecurity.mail.metainfo.xml.in" "${out}/com.kysecurity.mail.metainfo.xml" @ONLY)
  configure_file("${_ky_flatpak}/KyPost.notifyrc.in" "${out}/KyPost.notifyrc" @ONLY)
  if(DEFINED PAGES_URL)
    configure_file("${_ky_flatpak}/site/index.html.in" "${out}/index.html" @ONLY)
  endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
  ky_brand_configure("${KY_BRAND_OUT}")
endif()
