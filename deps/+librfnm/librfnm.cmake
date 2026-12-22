#
# librfnm — RFNM SDR driver (Alex Rouma's fork).
#
# Use the immutable GitHub source archive for the last revision that provides
# the legacy librfnm/librfnm.h API consumed by source_modules/rfnm_source.
# The commit remains addressable as a Git object, but is no longer reachable
# from an advertised branch, so ExternalProject's git clone cannot check it out.
add_cmake_project(librfnm
    URL            https://github.com/AlexandreRouma/librfnm/archive/4e804ec4e77b7f5f1082bafb203f5ad97d65f85a.tar.gz
    SOURCE_SUBDIR  librfnm-4e804ec4e77b7f5f1082bafb203f5ad97d65f85a
    PATCH_COMMAND  ${CMAKE_COMMAND}
                       -DSRC=<SOURCE_DIR>/librfnm-4e804ec4e77b7f5f1082bafb203f5ad97d65f85a
                       -P ${CMAKE_CURRENT_LIST_DIR}/patch_librfnm.cmake
    CMAKE_ARGS
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON
)

set(DEP_librfnm_DEPENDS libusb spdlog)

sdrpp_emit_imported_config(librfnm
    LIB_NAMES   rfnm librfnm
    DLL_NAMES   rfnm.dll librfnm.dll
    HEADER      librfnm.h
    INCLUDE_SUBDIR librfnm
)
