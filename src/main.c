/* Shadow Fight 2 -- R36S loader.
 *
 * Maps the game's Marmalade XE3U image (ShadowFight2.s3e.raw, made by
 * tools/make_game_data.py) into memory, points its import slots at our
 * s3e/EGL/GLES shims (src/s3e/), and runs its entry point on a thread with
 * a big stack. There is no libs3e_android.so involved: we are the Marmalade
 * runtime. The game's code is 32-bit ARM, so this binary is armhf; the
 * R36S's Cortex-A35 cores run it natively.
 */
#define _GNU_SOURCE
#include "loader/s3e_loader.h"
#include "platform/log.h"
#include "platform/platform.h"
#include "s3e/s3e_internal.h"

#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#define SF_LOAD_ADDR  0x98000000u
#define SF_GAME_STACK (8 * 1024 * 1024)

/* What s3eMemory reports as the game heap (memory.c). The Vita sized its newlib
 * heap with this; here glibc grows on demand and it is only the reported size. */
int _newlib_heap_size_user = 200 * 1024 * 1024;

/* Log the reason, leave it in <data>/error.txt for the launcher to show on
 * screen, and stop. */
static void fatal(const char *fmt, ...)
{
    char msg[512], path[300];
    va_list ap;
    FILE *f;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    LOGE("FATAL: %s", msg);
    sf_log_flush();
    snprintf(path, sizeof(path), "%s/error.txt", sf_data_dir);
    if ((f = fopen(path, "w"))) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
    exit(2);
}

static int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void *game_thread(void *arg)
{
    (void)arg;
    LOGI("game thread: entering s3e entry %p", (void *)sf_game.entry);
    sf_log_flush();
    sf_game.entry();
    sf_file_sync();
    LOGI("s3e entry returned");
    sf_log_shutdown();
    _exit(0);
    return NULL;
}

/* Log the faulting PC as a link-time address too, so it can be looked up in
 * Ghidra directly. */
static void crash_handler(int sig, siginfo_t *si, void *vctx)
{
#ifdef __arm__
    ucontext_t *uc = (ucontext_t *)vctx;
    uint32_t pc = uc->uc_mcontext.arm_pc, lr = uc->uc_mcontext.arm_lr, sp = uc->uc_mcontext.arm_sp;
    int in_game = pc >= sf_game.base && pc < sf_game.base + sf_game.text_size;

    LOGE("CRASH signal=%d pc=%#08x%s lr=%#08x sp=%#08x addr=%p", sig, (unsigned)pc,
         in_game ? " (game)" : "", (unsigned)lr, (unsigned)sp, si->si_addr);
    if (in_game)
        LOGE("  game link addr pc=%#08x lr=%#08x", (unsigned)sf_s3e_to_link(&sf_game, pc),
             (unsigned)sf_s3e_to_link(&sf_game, lr));
    {
        /* Which library and function are the faulting pc and the caller in, and which
         * game functions are on the stack (as link addresses, for docs/RE_NOTES.md)? */
        uint32_t addrs[2] = { pc, lr & ~1u };
        int a, n = 0;
        uint32_t w;
        for (a = 0; a < 2; a++) {
            Dl_info di;
            if (dladdr((void *)addrs[a], &di))
                LOGE("  %s %#08x is in %s (base %p) at %s+%#x", a ? "lr" : "pc", (unsigned)addrs[a],
                     di.dli_fname ? di.dli_fname : "?", di.dli_fbase, di.dli_sname ? di.dli_sname : "?",
                     di.dli_saddr ? (unsigned)(addrs[a] - (uint32_t)(uintptr_t)di.dli_saddr) : 0u);
            else
                LOGE("  %s %#08x: no library info", a ? "lr" : "pc", (unsigned)addrs[a]);
        }
        LOGE("  cpsr=%08x fp=%08x ip=%08x r8=%08x r9=%08x r10=%08x", (unsigned)uc->uc_mcontext.arm_cpsr,
             (unsigned)uc->uc_mcontext.arm_fp, (unsigned)uc->uc_mcontext.arm_ip,
             (unsigned)uc->uc_mcontext.arm_r8, (unsigned)uc->uc_mcontext.arm_r9,
             (unsigned)uc->uc_mcontext.arm_r10);
        for (w = 0; w < 768 && n < 24; w++) {
            uint32_t v = ((const uint32_t *)sp)[w];
            if (v >= sf_game.base && v < sf_game.base + sf_game.text_size) {
                LOGE("  stack+%03x: game link addr %#08x", (unsigned)(w * 4),
                     (unsigned)sf_s3e_to_link(&sf_game, v));
                n++;
            }
        }
    }
    LOGE("  r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x",
         (unsigned)uc->uc_mcontext.arm_r0, (unsigned)uc->uc_mcontext.arm_r1,
         (unsigned)uc->uc_mcontext.arm_r2, (unsigned)uc->uc_mcontext.arm_r3,
         (unsigned)uc->uc_mcontext.arm_r4, (unsigned)uc->uc_mcontext.arm_r5,
         (unsigned)uc->uc_mcontext.arm_r6, (unsigned)uc->uc_mcontext.arm_r7);
#else
    (void)vctx;
    LOGE("CRASH signal=%d addr=%p", sig, si->si_addr);
#endif
    sf_log_flush();
    _exit(128 + sig);
}

static void install_crash_handlers(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
}

/* "screen_size = 640x480" from settings.txt, read before the game asks for
 * the surface size. input.c owns the rest of the file. */
static void read_screen_size(void)
{
    char path[300], line[160];
    FILE *f;
    int w, h;

    snprintf(path, sizeof(path), "%s/settings.txt", sf_root_dir);
    if (!(f = fopen(path, "r"))) {
        snprintf(path, sizeof(path), "%s/settings.txt", sf_data_dir);   /* older builds */
        if (!(f = fopen(path, "r")))
            return;
    }
    while (fgets(line, sizeof(line), f))
        if (line[0] != '#' && sscanf(line, " screen_size = %dx%d", &w, &h) == 2 &&
            w >= 320 && w <= 2048 && h >= 240 && h <= 2048) {
            sf_screen_w = w;
            sf_screen_h = h;
        }
    fclose(f);
}

/* The launcher stops the game with a signal (Hotkey+Start in gptokeyb, or the frontend closing
 * it). The default action ends the process on the spot, with any save still queued for the
 * writer thread lost. The signals are blocked in every thread and taken here instead: ask the
 * game to quit (it saves and leaves by itself), and if it has not gone after a moment, write out
 * whatever is queued and leave. SIGKILL cannot be caught; saves are flushed to the card as soon
 * as the writer thread gets to them (file.c) so little is exposed even then. */
static void *signal_thread(void *arg)
{
    sigset_t set = *(const sigset_t *)arg;
    int sig = 0, i;

    sigwait(&set, &sig);
    LOGI("signal %d: asking the game to quit", sig);
    sf_log_flush();
    sf_device_request_quit();
    for (i = 0; i < 30; i++)   /* up to 3 s for the game to save and exit by itself */
        usleep(100000);
    LOGW("game did not exit after signal %d; writing pending saves and leaving", sig);
    sf_file_sync();
    sf_log_flush();
    _exit(0);
    return NULL;
}

static void install_signal_thread(void)
{
    static sigset_t set;
    pthread_t th;

    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGHUP);
    /* blocked here, before any other thread exists, so every thread inherits the mask */
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    if (pthread_create(&th, NULL, signal_thread, &set) == 0)
        pthread_detach(th);
    else
        LOGW("no signal thread; a kill will not wait for pending saves");
}

int main(int argc, char **argv)
{
    pthread_attr_t attr;
    pthread_t th;
    char s3e_path[300], cwd[200];
    int i;

    /* data lives in ./data next to the binary unless --data <dir> says otherwise */
    if (!getcwd(cwd, sizeof(cwd)))
        snprintf(cwd, sizeof(cwd), ".");
    snprintf(sf_root_dir, sizeof(sf_root_dir), "%s", cwd);
    snprintf(sf_data_dir, sizeof(sf_data_dir), "%s/data", cwd);
    for (i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--data"))
            snprintf(sf_data_dir, sizeof(sf_data_dir), "%s", argv[i + 1]);
    mkdir(sf_data_dir, 0777);

    sf_log_init();
    LOGI("data dir %s", sf_data_dir);
    read_screen_size();
    LOGI("surface %dx%d", sf_screen_w, sf_screen_h);
    install_crash_handlers();
    install_signal_thread();

    snprintf(s3e_path, sizeof(s3e_path), "%s/ShadowFight2.s3e.raw", sf_data_dir);
    if (!file_exists(s3e_path))
        fatal("%s is missing.\n\nBuild the game data with the builder (it unpacks your APK) "
              "and copy the data folder to ports/shadowfight2/.", s3e_path);

    {
        char ram[300];
        snprintf(ram, sizeof(ram), "%s/ram", sf_data_dir);
        mkdir(ram, 0777);
    }
    sf_device_init(NULL);

    if (sf_s3e_load(&sf_game, s3e_path, SF_LOAD_ADDR, sf_import_resolve, sf_import_stub) < 0)
        fatal("Could not load %s.\n\nSee %s/debug.log for the reason.", s3e_path, sf_data_dir);
    LOGI("%d imports left unresolved", sf_game.unresolved);
    sf_device_init(sf_game.config);
    sf_apply_patches(&sf_game);
    sf_packs_register();

    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, SF_GAME_STACK);
    if (pthread_create(&th, &attr, game_thread, NULL) != 0)
        fatal("Cannot create the game thread.");
    pthread_join(th, NULL);
    return 0;
}
