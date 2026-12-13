# Shared PS Vita platform support (tools/vita), the way KazarovSwitch.cmake serves the Switch. Included by a game's
# port/CMakeLists.txt when it is configured with VitaSDK's toolchain ($VITASDK/share/vita.toolchain.cmake).
#
# Before including it a game may set:
#   KZ_VITA_APPLICATION_NAME   the name in the log and LiveArea ("game")
#   KZ_VITA_TITLEID            nine characters, e.g. DCHR20001
#   KZ_VITA_ROOT               the game's folder on the Vita, e.g. ux0:data/chronicletwo
#   KZ_VITA_DATA_INSTRUCTIONS  what the log says when the game data is missing
#
# zstd, libiconv and FFmpeg come from tools/vita/deps.sh, in KZ_VITA_PREFIX (default <project>/.kazarov/vita).
include_guard(GLOBAL)
enable_language(C)
get_filename_component(KZ_VITA_DIR "${CMAKE_CURRENT_LIST_DIR}/../tools/vita" ABSOLUTE)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

if(DEFINED ENV{KZ_VITA_PREFIX})
    set(KZ_VITA_PREFIX_DEFAULT "$ENV{KZ_VITA_PREFIX}")
else()
    set(KZ_VITA_PREFIX_DEFAULT "${CMAKE_SOURCE_DIR}/.kazarov/vita")
endif()
set(KZ_VITA_PREFIX "${KZ_VITA_PREFIX_DEFAULT}" CACHE PATH "zstd, libiconv and FFmpeg built by tools/vita/deps.sh")
if(NOT EXISTS "${KZ_VITA_PREFIX}/lib/libzstd.a")
    message(FATAL_ERROR "No Vita zstd in ${KZ_VITA_PREFIX}: run VITASDK=... tools/kazarov/tools/vita/deps.sh")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${KZ_VITA_PREFIX}")
include_directories(SYSTEM "${KZ_VITA_PREFIX}/include")
link_directories("${KZ_VITA_PREFIX}/lib")
set(Iconv_INCLUDE_DIR "${KZ_VITA_PREFIX}/include" CACHE PATH "" FORCE)
set(Iconv_LIBRARY "${KZ_VITA_PREFIX}/lib/libiconv.a" CACHE FILEPATH "" FORCE)
if(NOT DEFINED ENV{KZ_FFMPEG_DIR})
    set(KZ_FFMPEG_DIR "${KZ_VITA_PREFIX}/ffmpeg" CACHE PATH "FFmpeg tree: include/, lib/")
endif()

# libpthread is linked once, whole, by kz_vita_vpk's -pthread. FindThreads would put -pthread on every user's link
# line again, so its target is defined here, empty, first.
if(NOT TARGET Threads::Threads)
    add_library(Threads::Threads INTERFACE IMPORTED GLOBAL)
endif()
set(Threads_FOUND TRUE)
set(CMAKE_THREAD_LIBS_INIT "")
set(CMAKE_USE_PTHREADS_INIT TRUE)

# The Vita has no POSIX mmap; simdjson's optional mmap wrapper goes as on the Switch. Quill gets the Switch's
# patch for a newlib without thread names.
set(CMAKE_PROJECT_simdjson_INCLUDE_BEFORE "${KZ_VITA_DIR}/patch_simdjson.cmake")
set(CMAKE_PROJECT_quill_INCLUDE_BEFORE "${KZ_VITA_DIR}/patch_quill.cmake")
set(QUILL_NO_THREAD_NAME_SUPPORT ON CACHE BOOL "newlib has no pthread thread-name implementation" FORCE)

# newlib's POSIX declarations need GNU language mode. The Cortex-A9 with NEON; plain char signed, as on the PS2.
# vita-elf-create takes only the relocations of non-position-independent code.
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
include_directories(BEFORE SYSTEM "${KZ_VITA_DIR}/include")
add_compile_options("SHELL:-include \"${KZ_VITA_DIR}/include/vita_compat.h\"" -mcpu=cortex-a9 -mfpu=neon -fsigned-char)
add_compile_definitions(_GNU_SOURCE)

if(NOT DEFINED KZ_VITA_APPLICATION_NAME)
    set(KZ_VITA_APPLICATION_NAME "game")
endif()
if(NOT DEFINED KZ_VITA_ROOT)
    set(KZ_VITA_ROOT "ux0:data/game")
endif()
if(NOT DEFINED KZ_VITA_DATA_INSTRUCTIONS)
    set(KZ_VITA_DATA_INSTRUCTIONS "Copy the game data extracted on a PC into ${KZ_VITA_ROOT}.")
endif()

# Kazarov's host library with its virtual-memory unit replaced by the Vita's and the cooperative threads' context
# switch added.
function(kz_vita_host target)
    set_source_files_properties("${KZ_PORT_ROOT}/platform/memory.cpp" PROPERTIES HEADER_FILE_ONLY ON)
    # newlib's exit registry stops at 32 callbacks and has no lock on the Vita: Kazarov's grows and is guarded.
    target_sources(${target} PRIVATE "${KZ_VITA_DIR}/../switch/src/exit.c")
    target_sources(${target} PRIVATE "${KZ_VITA_DIR}/src/memory.cpp" "${KZ_VITA_DIR}/src/ucontext.cpp"
        "${KZ_VITA_DIR}/src/threads.cpp" "${KZ_VITA_DIR}/src/touch.cpp" "${KZ_VITA_DIR}/src/diag.cpp")
endfunction()

# The entry point and the native data archive reader (the Switch's: zlib and zstd, no Rust).
function(kz_vita_runtime target)
    target_sources(${target} PRIVATE "${KZ_VITA_DIR}/src/assert.cpp" "${KZ_VITA_DIR}/src/main.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/switch/src/zip_archive.cpp")
    set_source_files_properties("${KZ_VITA_DIR}/src/main.cpp" TARGET_DIRECTORY ${target} PROPERTIES COMPILE_DEFINITIONS
        "KZ_VITA_ROOT=\"${KZ_VITA_ROOT}\";KZ_VITA_APPLICATION_NAME=\"${KZ_VITA_APPLICATION_NAME}\";KZ_VITA_DATA_INSTRUCTIONS=\"${KZ_VITA_DATA_INSTRUCTIONS}\"")
endfunction()

# The game's VPK: the executable as a signed SELF with its LiveArea. Links what every Vita game here needs.
#   kz_vita_vpk(target NAME "..." TITLEID ABCD12345 VERSION 01.00 [SCE_SYS dir] [OUTPUT name.vpk])
function(kz_vita_vpk target)
    cmake_parse_arguments(KZ_VPK "" "NAME;TITLEID;VERSION;SCE_SYS;OUTPUT" "" ${ARGN})
    if(NOT KZ_VPK_VERSION)
        set(KZ_VPK_VERSION "01.00")
    endif()
    if(NOT KZ_VPK_OUTPUT)
        set(KZ_VPK_OUTPUT "${target}.vpk")
    endif()
    # libstdc++ calls pthread_once, pthread_cancel and the condition and rwlock calls through weak references,
    # which a static link leaves null unless they are pulled in: std::call_once then throws and std::mutex does
    # nothing. VitaSDK's -pthread links the whole of libpthread (--whole-archive in its specs), which resolves them.
    # A second -pthread would link libpthread twice and fail with multiple definitions, so Threads::Threads is
    # empty on the Vita (above) and this is the only one.
    target_link_options(${target} PRIVATE -pthread)
    # abort and C++ exceptions log a backtrace first; exit flushes the logs and ends the process; the heap
    # functions feed the heap watch, off unless KZ_VITA_MEMLOG=2 (tools/vita/src/diag.cpp).
    target_link_options(${target} PRIVATE -Wl,--wrap=abort -Wl,--wrap=__cxa_throw -Wl,--wrap=exit
        -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=memalign -Wl,--wrap=free
        -Wl,--wrap=_write_r -Wl,--wrap=_vfprintf_r -Wl,--wrap=_svfprintf_r -Wl,--wrap=_vfiprintf_r
        -Wl,--wrap=_svfiprintf_r)
    # vita-elf-create appends a few KB of SCE metadata after the code segment; when the code happened to end just
    # below the next 64 KB boundary there was no room before the data ("segment 1 overlaps"). VitaSDK's linker
    # script reserves __sce_headroom bytes for it.
    target_link_options(${target} PRIVATE -Wl,--defsym=__sce_headroom=0x4000)
    target_link_libraries(${target} PRIVATE zstd z
        SceAppMgr_stub SceAppUtil_stub SceAudio_stub SceAudioIn_stub SceCtrl_stub SceCommonDialog_stub
        SceDisplay_stub SceGxm_stub SceHid_stub SceIme_stub SceKernelDmacMgr_stub SceMotion_stub
        ScePower_stub SceSysmodule_stub SceTouch_stub SceLibKernel_stub SceKernelThreadMgr_stub SceSysmem_stub
        SceRtc_stub m)
    # Extended memory mode (ATTRIBUTE2=12): about 365 MB for the app instead of about 256 MB.
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")
    vita_create_self(${target}.self ${target} UNSAFE)
    set(files)
    if(KZ_VPK_SCE_SYS)
        file(GLOB_RECURSE sce_sys_files RELATIVE "${KZ_VPK_SCE_SYS}" "${KZ_VPK_SCE_SYS}/*")
        foreach(f IN LISTS sce_sys_files)
            list(APPEND files FILE "${KZ_VPK_SCE_SYS}/${f}" "sce_sys/${f}")
        endforeach()
    endif()
    vita_create_vpk(${KZ_VPK_OUTPUT} ${KZ_VPK_TITLEID} ${target}.self VERSION ${KZ_VPK_VERSION} NAME "${KZ_VPK_NAME}"
        ${files})
endfunction()
