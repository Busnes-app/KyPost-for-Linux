cmake_minimum_required(VERSION 3.21)
# VERSION is the single source of truth for the app version. It reaches C++
# as KYPOST_VERSION (a PUBLIC compile definition on kypostcore, set in
# core/CMakeLists.txt) and is currently consumed by the User-Agent header in
# core/net/HttpClient.cpp. Keep it in step with the <release> entries in
# packaging/flatpak/com.kysecurity.mail.metainfo.xml.in and with the release
# tag -- scripts/verify-version.sh enforces this in CI.
project(KyPost VERSION 0.6.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Warnings and hardening, applied to every target in the project.
#
# This code does raw EVP_* calls with manual length arithmetic
# (core/security/CredentialCipher.cpp), reinterpret_cast<quint32*> over
# QByteArray buffers, and indexes a function-pointer table by a value read
# out of the database (core/db/Database.cpp). Building that at default
# warning level is choosing not to know.
#
# Not -Werror: automoc/autorcc-generated translation units and Qt's own
# headers are outside this project's control, so a Qt point release could
# break the build for a warning nobody here can fix. CI runs the sanitizer
# job below instead, which catches the class of defect that actually
# matters here.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wshadow -Wnon-virtual-dtor -Woverloaded-virtual)
  # Hardening. _FORTIFY_SOURCE needs optimization to do anything and warns
  # noisily at -O0, so it is defined only for the configurations that carry
  # a -O flag; _GLIBCXX_ASSERTIONS is cheap enough to leave on everywhere and
  # turns container UB into an abort with a message.
  #
  # Named configurations, NOT "anything that is not Debug". An empty
  # CMAKE_BUILD_TYPE -- which is what `cmake -B build -S .` produces, i.e.
  # the documented build -- is not Debug, so the old guard defined
  # _FORTIFY_SOURCE=3 while compiling at -O0: fortification did nothing, and
  # every translation unit repeated glibc's "_FORTIFY_SOURCE requires
  # compiling with optimization (-O)" warning. The build commands in
  # docs/BUILDING.md and AGENTS.md now name RelWithDebInfo so the default
  # verification build is the hardened one.
  add_compile_options(-fstack-protector-strong -fno-common)
  add_compile_definitions(
    _GLIBCXX_ASSERTIONS
    $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:_FORTIFY_SOURCE=3>)
  add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()

# -DKYPOST_SANITIZE=ON builds everything (including the ctest targets) under
# ASan+UBSan. Not a default: it roughly triples test runtime and needs a
# matching libasan at runtime.
#
# Deliberately ASan+UBSan only, with no ThreadSanitizer option. TSan cannot
# produce a usable signal against an uninstrumented Qt -- every payload
# crossing a queued connection is reported as a race, and the suppression
# sets that quieten those also hide genuine ones. Measured numbers and the
# affinity check that replaces it are in docs/THREADING.md.
option(KYPOST_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# Where scripts/build-sqlcipher.sh installed SQLCipher.
#
# Empty means "no SQLCipher": the app builds and runs exactly as before,
# Database::open() refuses any request for an encrypted database rather than
# quietly opening a plaintext one, and the encryption tests report that they
# were not run instead of passing vacuously.
#
# Never resolved from the system paths. A find_library(NAMES sqlite3) with
# default paths would happily return the ordinary system SQLite, which
# accepts `PRAGMA key` and silently ignores it -- see Database::open() for
# what that costs. If it is not the copy we built, we do not want it.
set(KYPOST_SQLCIPHER_ROOT "" CACHE PATH "Prefix containing a SQLCipher built by scripts/build-sqlcipher.sh")

# A shipped build without SQLCipher is a plaintext mail cache, and nothing
# about it looks wrong: it builds, it runs, every test passes, and the
# encryption tests report a skip nobody reads. One dropped -D in a release or
# packaging job is all it takes. So an optimised build STOPS here instead.
#
# ALL THREE optimised types, not just Release. This check used to be
# STREQUAL "Release", which let RelWithDebInfo through -- and RelWithDebInfo
# is what this repo's own build/ directory was configured as: no SQLCipher,
# every encryption test quietly skipped, and CTest reporting "100% tests
# passed" over a suite that had not looked at encryption at all. A build type
# somebody picked because they wanted symbols is not a statement that they
# wanted plaintext mail.
#
# Debug and unspecified build types are left alone deliberately -- that is
# where somebody is working on something unrelated and has no reason to build
# SQLCipher first -- and an optimised build that really does mean it can say
# so with -DKYPOST_ALLOW_PLAINTEXT_DB=ON.
option(KYPOST_ALLOW_PLAINTEXT_DB "Permit an optimised build with no SQLCipher, which stores mail unencrypted" OFF)
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$"
    AND NOT KYPOST_SQLCIPHER_ROOT AND NOT KYPOST_ALLOW_PLAINTEXT_DB)
  message(FATAL_ERROR
    "${CMAKE_BUILD_TYPE} build with no SQLCipher: this binary would store the user's mail "
    "unencrypted on disk, and its encryption tests would skip rather than fail.\n"
    "  Build it:   ./scripts/build-sqlcipher.sh /tmp/sqlcipher\n"
    "  Point here: -DKYPOST_SQLCIPHER_ROOT=/tmp/sqlcipher\n"
    "If a plaintext build is genuinely what you want, say so: -DKYPOST_ALLOW_PLAINTEXT_DB=ON")
endif()
if(KYPOST_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

# Core-only builds libkypostcore and its tests, on Qt 6 or Qt 5.15: the
# separate Qt 5.15 Ubuntu Touch app shares core/. The app itself is Qt 6/KF6
# only, so the default build never looks for Qt 5.
option(KYPOST_CORE_ONLY "Build only libkypostcore and its tests, on Qt 6 or Qt 5.15" OFF)
if(KYPOST_CORE_ONLY)
  find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
  find_package(Qt${QT_VERSION_MAJOR} 5.15 REQUIRED COMPONENTS Core Network Sql Test)
else()
  set(QT_VERSION_MAJOR 6)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Core Network Sql Quick Qml QuickControls2 Test)
  find_package(KF6Kirigami REQUIRED)

  # Task 48: KI18n translation infrastructure. Found once here, same split as
  # KF6Kirigami above -- app/CMakeLists.txt links KF6::I18n/KF6::I18nQml
  # without a second find_package call, and po/CMakeLists.txt's ki18n_install()
  # call relies on KF6I18nMacros.cmake, which KF6I18nConfig.cmake includes
  # automatically as part of this find_package().
  find_package(KF6I18n REQUIRED)
endif()
message(STATUS "kypostcore: Qt ${Qt${QT_VERSION_MAJOR}Core_VERSION}")

# KY_BRAND=krotri|ky and the KY_BRAND_* values it selects, read from the
# vendored ky-ui brand config. Everything compiled in goes through kybrand.
include(packaging/brand/brand.cmake)
message(STATUS "brand: ${KY_BRAND} (${KY_BRAND_NAME})")
add_library(kybrand INTERFACE)
target_compile_definitions(kybrand INTERFACE
  KY_BRAND_KROTRI=${KY_BRAND_KROTRI}
  KY_BRAND_NAME="${KY_BRAND_NAME}"
  KY_BRAND_ACCOUNT_NAME="${KY_BRAND_ACCOUNT_NAME}"
  KY_BRAND_CALENDAR_NAME="${KY_BRAND_CALENDAR_NAME}"
  KY_BRAND_ENCRYPTED_SUBJECT="${KY_BRAND_ENCRYPTED_SUBJECT}"
  KY_BRAND_OPERATOR_LINE="${KY_BRAND_OPERATOR_LINE}"
  KY_BRAND_EULA_URL="${KY_BRAND_EULA_URL}"
  KY_BRAND_PRIVACY_URL="${KY_BRAND_PRIVACY_URL}")
# The brand's icon as Qt resources, for the app and every QML test harness.
set(KY_APPICON_QRC "${CMAKE_BINARY_DIR}/brand/appicon.qrc")
configure_file(app/resources/appicon.qrc.in "${KY_APPICON_QRC}" @ONLY)

add_subdirectory(core)
# libFuzzer targets for parsers of untrusted input; clang only. See fuzz/CMakeLists.txt.
option(KYPOST_FUZZ "Build the libFuzzer targets in fuzz/ (needs clang)" OFF)
if(KYPOST_FUZZ)
  add_subdirectory(fuzz)
endif()
if(NOT KYPOST_CORE_ONLY)
  add_subdirectory(app)
  add_subdirectory(po)
endif()
include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
