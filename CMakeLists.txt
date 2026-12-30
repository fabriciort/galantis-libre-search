cmake_minimum_required(VERSION 3.20)
project(search VERSION 0.6.7 LANGUAGES CXX)

# The identity of this edition. Everything that carries a name comes from these
# two and from the version above: code, services, menu entry and package.
set(GALANTIS_SEARCH_PRODUCT "Galantis Libre Search" CACHE STRING "Name of the product, as people read it")
set(GALANTIS_SEARCH_PACKAGE "galantis-libre-search" CACHE STRING "Name of the package, command, folders and services")
if(NOT GALANTIS_SEARCH_PACKAGE MATCHES "^[a-z][a-z0-9-]+$")
    message(FATAL_ERROR "GALANTIS_SEARCH_PACKAGE accepts only lowercase letters, digits and hyphens")
endif()

# Where the releases are, and the public key (64 hexadecimal digits) that signs
# them. Without the key, this edition does not look for updates.
set(GALANTIS_SEARCH_RELEASES "https://github.com/fabriciort/${GALANTIS_SEARCH_PACKAGE}/releases"
    CACHE STRING "Address of the releases")
set(GALANTIS_SEARCH_UPDATE_KEY "3b116fb304129a30d15dc24d8406319365bb01ef41f9b6389c508fd44dadf165"
    CACHE STRING "Public key of the releases")
if(NOT GALANTIS_SEARCH_UPDATE_KEY MATCHES "^([0-9a-f]*)$")
    message(FATAL_ERROR "GALANTIS_SEARCH_UPDATE_KEY accepts only lowercase hexadecimal digits")
endif()

find_package(CutefishToolkit CONFIG REQUIRED)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
find_package(LibLZMA REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SQLite3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(SquashFS REQUIRED IMPORTED_TARGET libsquashfs1)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(GALANTIS_SEARCH_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# Hardening for every program: PIE, full RELRO, stack protector, _FORTIFY_SOURCE.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(CheckPIESupported)
check_pie_supported()
add_compile_options(-fstack-protector-strong -fstack-clash-protection -fcf-protection)
add_link_options(-Wl,-z,relro,-z,now,-z,noexecstack)
if(GALANTIS_SEARCH_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
else()
    # _FORTIFY_SOURCE needs optimisation, and hides errors from the sanitizers.
    add_compile_options($<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE>
                        $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>)
endif()

# The language of the interface. The catalogs in po/ are the languages offered.
file(GLOB GALANTIS_SEARCH_PO CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/po/*.po)
set(GALANTIS_SEARCH_CATALOGS "")
foreach(po_file ${GALANTIS_SEARCH_PO})
    get_filename_component(language ${po_file} NAME_WE)
    list(APPEND GALANTIS_SEARCH_CATALOGS ${language})
endforeach()
list(SORT GALANTIS_SEARCH_CATALOGS)
list(JOIN GALANTIS_SEARCH_CATALOGS "," GALANTIS_SEARCH_CATALOGS)

set(generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
configure_file(src/core/identity.h.in ${generated}/identity.h @ONLY)

add_library(search_i18n STATIC src/core/i18n.cpp src/core/filters.cpp src/core/text.cpp)
target_include_directories(search_i18n PUBLIC
    ${generated}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)
target_compile_options(search_i18n PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(search_i18n PRIVATE GALANTIS_SEARCH_CATALOGS="${GALANTIS_SEARCH_CATALOGS}")
target_link_libraries(search_i18n PUBLIC Cutefish::Toolkit)

add_library(search_core STATIC
    src/core/action_service.cpp
    src/core/actions.cpp
    src/core/appimage_launch.cpp
    src/core/apps.cpp
    src/core/calculator.cpp
    src/core/clipboard_store.cpp
    src/core/config.cpp
    src/core/controller.cpp
    src/core/daemon.cpp
    src/core/desktop.cpp
    src/core/dictionary.cpp
    src/core/engine.cpp
    src/core/file_meta.cpp
    src/core/indexer.cpp
    src/core/ipc.cpp
    src/core/isolated.cpp
    src/core/migration.cpp
    src/core/json_util.cpp
    src/core/mime.cpp
    src/core/platform.cpp
    src/core/preview.cpp
    src/core/plist.cpp
    src/core/sha256.cpp
    src/core/shortcuts.cpp
    src/core/sqlite.cpp
    src/core/release.cpp
    src/core/thumbs.cpp
    src/core/update.cpp
    src/core/update_install.cpp
    src/core/url.cpp
    src/core/wallpaper.cpp
    src/core/xml.cpp
)
target_include_directories(search_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)
target_compile_options(search_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(search_core PUBLIC
    search_i18n
    Cutefish::Toolkit
    PkgConfig::SQLite3
    OpenSSL::Crypto
    Threads::Threads
)

# Public commands.
add_executable(search_command src/core/main_search.cpp)
set_target_properties(search_command PROPERTIES OUTPUT_NAME ${GALANTIS_SEARCH_PACKAGE})
target_link_libraries(search_command PRIVATE search_core)

add_executable(search_daemon src/core/main_searchd.cpp)
set_target_properties(search_daemon PROPERTIES OUTPUT_NAME ${GALANTIS_SEARCH_PACKAGE}d)
target_link_libraries(search_daemon PRIVATE search_core)

pkg_check_modules(GLES REQUIRED IMPORTED_TARGET egl glesv2)

add_executable(overlay src/overlay.cpp src/elegant_panel.cpp src/glass.cpp src/placer.cpp)
target_compile_features(overlay PRIVATE cxx_std_20)
target_link_libraries(overlay PRIVATE search_i18n Cutefish::Toolkit PkgConfig::GLES)

# Standalone Settings window (native Cutefish window controls + Dock glass).
add_executable(settings src/settings.cpp src/glass.cpp)
target_compile_features(settings PRIVATE cxx_std_20)
target_compile_options(settings PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(settings PRIVATE search_core)

# The window that asks whether an AppImage may open.
add_executable(permission src/permission.cpp src/glass.cpp)
target_compile_features(permission PRIVATE cxx_std_20)
target_compile_options(permission PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(permission PRIVATE search_core)

# The sound of that window, apart from it: PipeWire is not loaded with it.
add_executable(chime src/chime.cpp)
target_compile_features(chime PRIVATE cxx_std_20)
target_compile_options(chime PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(chime PRIVATE -Wl,--as-needed)
target_link_libraries(chime PRIVATE search_core PkgConfig::PIPEWIRE)
configure_file(sounds/appimage.wav ${CMAKE_CURRENT_BINARY_DIR}/appimage.wav COPYONLY)

# The toolkit compiles SkSL. Keep the same optical model available for
# Vulkan builds without adding a shader compiler dependency to the popup.
set(liquid_source "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/permission_liquid.glsl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${liquid_source}")
file(READ "${liquid_source}" PERMISSION_LIQUID)
configure_file(src/shaders/permission.sksl.in ${generated}/permission_shader.h @ONLY)
configure_file(src/shaders/permission.frag.in ${generated}/permission.frag @ONLY)
find_program(GLSLANG_VALIDATOR glslangValidator)
if(GLSLANG_VALIDATOR)
    add_custom_command(OUTPUT ${generated}/permission.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -Os ${generated}/permission.frag -o ${generated}/permission.frag.spv
        DEPENDS ${generated}/permission.frag VERBATIM)
    add_custom_target(permission_spirv ALL DEPENDS ${generated}/permission.frag.spv)
endif()

# The window that presents a new version.
add_executable(update-window src/update_window.cpp src/glass.cpp)
target_compile_features(update-window PRIVATE cxx_std_20)
target_compile_options(update-window PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(update-window PRIVATE search_core)

# Updates: the program of the user, and the one of root, which only needs a few
# libraries.
add_executable(update src/core/main_update.cpp)
target_compile_options(update PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(update PRIVATE search_core)
add_executable(update-install src/core/main_update_install.cpp)
target_compile_options(update-install PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_options(update-install PRIVATE -Wl,--as-needed)
target_link_libraries(update-install PRIVATE search_core)

# Reads untrusted images, PDFs and AppImages for the daemon, isolated from everything else.
add_executable(thumbnailer src/core/main_thumbnailer.cpp src/core/appimage.cpp)
target_compile_options(thumbnailer PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(thumbnailer PRIVATE Cutefish::Toolkit PkgConfig::SquashFS)

option(GALANTIS_SEARCH_GPU_PROBE "Build optional GLES timer-query overlay" OFF)
if(GALANTIS_SEARCH_GPU_PROBE)
    add_executable(overlay_probe src/overlay.cpp src/elegant_panel.cpp src/glass.cpp src/placer.cpp)
    target_compile_definitions(overlay_probe PRIVATE GALANTIS_SEARCH_GPU_PROBE)
    target_link_libraries(overlay_probe PRIVATE search_i18n Cutefish::Toolkit PkgConfig::GLES)
endif()

# Catalogs of po/, extracted with "cmake --build build --target update-translations".
# enable_testing() must come first: this adds the "translations" test.
include(CTest)
set(desktop_files packaging/desktop/search.desktop packaging/desktop/autostart.desktop)
cutefish_add_translations(search SOURCES src DESKTOP_FILES ${desktop_files})

# The files of the package, with the names of this edition, in the layout that
# build_deb reads.
set(package_tree ${CMAKE_CURRENT_BINARY_DIR}/package)
file(REMOVE_RECURSE ${package_tree})
foreach(name config control conffiles postinst postrm prerm templates)
    configure_file(packaging/debian/${name}.in ${package_tree}/debian/${name} @ONLY)
endforeach()
configure_file(packaging/debian/copyright.in
    ${package_tree}/usr/share/doc/${GALANTIS_SEARCH_PACKAGE}/copyright @ONLY)
configure_file(packaging/systemd/searchd.service.in
    ${package_tree}/usr/lib/systemd/user/${GALANTIS_SEARCH_PACKAGE}d.service @ONLY)
foreach(name ui migrate)
    configure_file(packaging/systemd/${name}.service.in
        ${package_tree}/usr/lib/systemd/user/${GALANTIS_SEARCH_PACKAGE}-${name}.service @ONLY)
endforeach()
if(GALANTIS_SEARCH_UPDATE_KEY)
    foreach(kind service timer)
        configure_file(packaging/systemd/update.${kind}.in
            ${package_tree}/usr/lib/systemd/user/${GALANTIS_SEARCH_PACKAGE}-update.${kind} @ONLY)
    endforeach()
    configure_file(packaging/polkit/update.policy.in
        ${package_tree}/usr/share/polkit-1/actions/io.github.fabriciort.${GALANTIS_SEARCH_PACKAGE}.policy @ONLY)
endif()
configure_file(packaging/icons/search.svg
    ${package_tree}/usr/share/icons/hicolor/scalable/apps/${GALANTIS_SEARCH_PACKAGE}.svg COPYONLY)
configure_file(sounds/appimage.wav
    ${package_tree}/usr/share/${GALANTIS_SEARCH_PACKAGE}/sounds/appimage.wav COPYONLY)
foreach(size 16 22 24 32 48 64 96 128 256 512)
    configure_file(packaging/icons/search-${size}.png
        ${package_tree}/usr/share/icons/hicolor/${size}x${size}/apps/${GALANTIS_SEARCH_PACKAGE}.png COPYONLY)
endforeach()

# The script of the releases that downloads the package, checks it and installs it.
if(GALANTIS_SEARCH_UPDATE_KEY)
    configure_file(packaging/install.sh.in ${CMAKE_CURRENT_BINARY_DIR}/install.sh @ONLY)
endif()

# The desktop files are translated during the build, and named after that.
set(package_desktop_files "")
foreach(pair
        "search|usr/share/applications/${GALANTIS_SEARCH_PACKAGE}.desktop"
        "autostart|etc/xdg/autostart/${GALANTIS_SEARCH_PACKAGE}-autostart.desktop")
    string(REPLACE "|" ";" pair "${pair}")
    list(GET pair 0 name)
    list(GET pair 1 destination)
    add_custom_command(OUTPUT ${package_tree}/${destination}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_BINARY_DIR}/${name}.desktop
                -DOUTPUT=${package_tree}/${destination}
                -DGALANTIS_SEARCH_PRODUCT=${GALANTIS_SEARCH_PRODUCT}
                -DGALANTIS_SEARCH_PACKAGE=${GALANTIS_SEARCH_PACKAGE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/expand.cmake
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${name}.desktop cmake/expand.cmake
        VERBATIM)
    list(APPEND package_desktop_files ${package_tree}/${destination})
endforeach()
add_custom_target(package-files ALL DEPENDS ${package_desktop_files})

# The catalogs in the layout gettext reads, to run from the build directory:
# GALANTIS_SEARCH_LOCALE_DIR=build/run-locale build/settings
set(GALANTIS_SEARCH_RUN_LOCALE ${CMAKE_CURRENT_BINARY_DIR}/run-locale)
foreach(po_file ${GALANTIS_SEARCH_PO})
    get_filename_component(language ${po_file} NAME_WE)
    set(catalog ${GALANTIS_SEARCH_RUN_LOCALE}/${language}/LC_MESSAGES/${GALANTIS_SEARCH_PACKAGE}.mo)
    add_custom_command(OUTPUT ${catalog}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GALANTIS_SEARCH_RUN_LOCALE}/${language}/LC_MESSAGES
        COMMAND ${CUTEFISH_MSGFMT} -o ${catalog} ${po_file}
        DEPENDS ${po_file}
        VERBATIM)
    list(APPEND GALANTIS_SEARCH_RUN_CATALOGS ${catalog})
endforeach()
add_custom_target(run-locale ALL DEPENDS ${GALANTIS_SEARCH_RUN_CATALOGS})

# What the "translations" test does not see: texts without a translation, a
# template that is out of date and texts written directly in the interface.
find_program(GALANTIS_SEARCH_MSGCMP msgcmp)
if(CUTEFISH_XGETTEXT AND CUTEFISH_MSGMERGE AND GALANTIS_SEARCH_MSGCMP)
    add_test(NAME texts COMMAND ${CMAKE_COMMAND}
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/check-texts
        -DTOOLKIT=${CutefishToolkit_DIR} -DXGETTEXT=${CUTEFISH_XGETTEXT}
        -DMSGMERGE=${CUTEFISH_MSGMERGE} -DMSGCMP=${GALANTIS_SEARCH_MSGCMP}
        -DDESKTOP_FILES=packaging/desktop/search.desktop,packaging/desktop/autostart.desktop
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_texts.cmake)
    set_tests_properties(texts PROPERTIES ENVIRONMENT "LC_ALL=C.UTF-8")
endif()

if(GALANTIS_SEARCH_UPDATE_KEY)
    add_test(NAME install COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_install.sh
        ${CMAKE_CURRENT_BINARY_DIR}/install.sh)
endif()

# Debian packager.
add_executable(build_deb tools/build_deb.cpp)
target_compile_options(build_deb PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(build_deb PRIVATE LibLZMA::LibLZMA)

# The news of a release, for the installed copies.
add_executable(make_update tools/make_update.cpp)
target_compile_options(make_update PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(make_update PRIVATE search_core)

foreach(test_name search language native elegant permission update update_window settings)
    add_executable(test_${test_name} tests/test_${test_name}.cpp)
    target_include_directories(test_${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_options(test_${test_name} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_link_libraries(test_${test_name} PRIVATE search_core)
    add_test(NAME ${test_name} COMMAND test_${test_name})
endforeach()
target_sources(test_settings PRIVATE src/glass.cpp)
target_sources(test_permission PRIVATE src/glass.cpp)
target_compile_definitions(test_permission PRIVATE GALANTIS_SEARCH_SOUND="${CMAKE_CURRENT_SOURCE_DIR}/sounds/appimage.wav")
set_tests_properties(native PROPERTIES
    ENVIRONMENT "GALANTIS_SEARCH_OVERLAY=$<TARGET_FILE:overlay>"
    TIMEOUT 180)
set_tests_properties(elegant PROPERTIES
    ENVIRONMENT "GALANTIS_SEARCH_OVERLAY=$<TARGET_FILE:overlay>;GALANTIS_SEARCH_SETTINGS=$<TARGET_FILE:settings>"
    TIMEOUT 180)
set_tests_properties(search PROPERTIES
    ENVIRONMENT "GALANTIS_SEARCH_THUMBNAILER=$<TARGET_FILE:thumbnailer>"
    TIMEOUT 180)
# The same language on every computer; the tests choose the others themselves.
set_property(TEST search language native elegant permission update update_window settings APPEND PROPERTY ENVIRONMENT
    "LANG=en_US.UTF-8" "LC_ALL=" "LANGUAGE=en_US" "GALANTIS_SEARCH_LOCALE_DIR=${GALANTIS_SEARCH_RUN_LOCALE}")
if(GALANTIS_SEARCH_SANITIZE)
    set_property(TEST search language native elegant permission update update_window settings APPEND PROPERTY ENVIRONMENT
        "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan.supp:print_suppressions=0")
endif()
