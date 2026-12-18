cmake_minimum_required(VERSION 3.16)

# CMP0156 (CMake 3.29+): De-duplicate link libraries on the final link line.
# Critical for iOS static Qt builds where duplicate framework references
# cause duplicate symbol errors (Qt bug QTBUG-135978, present since Qt 6.7.3).
if(POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
    set(QT_FORCE_CMP0156_TO_NEW ON CACHE BOOL
        "Force CMake policy CMP0156 to NEW behavior for Qt6")
endif()
if(IOS AND CMAKE_VERSION VERSION_LESS "3.29")
    message(FATAL_ERROR
        "iOS builds require CMake 3.29+ for link-library deduplication (CMP0156). "
        "Found CMake ${CMAKE_VERSION}."
    )
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" NYMEA_VERSION_LINES)
list(LENGTH NYMEA_VERSION_LINES NYMEA_VERSION_COUNT)
if(NOT NYMEA_VERSION_COUNT GREATER_EQUAL 1)
    message(FATAL_ERROR "version.txt must contain at least the application version")
endif()
list(GET NYMEA_VERSION_LINES 0 NYMEA_APP_VERSION)
if(NOT NYMEA_VERSION_COUNT GREATER_EQUAL 2)
    set(NYMEA_APP_REVISION "0")
else()
    list(GET NYMEA_VERSION_LINES 1 NYMEA_APP_REVISION)
endif()

project(nymea-app VERSION ${NYMEA_APP_VERSION} LANGUAGES CXX)

include(CTest)

if(IOS)
    enable_language(OBJCXX)
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(APPLICATION_NAME "nymea-app" CACHE STRING "Application name")
set(ORGANISATION_NAME "nymea" CACHE STRING "Organisation name")

option(NYMEA_ENABLE_ZEROCONF "Enable ZeroConf support" OFF)
option(NYMEA_USE_MATERIAL_ICONS "Use the Material icon set instead of Suru" OFF)
option(NYMEA_ENABLE_FIREBASE "Enable Firebase Cloud Messaging integration" ON)
# Controls only the phone's own NFC reader/writer (Qt6::Nfc, CoreNFC on iOS):
# scanning a tag's UID from within the RFID settings page, and the "Write NFC
# tag" assistant. It does NOT affect RFID tag management itself (adding/
# removing/enrolling tags), which talks to external RFID readers wired to the
# charger via the nymea backend over JSON-RPC and has no Qt6::Nfc dependency.
# Disable this when NFC hardware access is not needed, e.g. to avoid iOS
# provisioning profiles having to include the NFC Tag Reading capability and
# the com.apple.developer.nfc.readersession.formats entitlement.
option(NYMEA_ENABLE_PHONE_NFC "Enable using the phone's NFC reader/writer for RFID tag scanning and the Write NFC tag assistant" ON)
set(NYMEA_OVERLAY_PATH "" CACHE PATH "Optional overlay directory for branding")
# URL scheme that starts an isolated support session (e.g. "my-app" for
# my-app://connect?...). Empty disables the deep link handling. Overlays set it
# in their overlay-config.cmake.
set(NYMEA_DEEP_LINK_SCHEME "" CACHE STRING "URL scheme for support session deep links (empty = disabled)")
set(NYMEA_IOS_BUNDLE_IDENTIFIER "io.guh.nymeaApp" CACHE STRING "iOS bundle identifier")
set(NYMEA_IOS_TEAM_ID "" CACHE STRING "Apple Development Team ID")
set(NYMEA_IOS_PROVISIONING_PROFILE "" CACHE STRING "iOS provisioning profile specifier")

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Network
    Qml
    Quick
    QuickControls2
    Svg
    WebSockets
    Bluetooth
    Charts
    LinguistTools
)

# See NYMEA_ENABLE_PHONE_NFC comment above for what this gates.
if(NYMEA_ENABLE_PHONE_NFC)
    find_package(Qt6 REQUIRED COMPONENTS Nfc)
endif()

find_package(OpenSSL QUIET)

set(APP_VERSION ${NYMEA_APP_VERSION})
set(APP_REVISION ${NYMEA_APP_REVISION})

# Allow the overlay to override APP_VERSION/APP_REVISION before any platform
# packaging step consumes them.
if(NYMEA_OVERLAY_PATH AND EXISTS "${NYMEA_OVERLAY_PATH}/overlay-config.cmake")
    include("${NYMEA_OVERLAY_PATH}/overlay-config.cmake")
endif()

if(ANDROID)
    include(FetchContent)
    FetchContent_Declare(
        android_openssl
        DOWNLOAD_EXTRACT_TIMESTAMP true
        # Consolinno fork: rebuilds ssl_3 against OpenSSL 3.5.9 (LTS) since
        # KDAB upstream still ships the EOL'd OpenSSL 3.1.8. Pinned to a
        # commit (not a branch) for reproducible builds.
        URL https://github.com/ConsolinnoEnergy/android_openssl/archive/bfd9a207c018e5ec0c1f817490fca03fe550085a.zip
    )
    FetchContent_MakeAvailable(android_openssl)
    include(${android_openssl_SOURCE_DIR}/android_openssl.cmake)

    set(NYMEA_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_SOURCE_DIR}/packaging/android" CACHE PATH "Android packaging directory")

    set(_nymea_app_root_property "nymeaAppRoot=${CMAKE_SOURCE_DIR}")
    if(NYMEA_ENABLE_FIREBASE)
        set(_nymea_firebase_property "useFirebase=true")
    else()
        set(_nymea_firebase_property "useFirebase=false")
    endif()

    # Forward the (potentially overlay-overridden) version to the gradle build
    # so AndroidManifest's versionName/versionCode reflect the overlay's
    # version.txt rather than nymea-app's upstream version.txt.
    set(_nymea_app_version_property "nymeaAppVersion=${APP_VERSION}")
    set(_nymea_app_version_code_property "nymeaAppVersionCode=${APP_REVISION}")

    file(WRITE "${NYMEA_ANDROID_PACKAGE_SOURCE_DIR}/nymeaapp.properties"
        "${_nymea_app_root_property}\n${_nymea_firebase_property}\n${_nymea_app_version_property}\n${_nymea_app_version_code_property}\n")
    file(WRITE "${NYMEA_ANDROID_PACKAGE_SOURCE_DIR}/version.txt"
        "${APP_VERSION}\n${APP_REVISION}\n")

    add_link_options("-Wl,-z,max-page-size=16384")
endif()

if(NOT NYMEA_DEEP_LINK_SCHEME MATCHES "^([a-z][a-z0-9+.-]*)?$")
    message(FATAL_ERROR "NYMEA_DEEP_LINK_SCHEME '${NYMEA_DEEP_LINK_SCHEME}' is not a valid lowercase URL scheme")
endif()

# Make config.h available to all targets
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/config.h.in ${CMAKE_BINARY_DIR}/config.h @ONLY)

# Common warning flags
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-Wall)
    if(UNIX AND NOT APPLE)
        add_compile_options(-Wno-deprecated-declarations -Wno-deprecated-copy)
    endif()
endif()

if(MSVC)
    add_compile_options(/FS)
endif()

if(NYMEA_ENABLE_ZEROCONF AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/QtZeroConf/CMakeLists.txt")
    add_subdirectory(QtZeroConf)
endif()

add_subdirectory(libnymea-app)
add_subdirectory(experiences)
add_subdirectory(nymea-app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
