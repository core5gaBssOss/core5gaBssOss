# reSIProcate, the SIP stack of the CSCFs (ADR-0823). Only rutil, resip and dum are built: the
# repro proxy, the TURN server, the media libraries and their dependencies are not used.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO resiprocate/resiprocate
    REF 733e9b479a0d5947b400e76c52082db09dd5321f
    SHA512 5a39e1668e0477a46a4306db80588b740a02689607fb5899e8897c6cb7c015c848dc0e554a4bddb1d988b122c6b2d98e7a76e32162c924eea0eff366b0a4fe3c
    HEAD_REF master
    PATCHES
        # Upstream passes the congestion manager on but never stores it, so the stack never refuses
        # requests for an application that falls behind (test_ims_sip covers it).
        apply-tu-congestion-manager.patch
        no-add-library-override.patch # vcpkg.cmake overrides add_library too: endless recursion
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DCMAKE_CXX_STANDARD=20
        -DWITH_SSL=ON
        -DWITH_C_ARES=OFF
        -DUSE_CONTRIB=OFF
        -DUSE_POPT=OFF
        -DUSE_MAXMIND_GEOIP=OFF
        -DBUILD_REPRO=OFF
        -DBUILD_RETURN=OFF
        -DBUILD_REFLOW=OFF
        -DBUILD_MEDIA=OFF
        -DBUILD_REND=OFF
        -DBUILD_TFM=OFF
        -DBUILD_RECON=OFF
        -DBUILD_TESTING=OFF
        -DBUILD_DSO_PLUGINS=OFF
        -DBUILD_QPID_PROTON=OFF
        -DENABLE_LOG_REPOSITORY_DETAILS=OFF
        -DRUN_GPERF=OFF # the repository carries the generated hash tables
    MAYBE_UNUSED_VARIABLES
        RUN_GPERF
        USE_CONTRIB
)
vcpkg_cmake_install()

# The command-line dialler is built unconditionally and is not used.
file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/bin"
    "${CURRENT_PACKAGES_DIR}/debug/bin"
    "${CURRENT_PACKAGES_DIR}/include/sipdial"
)
file(GLOB sipdial_libs "${CURRENT_PACKAGES_DIR}/lib/libsipdial*" "${CURRENT_PACKAGES_DIR}/debug/lib/libsipdial*")
file(REMOVE ${sipdial_libs})

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.md")
