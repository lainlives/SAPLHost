# Minimal VST3 SDK host library.
#
# The SDK's own CMake project builds examples, validators and module-info
# tools that cannot run while cross-compiling. We only need the hosting
# interfaces, so compile the required SDK translation units directly. This
# keeps the Linux and MinGW builds on the same source list.

set(SAPL_VST3_ROOT "${CMAKE_SOURCE_DIR}/third-party/vst3sdk")

add_library(sapl_vst3 STATIC
    ${SAPL_VST3_ROOT}/base/source/baseiids.cpp
    ${SAPL_VST3_ROOT}/base/source/fbuffer.cpp
    ${SAPL_VST3_ROOT}/base/source/fdebug.cpp
    ${SAPL_VST3_ROOT}/base/source/fdynlib.cpp
    ${SAPL_VST3_ROOT}/base/source/fobject.cpp
    ${SAPL_VST3_ROOT}/base/source/fstreamer.cpp
    ${SAPL_VST3_ROOT}/base/source/fstring.cpp
    ${SAPL_VST3_ROOT}/base/source/timer.cpp
    ${SAPL_VST3_ROOT}/base/source/updatehandler.cpp
    ${SAPL_VST3_ROOT}/base/thread/source/fcondition.cpp
    ${SAPL_VST3_ROOT}/base/thread/source/flock.cpp

    ${SAPL_VST3_ROOT}/pluginterfaces/base/conststringtable.cpp
    ${SAPL_VST3_ROOT}/pluginterfaces/base/coreiids.cpp
    ${SAPL_VST3_ROOT}/pluginterfaces/base/funknown.cpp
    ${SAPL_VST3_ROOT}/pluginterfaces/base/ustring.cpp

    ${SAPL_VST3_ROOT}/public.sdk/source/common/memorystream.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/common/commoniids.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/common/commonstringconvert.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/connectionproxy.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/eventlist.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/hostclasses.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/module.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/parameterchanges.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/pluginterfacesupport.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/processdata.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/utility/stringconvert.cpp
    ${SAPL_VST3_ROOT}/public.sdk/source/vst/vstinitiids.cpp
)

target_include_directories(sapl_vst3 PUBLIC ${SAPL_VST3_ROOT})
target_compile_features(sapl_vst3 PUBLIC cxx_std_17)

if(WIN32)
    target_sources(sapl_vst3 PRIVATE
        ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/module_win32.cpp
    )
    target_link_libraries(sapl_vst3 PUBLIC shell32 ole32 uuid)
elseif(UNIX)
    target_sources(sapl_vst3 PRIVATE
        ${SAPL_VST3_ROOT}/public.sdk/source/vst/hosting/module_linux.cpp
    )
    target_link_libraries(sapl_vst3 PUBLIC ${CMAKE_DL_LIBS} pthread)
endif()

if(MSVC)
    target_compile_options(sapl_vst3 PRIVATE /W0)
else()
    target_compile_options(sapl_vst3 PRIVATE -w)
endif()
