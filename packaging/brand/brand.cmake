# The product's display names, read from the brand config vendored from ky-ui.
#
# brand.json and brand-build.json are copies of ky-ui 86e6249 (src/brand-krotri.json
# and its generator output), with strings.operatorLine from ky-ui 0.19.1. Refresh both together:
#   cp <ky-ui>/src/brand-krotri.json packaging/brand/brand.json
#   node <ky-ui>/scripts/brand.mjs packaging/brand/brand.json > packaging/brand/brand-build.json
#
# Only display text comes from here. The app ID, D-Bus name, binary, desktop-entry
# ID, the KyPost.notifyrc filename and setApplicationName() are identifiers and
# stay as they are (ctest BrandIdentity, tests/BrandIdentity.cmake, pins them).
#
# include()d by the top-level CMakeLists.txt. Also runs as a script, so CI can
# validate the configured metadata without building:
#   cmake -DKY_BRAND_OUT=<dir> -P packaging/brand/brand.cmake
# With -DPAGES_URL=... -DREPOSITORY=... it also writes the Flatpak channel page.
file(READ "${CMAKE_CURRENT_LIST_DIR}/brand-build.json" _ky_brand_build)
file(READ "${CMAKE_CURRENT_LIST_DIR}/brand.json" _ky_brand)
string(JSON KY_BRAND_NAME GET "${_ky_brand_build}" products kypost native name)
string(JSON KY_BRAND_LAUNCHER_LABEL GET "${_ky_brand_build}" products kypost native launcherLabel)
string(JSON KY_BRAND_CALENDAR_NAME GET "${_ky_brand_build}" products kycalendar native name)
string(JSON KY_BRAND_ENCRYPTED_SUBJECT GET "${_ky_brand_build}" strings encryptedMailSubject)
string(JSON KY_BRAND_OPERATOR GET "${_ky_brand}" operator)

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
