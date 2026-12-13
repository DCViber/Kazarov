// The PS Vita entry point (vita_main.hpp). Based on sycorange's Chronicle Vita port (port/vita/src/main.cpp).
//
// Everything lives in KZ_VITA_ROOT (ux0:data/<game>/):
//   data.zip, data.json  the game data extracted on a PC
//   args.txt             extra command-line words, as on the Switch
//   log.txt              stdout and stderr of the last run
//   memlog.txt           memory use every two seconds, with --env KZ_VITA_MEMLOG=1; with KZ_VITA_MEMLOG=2 also
//                        every heap block of 256 KB or more still held, and where it was allocated, every ten
//                        seconds (port/vita/tools/symbolize.sh memlog.txt names them)
//
// Hold L + R + SELECT for 3 seconds to crash on purpose for a core dump (diag.cpp).

#include "vita_main.hpp"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/power.h>

#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "vita_memory.hpp"

void KzVitaStartDiagnostics(); // diag.cpp: the L+R+SELECT hang dump
extern "C" void KzVitaLogCapture(int out_fd, int err_fd); // diag.cpp
extern "C" void KzVitaLogDrain();                          // diag.cpp
extern "C" int  KzVitaRunOnGameThread(int (*run)(int, const char **), int argc, const char **argv); // threads.cpp
extern "C" void KzVitaHeapWatchEnable();          // diag.cpp: track heap blocks of 256 KB or more
extern "C" void KzVitaHeapWatchDump(std::FILE *); // diag.cpp: list them

#ifndef KZ_VITA_ROOT
#error "KZ_VITA_ROOT must name the game's folder, e.g. ux0:data/chronicletwo"
#endif
#ifndef KZ_VITA_APPLICATION_NAME
#define KZ_VITA_APPLICATION_NAME "game"
#endif
#ifndef KZ_VITA_DATA_INSTRUCTIONS
#define KZ_VITA_DATA_INSTRUCTIONS "Copy the game data extracted on a PC into " KZ_VITA_ROOT "."
#endif

// The newlib heap VitaSDK gives the program; the default is small. The game's arenas, the data archive's
// index and the decoded assets all come from here. With extended memory (ATTRIBUTE2=12) the app has about
// 365 MB; the executable's globals, thread stacks, SDL and the kernel need the rest. KZ_VITA_HEAP_MB
// (a compile definition) overrides it.
#ifndef KZ_VITA_HEAP_MB
#define KZ_VITA_HEAP_MB 270
#endif
extern "C" {
__attribute__((used)) int _newlib_heap_size_user = KZ_VITA_HEAP_MB * 1024 * 1024;
}

/** Bytes of the newlib heap in use, for memory marks in the game's code (KZ_VITA_MEMLOG). */
extern "C" std::size_t KzVitaHeapUsed() { return static_cast<std::size_t>(mallinfo().uordblks); }

namespace {

std::atomic<bool> g_running{true};

void LogMemory(std::FILE *log, unsigned seconds) {
    static std::size_t peak_heap = 0, peak_arenas = 0;
    struct mallinfo    info = mallinfo();
    const std::size_t  heap = static_cast<std::size_t>(info.uordblks);
    const std::size_t  arenas = KzVitaArenaBytes();
    peak_heap = heap > peak_heap ? heap : peak_heap;
    peak_arenas = arenas > peak_arenas ? arenas : peak_arenas;
    SceKernelFreeMemorySizeInfo free_info{};
    free_info.size = sizeof(free_info);
    sceKernelGetFreeMemorySize(&free_info);
    std::fprintf(log,
                 "t=%4us heap_used=%6.1f MB (peak %6.1f)  arenas=%6.1f MB (peak %6.1f)  free_user=%6.1f MB  "
                 "free_cdram=%6.1f MB  free_phycont=%6.1f MB\n",
                 seconds, heap / 1048576.0, peak_heap / 1048576.0, arenas / 1048576.0, peak_arenas / 1048576.0,
                 free_info.size_user / 1048576.0, free_info.size_cdram / 1048576.0, free_info.size_phycont / 1048576.0);
    std::fflush(log);
}

void MemoryLogger(bool watch) {
    std::FILE *log = std::fopen(KZ_VITA_ROOT "/memlog.txt", "w");
    if (log == nullptr) {
        return;
    }
    std::fprintf(log, "%s, newlib heap %d MB\n", KZ_VITA_APPLICATION_NAME, KZ_VITA_HEAP_MB);
    unsigned seconds = 0;
    while (g_running.load()) {
        LogMemory(log, seconds);
        if (watch && seconds % 10 == 0) {
            KzVitaHeapWatchDump(log);
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
        seconds += 2;
    }
    LogMemory(log, seconds);
    std::fclose(log);
}

} // namespace

int VitaMain(int argc, const char **argv, VitaRunFunction run) {
    mkdir(KZ_VITA_ROOT, 0777);
    // The game's logic ran on a 294 MHz PS2; give the Cortex-A9 its full 444 MHz.
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);

    // Emptied first, then both streams append: a stream opened to write from the start wrote over the other's
    // first lines.
    if (std::FILE *fresh = std::fopen(KZ_VITA_ROOT "/log.txt", "w")) {
        std::fclose(fresh);
    }
    std::freopen(KZ_VITA_ROOT "/log.txt", "a", stdout);
    std::freopen(KZ_VITA_ROOT "/log.txt", "a", stderr);
    std::fprintf(stderr, "%s on PS Vita, built " __DATE__ " " __TIME__ "\n", KZ_VITA_APPLICATION_NAME);
    // VitaSDK's newlib does not lock a FILE: two threads printing to one buffered stream wrote over each other's
    // lines (and could run past the buffer). The streams are unbuffered, so each printf is one write, and
    // __wrap__write_r gathers the log's writes in a locked buffer that a thread writes out twice a second (every
    // line as its own write to the memory card held up a frame).
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    KzVitaLogCapture(fileno(stdout), fileno(stderr));
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            KzVitaLogDrain();
        }
    }).detach();

    // Paths without a device are relative to the working directory (app0: at start), so the game runs inside
    // its root and names its folders relative to it.
    if (chdir(KZ_VITA_ROOT) != 0) {
        std::fprintf(stderr, "vita: cannot enter %s\n", KZ_VITA_ROOT);
    }

    std::vector<std::string> words;
    if (std::ifstream args_file(KZ_VITA_ROOT "/args.txt"); args_file) {
        std::string word;
        while (args_file >> word) {
            words.push_back(std::move(word));
        }
    }
    std::vector<const char *> args;
    // The game finds scripts/, fonts/ and glyphs/ beside its executable. app0: is the installed, read-only package,
    // so the executable is named as if it sat in the game's root, where those folders are copied with the data.
    static_cast<void>(argc);
    static_cast<void>(argv);
    args.push_back(KZ_VITA_ROOT "/eboot.bin");
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i] == "--env" && i + 1 < words.size()) {
            const std::string &setting = words[++i];
            const std::size_t  equals = setting.find('=');
            if (equals != std::string::npos && equals > 0) {
                setenv(setting.substr(0, equals).c_str(), setting.c_str() + equals + 1, 1);
            }
            continue;
        }
        args.push_back(words[i].c_str());
    }
    args.push_back(nullptr);

    KzVitaStartDiagnostics();
    std::thread memory_logger;
    if (const char *memlog = std::getenv("KZ_VITA_MEMLOG"); memlog != nullptr && (memlog[0] == '1' || memlog[0] == '2')) {
        const bool watch = memlog[0] == '2';
        if (watch) {
            KzVitaHeapWatchEnable();
        }
        memory_logger = std::thread(MemoryLogger, watch);
    }

    std::fprintf(stderr, "vita: root %s; the game's main begins %.0f ms after the process started\n", KZ_VITA_ROOT,
                 sceKernelGetProcessTimeWide() / 1000.0);
    // On a thread with a large stack, from which the PS2 threads' fiber stacks are cut (threads.cpp).
    const int result = KzVitaRunOnGameThread(run, static_cast<int>(args.size()) - 1, args.data());
    std::fprintf(stderr, "vita: game returned %d\n", result);
    std::fflush(nullptr);

    g_running.store(false);
    if (memory_logger.joinable()) {
        memory_logger.join();
    }
    sceKernelExitProcess(result);
    return result;
}

void VitaDisplaySize(int &width, int &height) {
    width = 960;
    height = 544;
}

// Graphics memory is short: render at the PS2's own 512x448-ish raster and stretch it at present.
void VitaConfigureRenderer(gfx::RendererConfig &config) { config.render_scale = 1.0f; }

void VitaShowMissingData() {
    std::fprintf(stderr, "vita: no game data. %s\n", KZ_VITA_DATA_INSTRUCTIONS);
    std::fflush(nullptr);
}
