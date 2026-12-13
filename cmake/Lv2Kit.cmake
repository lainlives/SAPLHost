# SPDX-License-Identifier: GPL-3.0-only
#
# Static LV2 dependency stack from third-party/lv2kit.  The upstream
# projects use Meson; this wrapper keeps the main build CMake-only.

set(LV2KIT_ROOT "${CMAKE_SOURCE_DIR}/third-party/lv2kit/subprojects")
set(LV2KIT_INCLUDE "${LV2KIT_ROOT}/lv2/include")

add_library(lv2kit_zix STATIC
    ${LV2KIT_ROOT}/zix/src/allocator.c
    ${LV2KIT_ROOT}/zix/src/btree.c
    ${LV2KIT_ROOT}/zix/src/bump_allocator.c
    ${LV2KIT_ROOT}/zix/src/digest.c
    ${LV2KIT_ROOT}/zix/src/errno_status.c
    ${LV2KIT_ROOT}/zix/src/filesystem.c
    ${LV2KIT_ROOT}/zix/src/hash.c
    ${LV2KIT_ROOT}/zix/src/path.c
    ${LV2KIT_ROOT}/zix/src/ring.c
    ${LV2KIT_ROOT}/zix/src/status.c
    ${LV2KIT_ROOT}/zix/src/string_view.c
    ${LV2KIT_ROOT}/zix/src/system.c
    ${LV2KIT_ROOT}/zix/src/tree.c
    ${LV2KIT_ROOT}/zix/src/posix/environment_posix.c
    ${LV2KIT_ROOT}/zix/src/posix/filesystem_posix.c
    ${LV2KIT_ROOT}/zix/src/posix/system_posix.c
    ${LV2KIT_ROOT}/zix/src/posix/sem_posix.c
    ${LV2KIT_ROOT}/zix/src/posix/thread_posix.c
)
target_include_directories(lv2kit_zix PUBLIC ${LV2KIT_ROOT}/zix/include)
target_include_directories(lv2kit_zix PRIVATE ${LV2KIT_ROOT}/zix/src)
target_compile_definitions(lv2kit_zix PRIVATE ZIX_INTERNAL ZIX_STATIC)
target_compile_options(lv2kit_zix PRIVATE -w)
target_link_libraries(lv2kit_zix PUBLIC Threads::Threads)

add_library(lv2kit_serd STATIC
    ${LV2KIT_ROOT}/serd/src/base64.c
    ${LV2KIT_ROOT}/serd/src/byte_source.c
    ${LV2KIT_ROOT}/serd/src/env.c
    ${LV2KIT_ROOT}/serd/src/n3.c
    ${LV2KIT_ROOT}/serd/src/node.c
    ${LV2KIT_ROOT}/serd/src/read_utf8.c
    ${LV2KIT_ROOT}/serd/src/reader.c
    ${LV2KIT_ROOT}/serd/src/string.c
    ${LV2KIT_ROOT}/serd/src/system.c
    ${LV2KIT_ROOT}/serd/src/uri.c
    ${LV2KIT_ROOT}/serd/src/writer.c
)
target_include_directories(lv2kit_serd PUBLIC ${LV2KIT_ROOT}/serd/include)
target_include_directories(lv2kit_serd PRIVATE ${LV2KIT_ROOT}/serd/src)
target_compile_definitions(lv2kit_serd PRIVATE SERD_INTERNAL SERD_STATIC)
target_compile_options(lv2kit_serd PRIVATE -w)
target_link_libraries(lv2kit_serd PUBLIC m)

add_library(lv2kit_sord STATIC
    ${LV2KIT_ROOT}/sord/src/sord.c
    ${LV2KIT_ROOT}/sord/src/syntax.c
)
target_include_directories(lv2kit_sord PUBLIC ${LV2KIT_ROOT}/sord/include)
target_include_directories(lv2kit_sord PRIVATE ${LV2KIT_ROOT}/sord/src)
target_compile_definitions(lv2kit_sord PRIVATE SORD_INTERNAL SORD_STATIC)
target_compile_options(lv2kit_sord PRIVATE -w)
target_link_libraries(lv2kit_sord PUBLIC lv2kit_serd lv2kit_zix)

add_library(lv2kit_sratom STATIC ${LV2KIT_ROOT}/sratom/src/sratom.c)
target_include_directories(lv2kit_sratom PUBLIC ${LV2KIT_ROOT}/sratom/include ${LV2KIT_INCLUDE})
target_include_directories(lv2kit_sratom PRIVATE ${LV2KIT_ROOT}/sratom/src)
target_compile_definitions(lv2kit_sratom PRIVATE SRATOM_INTERNAL SRATOM_STATIC)
target_compile_options(lv2kit_sratom PRIVATE -w)
target_link_libraries(lv2kit_sratom PUBLIC lv2kit_serd lv2kit_sord)

add_library(lv2kit_lilv STATIC
    ${LV2KIT_ROOT}/lilv/src/collections.c
    ${LV2KIT_ROOT}/lilv/src/dylib.c
    ${LV2KIT_ROOT}/lilv/src/instance.c
    ${LV2KIT_ROOT}/lilv/src/lib.c
    ${LV2KIT_ROOT}/lilv/src/load_skimmer.c
    ${LV2KIT_ROOT}/lilv/src/node.c
    ${LV2KIT_ROOT}/lilv/src/node_hash.c
    ${LV2KIT_ROOT}/lilv/src/node_skimmer.c
    ${LV2KIT_ROOT}/lilv/src/plugin.c
    ${LV2KIT_ROOT}/lilv/src/pluginclass.c
    ${LV2KIT_ROOT}/lilv/src/port.c
    ${LV2KIT_ROOT}/lilv/src/query.c
    ${LV2KIT_ROOT}/lilv/src/scalepoint.c
    ${LV2KIT_ROOT}/lilv/src/state.c
    ${LV2KIT_ROOT}/lilv/src/string_util.c
    ${LV2KIT_ROOT}/lilv/src/syntax_skimmer.c
    ${LV2KIT_ROOT}/lilv/src/sys_util.c
    ${LV2KIT_ROOT}/lilv/src/type_skimmer.c
    ${LV2KIT_ROOT}/lilv/src/ui.c
    ${LV2KIT_ROOT}/lilv/src/uris.c
    ${LV2KIT_ROOT}/lilv/src/world.c
)
target_include_directories(lv2kit_lilv
    PUBLIC ${LV2KIT_ROOT}/lilv/include ${LV2KIT_INCLUDE}
    PRIVATE ${LV2KIT_ROOT}/lilv/src)
target_compile_definitions(lv2kit_lilv PRIVATE LILV_INTERNAL LILV_STATIC)
target_compile_options(lv2kit_lilv PRIVATE -w)
target_link_libraries(lv2kit_lilv
    PUBLIC lv2kit_zix lv2kit_serd lv2kit_sord lv2kit_sratom
    PRIVATE ${CMAKE_DL_LIBS} m)

foreach(lv2kit_target lv2kit_zix lv2kit_serd lv2kit_sord lv2kit_sratom lv2kit_lilv)
    target_compile_definitions(${lv2kit_target} PRIVATE _GNU_SOURCE)
    set_target_properties(${lv2kit_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()

set_target_properties(lv2kit_zix lv2kit_serd lv2kit_sord lv2kit_sratom lv2kit_lilv
    PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)

target_link_libraries(SAPLHost PRIVATE lv2kit_lilv)
target_compile_definitions(SAPLHost PRIVATE SAPLHOST_HAVE_LV2=1)