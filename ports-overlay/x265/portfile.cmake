vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO Multicorewareinc/x265
    REF "${VERSION}"
    SHA512 270d0db180ecebfc5c2f1fe6451be66042fab69273d073428f4af00420fa0f8b792ecdc71ec1a15ee2860e3b6a325c56295143f117e94fa3616f0ccecb2ded75
    HEAD_REF master
    PATCHES
        disable-install-pdb.patch
        version.patch
        linkage.diff
        pkgconfig.diff
        pthread.diff
        compiler-target.diff
        neon.diff
        advapi32.patch # Required since v4.2 as it is now using RegOpenKeyExA, RegQueryValueExA & RegCloseKey
)

vcpkg_check_features(OUT_FEATURE_OPTIONS OPTIONS
    FEATURES
        tool   ENABLE_CLI
)

if(VCPKG_TARGET_ARCHITECTURE STREQUAL "x86" OR VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
    vcpkg_find_acquire_program(NASM)
    list(APPEND OPTIONS "-DNASM_EXECUTABLE=${NASM}")
    if(VCPKG_LIBRARY_LINKAGE STREQUAL "static" AND NOT VCPKG_TARGET_IS_WINDOWS AND NOT VCPKG_TARGET_IS_OSX)
        # x265 doesn't create sufficient PIC for asm, breaking usage
        # in shared libs, e.g. the libheif gdk pixbuf plugin.
        # Users can override this in custom triplets.
        list(APPEND OPTIONS "-DENABLE_ASSEMBLY=OFF")
    endif()
elseif(VCPKG_TARGET_IS_WINDOWS)
    list(APPEND OPTIONS "-DENABLE_ASSEMBLY=OFF")
endif()

string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "dynamic" ENABLE_SHARED)

set(depths 10 12)
foreach(depth IN LISTS depths)
if(depth EQUAL 12)
    set(main12 ON)
else()
    set(main12 OFF)
endif()
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}/source"
    OPTIONS
        ${OPTIONS}
        -DENABLE_SHARED=OFF -DENABLE_CLI=OFF -DEXPORT_C_API=OFF
        -DMAIN12=${main12} -DHIGH_BIT_DEPTH=ON -DENABLE_PIC=ON -DENABLE_LIBNUMA=OFF
        -DCMAKE_DISABLE_FIND_PACKAGE_VLD=ON "-DVERSION=${VERSION}"
    MAYBE_UNUSED_VARIABLES ENABLE_LIBNUMA
)
vcpkg_cmake_build(TARGET x265-static LOGFILE_BASE main${depth})
if(VCPKG_TARGET_IS_WINDOWS)
    set(archive x265-static.lib)
else()
    set(archive libx265.a)
endif()
foreach(kind IN ITEMS rel dbg)
    set(dir "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-${kind}")
    if(EXISTS "${dir}/${archive}")
        file(COPY_FILE "${dir}/${archive}" "${dir}-main${depth}-${archive}")
    endif()
endforeach()
endforeach()
if(VCPKG_TARGET_IS_WINDOWS)
    vcpkg_replace_string("${SOURCE_PATH}/source/CMakeLists.txt"
        [[target_link_libraries(x265-static ${EXTRA_LIB})]]
        [[string(REPLACE main10 main12 main12_lib "${EXTRA_LIB}")
    list(APPEND EXTRA_LIB ${main12_lib})
    target_link_libraries(x265-static ${EXTRA_LIB})]])
endif()
list(APPEND OPTIONS -DLINKED_12BIT=ON)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}/source"
    OPTIONS
        ${OPTIONS}
        -DENABLE_SHARED=${ENABLE_SHARED}
        -DENABLE_PIC=ON
        -DHIGH_BIT_DEPTH=OFF -DEXPORT_C_API=ON -DLINKED_10BIT=ON
        -DENABLE_LIBNUMA=OFF
        -DCMAKE_DISABLE_FIND_PACKAGE_VLD=ON
        "-DVERSION=${VERSION}"
    OPTIONS_RELEASE
        "-DEXTRA_LIB=${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-rel-main10-${archive}"
    OPTIONS_DEBUG
        "-DEXTRA_LIB=${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-dbg-main10-${archive}"
        -DENABLE_CLI=OFF
    MAYBE_UNUSED_VARIABLES
        ENABLE_LIBNUMA
)

vcpkg_cmake_install()
if(VCPKG_TARGET_IS_ANDROID)
    # Static target_link_libraries does not merge the three archives.
    foreach(kind IN ITEMS rel dbg)
        set(dir "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-${kind}")
        if(NOT EXISTS "${dir}/CMakeCache.txt")
            continue()
        endif()
        file(STRINGS "${dir}/CMakeCache.txt" ar REGEX "^CMAKE_AR:FILEPATH=")
        string(REPLACE "CMAKE_AR:FILEPATH=" "" ar "${ar}")
        file(WRITE "${dir}/merge.mri" "CREATE combined.a\nADDLIB libx265.a\nADDLIB ../${TARGET_TRIPLET}-${kind}-main10-libx265.a\nADDLIB ../${TARGET_TRIPLET}-${kind}-main12-libx265.a\nSAVE\nEND\n")
        execute_process(COMMAND "${ar}" -M INPUT_FILE "${dir}/merge.mri"
                        WORKING_DIRECTORY "${dir}" COMMAND_ERROR_IS_FATAL ANY)
        set(dest "${CURRENT_PACKAGES_DIR}")
        if(kind STREQUAL "dbg")
            string(APPEND dest "/debug")
        endif()
        file(COPY_FILE "${dir}/combined.a" "${dest}/lib/libx265.a")
    endforeach()
endif()
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

if("tool" IN_LIST FEATURES)
    vcpkg_copy_tools(TOOL_NAMES x265 AUTO_CLEAN)
endif()

if(VCPKG_TARGET_IS_WINDOWS AND VCPKG_LIBRARY_LINKAGE STREQUAL "dynamic")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/x265.h" "#ifdef X265_API_IMPORTS" "#if 1")
endif()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
