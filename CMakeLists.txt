cmake_minimum_required(VERSION 3.21)
project(rewtf VERSION 0.3.0 LANGUAGES C CXX)

# The prebuilt SDK is release-only, and creact.hpp passes std:: types across the
# DLL boundary, so a Debug build (different CRT) would crash.
if (CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES Release RelWithDebInfo CACHE STRING "" FORCE)
elseif (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
elseif (CMAKE_BUILD_TYPE STREQUAL "Debug")
    message(FATAL_ERROR "Use Release or RelWithDebInfo: the creact SDK has no debug build")
endif ()

find_package(creact CONFIG REQUIRED PATHS "${CMAKE_CURRENT_SOURCE_DIR}" NO_DEFAULT_PATH)

# Microsoft's WebView2 SDK, pinned by checksum. Shows the HTML of a mail.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)
FetchContent_Declare(webview2
        URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4443.33/microsoft.web.webview2.1.0.4443.33.nupkg
        URL_HASH SHA256=a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b
        DOWNLOAD_NAME webview2.zip)
FetchContent_MakeAvailable(webview2)

# Accounts, synchronisation and the local mail database. Knows nothing about the UI.
add_library(mail STATIC
        host/mail/account_sync.cpp host/mail/compose.cpp host/mail/outbox.cpp host/mail/dav.cpp host/mail/discovery.cpp host/mail/engine.cpp host/mail/http.cpp host/mail/ics.cpp host/mail/imap.cpp
        host/mail/mail_json.cpp host/mail/mime.cpp host/mail/secret.cpp host/mail/oauth.cpp host/mail/organizer.cpp host/mail/pop3.cpp host/mail/sieve.cpp host/mail/planner_sync.cpp host/mail/planner.cpp host/mail/contact_files.cpp host/mail/pst.cpp host/mail/receipts.cpp host/mail/services.cpp host/mail/smime.cpp host/mail/smtp.cpp
        host/mail/store.cpp host/mail/stream.cpp host/mail/text.cpp)
target_compile_features(mail PUBLIC cxx_std_20)
target_compile_definitions(mail PRIVATE UNICODE PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(mail PRIVATE /W4 /utf-8 /bigobj /MP)
target_include_directories(mail PUBLIC host/mail)
target_link_libraries(mail PUBLIC windowsapp winsqlite3 crypt32 secur32 ws2_32 winhttp dnsapi icu bcrypt)

# Run with: python tests/run.py
add_executable(mail_tests EXCLUDE_FROM_ALL tests/mail_tests.cpp)
target_compile_options(mail_tests PRIVATE /W4 /utf-8)
target_link_libraries(mail_tests PRIVATE mail ncrypt)

add_executable(rewtf WIN32 host/main.cpp host/assets.cpp host/attachments.cpp host/editor_view.cpp host/files.cpp host/mail_view.cpp host/mail_window.cpp host/shell.cpp host/speech.cpp host/title_bar.cpp host/web_menu.cpp
        host/web_common.cpp host/app.rc)
target_compile_features(rewtf PRIVATE cxx_std_20)
target_compile_definitions(rewtf PRIVATE APP_VERSION="${PROJECT_VERSION}" UNICODE NOMINMAX)
target_compile_options(rewtf PRIVATE /W4 /utf-8 /external:W0 /external:I "${webview2_SOURCE_DIR}/build/native/include")
target_link_libraries(rewtf PRIVATE
        "${webview2_SOURCE_DIR}/build/native/x64/WebView2LoaderStatic.lib" windowsapp comctl32 dwmapi shell32 shlwapi version)
target_link_libraries(rewtf PRIVATE
        mail creact::creact creact::module_browser_layout creact::module_svg_raster SDL3::SDL3)

# The resource compiler does not see for itself that an icon was changed.
set_source_files_properties(host/app.rc PROPERTIES OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/taskbar-icon.ico;${CMAKE_CURRENT_SOURCE_DIR}/assets/tray-icon.ico")

add_custom_command(TARGET rewtf POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:creact::creact> $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:rewtf>)

# Runs on every build, so a new UI bundle is copied even when the host is unchanged.
add_custom_target(ui_assets ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/ui/dist" "$<TARGET_FILE_DIR:rewtf>/ui"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${creact_SHADERS_DIR}" "$<TARGET_FILE_DIR:rewtf>/ui/shaders"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/app-icon.png" "${CMAKE_CURRENT_SOURCE_DIR}/assets/banner.png" "$<TARGET_FILE_DIR:rewtf>/ui")

# The setup program: one file with everything in it. Built by .\build.ps1 -Setup
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
set(runtime ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
list(FILTER runtime INCLUDE REGEX "/(msvcp140|msvcp140_atomic_wait|vcruntime140|vcruntime140_1)\\.dll$")
# The folder with the mail and settings, as in kAppFolder of host/main.cpp. The tests use another one.
set(APP_DATA_FOLDER "mailcreact" CACHE STRING "Folder that the uninstaller can erase")
# The name in Windows' list of apps, the Start menu and of the folder. The tests use another one.
set(INSTALL_NAME "RE-WTF" CACHE STRING "Name that the setup registers")
string(REPLACE "." "," versionNumbers "${PROJECT_VERSION},0")

foreach (name setup uninstall)
    add_executable(${name} WIN32 EXCLUDE_FROM_ALL setup/setup.cpp setup/install.cpp setup/setup.rc)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_compile_options(${name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /utf-8>)
    target_compile_definitions(${name} PRIVATE UNICODE NOMINMAX WIN32_LEAN_AND_MEAN APP_VERSION="${PROJECT_VERSION}" APP_DATA_FOLDER="${APP_DATA_FOLDER}" INSTALL_NAME="${INSTALL_NAME}"
            APP_VERSION_NUMBERS=${versionNumbers} SETUP_TITLE="RE:WTF ${name}")
    target_link_libraries(${name} PRIVATE d2d1 dwrite dwmapi shell32 ole32 advapi32 version)
    # Runs before anything else is installed: no runtime DLLs, and only DLLs of Windows itself.
    set_target_properties(${name} PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded LINK_FLAGS "/DEPENDENTLOADFLAG:0x800 /MANIFEST:NO")
endforeach ()
target_compile_definitions(uninstall PRIVATE UNINSTALLER)

set(payload "${CMAKE_CURRENT_BINARY_DIR}/payload")
add_custom_target(payload
        COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_FILE_DIR:rewtf>" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}" "-DUNINSTALLER=$<TARGET_FILE:uninstall>"
        "-DRUNTIME=${runtime}" "-DOUT=${payload}" -P "${CMAKE_CURRENT_SOURCE_DIR}/setup/payload.cmake"
        BYPRODUCTS "${payload}/payload.rc" "${payload}/payload.h" VERBATIM)
add_dependencies(payload rewtf ui_assets uninstall)
target_sources(setup PRIVATE "${payload}/payload.rc")
target_include_directories(setup PRIVATE "${payload}")
set_target_properties(setup PROPERTIES OUTPUT_NAME "RE-WTF-setup")
add_dependencies(setup payload)
