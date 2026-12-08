//
// VirtualApp Native Project
//
#include <unistd.h>
#include <stdlib.h>
#include <sys/ptrace.h>
#include <Substrate/CydiaSubstrate.h>
#include <Jni/VAJni.h>
#include <sys/stat.h>
#include <syscall.h>
#include <Foundation/syscall/BinarySyscallFinder.h>
#include <limits.h>
#include <sys/socket.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/time.h>
#include <time.h>
#include <sys/system_properties.h>
#include <ucontext.h>
#include <android/log.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include <link.h>
#include <unwind.h>
#include <atomic>
#include <map>
#include <set>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

#include <asm/mman.h>
#include <sys/mman.h>
#include <arpa/inet.h>
#include <utils/zMd5.h>
#include <utils/controllerManagerNative.h>
#include <linux/in6.h>
#include <netdb.h>
#include <asm/unistd.h>

#include "IORelocator.h"
#include "LimbusTranslationRuntime.h"
#include "MapsRedirector.h"
#include "LimbusNativeCompat.h"
#include "SandboxFs.h"
#include "canonicalize_md.h"
#include "Symbol.h"
#include "Log.h"

#include "transparentED/originalInterface.h"
#include "transparentED/ff_Recognizer.h"

void startIOHook(JNIEnv *env);

bool need_load_env = true;

int g_api_level;

bool execve_process = false;
bool g_limbus_container_process_known = false;
bool g_limbus_container_process = false;
static volatile pid_t g_limbus_container_pid = 0;
static thread_local bool g_proc_redirect_active = false;
static pthread_mutex_t g_limbus_syscall_hook_lock = PTHREAD_MUTEX_INITIALIZER;
static std::set<void *> g_limbus_hooked_syscalls;
static std::set<int> g_limbus_seen_syscall_nums;
static std::set<std::string> g_limbus_seen_syscall_sites;
static std::set<std::string> g_limbus_scanned_libs;
static std::atomic<int> g_limbus_syscall_scan_log_count{0};
static pthread_mutex_t g_limbus_signal_diag_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_limbus_signal_diag_count = 0;
static int g_limbus_network_diag_count = 0;
static int g_limbus_network_io_diag_count = 0;
static struct sigaction g_limbus_sigsegv_action;
static volatile sig_atomic_t g_limbus_sigsegv_action_set = 0;
static struct sigaction g_limbus_sigill_actions[2];
static volatile sig_atomic_t g_limbus_sigill_action_index = 0;
static volatile sig_atomic_t g_limbus_sigill_action_set = 0;
static volatile uintptr_t g_limbus_appsealing_base = 0;
static const size_t kLimbusSignalModuleLimit = 128;
static const size_t kLimbusSignalModuleNameSize = 64;

struct LimbusSignalModule {
    uintptr_t start;
    uintptr_t end;
    char name[kLimbusSignalModuleNameSize];
};

static LimbusSignalModule g_limbus_signal_modules[2][kLimbusSignalModuleLimit];
static volatile sig_atomic_t g_limbus_signal_module_counts[2] = {0, 0};
static volatile sig_atomic_t g_limbus_signal_module_active = 0;
static pthread_mutex_t g_limbus_localize_io_lock = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<int> g_limbus_localize_fd_count{0};
static std::set<std::string> g_limbus_localize_logged_paths;
static int g_limbus_localize_detail_log_count = 0;
static int g_limbus_localize_total_event_count = 0;
static int g_limbus_localize_last_summary_total = 0;
static long long g_limbus_localize_last_summary_ms = -1;
static const int kLimbusLocalizeDetailLogLimit = 120;
static const int kLimbusLocalizeSummaryEventInterval = 5000;
static const long long kLimbusLocalizeSummaryTimeIntervalMs = 5000;
static int g_limbus_localize_mmap_log_count = 0;
static const int kLimbusLocalizeMmapLogLimit = 1200;

struct LimbusLocalizeFdInfo {
    char original[PATH_MAX];
    char path[PATH_MAX];
    int flags;
    long long total_read;
    int read_ops;
};

static std::map<int, LimbusLocalizeFdInfo> g_limbus_localize_fds;
static timeval g_limbus_localize_io_start_time;
static bool g_limbus_localize_io_start_set = false;

#include "utils/zString.h"
#include "utils/utils.h"
#include "utils/Autolock.h"
#include "transparentED/virtualFileSystem.h"
#include "utils/mylog.h"

std::map<int64_t, MmapFileInfo *> MmapInfoMap;
using namespace xdja;

void startIOHook(int api_level);

char *get_process_name() {
    char *cmdline = (char *) calloc(0x400u, 1u);
    if (cmdline) {
        FILE *file = fopen("/proc/self/cmdline", "r");
        if (file) {
            int count = fread(cmdline, 1u, 0x400u, file);
            if (count) {
                if (cmdline[count - 1] == '\n') {
                    cmdline[count - 1] = '\0';
                }
            }
            fclose(file);
        } else {
            ALOGE("fail open cmdline.");
        }
    }
    return cmdline;
}

#if defined(__aarch64__)
static long limbus_signal_raw_syscall6(long number,
                                       long argument0,
                                       long argument1,
                                       long argument2,
                                       long argument3,
                                       long argument4,
                                       long argument5) {
    register long x0 asm("x0") = argument0;
    register long x1 asm("x1") = argument1;
    register long x2 asm("x2") = argument2;
    register long x3 asm("x3") = argument3;
    register long x4 asm("x4") = argument4;
    register long x5 asm("x5") = argument5;
    register long x8 asm("x8") = number;
    asm volatile(
            "svc #0"
            : "+r"(x0)
            : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8)
            : "memory", "cc");
    return x0;
}

static long limbus_signal_raw_syscall4(long number,
                                       long argument0,
                                       long argument1,
                                       long argument2,
                                       long argument3) {
    return limbus_signal_raw_syscall6(number, argument0, argument1, argument2, argument3, 0, 0);
}

static inline long limbus_raw_syscall_errno6(long number,
                                             long a0 = 0,
                                             long a1 = 0,
                                             long a2 = 0,
                                             long a3 = 0,
                                             long a4 = 0,
                                             long a5 = 0) {
    long ret = limbus_signal_raw_syscall6(number, a0, a1, a2, a3, a4, a5);
    if (ret < 0 && ret >= -4095) {
        errno = static_cast<int>(-ret);
        return -1;
    }
    return ret;
}

static inline void limbus_raw_buf_append_str(char *buf, size_t cap, size_t *len, const char *s) {
    if (s == nullptr) {
        s = "(null)";
    }
    while (*s != '\0' && *len + 1 < cap) {
        char ch = *s++;
        if (ch == '\n' || ch == '\r') {
            ch = ' ';
        }
        buf[(*len)++] = ch;
    }
}

static inline void limbus_raw_buf_append_long(char *buf, size_t cap, size_t *len, long value) {
    char tmp[32];
    int pos = 0;
    unsigned long uv = 0;
    if (value < 0) {
        if (*len + 1 < cap) {
            buf[(*len)++] = '-';
        }
        uv = static_cast<unsigned long>(-(value + 1)) + 1UL;
    } else {
        uv = static_cast<unsigned long>(value);
    }
    do {
        tmp[pos++] = static_cast<char>('0' + (uv % 10UL));
        uv /= 10UL;
    } while (uv != 0 && pos < static_cast<int>(sizeof(tmp)));
    while (pos > 0 && *len + 1 < cap) {
        buf[(*len)++] = tmp[--pos];
    }
}

// 纯异步信号安全（零堆分配、零锁、纯 svc #0）记录子进程 execve 参数，
// 供 vfork/fork 阻塞取证确认子进程是否到达 execve 及具体执行命令。
static void limbus_record_child_execve_trace(const char *pathname,
                                             char *const argv[],
                                             int rewritten_args) {
    char line[1536];
    size_t len = 0;
    long cur_pid = limbus_signal_raw_syscall6(__NR_getpid, 0, 0, 0, 0, 0, 0);
    long cur_ppid = limbus_signal_raw_syscall6(__NR_getppid, 0, 0, 0, 0, 0, 0);
    struct timespec now = {};
    limbus_signal_raw_syscall6(__NR_clock_gettime, CLOCK_REALTIME, reinterpret_cast<long>(&now), 0, 0, 0, 0);
    // fork/vfork 子进程的 comm 继承自发起 fork 的父进程线程，可据此确认发起线程（如 UnityMain）。
    char origin_thread[17] = {};
    limbus_signal_raw_syscall6(__NR_prctl, PR_GET_NAME, reinterpret_cast<long>(origin_thread), 0, 0, 0, 0);
    origin_thread[16] = '\0';
    limbus_raw_buf_append_str(line, sizeof(line), &len, "execve ts=");
    limbus_raw_buf_append_long(line, sizeof(line), &len, static_cast<long>(now.tv_sec));
    limbus_raw_buf_append_str(line, sizeof(line), &len, ".");
    long millis = static_cast<long>(now.tv_nsec / 1000000L);
    if (millis < 100) limbus_raw_buf_append_str(line, sizeof(line), &len, "0");
    if (millis < 10) limbus_raw_buf_append_str(line, sizeof(line), &len, "0");
    limbus_raw_buf_append_long(line, sizeof(line), &len, millis);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " pid=");
    limbus_raw_buf_append_long(line, sizeof(line), &len, cur_pid);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " ppid=");
    limbus_raw_buf_append_long(line, sizeof(line), &len, cur_ppid);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " origin_thread=");
    limbus_raw_buf_append_str(line, sizeof(line), &len, origin_thread);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " rewritten_args=");
    limbus_raw_buf_append_long(line, sizeof(line), &len, rewritten_args);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " path=");
    limbus_raw_buf_append_str(line, sizeof(line), &len, pathname);
    limbus_raw_buf_append_str(line, sizeof(line), &len, " argv=[");
    if (argv != nullptr) {
        for (int i = 0; i < 10 && argv[i] != nullptr; ++i) {
            if (i > 0) {
                limbus_raw_buf_append_str(line, sizeof(line), &len, ", ");
            }
            limbus_raw_buf_append_str(line, sizeof(line), &len, argv[i]);
        }
    }
    limbus_raw_buf_append_str(line, sizeof(line), &len, "]");
    if (len + 1 >= sizeof(line)) {
        len = sizeof(line) - 2;
    }
    line[len++] = '\n';
    static const char kExecTracePath[] =
            "/data/user/0/io.limbuspe.box/no_backup/diagnostics/runtime-exec_trace.log";
    long fd = limbus_signal_raw_syscall6(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>(kExecTracePath),
            O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
            0600,
            0,
            0);
    if (fd >= 0) {
        limbus_signal_raw_syscall6(__NR_write, fd, reinterpret_cast<long>(line), static_cast<long>(len), 0, 0, 0);
        limbus_signal_raw_syscall6(__NR_close, fd, 0, 0, 0, 0, 0);
    }
}
#else
static inline long limbus_raw_syscall_errno6(long number,
                                             long a0 = 0,
                                             long a1 = 0,
                                             long a2 = 0,
                                             long a3 = 0,
                                             long a4 = 0,
                                             long a5 = 0) {
    return syscall(number, a0, a1, a2, a3, a4, a5);
}
static inline void limbus_record_child_execve_trace(const char *, char *const[], int) {}
#endif

static inline long limbus_raw_getpid() {
#if defined(__aarch64__)
    return limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0);
#else
    return syscall(__NR_getpid);
#endif
}

// AppSealing 会通过 fork() 拉起短期子进程执行反调试/ptrace 检测并立即 _exit()。
// 子进程必须能够正常退出，不能被父进程的退出保护拦截或卡在非 async-signal-safe 锁上。
static inline bool is_limbus_forked_child_process() {
    pid_t parent_pid = g_limbus_container_pid;
    if (parent_pid <= 0) {
        return false;
    }
    long current_pid = limbus_raw_getpid();
    return current_pid > 0 && static_cast<pid_t>(current_pid) != parent_pid;
}

static inline bool is_limbus_parent_process_target(long target_pid) {
    pid_t parent_pid = g_limbus_container_pid;
    return parent_pid > 0 && target_pid == static_cast<long>(parent_pid);
}

[[noreturn]] static inline void limbus_raw_exit_group_now(int status) {
#if defined(__aarch64__)
    for (;;) {
        limbus_signal_raw_syscall4(__NR_exit_group, status, 0, 0, 0);
        limbus_signal_raw_syscall4(__NR_exit, status, 0, 0, 0);
    }
#else
    for (;;) {
        syscall(__NR_exit_group, status);
        syscall(__NR_exit, status);
    }
#endif
}

bool is_limbus_container_process() {
    if (g_limbus_container_process_known) {
        return g_limbus_container_process;
    }
    char *process_name = get_process_name();
    bool is_limbus_container = process_name
            && (strstr(process_name, "limbuspe.box") != nullptr
            || strstr(process_name, "limbuszhcn") != nullptr
            || strstr(process_name, "com.ProjectMoon.LimbusCompany") != nullptr);
    free(process_name);
    return is_limbus_container;
}

static int block_limbus_signal_int() {
    errno = ESRCH;
    return -1;
}

static long block_limbus_signal_long() {
    errno = ESRCH;
    return -1;
}

static void log_limbus_network_bypass(const char *api, const char *target) {
    if (!is_limbus_container_process()) {
        return;
    }
    int count = __sync_fetch_and_add(&g_limbus_network_diag_count, 1);
    if (count >= 16) {
        return;
    }
    ALOGE("network guard >>> bypass Limbus VirtualApp network strategy api=%s target=%s state=%d white=%d",
          api,
          target != nullptr ? target : "(null)",
          getNetWorkState() ? 1 : 0,
          isWhiteList() ? 1 : 0);
}

static void log_limbus_network_io(const char *api, const char *target, long result, int error) {
    if (!is_limbus_container_process()) {
        return;
    }
    int count = __sync_fetch_and_add(&g_limbus_network_io_diag_count, 1);
    if (count >= 48) {
        return;
    }
    ALOGE("network io >>> Limbus api=%s target=%s result=%ld errno=%d strategy=%d",
          api,
          target != nullptr ? target : "(null)",
          result,
          error,
          getNetWorkState() ? 1 : 0);
}

static void format_limbus_socket_target(const struct sockaddr *address,
                                        char *target,
                                        size_t target_size) {
    if (target == nullptr || target_size == 0) {
        return;
    }
    target[0] = '\0';
    if (address == nullptr) {
        snprintf(target, target_size, "(null)");
        return;
    }
    char ip[INET6_ADDRSTRLEN] = {};
    if (address->sa_family == AF_INET) {
        const auto *ipv4 = reinterpret_cast<const struct sockaddr_in *>(address);
        if (inet_ntop(AF_INET, &ipv4->sin_addr, ip, sizeof(ip)) != nullptr) {
            snprintf(target, target_size, "%s:%u", ip, ntohs(ipv4->sin_port));
            return;
        }
    } else if (address->sa_family == AF_INET6) {
        const auto *ipv6 = reinterpret_cast<const struct sockaddr_in6 *>(address);
        if (inet_ntop(AF_INET6, &ipv6->sin6_addr, ip, sizeof(ip)) != nullptr) {
            snprintf(target, target_size, "[%s]:%u", ip, ntohs(ipv6->sin6_port));
            return;
        }
    }
    snprintf(target, target_size, "family=%d", address->sa_family);
}

static void patch_limbus_syscall_return_zero(void *func);

struct LimbusBacktraceState {
    uintptr_t *current;
    uintptr_t *end;
};

static _Unwind_Reason_Code limbus_unwind_callback(struct _Unwind_Context *context, void *arg) {
    auto *state = reinterpret_cast<LimbusBacktraceState *>(arg);
    uintptr_t pc = _Unwind_GetIP(context);
    if (pc != 0 && state->current < state->end) {
        *state->current++ = pc;
    }
    return state->current == state->end ? _URC_END_OF_STACK : _URC_NO_REASON;
}

static size_t capture_limbus_backtrace(uintptr_t *buffer, size_t max_frames) {
    LimbusBacktraceState state = {buffer, buffer + max_frames};
    _Unwind_Backtrace(limbus_unwind_callback, &state);
    return static_cast<size_t>(state.current - buffer);
}

static void log_limbus_native_backtrace(const char *api) {
    uintptr_t frames[32];
    size_t count = capture_limbus_backtrace(frames, sizeof(frames) / sizeof(frames[0]));
    ALOGE("%s >>> Limbus native backtrace frames=%zu", api, count);
    for (size_t i = 0; i < count; ++i) {
        Dl_info info;
        memset(&info, 0, sizeof(info));
        if (dladdr(reinterpret_cast<void *>(frames[i]), &info) != 0 && info.dli_fname != nullptr) {
            uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);
            ALOGE("%s >>> #%zu pc %p %s +0x%lx %s",
                  api,
                  i,
                  reinterpret_cast<void *>(frames[i]),
                  info.dli_fname,
                  static_cast<unsigned long>(frames[i] - base),
                  info.dli_sname != nullptr ? info.dli_sname : "");
        } else {
            ALOGE("%s >>> #%zu pc %p <unknown>",
                  api,
                  i,
                  reinterpret_cast<void *>(frames[i]));
        }
    }
}

static void read_limbus_thread_name(pid_t tid, char *buffer, size_t buffer_size) {
    if (buffer == nullptr || buffer_size == 0) {
        return;
    }
    buffer[0] = '\0';
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
    FILE *file = fopen(path, "r");
    if (file == nullptr) {
        return;
    }
    if (fgets(buffer, static_cast<int>(buffer_size), file) != nullptr) {
        size_t len = strlen(buffer);
        if (len > 0 && buffer[len - 1] == '\n') {
            buffer[len - 1] = '\0';
        }
    }
    fclose(file);
}

static bool should_return_from_limbus_known_exit() {
    char value[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.limbus.appsealing_exit_action", value) <= 0) {
        return false;
    }
    return strcmp(value, "return") == 0;
}

static void log_limbus_signal_diagnostic(const char *api, pid_t tid, int sig) {
    if (!is_limbus_container_process()) {
        return;
    }
#ifdef SIGXCPU
    bool interesting = sig == SIGXCPU;
#else
    bool interesting = false;
#endif
#ifdef SIGPWR
    interesting = interesting || sig == SIGPWR;
#endif
    if (!interesting) {
        return;
    }
    pthread_mutex_lock(&g_limbus_signal_diag_lock);
    if (g_limbus_signal_diag_count >= 8) {
        pthread_mutex_unlock(&g_limbus_signal_diag_lock);
        return;
    }
    g_limbus_signal_diag_count++;
    pthread_mutex_unlock(&g_limbus_signal_diag_lock);

    char target_name[64];
    read_limbus_thread_name(tid, target_name, sizeof(target_name));
    ALOGE("%s >>> Limbus signal diagnostic sig=%d caller_tid=%ld target_tid=%d target=%s",
          api,
          sig,
          static_cast<long>(syscall(__NR_gettid)),
          tid,
          target_name[0] == '\0' ? "<unknown>" : target_name);
}

static bool should_patch_limbus_known_exit_point(const char *api, int status, void *caller) {
    if (strcmp(api, "exit") != 0 || status != 0 || caller == nullptr) {
        return false;
    }
    Dl_info info;
    memset(&info, 0, sizeof(info));
    if (dladdr(caller, &info) == 0 || info.dli_fname == nullptr) {
        return false;
    }
    if (strstr(info.dli_fname, "libcovault-appsec.so") == nullptr) {
        return false;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);
    uintptr_t caller_offset = reinterpret_cast<uintptr_t>(caller) - base;
    if (caller_offset == 0x20c58) {
        void *exit_group_svc = reinterpret_cast<void *>(base + 0x20d40);
        ALOGE("%s >>> patch known libcovault exit_group syscall func=%p",
              api,
              exit_group_svc);
        patch_limbus_syscall_return_zero(exit_group_svc);
    } else if (caller_offset == 0x23088) {
        void *exit_group_svc = reinterpret_cast<void *>(base + 0x2313c);
        ALOGE("%s >>> patch known libcovault secondary exit_group syscall func=%p",
              api,
              exit_group_svc);
        patch_limbus_syscall_return_zero(exit_group_svc);
    } else if (caller_offset == 0x70e2c) {
        void *exit_group_svc = reinterpret_cast<void *>(base + 0x70ee0);
        ALOGE("%s >>> patch known libcovault late exit_group syscall func=%p",
              api,
              exit_group_svc);
        patch_limbus_syscall_return_zero(exit_group_svc);
    } else {
        return false;
    }
    ALOGE("%s >>> patched known Limbus caller and return caller=%s +0x%lx",
          api,
          info.dli_fname,
          static_cast<unsigned long>(caller_offset));
    return true;
}

static bool handle_limbus_process_exit(const char *api, int status, void *caller) {
    pid_t tid = static_cast<pid_t>(syscall(__NR_gettid));
    char thread_name[64];
    read_limbus_thread_name(tid, thread_name, sizeof(thread_name));
    ALOGE("%s >>> stop Limbus caller thread status : %d tid : %d thread : %s pid : %d",
          api,
          status,
          tid,
          thread_name[0] == '\0' ? "<unknown>" : thread_name,
          getpid());
    log_limbus_native_backtrace(api);
    if (should_patch_limbus_known_exit_point(api, status, caller)) {
        if (should_return_from_limbus_known_exit()) {
            ALOGE("%s >>> return from known Limbus AppSealing exit hook thread=%s",
                  api,
                  thread_name[0] == '\0' ? "<unknown>" : thread_name);
            return true;
        }
        ALOGE("%s >>> terminate known Limbus AppSealing caller thread", api);
        pthread_exit(nullptr);
        return true;
    }
    pthread_exit(nullptr);
    return false;
}

static bool should_block_limbus_terminating_signal(int sig) {
    if (!is_limbus_container_process()) {
        return false;
    }
#ifdef SIGXCPU
    if (sig == SIGXCPU) {
        return false;
    }
#endif
#ifdef SIGPWR
    if (sig == SIGPWR) {
        return false;
    }
#endif
    switch (sig) {
        case SIGKILL:
        case SIGTERM:
        case SIGABRT:
        case SIGQUIT:
        case SIGTRAP:
        case SIGUSR1:
        case SIGUSR2:
            return true;
        default:
            return false;
    }
}

static bool is_limbus_allowed_signal_noise(int sig) {
    if (!is_limbus_container_process()) {
        return false;
    }
#ifdef SIGXCPU
    if (sig == SIGXCPU) {
        return true;
    }
#endif
#ifdef SIGPWR
    if (sig == SIGPWR) {
        return true;
    }
#endif
    return false;
}

static bool limbus_should_log_io_path(const char *pathname) {
    if (!g_limbus_container_process_known || !g_limbus_container_process || pathname == nullptr) {
        return false;
    }
    // 常规版本不记录全部 I/O 路径，避免 Unity 高频文件探测拖慢游戏启动。
    return false;
}

static bool limbus_is_interesting_game_path(const char *pathname) {
    if (!g_limbus_container_process_known || !g_limbus_container_process || pathname == nullptr) {
        return false;
    }
    return strstr(pathname, "Resources_moved") != nullptr
            || strstr(pathname, "Localize") != nullptr
            || strstr(pathname, "AssetBundles") != nullptr
            || strstr(pathname, "Addressable") != nullptr
            || strstr(pathname, "/aa/") != nullptr;
}

static bool limbus_localize_io_diag_enabled() {
    char prop[PROP_VALUE_MAX] = {};
    return __system_property_get("debug.limbus.localize_io", prop) > 0
            && strcmp(prop, "1") == 0;
}

static bool limbus_is_localize_io_path(const char *pathname) {
    if (!g_limbus_container_process_known
            || !g_limbus_container_process
            || pathname == nullptr) {
        return false;
    }
    bool looks_like_localize = strstr(pathname, "Resources_moved/Localize") != nullptr
            || strstr(pathname, "/Localize/") != nullptr
            || strstr(pathname, "/Lang/") != nullptr
            || strstr(pathname, "/translation-cache/") != nullptr;
    return looks_like_localize && limbus_localize_io_diag_enabled();
}

static long long limbus_localize_elapsed_ms_locked() {
    timeval now{};
    gettimeofday(&now, nullptr);
    if (!g_limbus_localize_io_start_set) {
        g_limbus_localize_io_start_time = now;
        g_limbus_localize_io_start_set = true;
    }
    long long sec = static_cast<long long>(now.tv_sec) -
            static_cast<long long>(g_limbus_localize_io_start_time.tv_sec);
    long long usec = static_cast<long long>(now.tv_usec) -
            static_cast<long long>(g_limbus_localize_io_start_time.tv_usec);
    return sec * 1000LL + usec / 1000LL;
}

static long limbus_gettid() {
    return static_cast<long>(syscall(__NR_gettid));
}

static const char *limbus_basename(const char *path) {
    if (path == nullptr) {
        return "(null)";
    }
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

static void limbus_format_caller(char *dest, size_t size, void *caller) {
    if (dest == nullptr || size == 0) {
        return;
    }
    if (caller == nullptr) {
        snprintf(dest, size, "(null)");
        return;
    }
    Dl_info info{};
    if (dladdr(caller, &info) != 0 && info.dli_fname != nullptr && info.dli_fbase != nullptr) {
        uintptr_t offset = reinterpret_cast<uintptr_t>(caller)
                - reinterpret_cast<uintptr_t>(info.dli_fbase);
        snprintf(dest, size, "%s+0x%llx",
                 limbus_basename(info.dli_fname),
                 static_cast<unsigned long long>(offset));
        return;
    }
    snprintf(dest, size, "%p", caller);
}

static void limbus_copy_path(char *dest, size_t size, const char *source) {
    if (dest == nullptr || size == 0) {
        return;
    }
    if (source == nullptr) {
        snprintf(dest, size, "(null)");
        return;
    }
    snprintf(dest, size, "%s", source);
}

static bool limbus_should_log_localize_detail_locked(const char *op,
                                                     const char *original,
                                                     const char *relocated,
                                                     const char *caller) {
    g_limbus_localize_total_event_count++;
    if (g_limbus_localize_detail_log_count >= kLimbusLocalizeDetailLogLimit) {
        return false;
    }
    const char *path = relocated != nullptr ? relocated : original;
    if (path == nullptr) {
        path = "(null)";
    }
    std::string key = op != nullptr ? op : "(null)";
    key.push_back('\n');
    key.append(path);
    key.push_back('\n');
    key.append(caller != nullptr ? caller : "(null)");
    if (!g_limbus_localize_logged_paths.insert(key).second) {
        return false;
    }
    g_limbus_localize_detail_log_count++;
    return true;
}

static bool limbus_should_log_localize_summary_locked(long long elapsed) {
    if (g_limbus_localize_detail_log_count < kLimbusLocalizeDetailLogLimit) {
        return false;
    }
    if (g_limbus_localize_last_summary_ms < 0) {
        g_limbus_localize_last_summary_ms = elapsed;
        g_limbus_localize_last_summary_total = g_limbus_localize_total_event_count;
        return true;
    }
    if (g_limbus_localize_total_event_count - g_limbus_localize_last_summary_total
            >= kLimbusLocalizeSummaryEventInterval
            || elapsed - g_limbus_localize_last_summary_ms
            >= kLimbusLocalizeSummaryTimeIntervalMs) {
        g_limbus_localize_last_summary_ms = elapsed;
        g_limbus_localize_last_summary_total = g_limbus_localize_total_event_count;
        return true;
    }
    return false;
}

static void limbus_record_localize_open(const char *op,
                                        const char *original,
                                        const char *relocated,
                                        int fd,
                                        int flags,
                                        void *caller) {
    if (fd < 0 || (!limbus_is_localize_io_path(original) && !limbus_is_localize_io_path(relocated))) {
        return;
    }
    char caller_text[160];
    limbus_format_caller(caller_text, sizeof(caller_text), caller);
    pthread_mutex_lock(&g_limbus_localize_io_lock);
    auto existing = g_limbus_localize_fds.find(fd);
    if (existing == g_limbus_localize_fds.end()) {
        g_limbus_localize_fd_count.fetch_add(1, std::memory_order_relaxed);
    }
    LimbusLocalizeFdInfo &info = g_limbus_localize_fds[fd];
    limbus_copy_path(info.original, sizeof(info.original), original);
    limbus_copy_path(info.path, sizeof(info.path), relocated);
    info.flags = flags;
    info.total_read = 0;
    info.read_ops = 0;
    long long elapsed = limbus_localize_elapsed_ms_locked();
    bool should_log = limbus_should_log_localize_detail_locked(op, original, relocated, caller_text);
    bool should_summary = !should_log && limbus_should_log_localize_summary_locked(elapsed);
    int detail_count = g_limbus_localize_detail_log_count;
    int total_count = g_limbus_localize_total_event_count;
    pthread_mutex_unlock(&g_limbus_localize_io_lock);
    if (!should_log) {
        if (should_summary) {
            ALOGI("Limbus Localize IO summary t=%lld total=%d detail=%d last_op=%s caller=%s path=%s",
                  elapsed,
                  total_count,
                  detail_count,
                  op != nullptr ? op : "(null)",
                  caller_text,
                  relocated != nullptr ? relocated : (original != nullptr ? original : "(null)"));
        }
        return;
    }
    ALOGI("Limbus Localize IO open t=%lld tid=%ld op=%s fd=%d flags=0x%x caller=%s original=%s path=%s",
          elapsed,
          limbus_gettid(),
          op != nullptr ? op : "(null)",
          fd,
          flags,
          caller_text,
          original != nullptr ? original : "(null)",
          relocated != nullptr ? relocated : "(null)");
    if (detail_count == kLimbusLocalizeDetailLogLimit) {
        ALOGI("Limbus Localize IO detail limit reached total=%d detail=%d", total_count, detail_count);
    }
}

static void limbus_record_localize_meta(const char *op,
                                        const char *original,
                                        const char *relocated) {
    if (!limbus_is_localize_io_path(original) && !limbus_is_localize_io_path(relocated)) {
        return;
    }
    pthread_mutex_lock(&g_limbus_localize_io_lock);
    long long elapsed = limbus_localize_elapsed_ms_locked();
    bool should_log = limbus_should_log_localize_detail_locked(op, original, relocated, "meta");
    bool should_summary = !should_log && limbus_should_log_localize_summary_locked(elapsed);
    int detail_count = g_limbus_localize_detail_log_count;
    int total_count = g_limbus_localize_total_event_count;
    pthread_mutex_unlock(&g_limbus_localize_io_lock);
    if (!should_log) {
        if (should_summary) {
            ALOGI("Limbus Localize IO summary t=%lld total=%d detail=%d last_op=%s caller=meta path=%s",
                  elapsed,
                  total_count,
                  detail_count,
                  op != nullptr ? op : "(null)",
                  relocated != nullptr ? relocated : (original != nullptr ? original : "(null)"));
        }
        return;
    }
    ALOGI("Limbus Localize IO meta t=%lld tid=%ld op=%s original=%s path=%s",
          elapsed,
          limbus_gettid(),
          op != nullptr ? op : "(null)",
          original != nullptr ? original : "(null)",
          relocated != nullptr ? relocated : "(null)");
    if (detail_count == kLimbusLocalizeDetailLogLimit) {
        ALOGI("Limbus Localize IO detail limit reached total=%d detail=%d", total_count, detail_count);
    }
}

static void limbus_record_localize_read(const char *op,
                                        int fd,
                                        size_t requested,
                                        ssize_t ret,
                                        off64_t offset,
                                        bool has_offset) {
    if (g_limbus_localize_fd_count.load(std::memory_order_relaxed) <= 0) {
        return;
    }
    char original[PATH_MAX];
    char path[PATH_MAX];
    int flags = 0;
    long long total = 0;
    int ops = 0;
    long long elapsed = 0;
    bool found = false;
    pthread_mutex_lock(&g_limbus_localize_io_lock);
    auto it = g_limbus_localize_fds.find(fd);
    if (it != g_limbus_localize_fds.end()) {
        found = true;
        if (ret > 0) {
            it->second.total_read += ret;
        }
        it->second.read_ops += 1;
        limbus_copy_path(original, sizeof(original), it->second.original);
        limbus_copy_path(path, sizeof(path), it->second.path);
        flags = it->second.flags;
        total = it->second.total_read;
        ops = it->second.read_ops;
        elapsed = limbus_localize_elapsed_ms_locked();
    }
    pthread_mutex_unlock(&g_limbus_localize_io_lock);
    if (!found) {
        return;
    }
    if (has_offset) {
        ALOGI("Limbus Localize IO read t=%lld tid=%ld op=%s fd=%d requested=%zu ret=%zd offset=%lld total=%lld ops=%d flags=0x%x original=%s path=%s",
              elapsed,
              limbus_gettid(),
              op != nullptr ? op : "(null)",
              fd,
              requested,
              ret,
              static_cast<long long>(offset),
              total,
              ops,
              flags,
              original,
              path);
    } else {
        ALOGI("Limbus Localize IO read t=%lld tid=%ld op=%s fd=%d requested=%zu ret=%zd total=%lld ops=%d flags=0x%x original=%s path=%s",
              elapsed,
              limbus_gettid(),
              op != nullptr ? op : "(null)",
              fd,
              requested,
              ret,
              total,
              ops,
              flags,
              original,
              path);
    }
}

static void limbus_record_localize_stream_read(const char *op,
                                               FILE *stream,
                                               size_t requested,
                                               ssize_t ret) {
    if (stream == nullptr) {
        return;
    }
    int fd = fileno(stream);
    if (fd < 0) {
        return;
    }
    limbus_record_localize_read(op, fd, requested, ret, 0, false);
}

static void limbus_record_localize_close(int fd) {
    if (g_limbus_localize_fd_count.load(std::memory_order_relaxed) <= 0) {
        return;
    }
    char original[PATH_MAX];
    char path[PATH_MAX];
    int flags = 0;
    long long total = 0;
    int ops = 0;
    long long elapsed = 0;
    bool found = false;
    pthread_mutex_lock(&g_limbus_localize_io_lock);
    auto it = g_limbus_localize_fds.find(fd);
    if (it != g_limbus_localize_fds.end()) {
        found = true;
        limbus_copy_path(original, sizeof(original), it->second.original);
        limbus_copy_path(path, sizeof(path), it->second.path);
        flags = it->second.flags;
        total = it->second.total_read;
        ops = it->second.read_ops;
        elapsed = limbus_localize_elapsed_ms_locked();
        g_limbus_localize_fds.erase(it);
        g_limbus_localize_fd_count.fetch_sub(1, std::memory_order_relaxed);
    }
    pthread_mutex_unlock(&g_limbus_localize_io_lock);
    if (!found) {
        return;
    }
    (void) elapsed;
    (void) total;
    (void) ops;
    (void) flags;
    (void) original;
    (void) path;
}

static bool limbus_find_localize_fd_info(int fd,
                                         LimbusLocalizeFdInfo *out,
                                         long long *elapsed_out) {
    if (g_limbus_localize_fd_count.load(std::memory_order_relaxed) <= 0) {
        return false;
    }
    bool found = false;
    pthread_mutex_lock(&g_limbus_localize_io_lock);
    auto it = g_limbus_localize_fds.find(fd);
    if (it != g_limbus_localize_fds.end()) {
        found = true;
        if (out != nullptr) {
            *out = it->second;
        }
        if (elapsed_out != nullptr) {
            *elapsed_out = limbus_localize_elapsed_ms_locked();
        }
    }
    pthread_mutex_unlock(&g_limbus_localize_io_lock);
    return found;
}

static bool limbus_should_log_localize_mmap_detail() {
    if (!limbus_localize_io_diag_enabled()) {
        return false;
    }
    int count = __sync_fetch_and_add(&g_limbus_localize_mmap_log_count, 1);
    if (count == kLimbusLocalizeMmapLogLimit) {
        ALOGI("Limbus Localize FD mmap diagnostic detail limit reached limit=%d",
              kLimbusLocalizeMmapLogLimit);
    }
    return count < kLimbusLocalizeMmapLogLimit;
}

static void limbus_record_localize_fd_meta(const char *op,
                                           int fd,
                                           long long arg1,
                                           long long arg2,
                                           long long ret) {
    LimbusLocalizeFdInfo info{};
    long long elapsed = 0;
    if (!limbus_find_localize_fd_info(fd, &info, &elapsed)
            || !limbus_should_log_localize_mmap_detail()) {
        return;
    }
    ALOGI("Limbus Localize FD %s t=%lld tid=%ld fd=%d arg1=%lld arg2=%lld ret=%lld total=%lld ops=%d flags=0x%x original=%s path=%s",
          op != nullptr ? op : "(null)",
          elapsed,
          limbus_gettid(),
          fd,
          arg1,
          arg2,
          ret,
          info.total_read,
          info.read_ops,
          info.flags,
          info.original,
          info.path);
}

static void limbus_record_localize_mmap(const char *op,
                                        int fd,
                                        void *ret,
                                        size_t length,
                                        int prot,
                                        int flags,
                                        size_t pgoffset,
                                        bool virtual_file) {
    LimbusLocalizeFdInfo info{};
    long long elapsed = 0;
    if (!limbus_find_localize_fd_info(fd, &info, &elapsed)
            || !limbus_should_log_localize_mmap_detail()) {
        return;
    }
    ALOGI("Limbus Localize FD %s t=%lld tid=%ld fd=%d ret=%p length=%zu prot=0x%x flags=0x%x pgoffset=%zu virtual=%d total=%lld ops=%d original=%s path=%s",
          op != nullptr ? op : "(null)",
          elapsed,
          limbus_gettid(),
          fd,
          ret,
          length,
          prot,
          flags,
          pgoffset,
          virtual_file ? 1 : 0,
          info.total_read,
          info.read_ops,
          info.original,
          info.path);
}

static void limbus_log_io_path(const char *op, const char *pathname, const char *relocated_path) {
    limbus_record_localize_meta(op, pathname, relocated_path);
    if (!limbus_should_log_io_path(pathname)
            && !limbus_should_log_io_path(relocated_path)
            && !limbus_is_interesting_game_path(pathname)
            && !limbus_is_interesting_game_path(relocated_path)) {
        return;
    }
    // 只保留少量与汉化资源有关的诊断，避免高频文件访问刷满日志。
    static int resource_path_logs = 0;
    if (__atomic_fetch_add(&resource_path_logs, 1, __ATOMIC_RELAXED) > 160) {
        return;
    }
    ALOGI("Limbus IO %s path=%s relocated=%s",
          op,
          pathname != nullptr ? pathname : "(null)",
          relocated_path != nullptr ? relocated_path : "(null)");
}

static void limbus_log_io_failure(const char *op, const char *pathname, const char *relocated_path, int ret, int saved_errno) {
    static int failure_logs = 0;
    if (failure_logs++ > 80) {
        return;
    }
    if (!limbus_is_interesting_game_path(pathname)
            && !limbus_is_interesting_game_path(relocated_path)) {
        return;
    }
    ALOGE("Limbus IO failed %s ret=%d errno=%d path=%s relocated=%s",
          op,
          ret,
          saved_errno,
          pathname != nullptr ? pathname : "(null)",
          relocated_path != nullptr ? relocated_path : "(null)");
}

static const char *relocate_path_with_dirfd(int dirfd, const char *pathname, char *const buffer, const size_t size) {
    if (pathname == nullptr || pathname[0] == '/' || dirfd == AT_FDCWD) {
        return relocate_path(pathname, buffer, size);
    }
    char fd_link[64];
    snprintf(fd_link, sizeof(fd_link), "/proc/self/fd/%d", dirfd);
    char dir_path[PATH_MAX];
    long dir_len = syscall(__NR_readlinkat, AT_FDCWD, fd_link, dir_path, sizeof(dir_path) - 1);
    if (dir_len <= 0) {
        return relocate_path(pathname, buffer, size);
    }
    dir_path[dir_len] = '\0';
    char full_path[PATH_MAX];
    int written = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, pathname);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(full_path)) {
        return relocate_path(pathname, buffer, size);
    }
    const char *relocated_full = relocate_path(full_path, buffer, size);
    if (relocated_full != nullptr && strcmp(relocated_full, full_path) != 0) {
        if (limbus_is_interesting_game_path(full_path) || limbus_is_interesting_game_path(relocated_full)) {
            ALOGI("Limbus IO dirfd path fd=%d path=%s full=%s relocated=%s",
                  dirfd,
                  pathname,
                  full_path,
                  relocated_full);
        }
        return relocated_full;
    }
    return relocate_path(pathname, buffer, size);
}

static bool limbus_is_translation_cache_path(const char *path) {
    return path != nullptr
           && (strstr(path, "io.limbuspe.box") != nullptr
               || strstr(path, "com.example.limbuszhcn") != nullptr)
           && strstr(path, "/translation-cache/") != nullptr;
}

static const char *limbus_virtual_storage_path(const char *path, char *const buffer, const size_t size) {
    if (path == nullptr || buffer == nullptr || size == 0) {
        return path;
    }
    struct PrefixRule {
        const char *visible;
        const char *actual;
    };
    static const PrefixRule rules[] = {
            {"/storage/emulated/0/", "/data/user/0/io.limbuspe.box/virtual/storage/emulated/0/"},
            {"/sdcard/", "/data/user/0/io.limbuspe.box/virtual/storage/emulated/0/"},
            {"/mnt/sdcard/", "/data/user/0/io.limbuspe.box/virtual/storage/emulated/0/"},
    };
    for (const PrefixRule &rule : rules) {
        size_t prefix_len = strlen(rule.visible);
        if (strncmp(path, rule.visible, prefix_len) != 0) {
            continue;
        }
        int written = snprintf(buffer, size, "%s%s", rule.actual, path + prefix_len);
        if (written <= 0 || static_cast<size_t>(written) >= size) {
            return path;
        }
        return buffer;
    }
    return path;
}

static const char *relocate_metadata_path_with_dirfd(int dirfd, const char *pathname, char *const buffer, const size_t size) {
    const char *relocated_path = relocate_path_with_dirfd(dirfd, pathname, buffer, size);
    if (!limbus_is_translation_cache_path(relocated_path)) {
        return relocated_path;
    }
    char translated_path[PATH_MAX];
    translated_path[0] = '\0';
    if (relocated_path != nullptr) {
        snprintf(translated_path, sizeof(translated_path), "%s", relocated_path);
    }
    char full_path[PATH_MAX];
    const char *metadata_path = pathname;
    if (pathname != nullptr && pathname[0] != '/' && dirfd != AT_FDCWD) {
        char fd_link[64];
        snprintf(fd_link, sizeof(fd_link), "/proc/self/fd/%d", dirfd);
        char dir_path[PATH_MAX];
        long dir_len = syscall(__NR_readlinkat, AT_FDCWD, fd_link, dir_path, sizeof(dir_path) - 1);
        if (dir_len > 0) {
            dir_path[dir_len] = '\0';
            int written = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, pathname);
            if (written > 0 && static_cast<size_t>(written) < sizeof(full_path)) {
                metadata_path = full_path;
            }
        }
    }
    const char *actual_metadata_path = limbus_virtual_storage_path(metadata_path, buffer, size);
    if (limbus_is_interesting_game_path(metadata_path) || limbus_is_interesting_game_path(actual_metadata_path)) {
        ALOGI("Limbus IO metadata bypass translation path=%s translated=%s metadata=%s",
              metadata_path != nullptr ? metadata_path : "(null)",
              translated_path[0] != '\0' ? translated_path : "(null)",
              actual_metadata_path != nullptr ? actual_metadata_path : "(null)");
    }
    return actual_metadata_path;
}

static const char *limbus_reverse_host_vm_path(const char *path, char *const buffer, const size_t size) {
    if (!is_limbus_container_process() || path == nullptr || buffer == nullptr || size == 0) {
        return nullptr;
    }
    const char *app_lib_marker = "/virtual/data/app/com.ProjectMoon.LimbusCompany/lib/";
    const char *app_lib_pos = strstr(path, app_lib_marker);
    if (app_lib_pos != nullptr) {
        const char *real_lib_dir = getenv("V_LIMBUS_REAL_LIB_DIR");
        if (real_lib_dir != nullptr && real_lib_dir[0] != '\0') {
            const char *relative_lib = app_lib_pos + strlen(app_lib_marker);
            size_t dir_len = strlen(real_lib_dir);
            bool has_slash = dir_len > 0 && real_lib_dir[dir_len - 1] == '/';
            int written = snprintf(
                    buffer,
                    size,
                    has_slash ? "%s%s" : "%s/%s",
                    real_lib_dir,
                    relative_lib);
            if (written > 0 && static_cast<size_t>(written) < size) {
                return buffer;
            }
        }
    }
    struct PrefixRule {
        const char *actual;
        const char *visible;
    };
    static const PrefixRule rules[] = {
            {
                    "/data/data/io.limbuspe.box/virtual/storage/emulated/0/",
                    "/storage/emulated/0/"
            },
            {
                    "/data/user/0/io.limbuspe.box/virtual/storage/emulated/0/",
                    "/storage/emulated/0/"
            },
            {
                    "/data/data/io.limbuspe.box/virtual/data/user/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user/0/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/user/0/io.limbuspe.box/virtual/data/user/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user/0/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/data/io.limbuspe.box/virtual/data/user_de/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user_de/0/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/user/0/io.limbuspe.box/virtual/data/user_de/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user_de/0/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/data/io.limbuspe.box/virtual/data/data/com.ProjectMoon.LimbusCompany/",
                    "/data/data/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/user/0/io.limbuspe.box/virtual/data/data/com.ProjectMoon.LimbusCompany/",
                    "/data/data/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/data/com.example.limbuszhcn/virtual/storage/emulated/0/",
                    "/storage/emulated/0/"
            },
            {
                    "/data/user/0/com.example.limbuszhcn/virtual/storage/emulated/0/",
                    "/storage/emulated/0/"
            },
            {
                    "/data/data/com.example.limbuszhcn/virtual/data/user/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user/0/com.ProjectMoon.LimbusCompany/"
            },
            {
                    "/data/user/0/com.example.limbuszhcn/virtual/data/user/0/com.ProjectMoon.LimbusCompany/",
                    "/data/user/0/com.ProjectMoon.LimbusCompany/"
            },
    };
    for (const PrefixRule &rule : rules) {
        size_t prefix_len = strlen(rule.actual);
        if (strncmp(path, rule.actual, prefix_len) != 0) {
            continue;
        }
        int written = snprintf(buffer, size, "%s%s", rule.visible, path + prefix_len);
        if (written < 0 || static_cast<size_t>(written) >= size) {
            return nullptr;
        }
        return buffer;
    }
    return nullptr;
}

static int reverse_readlink_result(char *buf, size_t bufsiz, int ret) {
    if (ret <= 0 || buf == nullptr || bufsiz == 0) {
        return ret;
    }
    char link_temp[PATH_MAX];
    size_t copy_len = static_cast<size_t>(ret);
    if (copy_len >= sizeof(link_temp)) {
        copy_len = sizeof(link_temp) - 1;
    }
    memcpy(link_temp, buf, copy_len);
    link_temp[copy_len] = '\0';

    char reversed_temp[PATH_MAX];
    const char *reversed = reverse_relocate_path(link_temp, reversed_temp, sizeof(reversed_temp));
    if (reversed == nullptr || strcmp(reversed, link_temp) == 0) {
        reversed = limbus_reverse_host_vm_path(link_temp, reversed_temp, sizeof(reversed_temp));
    }
    if (reversed == nullptr || strcmp(reversed, link_temp) == 0) {
        return ret;
    }
    size_t reversed_len = strlen(reversed);
    if (reversed_len > bufsiz) {
        reversed_len = bufsiz;
    }
    memcpy(buf, reversed, reversed_len);
    if (strstr(link_temp, "io.limbuspe.box") != nullptr
            || strstr(link_temp, "com.example.limbuszhcn") != nullptr
            || strstr(link_temp, "/virtual/") != nullptr) {
        ALOGI("Limbus readlink reverse %s -> %.*s",
              link_temp,
              static_cast<int>(reversed_len),
              buf);
    }
    return static_cast<int>(reversed_len);
}

void init_limbus_container_process_flag() {
    char *process_name = get_process_name();
    g_limbus_container_process = process_name
            && (strstr(process_name, "limbuspe.box") != nullptr
            || strstr(process_name, "limbuszhcn") != nullptr
            || strstr(process_name, "com.ProjectMoon.LimbusCompany") != nullptr);
    g_limbus_container_pid = g_limbus_container_process
            ? static_cast<pid_t>(limbus_raw_getpid())
            : 0;
    g_limbus_container_process_known = true;
    ALOGI("Limbus container process flag : %d pid : %d name : %s",
          g_limbus_container_process ? 1 : 0,
          static_cast<int>(g_limbus_container_pid),
          process_name != nullptr ? process_name : "(null)");
    free(process_name);
}

// build 292：vivo 定制 liblog 的「单进程日志限流」在每次写日志时读取 /proc/self/cmdline
// （V2408A 约 2 分钟 10 万次），每次都被伪装并新建临时文件；且该路径正是 build 290 修复的
// Android 16 日志锁自死锁现场。liblog 发起的打开直接走真实文件（游戏进程真实 cmdline 已是游戏名）。
static uintptr_t g_limbus_liblog_start = 0;
static uintptr_t g_limbus_liblog_end = 0;
static volatile int g_limbus_liblog_proc_bypass = 0;

static int collect_limbus_liblog_range(struct dl_phdr_info *info, size_t, void *) {
    if (info == nullptr || info->dlpi_name == nullptr || info->dlpi_phdr == nullptr) {
        return 0;
    }
    const char *name = info->dlpi_name;
    size_t len = strlen(name);
    if (len < 9 || strcmp(name + len - 9, "liblog.so") != 0
            || (len > 9 && name[len - 10] != '/')) {
        return 0;
    }
    uintptr_t start = UINTPTR_MAX;
    uintptr_t end = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) &ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) {
            continue;
        }
        uintptr_t seg_start = static_cast<uintptr_t>(info->dlpi_addr + ph.p_vaddr);
        uintptr_t seg_end = seg_start + static_cast<uintptr_t>(ph.p_memsz);
        if (seg_start < start) start = seg_start;
        if (seg_end > end) end = seg_end;
    }
    if (end > start && start != UINTPTR_MAX) {
        g_limbus_liblog_start = start;
        g_limbus_liblog_end = end;
        return 1;
    }
    return 0;
}

static void init_limbus_liblog_range() {
    dl_iterate_phdr(collect_limbus_liblog_range, nullptr);
    ALOGI("Limbus liblog range >>> start=%p end=%p",
          reinterpret_cast<void *>(g_limbus_liblog_start),
          reinterpret_cast<void *>(g_limbus_liblog_end));
}

static inline bool limbus_is_liblog_caller(void *caller) {
    uintptr_t address = reinterpret_cast<uintptr_t>(caller);
    return address != 0 && g_limbus_liblog_end > g_limbus_liblog_start
            && address >= g_limbus_liblog_start && address < g_limbus_liblog_end;
}

int limbus_liblog_proc_bypass_count() {
    return g_limbus_liblog_proc_bypass;
}

static int redirect_proc_file_guarded(const char *pathname, int flags, int mode, void *caller) {
    // build 292：/proc 伪装只服务游戏容器进程内的 AppSealing；microG 等其他容器进程保持真实信息。
    if (!is_limbus_container_process()) {
        return 0;
    }
    if (limbus_is_liblog_caller(caller)) {
        __sync_fetch_and_add(&g_limbus_liblog_proc_bypass, 1);
        return 0;
    }
    if (g_proc_redirect_active) {
        return 0;
    }
    g_proc_redirect_active = true;
    int fake_fd = redirect_proc_file(pathname, flags, mode);
    g_proc_redirect_active = false;
    return fake_fd;
}

void ignore_limbus_sigalrm_if_needed() {
    if (!is_limbus_container_process()) {
        return;
    }
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = SIG_IGN;
    sigemptyset(&action.sa_mask);
    int ret = sigaction(SIGALRM, &action, nullptr);
    ALOGE("sigaction >>> install Limbus container SIGALRM ignore ret : %d errno : %d", ret, errno);
}

void IOUniformer::init_env_before_all() {
    if (!need_load_env) {
        return;
    }
    need_load_env = false;
    char *ld_preload = getenv("LD_PRELOAD");
    if (!ld_preload || !strstr(ld_preload, CORE_SO_NAME)) {
        return;
    }
    execve_process = true;
    char *process_name = get_process_name();
    ALOGI("Start init env : %s", process_name);
    free(process_name);
    char src_key[KEY_MAX];
    char dst_key[KEY_MAX];
    int i = 0;
    while (true) {
        memset(src_key, 0, sizeof(src_key));
        memset(dst_key, 0, sizeof(dst_key));
        sprintf(src_key, "V_REPLACE_ITEM_SRC_%d", i);
        sprintf(dst_key, "V_REPLACE_ITEM_DST_%d", i);
        char *src_value = getenv(src_key);
        if (!src_value) {
            break;
        }
        char *dst_value = getenv(dst_key);
        add_replace_item(src_value, dst_value);
        i++;
    }
    i = 0;
    while (true) {
        memset(src_key, 0, sizeof(src_key));
        sprintf(src_key, "V_KEEP_ITEM_%d", i);
        char *keep_value = getenv(src_key);
        if (!keep_value) {
            break;
        }
        add_keep_item(keep_value);
        i++;
    }
    i = 0;
    while (true) {
        memset(src_key, 0, sizeof(src_key));
        sprintf(src_key, "V_FORBID_ITEM_%d", i);
        char *forbid_value = getenv(src_key);
        if (!forbid_value) {
            break;
        }
        add_forbidden_item(forbid_value);
        i++;
    }
    char *api_level_char = getenv("V_API_LEVEL");
    if (api_level_char != NULL) {
        int api_level = atoi(api_level_char);
        startIOHook(api_level);
    }
}

// build 293：libc 内联钩子完整性监测。小米平板 6 Pro 上 AppSealing 线程在 libc.so+0x6453c 反复触发
// ILL_ILLOPC，疑为反挂钩检测只还原了我们 16 字节跳板的一部分。挂钩成功后记录入口 16 字节，维护线程
// 每轮比对，发生变化即把函数名、libc 偏移、前后字节持久化（每个符号最多报告 4 次不同变化）。
struct LimbusHookIntegrityEntry {
    const char *symbol;
    uintptr_t address;
    uintptr_t module_base;
    uint32_t words[4];
    int reports;
};
static LimbusHookIntegrityEntry g_limbus_hook_integrity[128];
static volatile int g_limbus_hook_integrity_count = 0;
static volatile int g_limbus_hook_integrity_table_written = 0;

static void limbus_register_hook_integrity(const char *symbol, void *address) {
    int index = g_limbus_hook_integrity_count;
    if (address == nullptr || index >= static_cast<int>(sizeof(g_limbus_hook_integrity) / sizeof(g_limbus_hook_integrity[0]))) {
        return;
    }
    LimbusHookIntegrityEntry &entry = g_limbus_hook_integrity[index];
    entry.symbol = symbol;
    entry.address = reinterpret_cast<uintptr_t>(address);
    Dl_info info = {};
    entry.module_base = dladdr(address, &info) != 0 ? reinterpret_cast<uintptr_t>(info.dli_fbase) : 0;
    memcpy(entry.words, address, sizeof(entry.words));
    entry.reports = 0;
    __sync_synchronize();
    g_limbus_hook_integrity_count = index + 1;
}

// build 294：内联钩子越界保护。And64InlineHook 跳板为 `ldr x17,#8; br x17; .quad 地址`，当 addr+8
// 未 8 字节对齐时前置 nop，共 20 字节，否则 16 字节。小米平板 6 Pro（Android 15）的 libc 中 execve 只有
// 8 字节（`bti c; b __execve`）、_exit 只有 16 字节、connect 为 16 字节间接跳转桩，跳板写出函数边界后
// 覆盖了相邻的 execvp / exit / sendmmsg，导致 Runtime.exec 子进程在 execvp 原地死循环（Warning 后黑屏）
// 与 exit 首字变成 UDF（SIGILL 风暴）。挂钩前按模块 ELF 符号表计算「到下一个函数起点」的可用空间：
// 放得下直接挂；放不下时若目标是直接跳转桩（b imm26）或间接跳转桩（adrp; ldr x16/x17; br），改挂真实目标；
// 仍放不下则跳过该钩子。每个钩子的决策都写入诊断日志。
static void limbus_persist_signal_text(const char *message, size_t length);

struct LimbusSymbolStartTable {
    uintptr_t base;
    uintptr_t *starts;
    size_t count;
    bool loaded;
};
static LimbusSymbolStartTable g_limbus_symbol_tables[4] = {};

static int limbus_compare_uintptr(const void *a, const void *b) {
    uintptr_t x = *static_cast<const uintptr_t *>(a);
    uintptr_t y = *static_cast<const uintptr_t *>(b);
    return x < y ? -1 : (x > y ? 1 : 0);
}

static bool limbus_load_symbol_starts(const char *path, LimbusSymbolStartTable *table) {
    long fd = limbus_raw_syscall_errno6(__NR_openat, AT_FDCWD, reinterpret_cast<long>(path),
                                        O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    struct stat st = {};
    if (limbus_raw_syscall_errno6(__NR_fstat, fd, reinterpret_cast<long>(&st)) != 0
            || st.st_size <= static_cast<off_t>(sizeof(ElfW(Ehdr)))) {
        limbus_raw_syscall_errno6(__NR_close, fd);
        return false;
    }
    size_t size = static_cast<size_t>(st.st_size);
    long mapped = limbus_raw_syscall_errno6(__NR_mmap, 0, static_cast<long>(size), PROT_READ, MAP_PRIVATE, fd, 0);
    limbus_raw_syscall_errno6(__NR_close, fd);
    if (mapped == -1 || mapped == 0) {
        return false;
    }
    const uint8_t *data = reinterpret_cast<const uint8_t *>(mapped);
    bool ok = false;
    const auto *ehdr = reinterpret_cast<const ElfW(Ehdr) *>(data);
    if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) == 0 && ehdr->e_ident[EI_CLASS] == ELFCLASS64
            && ehdr->e_shoff != 0 && ehdr->e_shentsize == sizeof(ElfW(Shdr))
            && ehdr->e_shoff + static_cast<size_t>(ehdr->e_shnum) * sizeof(ElfW(Shdr)) <= size) {
        const auto *shdrs = reinterpret_cast<const ElfW(Shdr) *>(data + ehdr->e_shoff);
        size_t capacity = 0;
        for (int i = 0; i < ehdr->e_shnum; ++i) {
            if (shdrs[i].sh_type == SHT_DYNSYM || shdrs[i].sh_type == SHT_SYMTAB) {
                capacity += shdrs[i].sh_size / sizeof(ElfW(Sym));
            }
        }
        uintptr_t *starts = capacity > 0 ? static_cast<uintptr_t *>(malloc(capacity * sizeof(uintptr_t))) : nullptr;
        size_t count = 0;
        for (int i = 0; starts != nullptr && i < ehdr->e_shnum; ++i) {
            const ElfW(Shdr) &sh = shdrs[i];
            if ((sh.sh_type != SHT_DYNSYM && sh.sh_type != SHT_SYMTAB)
                    || sh.sh_offset + sh.sh_size > size) {
                continue;
            }
            const auto *syms = reinterpret_cast<const ElfW(Sym) *>(data + sh.sh_offset);
            size_t n = sh.sh_size / sizeof(ElfW(Sym));
            for (size_t k = 0; k < n; ++k) {
                unsigned type = ELF64_ST_TYPE(syms[k].st_info);
                if ((type == STT_FUNC || type == STT_GNU_IFUNC) && syms[k].st_value != 0
                        && syms[k].st_shndx != SHN_UNDEF) {
                    starts[count++] = static_cast<uintptr_t>(syms[k].st_value);
                }
            }
        }
        if (count > 0) {
            qsort(starts, count, sizeof(uintptr_t), limbus_compare_uintptr);
            size_t unique = 1;
            for (size_t k = 1; k < count; ++k) {
                if (starts[k] != starts[unique - 1]) starts[unique++] = starts[k];
            }
            table->starts = starts;
            table->count = unique;
            ok = true;
        } else {
            free(starts);
        }
    }
    limbus_raw_syscall_errno6(__NR_munmap, mapped, static_cast<long>(size));
    return ok;
}

static LimbusSymbolStartTable *limbus_symbol_table_for(uintptr_t address) {
    Dl_info info = {};
    if (dladdr(reinterpret_cast<void *>(address), &info) == 0 || info.dli_fbase == nullptr
            || info.dli_fname == nullptr) {
        return nullptr;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);
    LimbusSymbolStartTable *free_slot = nullptr;
    for (auto &table : g_limbus_symbol_tables) {
        if (table.base == base) {
            return table.loaded ? &table : nullptr;
        }
        if (table.base == 0 && free_slot == nullptr) {
            free_slot = &table;
        }
    }
    if (free_slot == nullptr) {
        return nullptr;
    }
    free_slot->base = base;
    free_slot->loaded = limbus_load_symbol_starts(info.dli_fname, free_slot);
    ALOGI("IO hook >>> symbol table %s base=%p loaded=%d functions=%zu",
          info.dli_fname, info.dli_fbase, free_slot->loaded ? 1 : 0, free_slot->count);
    return free_slot->loaded ? free_slot : nullptr;
}

// 返回 address 到同模块下一个函数起点的字节数；-1 表示无法确定（未找到符号表或地址不是已知函数起点）。
static long limbus_hook_room(uintptr_t address, uintptr_t *module_base) {
    LimbusSymbolStartTable *table = limbus_symbol_table_for(address);
    if (table == nullptr) {
        return -1;
    }
    if (module_base != nullptr) *module_base = table->base;
    uintptr_t offset = address - table->base;
    size_t lo = 0, hi = table->count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (table->starts[mid] <= offset) lo = mid + 1; else hi = mid;
    }
    if (lo == 0 || table->starts[lo - 1] != offset) {
        return -1;
    }
    if (lo >= table->count) {
        return 4096;
    }
    return static_cast<long>(table->starts[lo] - offset);
}

static inline long limbus_hook_patch_length(uintptr_t address) {
    return ((address + 8) & 7u) != 0 ? 20 : 16;
}

static inline bool limbus_is_bti_or_nop(uint32_t word) {
    return word == 0xd503201fu || word == 0xd503241fu || word == 0xd503245fu
            || word == 0xd503249fu || word == 0xd50324dfu;
}

// 识别纯跳转桩并返回真实目标：`[bti] b imm26` 或 `[bti] adrp xN; ldr x16/x17,[xN,#imm]; br x16/x17`。
static uintptr_t limbus_follow_jump_stub(uintptr_t address) {
    const auto *code = reinterpret_cast<const volatile uint32_t *>(address);
    size_t index = 0;
    while (index < 2 && limbus_is_bti_or_nop(code[index])) {
        ++index;
    }
    uintptr_t pc = address + index * 4;
    uint32_t w0 = code[index];
    if ((w0 >> 26) == 0x05u) {
        int64_t imm = static_cast<int64_t>(w0 & 0x3ffffffu);
        if (imm & (1 << 25)) imm -= (1 << 26);
        return static_cast<uintptr_t>(static_cast<int64_t>(pc) + imm * 4);
    }
    uint32_t w1 = code[index + 1];
    uint32_t w2 = code[index + 2];
    if ((w0 & 0x9f000000u) == 0x90000000u
            && (w1 & 0xffc00000u) == 0xf9400000u
            && (w2 & 0xfffffc1fu) == 0xd61f0000u) {
        uint32_t adrp_rd = w0 & 31u;
        uint32_t ldr_rn = (w1 >> 5) & 31u;
        uint32_t ldr_rt = w1 & 31u;
        uint32_t br_rn = (w2 >> 5) & 31u;
        if (adrp_rd != ldr_rn || ldr_rt != br_rn || (ldr_rt != 16u && ldr_rt != 17u)) {
            return 0;
        }
        int64_t immlo = (w0 >> 29) & 3;
        int64_t immhi = (w0 >> 5) & 0x7ffff;
        int64_t imm = (immhi << 2) | immlo;
        if (imm & (1 << 20)) imm -= (1 << 21);
        uintptr_t page = (pc & ~static_cast<uintptr_t>(0xfff)) + static_cast<uintptr_t>(imm << 12);
        uintptr_t slot = page + ((w1 >> 10) & 0xfffu) * 8u;
        return *reinterpret_cast<const volatile uintptr_t *>(slot);
    }
    return 0;
}

static void limbus_log_hook_plan(const char *symbol, uintptr_t original, uintptr_t chosen,
                                 uintptr_t base, long room, long patch, const char *action) {
    char line[256];
    int n = snprintf(line, sizeof(line),
                     "Limbus hook plan: symbol=%s offset=0x%lx room=%ld patch=%ld action=%s target_offset=0x%lx\n",
                     symbol,
                     static_cast<unsigned long>(base != 0 ? original - base : original),
                     room, patch, action,
                     static_cast<unsigned long>(chosen != 0 && base != 0 ? chosen - base : chosen));
    if (n > 0) {
        size_t len = static_cast<size_t>(n) < sizeof(line) ? static_cast<size_t>(n) : sizeof(line) - 1;
        ALOGE("%.*s", static_cast<int>(len - 1), line);
        limbus_persist_signal_text(line, len);
    }
}

// 返回可安全写入跳板的地址；nullptr 表示必须跳过该钩子。
static void *limbus_resolve_safe_hook_target(const char *symbol, void *address) {
    uintptr_t original = reinterpret_cast<uintptr_t>(address);
    uintptr_t current = original;
    uintptr_t base = 0;
    bool followed = false;
    for (int depth = 0; depth < 3; ++depth) {
        uintptr_t current_base = 0;
        long room = limbus_hook_room(current, &current_base);
        if (base == 0) base = current_base;
        long patch = limbus_hook_patch_length(current);
        if (room < 0) {
            if (!followed) {
                // 无法确定边界（符号表缺失等）时保持旧行为，但留痕。
                limbus_log_hook_plan(symbol, original, current, base, room, patch, "unknown-room");
                return reinterpret_cast<void *>(current);
            }
            limbus_log_hook_plan(symbol, original, current, base, room, patch, "skip-unknown-target");
            return nullptr;
        }
        if (patch <= room) {
            limbus_log_hook_plan(symbol, original, current, base, room, patch, followed ? "follow" : "direct");
            return reinterpret_cast<void *>(current);
        }
        uintptr_t next = limbus_follow_jump_stub(current);
        if (next == 0 || next == current) {
            limbus_log_hook_plan(symbol, original, current, base, room, patch, "skip-too-small");
            return nullptr;
        }
        current = next;
        followed = true;
    }
    limbus_log_hook_plan(symbol, original, current, base, -1, 0, "skip-depth");
    return nullptr;
}

static inline void
hook_function(void *handle, const char *symbol, void *new_func, void **old_func) {
    void *addr = dlsym(handle, symbol);
    if (addr == NULL) {
        ALOGE("Not found symbol : %s", symbol);
        return;
    }
    addr = limbus_resolve_safe_hook_target(symbol, addr);
    if (addr == NULL) {
        return;
    }
    // bionic 的 open/open64 等可能导出同一个地址，不能把第一次跳转内嵌的指针再当指令搬运。
    struct InstalledIoHook {
        void *address;
        void *replacement;
        void *original;
        const char *symbol;
    };
    static InstalledIoHook installed[128] = {};
    static size_t installed_count = 0;
    static pthread_mutex_t installed_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&installed_lock);
    for (size_t index = 0; index < installed_count; ++index) {
        const InstalledIoHook &existing = installed[index];
        if (existing.address != addr) continue;
        if (existing.replacement == new_func
                || limbus_equivalent_io_aliases(existing.symbol, symbol)) {
            if (old_func != nullptr) *old_func = existing.original;
            ALOGE("IO hook >>> reuse libc alias %s -> %s address=%p original=%p",
                  symbol, existing.symbol, addr, existing.original);
        } else {
            // 未知的同址不同语义 hook 不可组合；明确拒绝第二次改写，避免损坏既有跳板。
            ALOGE("IO hook >>> reject conflicting hook %s / %s address=%p",
                  symbol, existing.symbol, addr);
        }
        pthread_mutex_unlock(&installed_lock);
        return;
    }
    if (installed_count == sizeof(installed) / sizeof(installed[0])) {
        ALOGE("IO hook >>> registry capacity exceeded symbol=%s", symbol);
        pthread_mutex_unlock(&installed_lock);
        return;
    }
    void *original = limbus_install_published_inline_hook(
            MSHookFunction, addr, new_func, old_func);
    if (original != nullptr) {
        installed[installed_count++] = {addr, new_func, original, symbol};
        limbus_register_hook_integrity(symbol, addr);
    } else {
        ALOGE("IO hook >>> installation failed symbol=%s address=%p", symbol, addr);
    }
    pthread_mutex_unlock(&installed_lock);
}

void onSoLoaded(const char *name, void *handle);

void IOUniformer::relocate(const char *orig_path, const char *new_path) {
    add_replace_item(orig_path, new_path);
}

const char *IOUniformer::query(const char *orig_path, char *const buffer, const size_t size) {
    return relocate_path(orig_path, buffer, size);
}

void IOUniformer::whitelist(const char *_path) {
    add_keep_item(_path);
}

void IOUniformer::forbid(const char *_path) {
    add_forbidden_item(_path);
}

void IOUniformer::readOnly(const char *_path) {
    add_readonly_item(_path);
}

const char *IOUniformer::reverse(const char *_path, char *const buffer, const size_t size) {
    return reverse_relocate_path(_path, buffer, size);
}


__BEGIN_DECLS

// int faccessat(int dirfd, const char *pathname, int mode, int flags);
HOOK_DEF(int, faccessat, int dirfd, const char *pathname, int mode, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_faccessat, dirfd, reinterpret_cast<long>(pathname), mode, flags));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_metadata_path_with_dirfd(dirfd, pathname, temp, sizeof(temp));
    limbus_log_io_path("faccessat", pathname, relocated_path);
    if (relocated_path && !(mode & W_OK && isReadOnly(relocated_path))) {
        int ret = static_cast<int>(syscall(__NR_faccessat, dirfd, relocated_path, mode, flags));
        if (ret < 0) {
            limbus_log_io_failure("faccessat", pathname, relocated_path, ret, errno);
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("faccessat", pathname, relocated_path, -1, errno);
    return -1;
}

// int fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);
HOOK_DEF(int, fchmodat, int dirfd, const char *pathname, mode_t mode, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_fchmodat, dirfd, reinterpret_cast<long>(pathname), mode, flags));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_fchmodat, dirfd, relocated_path, mode, flags));
    }
    errno = EACCES;
    return -1;
}

// int fstatat64(int dirfd, const char *pathname, struct stat *buf, int flags);
HOOK_DEF(int, fstatat64, int dirfd, const char *pathname, struct stat *buf, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_newfstatat, dirfd, reinterpret_cast<long>(pathname), reinterpret_cast<long>(buf), flags));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_metadata_path_with_dirfd(dirfd, pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        int ret = static_cast<int>(syscall(__NR_newfstatat, dirfd, relocated_path, buf, flags));
        if (is_TED_Enable()) {
            int fd = originalInterface::original_openat(AT_FDCWD, relocated_path, O_RDONLY, 0);

            if (fd > 0) {
                if (EncryptFile::isEncryptFile(fd)) {
                    EncryptFile ef(relocated_path);
                    if (ef.create(fd, ENCRYPT_READ)) {
                        ef.fstat(fd, buf);
                    }
                }
                originalInterface::original_close(fd);
            }
        }
        return ret;
    }
    errno = EACCES;
    return -1;
}

// int kill(pid_t pid, int sig);
HOOK_DEF(int, kill, pid_t pid, int sig) {
    if (is_limbus_forked_child_process()) {
        if (is_limbus_parent_process_target(pid) && should_block_limbus_terminating_signal(sig)) {
            return block_limbus_signal_int();
        }
        return static_cast<int>(syscall(__NR_kill, pid, sig));
    }
    pid_t self = getpid();
    ALOGE("kill >>> pid : %d, sig : %d, self : %d", pid, sig, self);
    if (should_block_limbus_terminating_signal(sig)) {
        ALOGE("kill >>> blocked Limbus container signal : %d target : %d", sig, pid);
        return block_limbus_signal_int();
    }
    if (pid == self && sig == SIGALRM) {
        char *process_name = get_process_name();
        bool is_limbus_container = process_name
                && (strstr(process_name, "limbuspe.box") != nullptr
                || strstr(process_name, "limbuszhcn") != nullptr);
        ALOGE("kill >>> self SIGALRM process : %s, blocked : %d",
              process_name ? process_name : "<null>", is_limbus_container ? 1 : 0);
        free(process_name);
        if (is_limbus_container) {
            return 0;
        }
    }
    return static_cast<int>(syscall(__NR_kill, pid, sig));
}

static bool is_limbus_one_shot_one_sec_itimer(const struct itimerval *value) {
    return value != nullptr
           && value->it_value.tv_sec == 1
           && value->it_value.tv_usec == 0
           && value->it_interval.tv_sec == 0
           && value->it_interval.tv_usec == 0;
}

[[noreturn]] static void park_limbus_appsealing_killer_thread(const char *source, pid_t tid, pid_t pid) {
    ALOGE("%s >>> parking AppSealing delayed killer thread tid=%d pid=%d", source, tid, pid);
    for (;;) {
        struct timespec ts = { 3600, 0 };
        nanosleep(&ts, nullptr);
    }
}

// unsigned int alarm(unsigned int seconds);
HOOK_DEF(unsigned int, alarm, unsigned int seconds) {
    if (seconds > 0 && is_limbus_container_process()) {
        pid_t tid = static_cast<pid_t>(syscall(__NR_gettid));
        pid_t pid = getpid();
        ALOGE("alarm >>> blocked Limbus container alarm seconds : %u tid : %d pid : %d",
              seconds, tid, pid);
        if (seconds == 1 && tid != pid) {
            // 与 setitimer(1s) 保持一致：在 Native 安全点永久挂起后台检测线程，
            // 避免在附着 ART 的 Java 线程中直接 pthread_exit 引发未 detach 异常或持锁泄漏。
            park_limbus_appsealing_killer_thread("alarm", tid, pid);
        }
        return 0;
    }
    return orig_alarm(seconds);
}

// int setitimer(int which, const struct itimerval *new_value, struct itimerval *old_value);
HOOK_DEF(int, setitimer, int which, const struct itimerval *new_value, struct itimerval *old_value) {
    if (which == ITIMER_REAL && new_value && is_limbus_container_process()) {
        pid_t tid = static_cast<pid_t>(syscall(__NR_gettid));
        pid_t pid = getpid();
        ALOGE("setitimer >>> blocked Limbus container ITIMER_REAL sec : %ld usec : %ld interval_sec : %ld interval_usec : %ld tid : %d pid : %d",
              static_cast<long>(new_value->it_value.tv_sec),
              static_cast<long>(new_value->it_value.tv_usec),
              static_cast<long>(new_value->it_interval.tv_sec),
              static_cast<long>(new_value->it_interval.tv_usec),
              tid, pid);
        if (is_limbus_one_shot_one_sec_itimer(new_value) && tid != pid) {
            // AppSealing 后台检测线程（可能附着在 ART JavaVM 上）触发 MemoryHash 后会调用单次 1s ITIMER_REAL，
            // 若直接返回 0，该线程会在数百毫秒后主动触发 SIGSEGV 崩死进程；
            // 在 Native 安全点永久 nanosleep 挂起既可阻断自杀链路，又避免触发 ART DetachCurrentThread 致命检查。
            park_limbus_appsealing_killer_thread("setitimer", tid, pid);
        }
        if (old_value) {
            memset(old_value, 0, sizeof(*old_value));
        }
        return 0;
    }
    return orig_setitimer(which, new_value, old_value);
}

// int raise(int sig);
HOOK_DEF(int, raise, int sig) {
    if (is_limbus_forked_child_process()) {
        return orig_raise(sig);
    }
    if (should_block_limbus_terminating_signal(sig)) {
        ALOGE("raise >>> blocked Limbus container signal : %d", sig);
        return block_limbus_signal_int();
    }
    if (sig == SIGALRM && is_limbus_container_process()) {
        ALOGE("raise >>> blocked Limbus container SIGALRM");
        return 0;
    }
    return orig_raise(sig);
}

// int tkill(pid_t tid, int sig);
HOOK_DEF(int, tkill, pid_t tid, int sig) {
    if (is_limbus_forked_child_process()) {
        return orig_tkill(tid, sig);
    }
    ALOGE("tkill >>> tid : %d, sig : %d", tid, sig);
    log_limbus_signal_diagnostic("tkill", tid, sig);
    if (should_block_limbus_terminating_signal(sig)) {
        ALOGE("tkill >>> blocked Limbus container signal : %d tid : %d", sig, tid);
        return block_limbus_signal_int();
    }
    if (sig == SIGALRM && is_limbus_container_process()) {
        ALOGE("tkill >>> blocked Limbus container SIGALRM");
        return 0;
    }
    return orig_tkill(tid, sig);
}

// int tgkill(pid_t tgid, pid_t tid, int sig);
HOOK_DEF(int, tgkill, pid_t tgid, pid_t tid, int sig) {
    if (is_limbus_forked_child_process()) {
        if (is_limbus_parent_process_target(tgid) && should_block_limbus_terminating_signal(sig)) {
            return block_limbus_signal_int();
        }
        return orig_tgkill(tgid, tid, sig);
    }
    pid_t self = getpid();
    if (!is_limbus_allowed_signal_noise(sig)) {
        ALOGE("tgkill >>> tgid : %d, tid : %d, sig : %d, self : %d", tgid, tid, sig, self);
    }
    log_limbus_signal_diagnostic("tgkill", tid, sig);
    if (should_block_limbus_terminating_signal(sig)) {
        ALOGE("tgkill >>> blocked Limbus container signal : %d tid : %d", sig, tid);
        return block_limbus_signal_int();
    }
    if (tgid == self && sig == SIGALRM && is_limbus_container_process()) {
        ALOGE("tgkill >>> blocked Limbus container self SIGALRM");
        return 0;
    }
    return orig_tgkill(tgid, tid, sig);
}

// int pthread_kill(pthread_t thread, int sig);
HOOK_DEF(int, pthread_kill, pthread_t thread, int sig) {
    if (is_limbus_forked_child_process()) {
        return orig_pthread_kill(thread, sig);
    }
    if (!is_limbus_allowed_signal_noise(sig)) {
        ALOGE("pthread_kill >>> sig : %d", sig);
    }
    log_limbus_signal_diagnostic("pthread_kill", static_cast<pid_t>(syscall(__NR_gettid)), sig);
    if (should_block_limbus_terminating_signal(sig)) {
        ALOGE("pthread_kill >>> blocked Limbus container signal : %d", sig);
        return block_limbus_signal_int();
    }
    if (sig == SIGALRM && is_limbus_container_process()) {
        ALOGE("pthread_kill >>> blocked Limbus container SIGALRM");
        return 0;
    }
    return orig_pthread_kill(thread, sig);
}

// void exit(int status);
HOOK_DEF(void, exit, int status) {
    if (is_limbus_forked_child_process()) {
        limbus_raw_exit_group_now(status);
    }
    if (is_limbus_container_process()) {
        if (handle_limbus_process_exit("exit", status, __builtin_return_address(0))) {
            return;
        }
    }
    orig_exit(status);
}

// void _exit(int status);
HOOK_DEF(void, _exit, int status) {
    if (is_limbus_forked_child_process()) {
        limbus_raw_exit_group_now(status);
    }
    if (is_limbus_container_process()) {
        handle_limbus_process_exit("_exit", status, __builtin_return_address(0));
    }
    orig__exit(status);
}

// void abort(void);
HOOK_DEF(void, abort) {
    if (is_limbus_forked_child_process()) {
        orig_abort();
        limbus_raw_exit_group_now(128 + SIGABRT);
    }
    if (is_limbus_container_process()) {
        handle_limbus_process_exit("abort", 0, __builtin_return_address(0));
    }
    orig_abort();
}

static void limbus_sigsegv_guard(int sig, siginfo_t *info, void *context);
static void limbus_sigill_guard(int sig, siginfo_t *info, void *context);
static void maintain_limbus_sigsegv_guard();
static void maintain_limbus_sigill_guard();
static bool limbus_is_fatal_recorded_signal(int sig);
static int limbus_fatal_recorder_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
static void maintain_limbus_fatal_signal_recorders();
static void limbus_prepare_child_path_relocation();
static void limbus_persist_signal_text(const char *message, size_t length);
static void maintain_limbus_hook_integrity();
static void limbus_record_fatal_signal(const char *label, int sig, siginfo_t *info, void *context);
// build 293：fork/vfork 子进程原先收到致命信号即静默退出，现在退出前先落盘（每个子进程最多 4 条）。
static volatile long g_limbus_child_signal_pid = 0;
static volatile int g_limbus_child_signal_records = 0;
static void limbus_record_child_fatal_signal(int sig, siginfo_t *info, void *context) {
    long cur_pid = limbus_raw_getpid();
    if (g_limbus_child_signal_pid != cur_pid) {
        g_limbus_child_signal_pid = cur_pid;
        g_limbus_child_signal_records = 0;
    }
    if (g_limbus_child_signal_records >= 4) {
        return;
    }
    g_limbus_child_signal_records = g_limbus_child_signal_records + 1;
    limbus_record_fatal_signal("Limbus child fatal signal:", sig, info, context);
}
static volatile sig_atomic_t g_limbus_sigill_record_count = 0;

static int collect_limbus_signal_module(struct dl_phdr_info *info, size_t, void *data) {
    if (info == nullptr || data == nullptr || info->dlpi_phdr == nullptr) {
        return 0;
    }
    auto *state = reinterpret_cast<std::pair<LimbusSignalModule *, size_t> *>(data);
    if (state->second >= kLimbusSignalModuleLimit) {
        return 1;
    }
    uintptr_t start = UINTPTR_MAX;
    uintptr_t end = 0;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) &header = info->dlpi_phdr[i];
        if (header.p_type != PT_LOAD || header.p_memsz == 0) {
            continue;
        }
        uintptr_t segment_start = static_cast<uintptr_t>(info->dlpi_addr) + header.p_vaddr;
        uintptr_t segment_end = segment_start + header.p_memsz;
        if (segment_start < start) {
            start = segment_start;
        }
        if (segment_end > end) {
            end = segment_end;
        }
    }
    if (start == UINTPTR_MAX || end <= start) {
        return 0;
    }
    LimbusSignalModule &module = state->first[state->second++];
    module.start = start;
    module.end = end;
    const char *path = info->dlpi_name;
    const char *name = path == nullptr || path[0] == '\0' ? "<main>" : strrchr(path, '/');
    if (name != nullptr && name[0] == '/') {
        name++;
    }
    if (name == nullptr || name[0] == '\0') {
        name = "<unknown>";
    }
    size_t length = strnlen(name, kLimbusSignalModuleNameSize - 1);
    memcpy(module.name, name, length);
    module.name[length] = '\0';
    return 0;
}

static size_t collect_limbus_signal_exec_maps(
        std::pair<LimbusSignalModule *, size_t> *state) {
    if (state == nullptr || state->second >= kLimbusSignalModuleLimit) {
        return 0;
    }
    size_t initial_count = state->second;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        return 0;
    }

    char line[PATH_MAX + 128];
    while (state->second < kLimbusSignalModuleLimit
            && fgets(line, sizeof(line), maps) != nullptr) {
        uintptr_t start = 0;
        uintptr_t end = 0;
        unsigned long offset = 0;
        unsigned long inode = 0;
        char permissions[5] = {};
        char device[16] = {};
        char path[PATH_MAX] = {};
        int fields = sscanf(line,
                            "%lx-%lx %4s %lx %15s %lu %4095s",
                            &start,
                            &end,
                            permissions,
                            &offset,
                            device,
                            &inode,
                            path);
        if (fields < 6 || end <= start || permissions[2] != 'x') {
            continue;
        }

        /*
         * dl_iterate_phdr 不会报告 ART 的 OAT/JIT/匿名执行区。Android 16 当前故障
         * 正发生在低 4GB 代码地址，因此只缓存这些缺口，避免普通共享库重复占满表。
         */
        bool low_exec_map = end <= 0x100000000ULL;
        bool art_exec_map = strstr(path, "oat") != nullptr
                || strstr(path, "jit") != nullptr
                || strstr(path, "dalvik") != nullptr
                || strstr(path, "base.apk") != nullptr;
        if (!low_exec_map && !art_exec_map) {
            continue;
        }

        LimbusSignalModule &module = state->first[state->second++];
        module.start = start;
        module.end = end;
        const char *name = path[0] == '\0' ? "<anonymous-exec>" : strrchr(path, '/');
        if (name != nullptr && name[0] == '/') {
            name++;
        }
        if (name == nullptr || name[0] == '\0') {
            name = path[0] == '\0' ? "<anonymous-exec>" : path;
        }
        size_t length = strnlen(name, kLimbusSignalModuleNameSize - 1);
        memcpy(module.name, name, length);
        module.name[length] = '\0';
    }
    fclose(maps);
    return state->second - initial_count;
}

static void refresh_limbus_signal_modules() {
    if (!is_limbus_container_process() || is_limbus_forked_child_process()) {
        return;
    }
    int active = g_limbus_signal_module_active == 0 ? 0 : 1;
    int next = active == 0 ? 1 : 0;
    memset(g_limbus_signal_modules[next], 0, sizeof(g_limbus_signal_modules[next]));
    std::pair<LimbusSignalModule *, size_t> state = {
            g_limbus_signal_modules[next],
            0,
    };
    // 先记录装载器看不到的 ART 执行区，再补充常规 ELF 模块。
    size_t exec_maps_added = collect_limbus_signal_exec_maps(&state);
    if (exec_maps_added == 0) {
        // 如果当前环境暂不可读 /proc/self/maps，保留旧缓存中的低地址与 ART 执行区条目。
        sig_atomic_t prev_count = g_limbus_signal_module_counts[active];
        if (prev_count > 0 && static_cast<size_t>(prev_count) <= kLimbusSignalModuleLimit) {
            for (sig_atomic_t i = 0; i < prev_count && state.second < kLimbusSignalModuleLimit; ++i) {
                const LimbusSignalModule &prev = g_limbus_signal_modules[active][i];
                bool is_preserved_exec = prev.end <= 0x100000000ULL
                        || strstr(prev.name, "oat") != nullptr
                        || strstr(prev.name, "jit") != nullptr
                        || strstr(prev.name, "dalvik") != nullptr
                        || strstr(prev.name, "base.apk") != nullptr
                        || strcmp(prev.name, "<anonymous-exec>") == 0;
                if (is_preserved_exec) {
                    state.first[state.second++] = prev;
                }
            }
        }
    }
    dl_iterate_phdr(collect_limbus_signal_module, &state);
    if (state.second == 0 && g_limbus_signal_module_counts[active] > 0) {
        return;
    }
    g_limbus_signal_module_counts[next] = static_cast<sig_atomic_t>(state.second);
    __sync_synchronize();
    g_limbus_signal_module_active = static_cast<sig_atomic_t>(next);
}

static char *limbus_signal_append_text(char *cursor, char *end, const char *text) {
    if (text == nullptr) {
        return cursor;
    }
    while (cursor < end && *text != '\0') {
        *cursor++ = *text++;
    }
    return cursor;
}

static char *limbus_signal_append_hex(char *cursor, char *end, uintptr_t value) {
    static const char hex[] = "0123456789abcdef";
    if (end - cursor < 18) {
        return cursor;
    }
    *cursor++ = '0';
    *cursor++ = 'x';
    for (int shift = static_cast<int>(sizeof(uintptr_t) * 8) - 4; shift >= 0; shift -= 4) {
        *cursor++ = hex[(value >> shift) & 0xf];
    }
    return cursor;
}

static char *limbus_signal_append_signed(char *cursor, char *end, long value) {
    char digits[32];
    size_t count = 0;
    unsigned long magnitude;
    if (value < 0) {
        if (cursor < end) {
            *cursor++ = '-';
        }
        magnitude = static_cast<unsigned long>(-(value + 1)) + 1;
    } else {
        magnitude = static_cast<unsigned long>(value);
    }
    do {
        digits[count++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0 && count < sizeof(digits));
    while (count > 0 && cursor < end) {
        *cursor++ = digits[--count];
    }
    return cursor;
}

static char *limbus_signal_append_module(char *cursor,
                                         char *end,
                                         const char *label,
                                         uintptr_t address) {
    cursor = limbus_signal_append_text(cursor, end, label);
    int active = g_limbus_signal_module_active == 0 ? 0 : 1;
    sig_atomic_t count = g_limbus_signal_module_counts[active];
    if (count < 0 || static_cast<size_t>(count) > kLimbusSignalModuleLimit) {
        count = 0;
    }
    const LimbusSignalModule *match = nullptr;
    for (sig_atomic_t i = 0; i < count; ++i) {
        const LimbusSignalModule &module = g_limbus_signal_modules[active][i];
        if (address >= module.start && address < module.end) {
            match = &module;
            break;
        }
    }
    if (match == nullptr) {
        return limbus_signal_append_text(cursor, end, "<unknown>");
    }
    cursor = limbus_signal_append_text(cursor, end, match->name);
    cursor = limbus_signal_append_text(cursor, end, "+");
    return limbus_signal_append_hex(cursor, end, address - match->start);
}

#if defined(__aarch64__)
static void limbus_persist_signal_diagnostic(const char *message, size_t length) {
    if (message == nullptr || length == 0) {
        return;
    }
    static const char *const paths[] = {
            "/data/user/0/io.limbuspe.box/no_backup/diagnostics/runtime-native_signal.log",
            "/data/data/io.limbuspe.box/no_backup/diagnostics/runtime-native_signal.log",
    };
    for (const char *path : paths) {
        long fd = limbus_signal_raw_syscall4(
                __NR_openat,
                AT_FDCWD,
                reinterpret_cast<long>(path),
                O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
                0600);
        if (fd >= 0) {
            limbus_signal_raw_syscall4(
                    __NR_write,
                    fd,
                    reinterpret_cast<long>(message),
                    static_cast<long>(length),
                    0);
            limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
            break;
        }
    }
}

static char *limbus_signal_append_proc_map(char *cursor,
                                           char *end,
                                           const char *label,
                                           uintptr_t address) {
    cursor = limbus_signal_append_text(cursor, end, label);
    static const char maps_path[] = "/proc/self/maps";
    long fd = limbus_signal_raw_syscall4(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>(maps_path),
            O_RDONLY | O_CLOEXEC,
            0);
    if (fd < 0) {
        cursor = limbus_signal_append_text(cursor, end, "<open-err:");
        cursor = limbus_signal_append_signed(cursor, end, -fd);
        return limbus_signal_append_text(cursor, end, ">");
    }

    char read_buffer[512];
    char line[768];
    size_t line_length = 0;
    bool line_overflow = false;
    bool matched = false;
    long total_bytes = 0;
    long read_error = 0;
    while (!matched) {
        long count = limbus_signal_raw_syscall4(
                __NR_read,
                fd,
                reinterpret_cast<long>(read_buffer),
                sizeof(read_buffer),
                0);
        if (count < 0) {
            read_error = -count;
            break;
        }
        if (count == 0) {
            break;
        }
        total_bytes += count;
        for (long i = 0; i < count && !matched; ++i) {
            char value = read_buffer[i];
            if (value != '\n') {
                if (line_length < sizeof(line)) {
                    line[line_length++] = value;
                } else {
                    line_overflow = true;
                }
                continue;
            }

            if (!line_overflow && line_length > 0) {
                size_t position = 0;
                uintptr_t start = 0;
                uintptr_t finish = 0;
                while (position < line_length && line[position] != '-') {
                    char digit = line[position++];
                    unsigned value_digit;
                    if (digit >= '0' && digit <= '9') {
                        value_digit = static_cast<unsigned>(digit - '0');
                    } else if (digit >= 'a' && digit <= 'f') {
                        value_digit = static_cast<unsigned>(digit - 'a' + 10);
                    } else {
                        start = 0;
                        break;
                    }
                    start = (start << 4U) | value_digit;
                }
                if (position < line_length && line[position] == '-') {
                    position++;
                    while (position < line_length && line[position] != ' ') {
                        char digit = line[position++];
                        unsigned value_digit;
                        if (digit >= '0' && digit <= '9') {
                            value_digit = static_cast<unsigned>(digit - '0');
                        } else if (digit >= 'a' && digit <= 'f') {
                            value_digit = static_cast<unsigned>(digit - 'a' + 10);
                        } else {
                            finish = 0;
                            break;
                        }
                        finish = (finish << 4U) | value_digit;
                    }
                }

                if (address >= start && address < finish) {
                    /*
                     * 跳过权限、偏移、设备号和 inode，保留映射路径原文。
                     * 该解析器仅用于崩溃诊断，完全依赖栈缓冲和原始系统调用，
                     * 不会在信号上下文中触发 malloc、锁或现有 IO hook。
                     */
                    int remaining_fields = 4;
                    while (position < line_length && remaining_fields > 0) {
                        while (position < line_length && line[position] == ' ') {
                            position++;
                        }
                        while (position < line_length && line[position] != ' ') {
                            position++;
                        }
                        remaining_fields--;
                    }
                    while (position < line_length && line[position] == ' ') {
                        position++;
                    }
                    if (position >= line_length) {
                        cursor = limbus_signal_append_text(cursor, end, "<anonymous>");
                    } else {
                        while (position < line_length && cursor < end) {
                            *cursor++ = line[position++];
                        }
                    }
                    cursor = limbus_signal_append_text(cursor, end, "+");
                    cursor = limbus_signal_append_hex(cursor, end, address - start);
                    matched = true;
                }
            }
            line_length = 0;
            line_overflow = false;
        }
    }
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
    if (!matched) {
        if (read_error > 0) {
            cursor = limbus_signal_append_text(cursor, end, "<read-err:");
            cursor = limbus_signal_append_signed(cursor, end, read_error);
            cursor = limbus_signal_append_text(cursor, end, ">");
        } else if (total_bytes == 0) {
            cursor = limbus_signal_append_text(cursor, end, "<empty>");
        } else {
            cursor = limbus_signal_append_text(cursor, end, "<unknown>");
        }
    }
    return cursor;
}

static bool limbus_signal_is_mapped(uintptr_t address) {
    if (address == 0) {
        return false;
    }
    unsigned char residency = 0;
    constexpr uintptr_t page_size = 4096;
    uintptr_t page = address & ~(page_size - 1);
    return limbus_signal_raw_syscall4(
            __NR_mincore,
            static_cast<long>(page),
            static_cast<long>(page_size),
            reinterpret_cast<long>(&residency),
            0) == 0;
}

/*
 * build 296：IL2CPP 运行时崩溃取证。
 * v1.1.0 实机两次闪退均为 UnityMain 在 libil2cpp.so 运行时代码内读取 0x135 的 SIGSEGV，
 * 而磁盘上的 libil2cpp 代码段被 AppSealing 加密、系统也未生成 tombstone，无法离线定位函数。
 * 故障 PC 位于 libil2cpp 可执行映射时，在交给下游处理器前额外记录：
 *   1) 运行时已解密的故障点前后指令；
 *   2) 帧指针调用链（每帧换算为模块内偏移与文件偏移），前 4 帧附带返回点前的指令；
 *   3) 汉化运行库最近几次文本替换。
 * 全程只用栈缓冲与原始系统调用；每个进程最多记录 4 次。
 */
struct LimbusSignalMap {
    uintptr_t start;
    uintptr_t end;
    uintptr_t file_offset;
    char perms[5];
    char name[64];
};

static volatile sig_atomic_t g_limbus_il2cpp_fault_records = 0;

static uintptr_t limbus_signal_parse_map_hex(const char *text, size_t length, size_t *position) {
    uintptr_t value = 0;
    while (*position < length) {
        char digit = text[*position];
        unsigned digit_value;
        if (digit >= '0' && digit <= '9') {
            digit_value = static_cast<unsigned>(digit - '0');
        } else if (digit >= 'a' && digit <= 'f') {
            digit_value = static_cast<unsigned>(digit - 'a' + 10);
        } else {
            break;
        }
        value = (value << 4U) | digit_value;
        (*position)++;
    }
    return value;
}

/** 解析一行 /proc/self/maps：start-end perms offset dev inode path，只保留路径的文件名部分。 */
static bool limbus_signal_parse_map_line(const char *line, size_t length, LimbusSignalMap *out) {
    size_t position = 0;
    out->start = limbus_signal_parse_map_hex(line, length, &position);
    if (position >= length || line[position] != '-') {
        return false;
    }
    position++;
    out->end = limbus_signal_parse_map_hex(line, length, &position);
    if (position >= length || line[position] != ' ') {
        return false;
    }
    position++;
    for (size_t i = 0; i < 4; ++i) {
        out->perms[i] = position < length ? line[position++] : '-';
    }
    out->perms[4] = '\0';
    if (position >= length || line[position] != ' ') {
        return false;
    }
    position++;
    out->file_offset = limbus_signal_parse_map_hex(line, length, &position);
    for (int field = 0; field < 2; ++field) {
        while (position < length && line[position] == ' ') position++;
        while (position < length && line[position] != ' ') position++;
    }
    while (position < length && line[position] == ' ') position++;
    size_t base = position;
    for (size_t i = position; i < length; ++i) {
        if (line[i] == '/') {
            base = i + 1;
        }
    }
    size_t count = 0;
    while (base < length && count + 1 < sizeof(out->name)) {
        out->name[count++] = line[base++];
    }
    out->name[count] = '\0';
    return true;
}

/** 在 /proc/self/maps 中查找包含 address 的映射。 */
static bool limbus_signal_find_map(uintptr_t address, LimbusSignalMap *out) {
    if (address == 0 || out == nullptr) {
        return false;
    }
    static const char maps_path[] = "/proc/self/maps";
    long fd = limbus_signal_raw_syscall4(
            __NR_openat, AT_FDCWD, reinterpret_cast<long>(maps_path), O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    char read_buffer[512];
    char line[512];
    size_t line_length = 0;
    bool line_overflow = false;
    bool found = false;
    while (!found) {
        long count = limbus_signal_raw_syscall4(
                __NR_read, fd, reinterpret_cast<long>(read_buffer), sizeof(read_buffer), 0);
        if (count <= 0) {
            break;
        }
        for (long i = 0; i < count && !found; ++i) {
            char value = read_buffer[i];
            if (value != '\n') {
                if (line_length < sizeof(line)) {
                    line[line_length++] = value;
                } else {
                    line_overflow = true;
                }
                continue;
            }
            if (!line_overflow && line_length > 0) {
                LimbusSignalMap candidate = {};
                if (limbus_signal_parse_map_line(line, line_length, &candidate)
                        && address >= candidate.start && address < candidate.end) {
                    *out = candidate;
                    found = true;
                }
            }
            line_length = 0;
            line_overflow = false;
        }
    }
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
    return found;
}

static bool limbus_signal_text_contains(const char *text, const char *needle) {
    for (; text != nullptr && *text != '\0'; ++text) {
        const char *a = text;
        const char *b = needle;
        while (*a != '\0' && *b != '\0' && *a == *b) {
            ++a;
            ++b;
        }
        if (*b == '\0') {
            return true;
        }
    }
    return false;
}

/** 追加 address 所在映射的「文件名+映射内偏移/file+文件偏移」。 */
static char *limbus_signal_append_location(char *cursor, char *end, uintptr_t address,
                                           LimbusSignalMap *resolved) {
    LimbusSignalMap map = {};
    if (!limbus_signal_find_map(address, &map)) {
        cursor = limbus_signal_append_hex(cursor, end, address);
        return limbus_signal_append_text(cursor, end, "(unmapped)");
    }
    if (resolved != nullptr) {
        *resolved = map;
    }
    cursor = limbus_signal_append_text(cursor, end, map.name[0] != '\0' ? map.name : "<anon>");
    cursor = limbus_signal_append_text(cursor, end, "+");
    cursor = limbus_signal_append_hex(cursor, end, address - map.start);
    cursor = limbus_signal_append_text(cursor, end, "/file+");
    return limbus_signal_append_hex(cursor, end, address - map.start + map.file_offset);
}

/** 追加 [from, to) 内的 32 位指令字，mark 处加 '>'；调用方保证区间落在可读映射内。 */
static char *limbus_signal_append_words(char *cursor, char *end,
                                        uintptr_t from, uintptr_t to, uintptr_t mark) {
    static const char hex[] = "0123456789abcdef";
    for (uintptr_t a = from; a < to && end - cursor > 12; a += 4) {
        uint32_t word = *reinterpret_cast<const volatile uint32_t *>(a);
        if (a != from) {
            *cursor++ = ' ';
        }
        if (a == mark) {
            *cursor++ = '>';
        }
        for (int shift = 28; shift >= 0; shift -= 4) {
            *cursor++ = hex[(word >> shift) & 0xf];
        }
    }
    return cursor;
}

static void limbus_signal_flush_line(char *buffer, char *cursor) {
    *cursor++ = '\n';
    size_t length = static_cast<size_t>(cursor - buffer);
    limbus_persist_signal_diagnostic(buffer, length);
    limbus_signal_raw_syscall4(__NR_write, STDERR_FILENO, reinterpret_cast<long>(buffer),
                               static_cast<long>(length), 0);
}

/** 初始化阶段缓存的模块表能识别该地址（如 boot.oat / libart），说明不是 libil2cpp。 */
static bool limbus_signal_cached_module_known(uintptr_t address) {
    int active = g_limbus_signal_module_active == 0 ? 0 : 1;
    sig_atomic_t count = g_limbus_signal_module_counts[active];
    if (count < 0 || static_cast<size_t>(count) > kLimbusSignalModuleLimit) {
        return false;
    }
    for (sig_atomic_t i = 0; i < count; ++i) {
        const LimbusSignalModule &module = g_limbus_signal_modules[active][i];
        if (address >= module.start && address < module.end) {
            return !limbus_signal_text_contains(module.name, "libil2cpp");
        }
    }
    return false;
}

static void limbus_record_il2cpp_fault(siginfo_t *info, void *context) {
    if (context == nullptr || g_limbus_il2cpp_fault_records >= 4) {
        return;
    }
    auto *ucontext = reinterpret_cast<ucontext_t *>(context);
    uintptr_t pc = static_cast<uintptr_t>(ucontext->uc_mcontext.pc);
    // ART 隐式空指针检查等高频非致命 SIGSEGV 落在已缓存模块内，直接跳过，避免每次都扫描 maps。
    if (limbus_signal_cached_module_known(pc)) {
        return;
    }
    LimbusSignalMap pc_map = {};
    if (!limbus_signal_find_map(pc, &pc_map)
            || pc_map.perms[0] != 'r' || pc_map.perms[2] != 'x'
            || !limbus_signal_text_contains(pc_map.name, "libil2cpp.so")) {
        return;
    }
    g_limbus_il2cpp_fault_records = g_limbus_il2cpp_fault_records + 1;

    char line[1536];
    char *end = line + sizeof(line) - 2;
    char *cursor = line;
    struct timespec now = {};
    limbus_signal_raw_syscall4(__NR_clock_gettime, CLOCK_REALTIME, reinterpret_cast<long>(&now), 0, 0);
    cursor = limbus_signal_append_text(cursor, end, "Limbus il2cpp fault: ts=");
    cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(now.tv_sec));
    cursor = limbus_signal_append_text(cursor, end, " pid=");
    cursor = limbus_signal_append_signed(cursor, end, limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0));
    cursor = limbus_signal_append_text(cursor, end, " tid=");
    cursor = limbus_signal_append_signed(cursor, end, limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0));
    char thread_name[17] = {};
    if (limbus_signal_raw_syscall4(__NR_prctl, PR_GET_NAME, reinterpret_cast<long>(thread_name), 0, 0) == 0) {
        thread_name[16] = '\0';
        cursor = limbus_signal_append_text(cursor, end, " thread=");
        cursor = limbus_signal_append_text(cursor, end, thread_name);
    }
    cursor = limbus_signal_append_text(cursor, end, " addr=");
    cursor = limbus_signal_append_hex(cursor, end,
                                      info != nullptr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0);
    cursor = limbus_signal_append_text(cursor, end, " pc=");
    cursor = limbus_signal_append_location(cursor, end, pc, nullptr);
    cursor = limbus_signal_append_text(cursor, end, " map=");
    cursor = limbus_signal_append_hex(cursor, end, pc_map.start);
    cursor = limbus_signal_append_text(cursor, end, "-");
    cursor = limbus_signal_append_hex(cursor, end, pc_map.end);
    cursor = limbus_signal_append_text(cursor, end, " sp=");
    cursor = limbus_signal_append_hex(cursor, end, static_cast<uintptr_t>(ucontext->uc_mcontext.sp));
    for (size_t i = 16; i < 31; ++i) {
        cursor = limbus_signal_append_text(cursor, end, " x");
        cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(i));
        cursor = limbus_signal_append_text(cursor, end, "=");
        cursor = limbus_signal_append_hex(cursor, end, static_cast<uintptr_t>(ucontext->uc_mcontext.regs[i]));
    }
    limbus_signal_flush_line(line, cursor);
    __android_log_write(ANDROID_LOG_ERROR, "LimbusSIG", "Limbus il2cpp fault recorded");

    // 故障点前 128 字节、后 32 字节（截断到当前映射内）。
    uintptr_t code_from = pc >= pc_map.start + 128 ? pc - 128 : pc_map.start;
    uintptr_t code_to = pc + 32 <= pc_map.end ? pc + 32 : pc_map.end;
    code_from &= ~static_cast<uintptr_t>(3);
    cursor = line;
    cursor = limbus_signal_append_text(cursor, end, "  il2cpp code from=pc-");
    cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(pc - code_from));
    cursor = limbus_signal_append_text(cursor, end, " words=[");
    cursor = limbus_signal_append_words(cursor, end, code_from, code_to, pc);
    cursor = limbus_signal_append_text(cursor, end, "]");
    limbus_signal_flush_line(line, cursor);

    // 帧指针调用链：frame#0 为 lr，其余沿 x29 回溯；只在当前线程栈范围内读取。
    constexpr uintptr_t kPointerMask = 0x0000ffffffffffffULL;
    uintptr_t sp = static_cast<uintptr_t>(ucontext->uc_mcontext.sp);
    uintptr_t fp = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[29]);
    uintptr_t return_address = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[30]) & kPointerMask;
    for (int frame = 0; frame < 24 && return_address != 0; ++frame) {
        cursor = line;
        cursor = limbus_signal_append_text(cursor, end, "  il2cpp frame#");
        cursor = limbus_signal_append_signed(cursor, end, frame);
        cursor = limbus_signal_append_text(cursor, end, " ret=");
        LimbusSignalMap frame_map = {};
        cursor = limbus_signal_append_location(cursor, end, return_address, &frame_map);
        if (frame < 4 && frame_map.end != 0 && frame_map.perms[0] == 'r' && frame_map.perms[2] == 'x'
                && return_address >= frame_map.start + 32 && return_address <= frame_map.end) {
            cursor = limbus_signal_append_text(cursor, end, " call_site=[");
            cursor = limbus_signal_append_words(cursor, end, return_address - 32, return_address, 0);
            cursor = limbus_signal_append_text(cursor, end, "]");
        }
        limbus_signal_flush_line(line, cursor);

        if ((fp & 7U) != 0 || fp < sp || fp - sp > 8U * 1024U * 1024U
                || !limbus_signal_is_mapped(fp) || !limbus_signal_is_mapped(fp + 8)) {
            break;
        }
        uintptr_t next_fp = *reinterpret_cast<const volatile uintptr_t *>(fp);
        return_address = *reinterpret_cast<const volatile uintptr_t *>(fp + 8) & kPointerMask;
        if (next_fp <= fp) {
            // 记录最后一帧返回地址后结束。
            if (return_address != 0 && frame + 1 < 24) {
                cursor = line;
                cursor = limbus_signal_append_text(cursor, end, "  il2cpp frame#");
                cursor = limbus_signal_append_signed(cursor, end, frame + 1);
                cursor = limbus_signal_append_text(cursor, end, " ret=");
                cursor = limbus_signal_append_location(cursor, end, return_address, nullptr);
                limbus_signal_flush_line(line, cursor);
            }
            break;
        }
        fp = next_fp;
    }

    // 汉化运行库最近几次文本替换。
    char recent[1400];
    size_t recent_length = format_limbus_translation_recent(recent, sizeof(recent));
    if (recent_length > 0) {
        limbus_persist_signal_diagnostic(recent, recent_length);
    } else {
        static const char none[] = "  translation recent: <none>\n";
        limbus_persist_signal_diagnostic(none, sizeof(none) - 1);
    }
}
#endif

// int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
HOOK_DEF(int, sigaction, int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (signum == SIGALRM && is_limbus_container_process()) {
        ALOGE("sigaction >>> keep Limbus container SIGALRM ignored");
        struct sigaction ignored;
        memset(&ignored, 0, sizeof(ignored));
        ignored.sa_handler = SIG_IGN;
        sigemptyset(&ignored.sa_mask);
        return orig_sigaction(signum, &ignored, oldact);
    }
    if (signum == SIGSEGV && is_limbus_container_process()) {
        if (act == nullptr) {
            if (oldact != nullptr && g_limbus_sigsegv_action_set) {
                *oldact = g_limbus_sigsegv_action;
                return 0;
            }
            return orig_sigaction(signum, nullptr, oldact);
        }
        if (oldact != nullptr) {
            if (g_limbus_sigsegv_action_set) {
                *oldact = g_limbus_sigsegv_action;
            } else {
                orig_sigaction(signum, nullptr, oldact);
            }
        }
        g_limbus_sigsegv_action = *act;
        g_limbus_sigsegv_action_set = 1;
        struct sigaction guarded = *act;
        guarded.sa_sigaction = limbus_sigsegv_guard;
        guarded.sa_flags |= SA_SIGINFO;
        ALOGE("sigaction >>> guard Limbus user-delivered SIGSEGV flags=0x%x",
              act->sa_flags);
        return orig_sigaction(signum, &guarded, nullptr);
    }
    if (limbus_is_fatal_recorded_signal(signum) && is_limbus_container_process()) {
        return limbus_fatal_recorder_sigaction(signum, act, oldact);
    }
    return orig_sigaction(signum, act, oldact);
}

static void limbus_sigsegv_guard(int sig, siginfo_t *info, void *context) {
    if (is_limbus_forked_child_process()) {
        limbus_record_child_fatal_signal(sig, info, context);
        struct sigaction default_action;
        memset(&default_action, 0, sizeof(default_action));
        default_action.sa_handler = SIG_DFL;
        sigemptyset(&default_action.sa_mask);
        orig_sigaction(SIGSEGV, &default_action, nullptr);
        limbus_raw_exit_group_now(128 + SIGSEGV);
    }
    char diagnostic[2048];
    char *cursor = diagnostic;
    char *end = diagnostic + sizeof(diagnostic) - 2;
    uintptr_t pc = 0;
    uintptr_t lr = 0;
    uintptr_t sp = 0;
    uintptr_t registers[16] = {};
    LimbusSignalContextSnapshot original_context = {};
#if defined(__aarch64__)
    if (context != nullptr) {
        auto *ucontext = reinterpret_cast<ucontext_t *>(context);
        pc = static_cast<uintptr_t>(ucontext->uc_mcontext.pc);
        lr = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[30]);
        sp = static_cast<uintptr_t>(ucontext->uc_mcontext.sp);
        original_context.pc = ucontext->uc_mcontext.pc;
        original_context.sp = ucontext->uc_mcontext.sp;
        original_context.pstate = ucontext->uc_mcontext.pstate;
        for (size_t i = 0; i < 31; ++i) {
            original_context.regs[i] = ucontext->uc_mcontext.regs[i];
        }
        for (size_t i = 0; i < 16; ++i) {
            registers[i] = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[i]);
        }
    }
#endif
    uintptr_t address = info != nullptr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
#if defined(__aarch64__)
    /*
     * Android 16 上，当前版本 AppSealing 的内置回溯器在找不到上一层描述时，
     * 会把一个已经失效的候选地址当成指令地址读取。固定现场如下：
     *   pc = libcovault-appsec.so + 0x145820
     *   lr = libcovault-appsec.so + 0x14580c
     *   x1 = 0xd2801168（它想匹配的 mov x8,#139 指令）
     *
     * 这里同时核对前后指令、返回位置、故障地址和寄存器，确保只接管这个
     * 已确认的回溯结束分支。跳回 +0x1457ec 后，原函数会返回“回溯结束”，
     * 不再读取失效地址；其他位置的真实内存错误仍交给原处理流程。
     */
    if (context != nullptr
            && info != nullptr
            && info->si_code > 0
            && pc > 0x34
            && lr + 0x14 == pc
            && address == registers[0]
            && registers[1] == 0x00000000d2801168ULL) {
        const auto *instructions = reinterpret_cast<const volatile uint32_t *>(pc);
        if (instructions[-5] == 0xaa0003f9
                && instructions[-1] == 0x72ba5001
                && instructions[0] == 0xb9400002
                && instructions[1] == 0x6b01005f
                && *reinterpret_cast<const volatile uint32_t *>(pc - 0x34) == 0x528000a0) {
            auto *ucontext = reinterpret_cast<ucontext_t *>(context);
            ucontext->uc_mcontext.pc = pc - 0x34;
            static const char message[] =
                    "Limbus SIGSEGV guard: recovered AppSealing invalid unwind candidate\n";
            syscall(__NR_write, STDERR_FILENO, message, sizeof(message) - 1);
            limbus_persist_signal_text(message, sizeof(message) - 1);
            __android_log_write(ANDROID_LOG_WARN, "LimbusSIG", message);
            return;
        }
    }
#endif
    // Crashlytics/AppSealing 的下游 handler 可能直接终止进程。必须在调用下游前
    // 持久化真实故障现场，否则诊断包只能看到 SILENTKILL，丢失 PC/LR 和模块。
    if (info != nullptr && info->si_code > 0) {
    cursor = limbus_signal_append_text(cursor, end, "Limbus SIGSEGV guard: si_code=");
    cursor = limbus_signal_append_signed(cursor, end, info != nullptr ? info->si_code : 0);
    cursor = limbus_signal_append_text(cursor, end, " tid=");
    cursor = limbus_signal_append_signed(cursor, end, syscall(__NR_gettid));
#if defined(__aarch64__)
    char thread_name[16] = {};
    if (limbus_signal_raw_syscall4(
            __NR_prctl,
            PR_GET_NAME,
            reinterpret_cast<long>(thread_name),
            0,
            0) == 0) {
        cursor = limbus_signal_append_text(cursor, end, " thread=");
        cursor = limbus_signal_append_text(cursor, end, thread_name);
    }
#endif
    cursor = limbus_signal_append_text(cursor, end, " pc=");
    cursor = limbus_signal_append_hex(cursor, end, pc);
    cursor = limbus_signal_append_text(cursor, end, " lr=");
    cursor = limbus_signal_append_hex(cursor, end, lr);
    cursor = limbus_signal_append_text(cursor, end, " sp=");
    cursor = limbus_signal_append_hex(cursor, end, sp);
    cursor = limbus_signal_append_text(cursor, end, " addr=");
    cursor = limbus_signal_append_hex(cursor, end, address);
    for (size_t i = 0; i < 16; ++i) {
        cursor = limbus_signal_append_text(cursor, end, " x");
        cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(i));
        cursor = limbus_signal_append_text(cursor, end, "=");
        cursor = limbus_signal_append_hex(cursor, end, registers[i]);
    }
    // 只记录初始化阶段缓存的模块摘要；未知范围不等于未映射，也不能据此读取指令。
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_module(cursor, end, "pc_module=", pc);
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_module(cursor, end, "lr_module=", lr);
#if defined(__aarch64__)
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_proc_map(cursor, end, "pc_map=", pc);
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_proc_map(cursor, end, "lr_map=", lr);
#endif
    *cursor++ = '\n';
    *cursor = '\0';
    size_t diagnostic_length = static_cast<size_t>(cursor - diagnostic);
#if defined(__aarch64__)
    limbus_persist_signal_diagnostic(diagnostic, diagnostic_length);
#endif
    syscall(__NR_write, STDERR_FILENO, diagnostic, diagnostic_length);
    __android_log_write(ANDROID_LOG_ERROR, "LimbusSIG", diagnostic);
#if defined(__aarch64__)
    // 下游（Crashlytics/AppSealing）可能直接结束进程，必须在调用下游前完成 IL2CPP 取证。
    limbus_record_il2cpp_fault(info, context);
#endif
    }

    // 先交下游处理正常 ART 隐式检查；已消费的信号无需再次终止进程。
    const struct sigaction action = g_limbus_sigsegv_action;
    bool downstream_called = false;
    if (info == nullptr || info->si_code > 0) {
        if ((action.sa_flags & SA_SIGINFO) != 0 && action.sa_sigaction != nullptr
                && action.sa_sigaction != limbus_sigsegv_guard) {
            action.sa_sigaction(sig, info, context);
            downstream_called = true;
        } else if (action.sa_handler != SIG_DFL && action.sa_handler != SIG_IGN
                && action.sa_handler != nullptr) {
            action.sa_handler(sig);
            downstream_called = true;
        }
        if (downstream_called) {
            if (context == nullptr) return;
#if defined(__aarch64__)
            const auto *updated = reinterpret_cast<const ucontext_t *>(context);
            if (limbus_machine_context_changed(original_context, updated->uc_mcontext)) return;
#else
            return;
#endif
        }
    }

    if (info != nullptr && info->si_code <= 0) {
        static const char message[] = "Limbus SIGSEGV guard: ignored user-delivered signal\n";
        syscall(__NR_write, STDERR_FILENO, message, sizeof(message) - 1);
        static volatile sig_atomic_t ignored_records = 0;
        if (ignored_records < 32) {
            ignored_records = ignored_records + 1;
            limbus_persist_signal_text(message, sizeof(message) - 1);
        }
        return;
    }

    if (downstream_called) {
#if defined(__aarch64__)
#if defined(__NR_exit) && defined(__NR_gettid) && defined(__NR_getpid)
            /*
             * vivo V2314A / Android 13 的 v1.2 回归日志确认：AppSealing 后台 Thread-5
             * 会在 +0x248d4 通过空对象读取回调，随后其下游 handler 调用被容器拦截的
             * exit_group(139) 并原样返回。若继续恢复默认 SIGSEGV，会把一个保护库后台
             * 线程故障升级为整个游戏进程闪退；若直接返回，又会重试同一条指令形成死循环。
             *
             * 这里只在基址、偏移、故障地址、寄存器、四条指令以及“非主线程”全部匹配
             * 诊断现场时，用未经过 libc hook 的原始 exit 系统调用结束当前后台线程。
             * 其他同步故障仍保留下面的默认终止语义，避免吞掉真实崩溃。
             */
            uintptr_t appsealing_base = g_limbus_appsealing_base;
            long current_tid = limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0);
            long process_id = limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0);
            if (appsealing_base != 0
                    && pc == appsealing_base + 0x248d4
                    && address == 0x30
                    && registers[0] == 0
                    && current_tid > 0
                    && process_id > 0
                    && current_tid != process_id) {
                const auto *instructions =
                        reinterpret_cast<const volatile uint32_t *>(pc);
                if (instructions[0] == 0xf9401802
                        && instructions[1] == 0xaa1303e0
                        && instructions[2] == 0xd63f0040
                        && instructions[3] == 0xaa0003f6) {
                    static const char isolated_message[] =
                            "Limbus SIGSEGV guard: isolated confirmed AppSealing background fault\n";
                    limbus_signal_raw_syscall4(
                            __NR_write,
                            STDERR_FILENO,
                            reinterpret_cast<long>(isolated_message),
                            sizeof(isolated_message) - 1,
                            0);
                    limbus_persist_signal_text(isolated_message, sizeof(isolated_message) - 1);
                    for (;;) {
                        limbus_signal_raw_syscall4(__NR_exit, 0, 0, 0, 0);
                    }
                }
            }
#endif
#endif
        // 下游未改变任何执行状态时仍保留真实故障的终止语义，避免原样重试的无限循环。
        static const char unchanged_message[] =
                "Limbus SIGSEGV guard: downstream handler left full fault context unchanged\n";
        syscall(__NR_write, STDERR_FILENO, unchanged_message, sizeof(unchanged_message) - 1);
        limbus_persist_signal_text(unchanged_message, sizeof(unchanged_message) - 1);
    }

    // 没有可调用的下游处理器时才保留真实 SIGSEGV 的默认终止语义。
    struct sigaction default_action;
    memset(&default_action, 0, sizeof(default_action));
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);
    orig_sigaction(SIGSEGV, &default_action, nullptr);
    syscall(__NR_tgkill, getpid(), syscall(__NR_gettid), SIGSEGV);
    syscall(__NR_exit_group, 128 + SIGSEGV);
}

static void install_limbus_sigsegv_guard() {
    if (!is_limbus_container_process() || orig_sigaction == nullptr) {
        return;
    }
    refresh_limbus_signal_modules();
    struct sigaction current;
    memset(&current, 0, sizeof(current));
    if (orig_sigaction(SIGSEGV, nullptr, &current) != 0) {
        ALOGE("sigaction >>> unable to read current Limbus SIGSEGV handler errno=%d", errno);
        return;
    }
    g_limbus_sigsegv_action = current;
    g_limbus_sigsegv_action_set = 1;
    struct sigaction guarded = current;
    guarded.sa_sigaction = limbus_sigsegv_guard;
    guarded.sa_flags |= SA_SIGINFO;
    if (orig_sigaction(SIGSEGV, &guarded, nullptr) != 0) {
        ALOGE("sigaction >>> unable to install Limbus SIGSEGV guard errno=%d", errno);
        return;
    }
    ALOGE("sigaction >>> installed Limbus SIGSEGV guard flags=0x%x", current.sa_flags);
    maintain_limbus_fatal_signal_recorders();
}

static void maintain_limbus_sigsegv_guard() {
    if (!is_limbus_container_process() || orig_sigaction == nullptr) {
        return;
    }
    struct sigaction current;
    memset(&current, 0, sizeof(current));
    if (orig_sigaction(SIGSEGV, nullptr, &current) != 0) {
        return;
    }
    if ((current.sa_flags & SA_SIGINFO) != 0
            && current.sa_sigaction == limbus_sigsegv_guard) {
        return;
    }

    // AppSealing 会使用直接 rt_sigaction 系统调用覆盖 libc 层安装的守卫。
    // 扫描线程需要保存它的新处理器后重新包裹，既能忽略人为投递的 SIGSEGV，
    // 又能在真实内存错误发生时记录 PC/LR 并继续交给原处理器处理。
    g_limbus_sigsegv_action = current;
    g_limbus_sigsegv_action_set = 1;
    struct sigaction guarded = current;
    guarded.sa_sigaction = limbus_sigsegv_guard;
    guarded.sa_flags |= SA_SIGINFO;
    if (orig_sigaction(SIGSEGV, &guarded, nullptr) == 0) {
        ALOGE("sigaction >>> restored Limbus SIGSEGV guard flags=0x%x",
              current.sa_flags);
    }
}

static void limbus_sigill_guard(int sig, siginfo_t *info, void *context) {
    if (is_limbus_forked_child_process()) {
        limbus_record_child_fatal_signal(sig, info, context);
        struct sigaction default_action;
        memset(&default_action, 0, sizeof(default_action));
        default_action.sa_handler = SIG_DFL;
        sigemptyset(&default_action.sa_mask);
        orig_sigaction(SIGILL, &default_action, nullptr);
        limbus_raw_exit_group_now(128 + SIGILL);
    }
#if defined(__aarch64__)
    if (context != nullptr && info != nullptr && info->si_code == ILL_ILLOPC) {
        auto *ucontext = reinterpret_cast<ucontext_t *>(context);
        uintptr_t base = g_limbus_appsealing_base;
        uintptr_t pc = static_cast<uintptr_t>(ucontext->uc_mcontext.pc);
        uintptr_t lr = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[30]);
        if (base != 0 && pc == base + 0x4e564 && lr == base + 0x4e550) {
            ucontext->uc_mcontext.pc = base + 0x4e998;
            static const char message[] =
                    "Limbus SIGILL guard: redirected confirmed AppSealing 50048 site\n";
            syscall(__NR_write, STDERR_FILENO, message, sizeof(message) - 1);
            static volatile sig_atomic_t redirect_records = 0;
            if (redirect_records < 32) {
                redirect_records = redirect_records + 1;
                limbus_persist_signal_text(message, sizeof(message) - 1);
            }
            return;
        }
    }
#endif

    if (g_limbus_sigill_record_count < 64) {
        g_limbus_sigill_record_count = g_limbus_sigill_record_count + 1;
        limbus_record_fatal_signal("Limbus fatal signal:", sig, info, context);
    }

    if (g_limbus_sigill_action_set != 0) {
        sig_atomic_t index = g_limbus_sigill_action_index;
        struct sigaction action = g_limbus_sigill_actions[index == 0 ? 0 : 1];
        if ((action.sa_flags & SA_SIGINFO) != 0 && action.sa_sigaction != nullptr
                && action.sa_sigaction != limbus_sigill_guard) {
            action.sa_sigaction(sig, info, context);
            return;
        }
        if (action.sa_handler == SIG_IGN) {
            return;
        }
        if (action.sa_handler != SIG_DFL && action.sa_handler != nullptr) {
            action.sa_handler(sig);
            return;
        }
    }

    struct sigaction default_action;
    memset(&default_action, 0, sizeof(default_action));
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);
    orig_sigaction(SIGILL, &default_action, nullptr);
    syscall(__NR_tgkill, getpid(), syscall(__NR_gettid), SIGILL);
}

static void maintain_limbus_sigill_guard() {
    if (orig_sigaction == nullptr || g_limbus_appsealing_base == 0) {
        return;
    }
    struct sigaction current;
    memset(&current, 0, sizeof(current));
    if (orig_sigaction(SIGILL, nullptr, &current) != 0) {
        return;
    }
    if ((current.sa_flags & SA_SIGINFO) != 0
            && current.sa_sigaction == limbus_sigill_guard) {
        return;
    }

    sig_atomic_t next_index = g_limbus_sigill_action_index == 0 ? 1 : 0;
    g_limbus_sigill_actions[next_index] = current;
    __sync_synchronize();
    g_limbus_sigill_action_index = next_index;
    g_limbus_sigill_action_set = 1;

    struct sigaction guarded = current;
    guarded.sa_sigaction = limbus_sigill_guard;
    guarded.sa_flags |= SA_SIGINFO;
    if (orig_sigaction(SIGILL, &guarded, nullptr) == 0) {
        ALOGE("sigaction >>> maintained confirmed Limbus AppSealing SIGILL guard flags=0x%x",
              current.sa_flags);
    }
}


// ---------------------------------------------------------------------------------------------
// build 291：致命信号持久取证。小米平板 6 Pro 的 build 287 诊断包显示游戏在 Warning 后已进入
// Crashpad 崩溃处理流程，但 SIGSEGV 守卫未记录任何致命故障，说明真正的信号是 SIGILL/SIGABRT/
// SIGTRAP/SIGBUS/SIGFPE/SIGSYS 之一。这里只记录现场（纯 svc 落盘，不进 logcat、不分配内存、不加锁），
// 随后原样交还给原处理器（debuggerd / Crashpad / AppSealing），不改变任何崩溃语义。
static const int kLimbusFatalRecordedSignals[] = {SIGABRT, SIGBUS, SIGFPE, SIGTRAP, SIGSYS};
static struct sigaction g_limbus_fatal_actions[NSIG][2];
static volatile sig_atomic_t g_limbus_fatal_action_index[NSIG];
static volatile sig_atomic_t g_limbus_fatal_action_set[NSIG];
static volatile sig_atomic_t g_limbus_fatal_active_tid[NSIG];
static volatile sig_atomic_t g_limbus_fatal_record_count = 0;

static bool limbus_is_fatal_recorded_signal(int sig) {
    for (int candidate : kLimbusFatalRecordedSignals) {
        if (candidate == sig) {
            return true;
        }
    }
    return false;
}

static const char *limbus_fatal_signal_name(int sig) {
    switch (sig) {
        case SIGILL: return "SIGILL";
        case SIGABRT: return "SIGABRT";
        case SIGBUS: return "SIGBUS";
        case SIGFPE: return "SIGFPE";
        case SIGTRAP: return "SIGTRAP";
        case SIGSYS: return "SIGSYS";
        case SIGSEGV: return "SIGSEGV";
        default: return "SIG?";
    }
}

static void limbus_persist_signal_text(const char *message, size_t length) {
#if defined(__aarch64__)
    limbus_persist_signal_diagnostic(message, length);
#else
    (void) message;
    (void) length;
#endif
}

static void limbus_record_fatal_signal(const char *label, int sig, siginfo_t *info, void *context) {
#if defined(__aarch64__)
    char diagnostic[2048];
    char *cursor = diagnostic;
    char *end = diagnostic + sizeof(diagnostic) - 2;
    uintptr_t pc = 0;
    uintptr_t lr = 0;
    uintptr_t sp = 0;
    if (context != nullptr) {
        auto *ucontext = reinterpret_cast<ucontext_t *>(context);
        pc = static_cast<uintptr_t>(ucontext->uc_mcontext.pc);
        lr = static_cast<uintptr_t>(ucontext->uc_mcontext.regs[30]);
        sp = static_cast<uintptr_t>(ucontext->uc_mcontext.sp);
    }
    struct timespec now = {};
    limbus_signal_raw_syscall4(__NR_clock_gettime, CLOCK_REALTIME, reinterpret_cast<long>(&now), 0, 0);
    cursor = limbus_signal_append_text(cursor, end, label);
    cursor = limbus_signal_append_text(cursor, end, " ts=");
    cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(now.tv_sec));
    cursor = limbus_signal_append_text(cursor, end, ".");
    long millis = static_cast<long>(now.tv_nsec / 1000000L);
    if (millis < 100) cursor = limbus_signal_append_text(cursor, end, "0");
    if (millis < 10) cursor = limbus_signal_append_text(cursor, end, "0");
    cursor = limbus_signal_append_signed(cursor, end, millis);
    cursor = limbus_signal_append_text(cursor, end, " sig=");
    cursor = limbus_signal_append_text(cursor, end, limbus_fatal_signal_name(sig));
    cursor = limbus_signal_append_text(cursor, end, " si_code=");
    cursor = limbus_signal_append_signed(cursor, end, info != nullptr ? info->si_code : 0);
    if (info != nullptr && info->si_code <= 0) {
        cursor = limbus_signal_append_text(cursor, end, " sender_pid=");
        cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(info->si_pid));
        cursor = limbus_signal_append_text(cursor, end, " sender_uid=");
        cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(info->si_uid));
    }
    cursor = limbus_signal_append_text(cursor, end, " pid=");
    cursor = limbus_signal_append_signed(cursor, end, limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0));
    cursor = limbus_signal_append_text(cursor, end, " tid=");
    cursor = limbus_signal_append_signed(cursor, end, limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0));
    char thread_name[17] = {};
    if (limbus_signal_raw_syscall4(__NR_prctl, PR_GET_NAME, reinterpret_cast<long>(thread_name), 0, 0) == 0) {
        thread_name[16] = '\0';
        cursor = limbus_signal_append_text(cursor, end, " thread=");
        cursor = limbus_signal_append_text(cursor, end, thread_name);
    }
    cursor = limbus_signal_append_text(cursor, end, " pc=");
    cursor = limbus_signal_append_hex(cursor, end, pc);
    cursor = limbus_signal_append_text(cursor, end, " lr=");
    cursor = limbus_signal_append_hex(cursor, end, lr);
    cursor = limbus_signal_append_text(cursor, end, " sp=");
    cursor = limbus_signal_append_hex(cursor, end, sp);
    cursor = limbus_signal_append_text(cursor, end, " addr=");
    cursor = limbus_signal_append_hex(cursor, end,
                                      info != nullptr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0);
    uintptr_t appsealing_base = g_limbus_appsealing_base;
    if (appsealing_base != 0) {
        cursor = limbus_signal_append_text(cursor, end, " appsealing_base=");
        cursor = limbus_signal_append_hex(cursor, end, appsealing_base);
    }
    // build 293：记录故障 PC 前后最多 8 条指令（限定在 PC 所在页内，避免读越界触发嵌套故障）。
    if (pc != 0 && (pc & 3U) == 0) {
        uintptr_t page_start = pc & ~static_cast<uintptr_t>(0xfff);
        uintptr_t page_end = page_start + 0x1000;
        uintptr_t first = pc >= page_start + 16 ? pc - 16 : page_start;
        uintptr_t last = pc + 16 <= page_end ? pc + 16 : page_end;
        cursor = limbus_signal_append_text(cursor, end, " insn_from=pc");
        cursor = limbus_signal_append_signed(cursor, end, static_cast<long>(first) - static_cast<long>(pc));
        cursor = limbus_signal_append_text(cursor, end, " insn=[");
        for (uintptr_t a = first; a < last; a += 4) {
            uint32_t word = *reinterpret_cast<const volatile uint32_t *>(a);
            if (a != first) cursor = limbus_signal_append_text(cursor, end, " ");
            if (a == pc) cursor = limbus_signal_append_text(cursor, end, ">");
            static const char hex[] = "0123456789abcdef";
            for (int shift = 28; shift >= 0 && cursor < end; shift -= 4) {
                *cursor++ = hex[(word >> shift) & 0xf];
            }
        }
        cursor = limbus_signal_append_text(cursor, end, "]");
    }
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_module(cursor, end, "pc_module=", pc);
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_module(cursor, end, "lr_module=", lr);
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_proc_map(cursor, end, "pc_map=", pc);
    cursor = limbus_signal_append_text(cursor, end, " ");
    cursor = limbus_signal_append_proc_map(cursor, end, "lr_map=", lr);
    *cursor++ = '\n';
    *cursor = '\0';
    size_t length = static_cast<size_t>(cursor - diagnostic);
    limbus_persist_signal_diagnostic(diagnostic, length);
    limbus_signal_raw_syscall4(__NR_write, STDERR_FILENO, reinterpret_cast<long>(diagnostic),
                               static_cast<long>(length), 0);
#else
    (void) label;
    (void) sig;
    (void) info;
    (void) context;
#endif
}

static void limbus_fatal_signal_recorder(int sig, siginfo_t *info, void *context) {
    if (sig <= 0 || sig >= NSIG) {
        return;
    }
    if (is_limbus_forked_child_process()) {
        limbus_record_child_fatal_signal(sig, info, context);
        struct sigaction default_action;
        memset(&default_action, 0, sizeof(default_action));
        default_action.sa_handler = SIG_DFL;
        sigemptyset(&default_action.sa_mask);
        orig_sigaction(sig, &default_action, nullptr);
        limbus_raw_exit_group_now(128 + sig);
    }
    long tid = limbus_raw_getpid();
#if defined(__aarch64__)
    tid = limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0);
#endif
    bool reentered = g_limbus_fatal_active_tid[sig] == static_cast<sig_atomic_t>(tid);
    if (!reentered && g_limbus_fatal_record_count < 64) {
        g_limbus_fatal_record_count = g_limbus_fatal_record_count + 1;
        limbus_record_fatal_signal("Limbus fatal signal:", sig, info, context);
    }

    bool chained = false;
    if (!reentered && g_limbus_fatal_action_set[sig] != 0) {
        sig_atomic_t index = g_limbus_fatal_action_index[sig];
        struct sigaction action = g_limbus_fatal_actions[sig][index == 0 ? 0 : 1];
        g_limbus_fatal_active_tid[sig] = static_cast<sig_atomic_t>(tid);
        if ((action.sa_flags & SA_SIGINFO) != 0 && action.sa_sigaction != nullptr
                && action.sa_sigaction != limbus_fatal_signal_recorder) {
            action.sa_sigaction(sig, info, context);
            chained = true;
        } else if (action.sa_handler == SIG_IGN) {
            // 内核同步故障（si_code > 0）忽略后会原样重试同一条指令，只对用户投递信号保留忽略语义。
            chained = info == nullptr || info->si_code <= 0;
        } else if (action.sa_handler != SIG_DFL && action.sa_handler != nullptr
                && (action.sa_flags & SA_SIGINFO) == 0) {
            action.sa_handler(sig);
            chained = true;
        }
        g_limbus_fatal_active_tid[sig] = 0;
    }
    if (chained) {
        return;
    }

    struct sigaction default_action;
    memset(&default_action, 0, sizeof(default_action));
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);
    orig_sigaction(sig, &default_action, nullptr);
    syscall(__NR_tgkill, getpid(), syscall(__NR_gettid), sig);
}

static void limbus_store_fatal_previous_action(int sig, const struct sigaction &action) {
    sig_atomic_t next_index = g_limbus_fatal_action_index[sig] == 0 ? 1 : 0;
    g_limbus_fatal_actions[sig][next_index] = action;
    __sync_synchronize();
    g_limbus_fatal_action_index[sig] = next_index;
    g_limbus_fatal_action_set[sig] = 1;
}

static int limbus_fatal_recorder_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (signum <= 0 || signum >= NSIG) {
        return orig_sigaction(signum, act, oldact);
    }
    // 调用方永远看不到记录器本身，避免其「链回旧处理器」时形成递归。
    if (oldact != nullptr) {
        if (g_limbus_fatal_action_set[signum] != 0) {
            sig_atomic_t index = g_limbus_fatal_action_index[signum];
            *oldact = g_limbus_fatal_actions[signum][index == 0 ? 0 : 1];
        } else if (orig_sigaction(signum, nullptr, oldact) != 0) {
            return -1;
        }
    }
    if (act == nullptr) {
        return 0;
    }
    limbus_store_fatal_previous_action(signum, *act);
    struct sigaction guarded = *act;
    guarded.sa_sigaction = limbus_fatal_signal_recorder;
    guarded.sa_flags |= SA_SIGINFO;
    return orig_sigaction(signum, &guarded, nullptr);
}

static void maintain_limbus_fatal_signal_recorders() {
    if (!is_limbus_container_process() || is_limbus_forked_child_process() || orig_sigaction == nullptr) {
        return;
    }
    for (int sig : kLimbusFatalRecordedSignals) {
        struct sigaction current;
        memset(&current, 0, sizeof(current));
        if (orig_sigaction(sig, nullptr, &current) != 0) {
            continue;
        }
        if ((current.sa_flags & SA_SIGINFO) != 0
                && current.sa_sigaction == limbus_fatal_signal_recorder) {
            continue;
        }
        limbus_store_fatal_previous_action(sig, current);
        struct sigaction guarded = current;
        guarded.sa_sigaction = limbus_fatal_signal_recorder;
        guarded.sa_flags |= SA_SIGINFO;
        if (orig_sigaction(sig, &guarded, nullptr) == 0) {
            ALOGE("sigaction >>> wrapped Limbus fatal signal recorder sig=%d flags=0x%x",
                  sig, current.sa_flags);
        }
    }
}

static void limbus_append_hook_words(char *line, size_t cap, size_t *len, const uint32_t *words) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 4; ++i) {
        if (i > 0 && *len + 1 < cap) line[(*len)++] = ' ';
        for (int shift = 28; shift >= 0; shift -= 4) {
            if (*len + 1 < cap) line[(*len)++] = hex[(words[i] >> shift) & 0xf];
        }
    }
}

static void maintain_limbus_hook_integrity() {
    if (!is_limbus_container_process() || is_limbus_forked_child_process()) {
        return;
    }
    int count = g_limbus_hook_integrity_count;
    if (g_limbus_hook_integrity_table_written == 0 && count > 0) {
        g_limbus_hook_integrity_table_written = 1;
        for (int i = 0; i < count; ++i) {
            const LimbusHookIntegrityEntry &entry = g_limbus_hook_integrity[i];
            char line[256];
            size_t len = 0;
            limbus_raw_buf_append_str(line, sizeof(line), &len, "Limbus hook table: symbol=");
            limbus_raw_buf_append_str(line, sizeof(line), &len, entry.symbol);
            limbus_raw_buf_append_str(line, sizeof(line), &len, " module_offset=");
            char off[32];
            snprintf(off, sizeof(off), "0x%lx", static_cast<unsigned long>(entry.address - entry.module_base));
            limbus_raw_buf_append_str(line, sizeof(line), &len, off);
            limbus_raw_buf_append_str(line, sizeof(line), &len, " patched=[");
            limbus_append_hook_words(line, sizeof(line), &len, entry.words);
            limbus_raw_buf_append_str(line, sizeof(line), &len, "]");
            if (len + 1 >= sizeof(line)) len = sizeof(line) - 2;
            line[len++] = '\n';
            limbus_persist_signal_text(line, len);
        }
    }
    for (int i = 0; i < count; ++i) {
        LimbusHookIntegrityEntry &entry = g_limbus_hook_integrity[i];
        uint32_t current[4];
        memcpy(current, reinterpret_cast<const void *>(entry.address), sizeof(current));
        if (memcmp(current, entry.words, sizeof(current)) == 0) {
            continue;
        }
        if (entry.reports < 4) {
            entry.reports++;
            struct timespec now = {};
            clock_gettime(CLOCK_REALTIME, &now);
            char line[384];
            size_t len = 0;
            limbus_raw_buf_append_str(line, sizeof(line), &len, "Limbus hook tamper: ts=");
            limbus_raw_buf_append_long(line, sizeof(line), &len, static_cast<long>(now.tv_sec));
            limbus_raw_buf_append_str(line, sizeof(line), &len, ".");
            long millis = static_cast<long>(now.tv_nsec / 1000000L);
            if (millis < 100) limbus_raw_buf_append_str(line, sizeof(line), &len, "0");
            if (millis < 10) limbus_raw_buf_append_str(line, sizeof(line), &len, "0");
            limbus_raw_buf_append_long(line, sizeof(line), &len, millis);
            limbus_raw_buf_append_str(line, sizeof(line), &len, " symbol=");
            limbus_raw_buf_append_str(line, sizeof(line), &len, entry.symbol);
            char off[32];
            snprintf(off, sizeof(off), "0x%lx", static_cast<unsigned long>(entry.address - entry.module_base));
            limbus_raw_buf_append_str(line, sizeof(line), &len, " module_offset=");
            limbus_raw_buf_append_str(line, sizeof(line), &len, off);
            limbus_raw_buf_append_str(line, sizeof(line), &len, " before=[");
            limbus_append_hook_words(line, sizeof(line), &len, entry.words);
            limbus_raw_buf_append_str(line, sizeof(line), &len, "] after=[");
            limbus_append_hook_words(line, sizeof(line), &len, current);
            limbus_raw_buf_append_str(line, sizeof(line), &len, "]");
            if (len + 1 >= sizeof(line)) len = sizeof(line) - 2;
            line[len++] = '\n';
            limbus_persist_signal_text(line, len);
            ALOGE("%.*s", static_cast<int>(len - 1), line);
        }
        memcpy(entry.words, current, sizeof(current));
    }
}

// long syscall(long number, ...);
HOOK_DEF(long, syscall, long number, ...) {
    va_list args;
    va_start(args, number);
    long a1 = va_arg(args, long);
    long a2 = va_arg(args, long);
    long a3 = va_arg(args, long);
    long a4 = va_arg(args, long);
    long a5 = va_arg(args, long);
    long a6 = va_arg(args, long);
    va_end(args);

    if (is_limbus_forked_child_process()) {
#ifdef __NR_exit
        if (number == __NR_exit) {
#if defined(__aarch64__)
            return limbus_signal_raw_syscall4(__NR_exit, a1, 0, 0, 0);
#else
            return orig_syscall(number, a1, a2, a3, a4, a5, a6);
#endif
        }
#endif
#ifdef __NR_exit_group
        if (number == __NR_exit_group) {
            limbus_raw_exit_group_now(static_cast<int>(a1));
        }
#endif
        if (number == __NR_kill
                && is_limbus_parent_process_target(a1)
                && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            return block_limbus_signal_long();
        }
#ifdef __NR_tgkill
        if (number == __NR_tgkill
                && is_limbus_parent_process_target(a1)
                && should_block_limbus_terminating_signal(static_cast<int>(a3))) {
            return block_limbus_signal_long();
        }
#endif
#ifdef __NR_rt_sigqueueinfo
        if (number == __NR_rt_sigqueueinfo
                && is_limbus_parent_process_target(a1)
                && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            return block_limbus_signal_long();
        }
#endif
#ifdef __NR_rt_tgsigqueueinfo
        if (number == __NR_rt_tgsigqueueinfo
                && is_limbus_parent_process_target(a1)
                && should_block_limbus_terminating_signal(static_cast<int>(a3))) {
            return block_limbus_signal_long();
        }
#endif
        return orig_syscall(number, a1, a2, a3, a4, a5, a6);
    }

    if (is_limbus_container_process()) {
#ifdef __NR_openat
        if (number == __NR_openat && a2 != 0) {
            char temp[PATH_MAX];
            const char *relocated_path = relocate_path(reinterpret_cast<const char *>(a2), temp, sizeof(temp));
            if (relocated_path != NULL) {
                int fake_fd = redirect_proc_file_guarded(relocated_path, static_cast<int>(a3), static_cast<int>(a4),
                                                         __builtin_return_address(0));
                if (fake_fd != 0) {
                    return fake_fd;
                }
            }
        }
#endif
#ifdef __NR_readlinkat
        if (number == __NR_readlinkat && a2 != 0 && a3 != 0 && a4 > 0) {
            char temp[PATH_MAX];
            const char *relocated_path = relocate_path(reinterpret_cast<const char *>(a2), temp, sizeof(temp));
            if (relocated_path != NULL) {
                long ret = orig_syscall(number, a1, reinterpret_cast<long>(relocated_path), a3, a4, a5, a6);
                return reverse_readlink_result(reinterpret_cast<char *>(a3), static_cast<size_t>(a4), static_cast<int>(ret));
            }
        }
#endif
#ifdef __NR_read
        if (number == __NR_read) {
            long ret = orig_syscall(number, a1, a2, a3, a4, a5, a6);
            limbus_record_localize_read("syscall_read",
                                        static_cast<int>(a1),
                                        static_cast<size_t>(a3),
                                        static_cast<ssize_t>(ret),
                                        0,
                                        false);
            return ret;
        }
#endif
#ifdef __NR_pread64
        if (number == __NR_pread64) {
            long ret = orig_syscall(number, a1, a2, a3, a4, a5, a6);
            limbus_record_localize_read("syscall_pread64",
                                        static_cast<int>(a1),
                                        static_cast<size_t>(a3),
                                        static_cast<ssize_t>(ret),
                                        static_cast<off64_t>(a4),
                                        true);
            return ret;
        }
#endif
#ifdef __NR_lseek
        if (number == __NR_lseek) {
            long ret = orig_syscall(number, a1, a2, a3, a4, a5, a6);
            limbus_record_localize_fd_meta("syscall_lseek",
                                           static_cast<int>(a1),
                                           a2,
                                           a3,
                                           ret);
            return ret;
        }
#endif
#ifdef __NR_fstat
        if (number == __NR_fstat) {
            long ret = orig_syscall(number, a1, a2, a3, a4, a5, a6);
            struct stat *stat_buf = reinterpret_cast<struct stat *>(a2);
            limbus_record_localize_fd_meta("syscall_fstat",
                                           static_cast<int>(a1),
                                           stat_buf != nullptr ? static_cast<long long>(stat_buf->st_size) : -1,
                                           stat_buf != nullptr ? static_cast<long long>(stat_buf->st_mode) : -1,
                                           ret);
            return ret;
        }
#endif
        if (number == __NR_kill && a1 == getpid() && a2 == SIGALRM) {
            ALOGE("syscall >>> blocked Limbus container kill self SIGALRM");
            return 0;
        }
        if (number == __NR_kill && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            ALOGE("syscall >>> blocked Limbus container kill signal : %ld target : %ld", a2, a1);
            return block_limbus_signal_long();
        }
#ifdef __NR_tkill
        if (number == __NR_tkill && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            ALOGE("syscall >>> blocked Limbus container tkill signal : %ld tid : %ld", a2, a1);
            return block_limbus_signal_long();
        }
        if (number == __NR_tkill && a2 == SIGALRM) {
            ALOGE("syscall >>> blocked Limbus container tkill SIGALRM tid : %ld", a1);
            return 0;
        }
#endif
#ifdef __NR_tgkill
        if (number == __NR_tgkill && should_block_limbus_terminating_signal(static_cast<int>(a3))) {
            ALOGE("syscall >>> blocked Limbus container tgkill signal : %ld tid : %ld", a3, a2);
            return block_limbus_signal_long();
        }
        if (number == __NR_tgkill && a1 == getpid() && a3 == SIGALRM) {
            ALOGE("syscall >>> blocked Limbus container tgkill self SIGALRM tid : %ld", a2);
            return 0;
        }
#endif
#ifdef __NR_rt_sigqueueinfo
        if (number == __NR_rt_sigqueueinfo && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            ALOGE("syscall >>> blocked Limbus container rt_sigqueueinfo signal : %ld pid : %ld", a2, a1);
            return block_limbus_signal_long();
        }
#endif
#ifdef __NR_rt_tgsigqueueinfo
        if (number == __NR_rt_tgsigqueueinfo && should_block_limbus_terminating_signal(static_cast<int>(a3))) {
            ALOGE("syscall >>> blocked Limbus container rt_tgsigqueueinfo signal : %ld tid : %ld", a3, a2);
            return block_limbus_signal_long();
        }
#endif
#ifdef __NR_pidfd_send_signal
        if (number == __NR_pidfd_send_signal && should_block_limbus_terminating_signal(static_cast<int>(a2))) {
            ALOGE("syscall >>> blocked Limbus container pidfd_send_signal signal : %ld fd : %ld", a2, a1);
            return block_limbus_signal_long();
        }
#endif
#ifdef __NR_exit
        /*
         * AppSealing 在 Android 16 上可能通过 libc syscall() 只结束当前主线程。
         * 若放行，进程组中的 Binder/守护线程仍存活，Activity 会停在一个无法恢复的
         * zombie 主线程上；容器进程内应把该保护性退出视为已成功返回。
         */
        if (number == __NR_exit) {
            long tid = limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0);
            long pid = limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0);
            if (tid != pid) {
                return limbus_signal_raw_syscall4(__NR_exit, a1, 0, 0, 0);
            }
            ALOGE("syscall >>> blocked Limbus container main-thread exit status : %ld", a1);
            return 0;
        }
#endif
#ifdef __NR_exit_group
        if (number == __NR_exit_group) {
            ALOGE("syscall >>> blocked Limbus container exit_group status : %ld", a1);
            return 0;
        }
#endif
#ifdef __NR_setitimer
        if (number == __NR_setitimer && a1 == ITIMER_REAL && a2 != 0) {
            const auto *new_value = reinterpret_cast<const struct itimerval *>(a2);
            pid_t tid = static_cast<pid_t>(limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0));
            pid_t pid = static_cast<pid_t>(limbus_signal_raw_syscall4(__NR_getpid, 0, 0, 0, 0));
            ALOGE("syscall >>> blocked Limbus container setitimer ITIMER_REAL sec=%ld usec=%ld tid=%d pid=%d",
                  static_cast<long>(new_value->it_value.tv_sec),
                  static_cast<long>(new_value->it_value.tv_usec),
                  tid, pid);
            if (is_limbus_one_shot_one_sec_itimer(new_value) && tid != pid) {
                park_limbus_appsealing_killer_thread("syscall(setitimer)", tid, pid);
            }
            if (a3 != 0) {
                memset(reinterpret_cast<void *>(a3), 0, sizeof(struct itimerval));
            }
            return 0;
        }
#endif
#ifdef __NR_renameat
        if (number == __NR_renameat && a2 != 0 && a4 != 0) {
            char temp_old[PATH_MAX], temp_new[PATH_MAX];
            const char *relocated_old = relocate_path_with_dirfd(
                    static_cast<int>(a1), reinterpret_cast<const char *>(a2), temp_old, sizeof(temp_old));
            const char *relocated_new = relocate_path_with_dirfd(
                    static_cast<int>(a3), reinterpret_cast<const char *>(a4), temp_new, sizeof(temp_new));
            if (relocated_old == nullptr || relocated_new == nullptr) {
                errno = EACCES;
                return -1;
            }
            return orig_syscall(number, a1, reinterpret_cast<long>(relocated_old),
                                a3, reinterpret_cast<long>(relocated_new), a5, a6);
        }
#endif
#ifdef __NR_renameat2
        if (number == __NR_renameat2 && a2 != 0 && a4 != 0) {
            char temp_old[PATH_MAX], temp_new[PATH_MAX];
            const char *relocated_old = relocate_path_with_dirfd(
                    static_cast<int>(a1), reinterpret_cast<const char *>(a2), temp_old, sizeof(temp_old));
            const char *relocated_new = relocate_path_with_dirfd(
                    static_cast<int>(a3), reinterpret_cast<const char *>(a4), temp_new, sizeof(temp_new));
            if (relocated_old == nullptr || relocated_new == nullptr) {
                errno = EACCES;
                return -1;
            }
            return orig_syscall(number, a1, reinterpret_cast<long>(relocated_old),
                                a3, reinterpret_cast<long>(relocated_new), a5, a6);
        }
#endif
#ifdef __NR_rt_sigaction
        if (number == __NR_rt_sigaction && a1 == SIGALRM) {
            ALOGE("syscall >>> blocked Limbus container rt_sigaction SIGALRM");
            return 0;
        }
#endif
    }
    return orig_syscall(number, a1, a2, a3, a4, a5, a6);
}

static int fake_limbus_proc_file(const char *pathname, int flags, int mode, void *caller) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path == NULL) {
        return 0;
    }
    return redirect_proc_file_guarded(relocated_path, flags, mode, caller);
}

static const char *limbus_module_directory(const char *pathname, char *buffer, size_t size) {
    if (!is_limbus_container_process() || pathname == nullptr
            || (strcmp(pathname, "/sys/module") != 0
            && strcmp(pathname, "/sys/module/") != 0)) {
        return nullptr;
    }
    const char *native_path = getenv("V_NATIVE_PATH");
    if (native_path == nullptr || native_path[0] == '\0') {
        return nullptr;
    }
    int written = snprintf(buffer, size, "%s/limbus-empty-modules", native_path);
    if (written <= 0 || static_cast<size_t>(written) >= size) {
        return nullptr;
    }
    if (syscall(__NR_mkdirat, AT_FDCWD, buffer, 0700) != 0 && errno != EEXIST) {
        ALOGE("Limbus module view >>> mkdir failed path=%s errno=%d", buffer, errno);
        return nullptr;
    }
    return buffer;
}

HOOK_DEF(DIR *, opendir, const char *pathname) {
    if (is_limbus_forked_child_process()) {
        return orig_opendir(pathname);
    }
    char module_temp[PATH_MAX];
    const char *module_path = limbus_module_directory(pathname, module_temp, sizeof(module_temp));
    if (module_path != nullptr) {
        ALOGI("Limbus module view >>> redirect directory %s -> %s", pathname, module_path);
        return orig_opendir(module_path);
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path != nullptr) {
        return orig_opendir(relocated_path);
    }
    errno = EACCES;
    return nullptr;
}

HOOK_DEF(int, open, const char *pathname, int flags, int mode) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_openat, AT_FDCWD, reinterpret_cast<long>(pathname), flags, mode));
    }
    int fake_fd = fake_limbus_proc_file(pathname, flags, mode, __builtin_return_address(0));
    if (fake_fd != 0) {
        return fake_fd;
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path != NULL) {
        int ret = orig_open(relocated_path, flags, mode);
        limbus_record_localize_open("open", pathname, relocated_path, ret, flags, __builtin_return_address(0));
        if (ret < 0) {
            limbus_log_io_failure("open", pathname, relocated_path, ret, errno);
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("open", pathname, relocated_path, -1, errno);
    return -1;
}

HOOK_DEF(int, open64, const char *pathname, int flags, int mode) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_openat, AT_FDCWD, reinterpret_cast<long>(pathname), flags, mode));
    }
    int fake_fd = fake_limbus_proc_file(pathname, flags, mode, __builtin_return_address(0));
    if (fake_fd != 0) {
        return fake_fd;
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path != NULL) {
        int ret = orig_open64(relocated_path, flags, mode);
        limbus_record_localize_open("open64", pathname, relocated_path, ret, flags, __builtin_return_address(0));
        if (ret < 0) {
            limbus_log_io_failure("open64", pathname, relocated_path, ret, errno);
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("open64", pathname, relocated_path, -1, errno);
    return -1;
}

HOOK_DEF(int, __open_2, const char *pathname, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_openat, AT_FDCWD, reinterpret_cast<long>(pathname), flags, 0));
    }
    int fake_fd = fake_limbus_proc_file(pathname, flags, 0, __builtin_return_address(0));
    if (fake_fd != 0) {
        return fake_fd;
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path != NULL) {
        int ret = orig___open_2(relocated_path, flags);
        limbus_record_localize_open("__open_2", pathname, relocated_path, ret, flags, __builtin_return_address(0));
        return ret;
    }
    errno = EACCES;
    return -1;
}

HOOK_DEF(int, openat64, int fd, const char *pathname, int flags, int mode) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_openat, fd, reinterpret_cast<long>(pathname), flags, mode));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path_with_dirfd(fd, pathname, temp, sizeof(temp));
    limbus_log_io_path("openat64", pathname, relocated_path);
    if (relocated_path == NULL) {
        errno = EACCES;
        limbus_log_io_failure("openat64", pathname, relocated_path, -1, errno);
        return -1;
    }
    int fake_fd = redirect_proc_file_guarded(relocated_path, flags, mode, __builtin_return_address(0));
    if (fake_fd != 0) {
        return fake_fd;
    }
    int ret = static_cast<int>(syscall(__NR_openat, fd, relocated_path, flags, mode));
    limbus_record_localize_open("openat64", pathname, relocated_path, ret, flags, __builtin_return_address(0));
    if (ret < 0) {
        limbus_log_io_failure("openat64", pathname, relocated_path, ret, errno);
    }
    return ret;
}

HOOK_DEF(FILE *, fopen, const char *pathname, const char *mode) {
    if (is_limbus_forked_child_process()) {
        return orig_fopen(pathname, mode);
    }
    int fake_fd = fake_limbus_proc_file(pathname, O_RDONLY | O_CLOEXEC, 0, __builtin_return_address(0));
    if (fake_fd > 0) {
        return fdopen(fake_fd, mode);
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    limbus_log_io_path("fopen", pathname, relocated_path);
    if (relocated_path != NULL) {
        FILE *ret = orig_fopen(relocated_path, mode);
        if (ret != NULL) {
            limbus_record_localize_open("fopen", pathname, relocated_path, fileno(ret), O_RDONLY, __builtin_return_address(0));
        }
        if (ret == NULL) {
            limbus_log_io_failure("fopen", pathname, relocated_path, -1, errno);
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("fopen", pathname, relocated_path, -1, errno);
    return NULL;
}

HOOK_DEF(FILE *, fopen64, const char *pathname, const char *mode) {
    if (is_limbus_forked_child_process()) {
        return orig_fopen64(pathname, mode);
    }
    int fake_fd = fake_limbus_proc_file(pathname, O_RDONLY | O_CLOEXEC, 0, __builtin_return_address(0));
    if (fake_fd > 0) {
        return fdopen(fake_fd, mode);
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    limbus_log_io_path("fopen64", pathname, relocated_path);
    if (relocated_path != NULL) {
        FILE *ret = orig_fopen64(relocated_path, mode);
        if (ret != NULL) {
            limbus_record_localize_open("fopen64", pathname, relocated_path, fileno(ret), O_RDONLY, __builtin_return_address(0));
        }
        if (ret == NULL) {
            limbus_log_io_failure("fopen64", pathname, relocated_path, -1, errno);
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("fopen64", pathname, relocated_path, -1, errno);
    return NULL;
}

// int __statfs64(const char *path, size_t size, struct statfs *stat);
HOOK_DEF(int, __statfs64, const char *pathname, size_t size, struct statfs *stat) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    limbus_log_io_path("__statfs64", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_statfs, relocated_path, size, stat));
    }
    errno = EACCES;
    return -1;
}

// int lstat(const char *path, struct stat *buf);
HOOK_DEF(int, lstat, const char *pathname, struct stat *buf) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_newfstatat, AT_FDCWD, reinterpret_cast<long>(pathname),
                reinterpret_cast<long>(buf), AT_SYMLINK_NOFOLLOW));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_metadata_path_with_dirfd(AT_FDCWD, pathname, temp, sizeof(temp));
    limbus_log_io_path("lstat", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        int ret = orig_lstat(relocated_path, buf);

        if (is_TED_Enable()) {
            int fd = originalInterface::original_openat(AT_FDCWD, relocated_path, O_RDONLY, 0);

            if (fd > 0) {
                if (EncryptFile::isEncryptFile(fd)) {
                    EncryptFile ef(relocated_path);
                    if (ef.create(fd, ENCRYPT_READ)) {
                        ef.fstat(fd, buf);
                    }
                }
                originalInterface::original_close(fd);
            }
        }

        return ret;
    }
    errno = EACCES;
    return -1;
}

// int stat(const char *path, struct stat *buf);
HOOK_DEF(int, stat, const char *pathname, struct stat *buf) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_newfstatat, AT_FDCWD, reinterpret_cast<long>(pathname),
                reinterpret_cast<long>(buf), 0));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_metadata_path_with_dirfd(AT_FDCWD, pathname, temp, sizeof(temp));
    limbus_log_io_path("stat", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        int ret = orig_stat(relocated_path, buf);
        if (ret < 0) {
            limbus_log_io_failure("stat", pathname, relocated_path, ret, errno);
        }
        if (isReadOnly(relocated_path)) {
            buf->st_mode &= ~S_IWGRP;
        }

        if (is_TED_Enable()) {
            int fd = originalInterface::original_openat(AT_FDCWD, relocated_path, O_RDONLY, 0);

            if (fd > 0) {
                if (EncryptFile::isEncryptFile(fd)) {
                    EncryptFile ef(relocated_path);
                    if (ef.create(fd, ENCRYPT_READ)) {
                        ef.fstat(fd, buf);
                    }
                }
                originalInterface::original_close(fd);
            }
        }
        return ret;
    }
    errno = EACCES;
    limbus_log_io_failure("stat", pathname, relocated_path, -1, errno);
    return -1;
}

// int fchmod(const char *pathname, mode_t mode);
HOOK_DEF(int, fchmod, const char *pathname, mode_t mode) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_fchmod, relocated_path, mode));
    }
    errno = EACCES;
    return -1;
}


// int fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
HOOK_DEF(int, fstatat, int dirfd, const char *pathname, struct stat *buf, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_newfstatat, dirfd, reinterpret_cast<long>(pathname),
                reinterpret_cast<long>(buf), flags));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_metadata_path_with_dirfd(dirfd, pathname, temp, sizeof(temp));
    limbus_log_io_path("fstatat", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_newfstatat, dirfd, relocated_path, buf, flags));
    }
    errno = EACCES;
    return -1;
}

HOOK_DEF(int, fstat, int fd, struct stat *buf)
{
    if (is_limbus_forked_child_process()) {
        return orig_fstat(fd, buf);
    }
    int ret = -1;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if(virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("fstat fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vfstat(vfd.get(), buf);
            flag = true;
        }
    }
    if(!flag) {
        ret = orig_fstat(fd, buf);
    }
    limbus_record_localize_fd_meta("fstat", fd,
                                   buf != nullptr ? static_cast<long long>(buf->st_size) : -1,
                                   buf != nullptr ? static_cast<long long>(buf->st_mode) : -1,
                                   ret);
    return ret;
}

// int mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
HOOK_DEF(int, mknodat, int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_mknodat, dirfd, relocated_path, mode, dev));
    }
    errno = EACCES;
    return -1;
}

// int utimensat(int dirfd, const char *pathname, const struct timespec times[2], int flags);
HOOK_DEF(int, utimensat, int dirfd, const char *pathname, const struct timespec times[2],
         int flags) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_utimensat, dirfd, relocated_path, times, flags));
    }
    errno = EACCES;
    return -1;
}

// int fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags);
HOOK_DEF(int, fchownat, int dirfd, const char *pathname, uid_t owner, gid_t group, int flags) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_fchownat, dirfd, relocated_path, owner, group, flags));
    }
    errno = EACCES;
    return -1;
}

// int chroot(const char *pathname);
HOOK_DEF(int, chroot, const char *pathname) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_chroot, relocated_path));
    }
    errno = EACCES;
    return -1;
}

// int renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);
HOOK_DEF(int, renameat, int olddirfd, const char *oldpath, int newdirfd, const char *newpath) {
    char temp_old[PATH_MAX], temp_new[PATH_MAX];
    const char *relocated_path_old = relocate_path_with_dirfd(olddirfd, oldpath, temp_old, sizeof(temp_old));
    const char *relocated_path_new = relocate_path_with_dirfd(newdirfd, newpath, temp_new, sizeof(temp_new));
    if (relocated_path_old && relocated_path_new) {
        xdja::zs::sp <virtualFile> *vf2 = virtualFileManager::getVFM().queryVF(
                (char *) relocated_path_old);
        if (vf2 != nullptr) {
            slog(" *** need to force translate virtual File [%s] *** ", vf2->get()->getPath());

            xdja::zs::sp <virtualFile> pvf2(vf2->get());
            pvf2->lockWhole();
            pvf2->forceTranslate();
            pvf2->unlockWhole();
            pvf2->delRef();
        }

        {
            /**？？？？？？？？？？？？？？？？？？？？？？？？？？？？？？？？？**/
            virtualFileManager::getVFM().deleted((char *) relocated_path_old);
        }

        int ret = static_cast<int>(syscall(__NR_renameat, olddirfd, relocated_path_old, newdirfd,
                                           relocated_path_new));

        xdja::zs::sp <virtualFile> *vf3 = virtualFileManager::getVFM().queryVF(
                (char *) relocated_path_new);
        if (vf3 != nullptr) {
            xdja::zs::sp <virtualFile> pvf3(vf3->get());
            slog(" *** update virtual file [%s] *** ", pvf3->getPath());
            pvf3->lockWhole();
            virtualFileManager::getVFM().updateVF(*pvf3.get());
            pvf3->unlockWhole();
            pvf3->delRef();
        }

        /*zString op("renameat to %s ret %d err %s", redirect_path_new, ret, getErr);
        doFileTrace(redirect_path_old, op.toString());*/

        return ret;
    }
    errno = EACCES;
    return -1;
}

// int renameat2(int olddirfd, const char *oldpath, int newdirfd,
//               const char *newpath, unsigned int flags);
HOOK_DEF(int, renameat2, int olddirfd, const char *oldpath, int newdirfd,
         const char *newpath, unsigned int flags) {
    char temp_old[PATH_MAX], temp_new[PATH_MAX];
    // renameat2 允许相对路径，因此源、目标必须分别结合自己的 dirfd 解析后再重定向。
    const char *relocated_path_old = relocate_path_with_dirfd(
            olddirfd, oldpath, temp_old, sizeof(temp_old));
    const char *relocated_path_new = relocate_path_with_dirfd(
            newdirfd, newpath, temp_new, sizeof(temp_new));
    if (relocated_path_old == nullptr || relocated_path_new == nullptr) {
        errno = EACCES;
        return -1;
    }

    // 加密虚拟文件在重命名前必须先完成落盘，沿用旧 renameat hook 的缓存一致性处理。
    xdja::zs::sp<virtualFile> *source_virtual_file = virtualFileManager::getVFM().queryVF(
            const_cast<char *>(relocated_path_old));
    if (source_virtual_file != nullptr) {
        xdja::zs::sp<virtualFile> source(source_virtual_file->get());
        source->lockWhole();
        source->forceTranslate();
        source->unlockWhole();
        source->delRef();
    }
    virtualFileManager::getVFM().deleted(const_cast<char *>(relocated_path_old));

    int ret = static_cast<int>(syscall(__NR_renameat2,
                                       olddirfd,
                                       relocated_path_old,
                                       newdirfd,
                                       relocated_path_new,
                                       flags));
    int saved_errno = ret < 0 ? errno : 0;
#ifdef __NR_renameat
    if (ret < 0 && saved_errno == ENOSYS && flags == 0) {
        ret = static_cast<int>(syscall(__NR_renameat,
                                       olddirfd,
                                       relocated_path_old,
                                       newdirfd,
                                       relocated_path_new));
        saved_errno = ret < 0 ? errno : 0;
    }
#endif

    xdja::zs::sp<virtualFile> *target_virtual_file = virtualFileManager::getVFM().queryVF(
            const_cast<char *>(relocated_path_new));
    if (target_virtual_file != nullptr) {
        xdja::zs::sp<virtualFile> target(target_virtual_file->get());
        target->lockWhole();
        virtualFileManager::getVFM().updateVF(*target.get());
        target->unlockWhole();
        target->delRef();
    }

    // UnityCache 是资源包下载提交点：失败全部记录，成功仅保留前 16 条避免大更新刷屏。
    if ((oldpath != nullptr && strstr(oldpath, "/UnityCache/") != nullptr)
            || (newpath != nullptr && strstr(newpath, "/UnityCache/") != nullptr)) {
        static std::atomic<int> unity_cache_rename_ok_logs{0};
        if (ret < 0 || unity_cache_rename_ok_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
            ALOGI("Limbus UnityCache renameat2 >>> ret=%d errno=%d flags=0x%x old=%s relocated_old=%s new=%s relocated_new=%s",
                  ret,
                  saved_errno,
                  flags,
                  oldpath != nullptr ? oldpath : "(null)",
                  relocated_path_old,
                  newpath != nullptr ? newpath : "(null)",
                  relocated_path_new);
        }
    }
    if (ret < 0) {
        errno = saved_errno;
    }
    return ret;
}

// int statfs64(const char *__path, struct statfs64 *__buf) __INTRODUCED_IN(21);
HOOK_DEF(int, statfs64, const char *filename, struct statfs64 *buf) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(filename, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_statfs, relocated_path, buf));
    }
    errno = EACCES;
    return -1;
}

// int unlinkat(int dirfd, const char *pathname, int flags);
HOOK_DEF(int, unlinkat, int dirfd, const char *pathname, int flags) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path && !isReadOnly(relocated_path)) {
        int ret = static_cast<int>(syscall(__NR_unlinkat, dirfd, relocated_path, flags));

        if (ret == 0) {
            /***？？？？？？？？？？？？？？？？？？？？？？？？？？？？？***/
            virtualFileManager::getVFM().deleted((char *) relocated_path);
        }

        return ret;
    }
    errno = EACCES;
    return -1;
}

// int symlinkat(const char *oldpath, int newdirfd, const char *newpath);
HOOK_DEF(int, symlinkat, const char *oldpath, int newdirfd, const char *newpath) {
    char temp[PATH_MAX];
    const char *relocated_path_old = relocate_path(oldpath, temp, sizeof(temp));
    if (relocated_path_old) {
        return static_cast<int>(syscall(__NR_symlinkat, relocated_path_old, newdirfd, newpath));
    }
    errno = EACCES;
    return -1;
}

// int linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath, int flags);
HOOK_DEF(int, linkat, int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
         int flags) {
    char temp[PATH_MAX];
    const char *relocated_path_old = relocate_path(oldpath, temp, sizeof(temp));
    if (relocated_path_old) {
        return static_cast<int>(syscall(__NR_linkat, olddirfd, relocated_path_old, newdirfd,
                                        newpath,
                                        flags));
    }
    errno = EACCES;
    return -1;
}

// int mkdirat(int dirfd, const char *pathname, mode_t mode);
HOOK_DEF(int, mkdirat, int dirfd, const char *pathname, mode_t mode) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_mkdirat, dirfd, relocated_path, mode));
    }
    errno = EACCES;
    return -1;
}

// ssize_t readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
HOOK_DEF(ssize_t, readlinkat, int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    if (is_limbus_forked_child_process()) {
        return static_cast<ssize_t>(limbus_raw_syscall_errno6(
                __NR_readlinkat, dirfd, reinterpret_cast<long>(pathname),
                reinterpret_cast<long>(buf), static_cast<long>(bufsiz)));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    limbus_log_io_path("readlinkat", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        /*
         * readlinkat 的公开 ABI 返回 ssize_t。arm64 若错误返回 int，-1 会被零扩展为
         * 0x00000000ffffffff；Android 16 的 realpath 会把它当作长度并越界写入。
         */
        ssize_t ret = static_cast<ssize_t>(
                syscall(__NR_readlinkat, dirfd, relocated_path, buf, bufsiz));
        if (ret < 0) {
            return ret;
        }
        return static_cast<ssize_t>(
                reverse_readlink_result(buf, bufsiz, static_cast<int>(ret)));
    }
    errno = EACCES;
    return -1;
}


// int truncate(const char *path, off_t length);
HOOK_DEF(int, truncate, const char *pathname, off_t length) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_truncate, relocated_path, length));
    }
    errno = EACCES;
    return -1;
}

// int chdir(const char *path);
HOOK_DEF(int, chdir, const char *pathname) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_chdir, reinterpret_cast<long>(pathname)));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_chdir, relocated_path));
    }
    errno = EACCES;
    return -1;
}

// int truncate64(const char *pathname, off_t length);
HOOK_DEF(int, truncate64, const char *pathname, off_t length) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_truncate, reinterpret_cast<long>(pathname), length));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        int ret = static_cast<int>(syscall(__NR_truncate, relocated_path, length));

        /*zString op("truncate64 length %ld ret %d err %s", length, ret, getErr);
        doFileTrace(relocated_path, op.toString());*/
        return ret;
    }

    errno = EACCES;
    return -1;
}


HOOK_DEF(char *, getcwd, char *buf, size_t size) {
    if (is_limbus_forked_child_process()) {
        long raw = limbus_raw_syscall_errno6(
                __NR_getcwd, reinterpret_cast<long>(buf), static_cast<long>(size));
        return raw < 0 ? nullptr : buf;
    }
    long ret = syscall(__NR_getcwd, buf, size);
    if (ret < 0) {
        return nullptr;
    }
    if (reverse_relocate_path_inplace(buf, size) < 0) {
        errno = EACCES;
        return nullptr;
    }
    return buf;
}

// int __openat(int fd, const char *pathname, int flags, int mode);
HOOK_DEF(int, openat, int fd, const char *pathname, int flags, int mode) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_openat, fd, reinterpret_cast<long>(pathname), flags, mode));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path_with_dirfd(fd, pathname, temp, sizeof(temp));
    limbus_log_io_path("openat", pathname, relocated_path);
    if (__predict_true(relocated_path)) {
        int fake_fd = redirect_proc_file_guarded(relocated_path, flags, mode, __builtin_return_address(0));
        if (fake_fd != 0) {
            return fake_fd;
        }
        if ((flags & O_ACCMODE) == O_WRONLY) {
            flags &= ~O_ACCMODE;
            flags |= O_RDWR;
        }

        int ret = static_cast<int>(syscall(__NR_openat, fd, relocated_path, flags, mode));
        limbus_record_localize_open("openat", pathname, relocated_path, ret, flags, __builtin_return_address(0));
        if (ret < 0) {
            limbus_log_io_failure("openat", pathname, relocated_path, ret, errno);
        }
        /*zString op("openat fd = %d err = %s", ret, strerror(errno));
        doFileTrace(relocated_path, op.toString());*/

        if (getApiLevel() >= 29) {
            xdja::zs::sp<virtualFileDescribe> oldVfd(
                    virtualFileDescribeSet::getVFDSet().get(ret));
            if (oldVfd.get() != nullptr) {
                virtualFileDescribeSet::getVFDSet().reset(ret);
                xdja::zs::sp<virtualFile> vf(oldVfd->_vf->get());
                if (vf.get() != nullptr) {
                    virtualFileManager::getVFM().releaseVF(vf->getPath(), oldVfd.get());
                }
                oldVfd.get()->decStrong(0);
            }
        }

        if (ret > 0 && (is_TED_Enable() || changeDecryptState(false, 1)) &&
            isEncryptPath(relocated_path)) {

            /*******************only here**********************/
            virtualFileDescribe *pvfd = new virtualFileDescribe(ret);
            pvfd->incStrong(0);
            /***************************************************/
            xdja::zs::sp<virtualFileDescribe> vfd(pvfd);

            int _Errno;
            xdja::zs::sp <virtualFile> vf(
                    virtualFileManager::getVFM().getVF(vfd.get(), (char *) relocated_path, &_Errno));

            virtualFileDescribeSet::getVFDSet().set(ret, pvfd);

            if (vf.get() != nullptr) {
                LOGE("judge : open vf [PATH %s] [VFS %d] [FD %d] [VFD %p]", vf->getPath(),
                     vf->getVFS(), ret, vfd.get());
                if ((flags & O_APPEND) == O_APPEND) {
                    vf->vlseek(vfd.get(), 0, SEEK_END);
                } else {
                    vf->vlseek(vfd.get(), 0, SEEK_SET);
                }
            } else {
                virtualFileDescribeSet::getVFDSet().reset(ret);
                /******through this way to release vfd *********/
                virtualFileDescribeSet::getVFDSet().release(pvfd);
                /***********************************************/

                if (_Errno < 0) {
                    //这种情况需要让openat 返回失败
                    originalInterface::original_close(ret);
                    ret = -1;
                    errno = EACCES;

                    if (flags & O_CREAT) {
                        originalInterface::original_unlinkat(AT_FDCWD, relocated_path, 0);
                    }

                    LOGE("judge : **** force openat fail !!! ****");
                }
            }
        }
        return ret;
    }
    errno = EACCES;
    return -1;
}

HOOK_DEF(int, close, int __fd) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(__NR_close, __fd));
    }
    int ret;
    LOGE("close fd[%d]", __fd);
    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(__fd));
    if (vfd.get() == nullptr) {
        if (virtualFileDescribeSet::getVFDSet().getFlag(__fd)) {
            log("close fd[%d] flag is closing", __fd);
            return -1;
        }
    } else {
        virtualFileDescribeSet::getVFDSet().setFlag(__fd, FD_CLOSING);

        virtualFileDescribeSet::getVFDSet().reset(__fd);
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            log("trace_close fd[%d]path[%s]vfd[%p]", __fd, vf->getPath(), vfd.get());
            virtualFileManager::getVFM().releaseVF(vf->getPath(), vfd.get());
        }

        /******through this way to release vfd *********/
        virtualFileDescribeSet::getVFDSet().release(vfd.get());
        /***********************************************/
    }

    limbus_record_localize_close(__fd);
    ret = static_cast<int>(syscall(__NR_close, __fd));
    virtualFileDescribeSet::getVFDSet().clearFlag(__fd);
    return ret;
}


// int __statfs (__const char *__file, struct statfs *__buf);
HOOK_DEF(int, __statfs, __const char *__file, struct statfs *__buf) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(__file, temp, sizeof(temp));
    limbus_log_io_path("__statfs", __file, relocated_path);
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_statfs, relocated_path, __buf));
    }
    errno = EACCES;
    return -1;
}

HOOK_DEF(int, statfs, __const char *__file, struct statfs *__buf) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(__file, temp, sizeof(temp));
    if (__predict_true(relocated_path)) {
        return static_cast<int>(syscall(__NR_statfs, relocated_path, __buf));
    }
    errno = EACCES;
    return -1;
}

static char **relocate_envp(const char *pathname, char *const envp[]) {
    if (strstr(pathname, "libweexjsb.so")) {
        return const_cast<char **>(envp);
    }
    char *soPath = getenv("V_SO_PATH");
    char *soPath64 = getenv("V_SO_PATH_64");

    char *env_so_path = NULL;
    FILE *fd = fopen(pathname, "r");
    if (!fd) {
        return const_cast<char **>(envp);
    }
    for (int i = 0; i < 4; ++i) {
        fgetc(fd);
    }
    int type = fgetc(fd);
    if (type == ELFCLASS32) {
        env_so_path = soPath;
    } else if (type == ELFCLASS64) {
        env_so_path = soPath64;
    }
    fclose(fd);
    if (env_so_path == NULL) {
        return const_cast<char **>(envp);
    }
    int len = 0;
    int ld_preload_index = -1;
    int self_so_index = -1;
    while (envp[len]) {
        /* find LD_PRELOAD element */
        if (ld_preload_index == -1 && !strncmp(envp[len], "LD_PRELOAD=", 11)) {
            ld_preload_index = len;
        }
        if (self_so_index == -1 && !strncmp(envp[len], "V_SO_PATH=", 10)) {
            self_so_index = len;
        }
        ++len;
    }
    /* append LD_PRELOAD element */
    if (ld_preload_index == -1) {
        ++len;
    }
    /* append V_env element */
    if (self_so_index == -1) {
        // V_SO_PATH
        // V_API_LEVEL
        // V_PREVIEW_API_LEVEL
        // V_NATIVE_PATH
        len += 4;
        if (soPath64) {
            // V_SO_PATH_64
            len++;
        }
        len += get_keep_item_count();
        len += get_forbidden_item_count();
        len += get_replace_item_count() * 2;
    }

    /* append NULL element */
    ++len;

    char **relocated_envp = (char **) malloc(len * sizeof(char *));
    memset(relocated_envp, 0, len * sizeof(char *));
    for (int i = 0; envp[i]; ++i) {
        if (i != ld_preload_index) {
            relocated_envp[i] = strdup(envp[i]);
        }
    }
    char LD_PRELOAD_VARIABLE[PATH_MAX];
    if (ld_preload_index == -1) {
        ld_preload_index = len - 2;
        sprintf(LD_PRELOAD_VARIABLE, "LD_PRELOAD=%s", env_so_path);
    } else {
        const char *orig_ld_preload = envp[ld_preload_index] + 11;
        sprintf(LD_PRELOAD_VARIABLE, "LD_PRELOAD=%s:%s", env_so_path, orig_ld_preload);
    }
    relocated_envp[ld_preload_index] = strdup(LD_PRELOAD_VARIABLE);
    int index = 0;
    while (relocated_envp[index]) index++;
    if (self_so_index == -1) {
        char element[PATH_MAX] = {0};
        sprintf(element, "V_SO_PATH=%s", soPath);
        relocated_envp[index++] = strdup(element);
        if (soPath64) {
            sprintf(element, "V_SO_PATH_64=%s", soPath64);
            relocated_envp[index++] = strdup(element);
        }
        sprintf(element, "V_API_LEVEL=%s", getenv("V_API_LEVEL"));
        relocated_envp[index++] = strdup(element);
        sprintf(element, "V_PREVIEW_API_LEVEL=%s", getenv("V_PREVIEW_API_LEVEL"));
        relocated_envp[index++] = strdup(element);
        sprintf(element, "V_NATIVE_PATH=%s", getenv("V_NATIVE_PATH"));
        relocated_envp[index++] = strdup(element);

        for (int i = 0; i < get_keep_item_count(); ++i) {
            PathItem &item = get_keep_items()[i];
            char env[PATH_MAX] = {0};
            sprintf(env, "V_KEEP_ITEM_%d=%s", i, item.path);
            relocated_envp[index++] = strdup(env);
        }

        for (int i = 0; i < get_forbidden_item_count(); ++i) {
            PathItem &item = get_forbidden_items()[i];
            char env[PATH_MAX] = {0};
            sprintf(env, "V_FORBID_ITEM_%d=%s", i, item.path);
            relocated_envp[index++] = strdup(env);
        }

        for (int i = 0; i < get_replace_item_count(); ++i) {
            ReplaceItem &item = get_replace_items()[i];
            char src[PATH_MAX] = {0};
            char dst[PATH_MAX] = {0};
            sprintf(src, "V_REPLACE_ITEM_SRC_%d=%s", i, item.orig_path);
            sprintf(dst, "V_REPLACE_ITEM_DST_%d=%s", i, item.new_path);
            relocated_envp[index++] = strdup(src);
            relocated_envp[index++] = strdup(dst);
        }
    }
    return relocated_envp;
}


// int (*origin_execve)(const char *pathname, char *const argv[], char *const envp[]);
// build 291：Crashlytics/Crashpad 崩溃处理器由游戏进程 fork/vfork 后 execve 拉起，自 build 286 起
// 容器子进程不再注入 IO 重定向，处理器按 --database=/data/user/N/com.ProjectMoon.LimbusCompany/...
// 访问宿主机上不存在的真实目录而失败，游戏既不退出也不恢复。父进程预先算好「游戏视角 → 容器真实」
// 前缀映射，子进程内只做零分配字符串替换（栈上缓冲），不调用 relocate_path / malloc / 锁。
static char g_limbus_child_game_prefix[2][96];
static char g_limbus_child_virtual_prefix[2][PATH_MAX];
static size_t g_limbus_child_game_prefix_len[2];
static size_t g_limbus_child_virtual_prefix_len[2];
static volatile sig_atomic_t g_limbus_child_prefix_ready = 0;

static void limbus_prepare_child_path_relocation() {
    if (g_limbus_child_prefix_ready != 0 || !is_limbus_container_process()
            || is_limbus_forked_child_process()) {
        return;
    }
    int user_id = static_cast<int>(getuid() / 100000);
    snprintf(g_limbus_child_game_prefix[0], sizeof(g_limbus_child_game_prefix[0]),
             "/data/user/%d/com.ProjectMoon.LimbusCompany/", user_id);
    snprintf(g_limbus_child_game_prefix[1], sizeof(g_limbus_child_game_prefix[1]),
             "/data/data/com.ProjectMoon.LimbusCompany/");
    int ready = 0;
    for (int i = 0; i < 2; ++i) {
        char temp[PATH_MAX];
        const char *relocated = relocate_path(g_limbus_child_game_prefix[i], temp, sizeof(temp));
        g_limbus_child_game_prefix_len[i] = strlen(g_limbus_child_game_prefix[i]);
        g_limbus_child_virtual_prefix_len[i] = 0;
        if (relocated == nullptr || strcmp(relocated, g_limbus_child_game_prefix[i]) == 0) {
            continue;
        }
        size_t relocated_len = strlen(relocated);
        if (relocated_len == 0 || relocated_len + 2 >= sizeof(g_limbus_child_virtual_prefix[i])) {
            continue;
        }
        memcpy(g_limbus_child_virtual_prefix[i], relocated, relocated_len + 1);
        if (g_limbus_child_virtual_prefix[i][relocated_len - 1] != '/') {
            g_limbus_child_virtual_prefix[i][relocated_len++] = '/';
            g_limbus_child_virtual_prefix[i][relocated_len] = '\0';
        }
        g_limbus_child_virtual_prefix_len[i] = relocated_len;
        ++ready;
    }
    __sync_synchronize();
    g_limbus_child_prefix_ready = ready > 0 ? 1 : -1;
    ALOGE("Limbus child exec relocation >>> prepared ready=%d game=%s virtual=%s",
          ready,
          g_limbus_child_game_prefix[0],
          g_limbus_child_virtual_prefix_len[0] > 0 ? g_limbus_child_virtual_prefix[0] : "(none)");
}

static bool limbus_child_starts_with(const char *value, const char *prefix, size_t prefix_len) {
    if (value == nullptr || prefix_len == 0) {
        return false;
    }
    for (size_t i = 0; i < prefix_len; ++i) {
        if (value[i] != prefix[i]) {
            return false;
        }
    }
    return true;
}

static bool limbus_child_argv_is_crash_handler(char *const argv[]) {
    if (argv == nullptr) {
        return false;
    }
    for (int i = 0; i < 4 && argv[i] != nullptr; ++i) {
        const char *arg = argv[i];
        for (const char *p = arg; *p != '\0'; ++p) {
            if ((p[0] == 'c' && limbus_child_starts_with(p, "crashlytics", 11))
                    || (p[0] == 'c' && limbus_child_starts_with(p, "crashpad", 8))) {
                return true;
            }
        }
    }
    return false;
}

static constexpr int kLimbusChildArgvLimit = 64;
static constexpr int kLimbusChildRewriteLimit = 4;

// 仅在 fork/vfork 子进程内调用：零堆分配、零锁。返回替换条数，0 表示保持原 argv。
static int limbus_rewrite_child_crash_handler_argv(char *const argv[],
                                                   char **out_argv,
                                                   char (*storage)[PATH_MAX + 64]) {
    if (g_limbus_child_prefix_ready != 1 || !limbus_child_argv_is_crash_handler(argv)) {
        return 0;
    }
    int count = 0;
    while (argv[count] != nullptr) {
        if (count + 1 >= kLimbusChildArgvLimit) {
            return 0;
        }
        out_argv[count] = argv[count];
        ++count;
    }
    out_argv[count] = nullptr;
    int rewrites = 0;
    for (int i = 1; i < count && rewrites < kLimbusChildRewriteLimit; ++i) {
        const char *arg = argv[i];
        size_t value_offset = 0;
        if (arg[0] == '-' && arg[1] == '-') {
            const char *eq = arg;
            while (*eq != '\0' && *eq != '=') ++eq;
            if (*eq != '=') continue;
            value_offset = static_cast<size_t>(eq - arg) + 1;
        }
        const char *value = arg + value_offset;
        for (int prefix = 0; prefix < 2; ++prefix) {
            size_t game_len = g_limbus_child_game_prefix_len[prefix];
            size_t virtual_len = g_limbus_child_virtual_prefix_len[prefix];
            if (virtual_len == 0
                    || !limbus_child_starts_with(value, g_limbus_child_game_prefix[prefix], game_len)) {
                continue;
            }
            const char *rest = value + game_len;
            size_t rest_len = 0;
            while (rest[rest_len] != '\0') ++rest_len;
            if (value_offset + virtual_len + rest_len + 1 > sizeof(storage[rewrites])) {
                break;
            }
            char *dst = storage[rewrites];
            memcpy(dst, arg, value_offset);
            memcpy(dst + value_offset, g_limbus_child_virtual_prefix[prefix], virtual_len);
            memcpy(dst + value_offset + virtual_len, rest, rest_len + 1);
            out_argv[i] = dst;
            ++rewrites;
            break;
        }
    }
    return rewrites;
}

HOOK_DEF(int, execve, const char *pathname, char *argv[], char *const envp[]) {
    if (is_limbus_forked_child_process()) {
        // vfork/fork 子进程严禁调用 relocate_envp（内含 fopen/malloc/strdup）或修改父进程共享状态，
        // 先用纯 svc #0 零分配落盘取证，再直接直通内核 __NR_execve。
        char *rewritten_argv[kLimbusChildArgvLimit];
        char rewrite_storage[kLimbusChildRewriteLimit][PATH_MAX + 64];
        int rewrites = limbus_rewrite_child_crash_handler_argv(argv, rewritten_argv, rewrite_storage);
        char *const *exec_argv = rewrites > 0 ? rewritten_argv : argv;
        limbus_record_child_execve_trace(pathname, exec_argv, rewrites);
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_execve,
                reinterpret_cast<long>(pathname),
                reinterpret_cast<long>(exec_argv),
                reinterpret_cast<long>(envp)));
    }
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (!relocated_path) {
        errno = EACCES;
        return -1;
    }
    if (is_limbus_container_process()) {
        return static_cast<int>(syscall(__NR_execve, relocated_path, argv, envp));
    }

    char **relocated_envp = relocate_envp(relocated_path, envp);
    int ret = static_cast<int>(syscall(__NR_execve, relocated_path, argv, relocated_envp));
    if (relocated_envp != envp) {
        int i = 0;
        while (relocated_envp[i] != nullptr) {
            free(relocated_envp[i]);
            ++i;
        }
        free(relocated_envp);
    }
    return ret;
}

HOOK_DEF(void *, dlopen_CI, const char *filename, int flag) {
    char temp[PATH_MAX];
    const char *redirect_path = relocate_path(filename, temp, sizeof(temp));
    void *ret = orig_dlopen_CI(redirect_path, flag);
    onSoLoaded(filename, ret);
    return ret;
}

HOOK_DEF(void*, do_dlopen_CIV, const char *filename, int flag, const void *extinfo) {
    char temp[PATH_MAX];
    const char *redirect_path = relocate_path(filename, temp, sizeof(temp));
    void *ret = orig_do_dlopen_CIV(redirect_path, flag, extinfo);
    onSoLoaded(filename, ret);
    return ret;
}

HOOK_DEF(void*, do_dlopen_CIVV, const char *name, int flags, const void *extinfo,
         void *caller_addr) {
    char temp[PATH_MAX];
    const char *redirect_path = relocate_path(name, temp, sizeof(temp));
    void *ret = orig_do_dlopen_CIVV(redirect_path, flags, extinfo, caller_addr);
    onSoLoaded(name, ret);
    return ret;
}

//void *dlsym(void *handle, const char *symbol)
HOOK_DEF(void*, dlsym, void *handle, char *symbol) {
    return orig_dlsym(handle, symbol);
}

HOOK_DEF(pid_t, vfork) {
    return fork();
}

HOOK_DEF(ssize_t, pread64, int fd, void* buf, size_t count, off64_t offset) {
    if (is_limbus_forked_child_process()) {
        return orig_pread64(fd, buf, count, offset);
    }
    ssize_t ret = 0;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if (virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("pread64 fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vpread64(vfd.get(), (char *) buf, count, offset);
            flag = true;
        }
    }

    if(!flag)
        ret = orig_pread64(fd, buf, count, offset);

    limbus_record_localize_read("pread64", fd, count, ret, offset, true);
    return ret;
}

HOOK_DEF(ssize_t, pwrite64, int fd, const void *buf, size_t count, off64_t offset) {
    if (is_limbus_forked_child_process()) {
        return orig_pwrite64(fd, buf, count, offset);
    }
    ssize_t ret = 0;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if (virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("pwrite64 fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vpwrite64(vfd.get(), (char *) buf, count, offset);
            flag = true;
        }
    }

    if(!flag)
        ret = orig_pwrite64(fd, buf, count, offset);

    return ret;
}

HOOK_DEF(ssize_t, read, int fd, void *buf, size_t count) {
    if (is_limbus_forked_child_process()) {
        return static_cast<ssize_t>(limbus_raw_syscall_errno6(
                __NR_read, fd, reinterpret_cast<long>(buf), static_cast<long>(count)));
    }
    ssize_t ret = 0;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if (virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("read fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vread(vfd.get(), (char *) buf, count);
            flag = true;
        }
    }

    if(!flag)
        ret = syscall(__NR_read, fd, buf, count);

    limbus_record_localize_read("read", fd, count, ret, 0, false);
    return ret;
}

HOOK_DEF(size_t, fread, void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (is_limbus_forked_child_process()) {
        return orig_fread(ptr, size, nmemb, stream);
    }
    size_t ret = orig_fread(ptr, size, nmemb, stream);
    size_t requested = 0;
    if (size != 0 && nmemb <= SIZE_MAX / size) {
        requested = size * nmemb;
    } else {
        requested = SIZE_MAX;
    }
    size_t bytes = 0;
    if (size != 0 && ret <= SIZE_MAX / size) {
        bytes = ret * size;
    } else {
        bytes = SIZE_MAX;
    }
    limbus_record_localize_stream_read("fread", stream, requested,
                                       bytes > static_cast<size_t>(SSIZE_MAX)
                                               ? SSIZE_MAX
                                               : static_cast<ssize_t>(bytes));
    return ret;
}

HOOK_DEF(size_t, fread_unlocked, void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (is_limbus_forked_child_process()) {
        return orig_fread_unlocked(ptr, size, nmemb, stream);
    }
    size_t ret = orig_fread_unlocked(ptr, size, nmemb, stream);
    size_t requested = 0;
    if (size != 0 && nmemb <= SIZE_MAX / size) {
        requested = size * nmemb;
    } else {
        requested = SIZE_MAX;
    }
    size_t bytes = 0;
    if (size != 0 && ret <= SIZE_MAX / size) {
        bytes = ret * size;
    } else {
        bytes = SIZE_MAX;
    }
    limbus_record_localize_stream_read("fread_unlocked", stream, requested,
                                       bytes > static_cast<size_t>(SSIZE_MAX)
                                               ? SSIZE_MAX
                                               : static_cast<ssize_t>(bytes));
    return ret;
}

HOOK_DEF(char *, fgets, char *s, int size, FILE *stream) {
    if (is_limbus_forked_child_process()) {
        return orig_fgets(s, size, stream);
    }
    char *ret = orig_fgets(s, size, stream);
    ssize_t bytes = ret != nullptr ? static_cast<ssize_t>(strlen(s)) : 0;
    limbus_record_localize_stream_read("fgets", stream,
                                       size > 0 ? static_cast<size_t>(size) : 0,
                                       bytes);
    return ret;
}

HOOK_DEF(ssize_t, write, int fd, const void* buf, size_t count) {
    if (is_limbus_forked_child_process()) {
        return static_cast<ssize_t>(limbus_raw_syscall_errno6(
                __NR_write, fd, reinterpret_cast<long>(buf), static_cast<long>(count)));
    }
    ssize_t ret = 0;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if (virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("write fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vwrite(vfd.get(), (char *) buf, count);
            flag = true;
        }
    }

    if(!flag)
        ret = syscall(__NR_write, fd, buf, count);

    return ret;
}

HOOK_DEF(int, munmap, void *addr, size_t length) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_munmap, reinterpret_cast<long>(addr), static_cast<long>(length)));
    }
    int ret = -1;

    MmapFileInfo *fileInfo = 0;
    std::map<int64_t , MmapFileInfo *>::iterator iter = MmapInfoMap.find(std::int64_t(addr));
    if (iter != MmapInfoMap.end()) {
        MmapInfoMap.erase(iter);
        fileInfo = iter->second;
        if ((fileInfo->_flag & MAP_SHARED)) {
            int fd = syscall(__NR_openat, AT_FDCWD, fileInfo->_path, O_RDWR, 0);

            if (fd > 0 && isEncryptPath(fileInfo->_path)) {
                virtualFileDescribe *pvfd = new virtualFileDescribe(fd);
                xdja::zs::sp<virtualFileDescribe> vfd(pvfd);

                int _Errno;
                xdja::zs::sp<virtualFile> vf(virtualFileManager::getVFM().getVF(vfd.get(), fileInfo->_path,
                                                                     &_Errno));
                virtualFileDescribeSet::getVFDSet().set(fd, pvfd);
                if (vf.get() != nullptr) {
                    vf->vpwrite64(vfd.get(), (char *) addr, length, fileInfo->_offsize * 4096);
                }

                virtualFileDescribeSet::getVFDSet().reset(fd);
                vf->delRef();
            }
            syscall(__NR_close, fd);
        }
    }

    ret = static_cast<int>(syscall(__NR_munmap, addr, length));

    return ret;
}

HOOK_DEF(int, msync, void *addr, size_t size, int flags) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_msync, reinterpret_cast<long>(addr), static_cast<long>(size), flags));
    }
    int ret = -1;

    MmapFileInfo *fileInfo = 0;
    std::map<int64_t , MmapFileInfo *>::iterator iter = MmapInfoMap.find(std::int64_t(addr));
    if (iter != MmapInfoMap.end()) {
        MmapInfoMap.erase(iter);
        fileInfo = iter->second;
        if ((fileInfo->_flag & MAP_SHARED)) {
            int fd = syscall(__NR_openat, AT_FDCWD, fileInfo->_path, O_RDWR, 0);

            if (fd > 0 && isEncryptPath(fileInfo->_path)) {
                virtualFileDescribe *pvfd = new virtualFileDescribe(fd);
                xdja::zs::sp<virtualFileDescribe> vfd(pvfd);

                int _Errno;
                xdja::zs::sp<virtualFile> vf(virtualFileManager::getVFM().getVF(vfd.get(), fileInfo->_path,
                                                                     &_Errno));
                virtualFileDescribeSet::getVFDSet().set(fd, pvfd);
                if (vf.get() != nullptr) {
                    vf->vpwrite64(vfd.get(), (char *) addr, size, fileInfo->_offsize * 4096);
                }

                virtualFileDescribeSet::getVFDSet().reset(fd);
                vf->delRef();
            }
            syscall(__NR_close, fd);
        }
    }

    ret = static_cast<int>(syscall(__NR_msync, addr, size, flags));

    return ret;
}

HOOK_DEF(void *, mmap, void *addr, size_t length, int prot,int flags, int fd, size_t pgoffset) {
    if (is_limbus_forked_child_process()) {
        long raw = limbus_raw_syscall_errno6(
                __NR_mmap,
                reinterpret_cast<long>(addr),
                static_cast<long>(length),
                prot,
                flags,
                fd,
                static_cast<long>(pgoffset));
        return raw == -1 ? MAP_FAILED : reinterpret_cast<void *>(raw);
    }
    void * ret = 0;
    bool flag = false;

    do {
        if (fd == -1) break;

        xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));

        if (vfd.get() == nullptr) {
            if(virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
                log("__mmap2 fd[%d] flag is closing", fd);
                return MAP_FAILED;
            }
        } else {
            xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
            if (vf.get() != nullptr) {
                if (vf->getVFS() == VFS_ENCRYPT) {
                    flags |= MAP_ANONYMOUS;     //申请匿名内存
                    ret = (void *) syscall(__NR_mmap, addr, length, prot, flags, 0, 0);

                    bool nowrite = (prot & PROT_WRITE) == 0;
                    if (nowrite && -1 == mprotect(ret, length, prot | PROT_WRITE)) {
                        LOGE("__mmap2 mprotect failed.");
                    } else {
                        vf->vpread64(vfd.get(), (char *) ret, length, pgoffset * 4096);

                        if (nowrite) {
                            if (0 != mprotect(ret, length, prot)) {
                                LOGE("__mmap2 mprotect restore prot fails.");
                            }
                        }
                        MmapFileInfo *fileInfo = new MmapFileInfo(vf->getPath(), pgoffset,
                                                                  flags);
                        MmapInfoMap.insert(
                                std::pair<int64_t , MmapFileInfo *>(int64_t(ret), fileInfo));
                        flag = true;
                    }
                }
            }
        }
    }while(false);

    if(fd > 0)
    {
        /*zString path;
        getPathFromFd(fd, path);

        zString op("%c__mmap2 length %d flags %p pgoffset %p", flag?'v':' ', length, flags, pgoffset);
        doFileTrace(path.toString(), op.toString());*/
    }

    if(!flag)
        ret = (void *) syscall(__NR_mmap, addr, length, prot, flags, fd, pgoffset);

    limbus_record_localize_mmap("mmap", fd, ret, length, prot, flags, pgoffset, flag);
    return ret;
}

HOOK_DEF(off_t, lseek, int fd, off_t offset, int whence)
{
    if (is_limbus_forked_child_process()) {
        return orig_lseek(fd, offset, whence);
    }
    off_t ret;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if(virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("lseek fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vlseek(vfd.get(), offset, whence);
            flag = true;
        }
    }

    if(!flag)
        ret = orig_lseek(fd, offset, whence);

    limbus_record_localize_fd_meta("lseek", fd, offset, whence, ret);
    return ret;
}

HOOK_DEF(int, __llseek, unsigned int fd, unsigned long offset_high,
         unsigned long offset_low, off64_t *result,
         unsigned int whence)
{
    if (is_limbus_forked_child_process()) {
        return orig___llseek(fd, offset_high, offset_low, result, whence);
    }
    bool flag = false;

    int ret;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if(virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("__llseek fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vllseek(vfd.get(), offset_high, offset_low, result, whence);
            flag = true;
        }
    }

    if(!flag)
        ret = orig___llseek(fd, offset_high, offset_low, result, whence);

    limbus_record_localize_fd_meta("__llseek",
                                   static_cast<int>(fd),
                                   (static_cast<long long>(offset_high) << 32)
                                           | static_cast<long long>(offset_low),
                                   whence,
                                   ret);
    return ret;
}

//int ftruncate64(int, off_t)
HOOK_DEF(int, ftruncate64, int fd, off64_t length)
{
    if (is_limbus_forked_child_process()) {
        return orig_ftruncate64(fd, length);
    }
    int ret;
    bool flag = false;

    xdja::zs::sp<virtualFileDescribe> vfd(virtualFileDescribeSet::getVFDSet().get(fd));
    if(vfd.get() == nullptr) {
        if(virtualFileDescribeSet::getVFDSet().getFlag(fd)) {
            log("ftruncate64 fd[%d] flag is closing", fd);
            return -1;
        }
    } else {
        /*path.format("%s", vfd->_vf->getPath());*/
        xdja::zs::sp<virtualFile> vf(vfd->_vf->get());
        if (vf.get() != nullptr) {
            ret = vf->vftruncate64(vfd.get(), length);
            flag = true;
        }
    }

    if(!flag)
        ret = orig_ftruncate64(fd, length);

    return ret;
}

//ssize_t sendfile(int out_fd, int in_fd, off_t* offset, size_t count)
HOOK_DEF(ssize_t, sendfile, int out_fd, int in_fd, off_t* offset, size_t count)
{
    if (is_limbus_forked_child_process()) {
        return orig_sendfile(out_fd, in_fd, offset, count);
    }
    ssize_t ret;

    off_t off = 0;
    if(offset != 0)
        off = *offset;

    struct stat st;
    originalInterface::original_fstat(in_fd,&st);

    xdja::zs::sp<virtualFileDescribe> in_vfd(virtualFileDescribeSet::getVFDSet().get(in_fd));
    xdja::zs::sp<virtualFileDescribe> out_vfd(virtualFileDescribeSet::getVFDSet().get(out_fd));
    if(in_vfd.get() == nullptr && out_vfd.get() == nullptr) {
        if((virtualFileDescribeSet::getVFDSet().getFlag(out_fd)) &&
           (virtualFileDescribeSet::getVFDSet().getFlag(in_fd))) {
            log("sendfile out_fd[%d] and in_fd[%d] flag is closing", out_fd, in_fd);
            return -1;
        }
        //完全不管
        ret = orig_sendfile(out_fd, in_fd, offset, count);
    } else {
        if(in_vfd.get() != nullptr && out_vfd.get() != nullptr) //完全管理
        {
            xdja::zs::sp<virtualFile> in_vf(in_vfd->_vf->get());
            xdja::zs::sp<virtualFile> out_vf(out_vfd->_vf->get());

            size_t real_count = 0;
            int encryptFileHeadLength = in_vf.get()->getHeaderOffSet();
            if(off + count > (st.st_size - encryptFileHeadLength)) {
                real_count = (size_t)(st.st_size - encryptFileHeadLength - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                in_vf->vlseek(in_vfd.get(), off, SEEK_SET);
            } else {
                in_vf->vlseek(in_vfd.get(), 0, SEEK_CUR);
            }

            char * buf = new char[1024]{0};
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = in_vf->vread(in_vfd.get(),buf,real_count % 1024);
                } else {
                    rl = in_vf->vread(in_vfd.get(),buf,1024);
                }
                out_vf->vwrite(out_vfd.get(),buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                in_vf->vlseek(in_vfd.get(), off, SEEK_SET);
            }
        }
        else if(in_vfd.get() == nullptr && out_vfd.get() != nullptr)
        {
            if (virtualFileDescribeSet::getVFDSet().getFlag(in_fd)) {
                log("sendfile in_fd[%d] flag is closing", in_fd);
                return -1;
            }

            xdja::zs::sp<virtualFile> out_vf(out_vfd->_vf->get());

            size_t real_count = 0;
            if(off + count > st.st_size) {
                real_count = (size_t)(st.st_size - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                ignoreFile::lseek(in_fd, off, SEEK_SET);
            } else {
                ignoreFile::lseek(in_fd, 0, SEEK_CUR);
            }

            char * buf = new char[1024]{0};
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = ignoreFile::read(in_fd,buf,real_count % 1024);
                } else {
                    rl = ignoreFile::read(in_fd,buf,1024);
                }
                out_vf->vwrite(out_vfd.get(),buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                ignoreFile::lseek(in_fd, off, SEEK_SET);
            }
        }
        else if(in_vfd.get() != nullptr && out_vfd.get() == nullptr)
        {
            if (virtualFileDescribeSet::getVFDSet().getFlag(out_fd)) {
                log("sendfile out_fd[%d] flag is closing", out_fd);
                return -1;
            }

            xdja::zs::sp<virtualFile> in_vf(in_vfd->_vf->get());

            size_t real_count = 0;
            int encryptFileHeadLength = in_vf.get()->getHeaderOffSet();
            if(off + count > (st.st_size - encryptFileHeadLength)) {
                real_count = (size_t)(st.st_size - encryptFileHeadLength - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                in_vf->vlseek(in_vfd.get(), off, SEEK_SET);
            } else {
                in_vf->vlseek(in_vfd.get(), 0, SEEK_CUR);
            }

            char * buf = new char[1024];
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = in_vf->vread(in_vfd.get(),buf,real_count % 1024);
                } else {
                    rl = in_vf->vread(in_vfd.get(),buf,1024);
                }
                ignoreFile::write(out_fd,buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                in_vf->vlseek(in_vfd.get(), off, SEEK_SET);
            }
        }
    }

    return ret;
}

//ssize_t sendfile64(int out_fd, int in_fd, off64_t* offset, size_t count)
HOOK_DEF(ssize_t, sendfile64, int out_fd, int in_fd, off64_t* offset, size_t count)
{
    ssize_t ret;

    off64_t off = 0;
    if(offset != 0)
        off = *offset;

    struct stat st;
    originalInterface::original_fstat(in_fd,&st);

    unsigned long off_hi = static_cast<unsigned long>(off >> 32);
    unsigned long off_lo = static_cast<unsigned long>(off);

    xdja::zs::sp<virtualFileDescribe> in_vfd(virtualFileDescribeSet::getVFDSet().get(in_fd));
    xdja::zs::sp<virtualFileDescribe> out_vfd(virtualFileDescribeSet::getVFDSet().get(out_fd));
    if(in_vfd.get() == nullptr && out_vfd.get() == nullptr) {
        if((virtualFileDescribeSet::getVFDSet().getFlag(out_fd)) &&
           (virtualFileDescribeSet::getVFDSet().getFlag(in_fd))) {
            log("sendfile64 out_fd[%d] and in_fd[%d] flag is closing", out_fd, in_fd);
            return -1;
        }
        //完全不管
        ret = orig_sendfile64(out_fd, in_fd, offset, count);
    } else {
        if(in_vfd.get() != nullptr && out_vfd.get() != nullptr) //完全管理
        {
            xdja::zs::sp<virtualFile> in_vf(in_vfd->_vf->get());
            xdja::zs::sp<virtualFile> out_vf(out_vfd->_vf->get());

            size_t real_count = 0;
            int encryptFileHeadLength = in_vf.get()->getHeaderOffSet();
            if(off + count > (st.st_size - encryptFileHeadLength)) {
                real_count = (size_t)(st.st_size - encryptFileHeadLength - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                loff_t result;
                in_vf->vllseek(in_vfd.get(), off_hi, off_lo, &result, SEEK_SET);
            } else {
                in_vf->vlseek(in_vfd.get(), 0, SEEK_CUR);
            }

            char * buf = new char[1024]{0};
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = in_vf->vread(in_vfd.get(),buf,real_count % 1024);
                } else {
                    rl = in_vf->vread(in_vfd.get(),buf,1024);
                }
                out_vf->vwrite(out_vfd.get(),buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                loff_t result;
                in_vf->vllseek(in_vfd.get(), off_hi, off_lo, &result, SEEK_SET);
            }
        }
        else if(in_vfd.get() == nullptr && out_vfd.get() != nullptr)
        {
            if (virtualFileDescribeSet::getVFDSet().getFlag(in_fd)) {
                log("sendfile64 in_fd[%d] flag is closing", in_fd);
                return -1;
            }
            xdja::zs::sp<virtualFile> out_vf(out_vfd->_vf->get());

            size_t real_count = 0;
            if(off + count > st.st_size) {
                real_count = (size_t)(st.st_size - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                loff_t result;
                ignoreFile::llseek(in_fd, off_hi, off_lo, &result, SEEK_SET);
            } else {
                ignoreFile::lseek(in_fd, 0, SEEK_CUR);
            }

            char * buf = new char[1024]{0};
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = ignoreFile::read(in_fd,buf,real_count % 1024);
                } else {
                    rl = ignoreFile::read(in_fd,buf,1024);
                }
                out_vf->vwrite(out_vfd.get(),buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                loff_t result;
                ignoreFile::llseek(in_fd, off_hi, off_lo, &result, SEEK_SET);
            }
        }
        else if(in_vfd.get() != nullptr && out_vfd.get() == nullptr)
        {
            if (virtualFileDescribeSet::getVFDSet().getFlag(out_fd)) {
                log("sendfile64 out_fd[%d] flag is closing", out_fd);
                return -1;
            }

            xdja::zs::sp<virtualFile> in_vf(in_vfd->_vf->get());

            size_t real_count = 0;
            int encryptFileHeadLength = in_vf.get()->getHeaderOffSet();
            if(off + count > (st.st_size - encryptFileHeadLength)) {
                real_count = (size_t)(st.st_size - encryptFileHeadLength - off);
            } else {
                real_count = count;
            }

            if(offset != 0)
            {
                loff_t result;
                in_vf->vllseek(in_vfd.get(), off_hi, off_lo, &result, SEEK_SET);
            } else {
                in_vf->vlseek(in_vfd.get(), 0, SEEK_CUR);
            }

            char * buf = new char[1024];
            ret = 0;
            int rl = 0;
            int size = 0;
            while(size < real_count) {
                size += 1024;
                if(size > real_count) {
                    rl = in_vf->vread(in_vfd.get(),buf,real_count % 1024);
                } else {
                    rl = in_vf->vread(in_vfd.get(),buf,1024);
                }
                ignoreFile::write(out_fd,buf,rl);
                ret += rl;
            }

            delete []buf;

            if(offset != 0)
            {
                loff_t result;
                in_vf->vllseek(in_vfd.get(), off_hi, off_lo, &result, SEEK_SET);
            }
        }
    }

    return ret;
}

//int dup(int oldfd);
HOOK_DEF(int, dup, int oldfd)
{
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(__NR_dup, oldfd));
    }
    int ret = static_cast<int>(syscall(__NR_dup, oldfd));

    zString path, path2;
    getPathFromFd(oldfd, path);
    getPathFromFd(ret, path2);

    if (getApiLevel() >= 29) {
        xdja::zs::sp<virtualFileDescribe> oldVfd(
                virtualFileDescribeSet::getVFDSet().get(ret));
        if (oldVfd.get() != nullptr) {
            virtualFileDescribeSet::getVFDSet().reset(ret);
            xdja::zs::sp<virtualFile> vf(oldVfd->_vf->get());
            if (vf.get() != nullptr) {
                virtualFileManager::getVFM().releaseVF(vf->getPath(), oldVfd.get());
            }
            oldVfd.get()->decStrong(0);
        }
    }

    if(ret > 0 && (is_TED_Enable()||changeDecryptState(false,1)) && isEncryptPath(path2.toString())) {
        /*******************only here**********************/
        virtualFileDescribe *pvfd = new virtualFileDescribe(ret);
        pvfd->incStrong(0);
        /***************************************************/
        xdja::zs::sp<virtualFileDescribe> vfd(pvfd);

        int _Errno;
        xdja::zs::sp<virtualFile> vf(virtualFileManager::getVFM().getVF(vfd.get(), path2.toString(), &_Errno));

        virtualFileDescribeSet::getVFDSet().set(ret, pvfd);

        if (vf.get() != nullptr) {
            LOGE("judge : dup vf [PATH %s] [VFS %d] [FD %d]", vf->getPath(), vf->getVFS(), ret);
            vf->vlseek(vfd.get(), 0, SEEK_SET);
        } else {
            virtualFileDescribeSet::getVFDSet().reset(ret);
            /******through this way to release vfd *********/
            virtualFileDescribeSet::getVFDSet().release(pvfd);
            /***********************************************/

            if(_Errno < 0)
            {
                //这种情况需要让openat 返回失败
                /*originalInterface::original_close(ret);
                ret = -1;
                errno = EACCES;

                if(flags & O_CREAT)
                {
                    originalInterface::original_unlinkat(AT_FDCWD, relocated_path, 0);
                }

                LOGE("judge : **** force openat fail !!! ****");*/
            }
        }
    }

    return ret;
}

//int dup3(int oldfd, int newfd, int flags);
HOOK_DEF(int, dup3, int oldfd, int newfd, int flags)
{
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(__NR_dup3, oldfd, newfd, flags));
    }
    return static_cast<int>(syscall(__NR_dup3, oldfd, newfd, flags));
}

HOOK_DEF(int, fcntl, int fd, int cmd, ...) {
    va_list arg;
    va_start (arg, cmd);
    if (is_limbus_forked_child_process()) {
        void *target = va_arg(arg, void *);
        va_end(arg);
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_fcntl, fd, cmd, reinterpret_cast<long>(target)));
    }
    int ret = -1;
    switch (cmd) {
        case F_DUPFD:
        case F_DUPFD_CLOEXEC: {
            int target = va_arg (arg, int);
            ret = static_cast<int>(syscall(__NR_fcntl, fd, cmd, target));

            if (getApiLevel() >= 29 && ret > 0) {
                xdja::zs::sp<virtualFileDescribe> oldVfd(
                        virtualFileDescribeSet::getVFDSet().get(ret));
                if (oldVfd.get() != nullptr) {
                    virtualFileDescribeSet::getVFDSet().reset(ret);
                    xdja::zs::sp<virtualFile> vf(oldVfd->_vf->get());
                    if (vf.get() != nullptr) {
                        virtualFileManager::getVFM().releaseVF(vf->getPath(), oldVfd.get());
                    }
                    oldVfd.get()->decStrong(0);
                }
            }

            zString path;
            getPathFromFd(ret, path);

            if (ret > 0 && (is_TED_Enable() || changeDecryptState(false, 1)) &&
                isEncryptPath(path.toString())) {
                /*******************only here**********************/
                virtualFileDescribe *pvfd = new virtualFileDescribe(ret);
                pvfd->incStrong(0);
                /***************************************************/
                xdja::zs::sp<virtualFileDescribe> vfd(pvfd);

                int _Errno;
                xdja::zs::sp<virtualFile> vf(
                        virtualFileManager::getVFM().getVF(vfd.get(), path.toString(), &_Errno));

                virtualFileDescribeSet::getVFDSet().set(ret, pvfd);

                if (vf.get() != nullptr) {
                    LOGE("judge : fcntl vf [PATH %s] [VFS %d] [FD %d]", vf->getPath(), vf->getVFS(),
                         ret);
                    vf->vlseek(vfd.get(), 0, SEEK_SET);
                } else {
                    virtualFileDescribeSet::getVFDSet().reset(ret);
                    /******through this way to release vfd *********/
                    virtualFileDescribeSet::getVFDSet().release(pvfd);
                    /***********************************************/
                }
            }
            va_end(arg);
        }
            break;
        default:
            void * target = va_arg(arg, void*);
            ret = orig_fcntl(fd, cmd, target);
            va_end(arg);
            break;
    }

    return ret;
}

HOOK_DEF(int, getaddrinfo,const char *__node, const char *__service, const struct addrinfo *__hints,
         struct addrinfo **__result) {
    int ret = -1;
    if (is_limbus_container_process()) {
        ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
        log_limbus_network_io("getaddrinfo", __node, ret, ret == 0 ? 0 : errno);
        return ret;
    }
    if (__node != nullptr) {
        if (getNetWorkState()) {
            if(isWhiteList()) {
                if(isIPAddress(__node) || isContainsStr(__node, ":")) {
                    if(isIPAddress(__node)) {
                        if(isIpV4Enable(__node)) {
                            ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
                            //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                            return ret;
                        }
                    } else if(isContainsStr(__node,":")) {
                        if(isIpV6Enable(__node)) {
                            ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
                            //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                            return ret;
                        }
                    }
                    errno = EAI_FAIL;
                    //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                    return ret;
                }

                if (!isDomainEnable(__node)) {
                    errno = EAI_FAIL;
                    return ret;
                }
                ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
                if (ret == 0) {
                    struct addrinfo *add_result = (*__result);
                    do {
                        if (add_result->ai_addr->sa_family == AF_INET) {
                            sockaddr_in *pSin = (sockaddr_in *) (add_result->ai_addr);
                            char *ipv4 = inet_ntoa(pSin->sin_addr);
                            //log("wkw getaddrinfo ipv4 %s domain %s", ipv4, __node);
                            addWhiteIpStrategy(ipv4);
                        } else if (add_result->ai_addr->sa_family == AF_INET6) {
                            sockaddr_in6 sin6;
                            memcpy(&sin6, add_result->ai_addr, sizeof(sin6));
                            char ipv6[INET6_ADDRSTRLEN];
                            inet_ntop(AF_INET6, &sin6.sin6_addr, ipv6, sizeof(ipv6));
                            //log("wkw getaddrinfo ipv6 %s domain %s", ipv6, __node);
                            addWhiteIpStrategy(ipv6);
                        }
                        add_result = add_result->ai_next;
                    } while (add_result != nullptr);
                }
                return ret;
            } else {
                if(isIPAddress(__node) || isContainsStr(__node,":")) {
                    if(isIPAddress(__node)) {
                        if(!isIpV4Enable(__node)) {
                            errno = EAI_FAIL;
                            //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                            return ret;
                        }
                    } else if(isContainsStr(__node,":")) {
                        if(!isIpV6Enable(__node)) {
                            errno = EAI_FAIL;
                            //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                            return ret;
                        }
                    }
                    ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
                    //log("wkw getaddrinfo: node %s ret %d",__node,ret);
                    return ret;
                }

                ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
                if(!isDomainEnable(__node)) {
                    struct addrinfo *add_result = (*__result);
                    do {
                        if (add_result->ai_addr->sa_family == AF_INET) {
                            sockaddr_in *pSin = (sockaddr_in *) (add_result->ai_addr);
                            char *ipv4 = inet_ntoa(pSin->sin_addr);
                            //log("wkw getaddrinfo ipv4 %s domain %s", ipv4, __node);
                            addWhiteIpStrategy(ipv4);
                        } else if (add_result->ai_addr->sa_family == AF_INET6) {
                            sockaddr_in6 sin6;
                            memcpy(&sin6, add_result->ai_addr, sizeof(sin6));
                            char ipv6[INET6_ADDRSTRLEN];
                            inet_ntop(AF_INET6, &sin6.sin6_addr, ipv6, sizeof(ipv6));
                            //log("wkw getaddrinfo ipv6 %s domain %s", ipv6, __node);
                            addWhiteIpStrategy(ipv6);
                        }
                        add_result = add_result->ai_next;
                    } while (add_result != nullptr);
                    errno = EAI_FAIL;
                    return -1;
                }
                return ret;
            }
        }
    }
    ret = originalInterface::original_getaddrinfo(__node, __service, __hints, __result);
    return ret;
}

HOOK_DEF(ssize_t, sendto, int fd, const void *buf, size_t n, int flags, struct sockaddr *dst_addr,
         socklen_t dst_addr_length) {
    if (is_limbus_forked_child_process()) {
        return static_cast<ssize_t>(limbus_raw_syscall_errno6(
                __NR_sendto, fd, reinterpret_cast<long>(buf), static_cast<long>(n),
                flags, reinterpret_cast<long>(dst_addr), static_cast<long>(dst_addr_length)));
    }
    ssize_t ret = -1;
    if (is_limbus_container_process() && getNetWorkState()) {
        ret = syscall(__NR_sendto, fd, buf, n, flags, dst_addr, dst_addr_length);
        log_limbus_network_bypass("sendto", "socket");
        return ret;
    }
    if (getNetWorkState()) {
        if (nullptr != dst_addr) {
            if (dst_addr->sa_family == AF_INET) {
                sockaddr_in *pSin = (sockaddr_in *) dst_addr;
                char *ipv4 = inet_ntoa(pSin->sin_addr);
                //log("wkw sendto [ipv4 %s]", ipv4);
                if (!isIpV4Enable(ipv4)) {
                    //log("return [ret %d] ",ret);
                    errno = EACCES;
                    return ret;
                }
            } else if (dst_addr->sa_family == AF_INET6) {
                sockaddr_in6 sin6;
                memcpy(&sin6, dst_addr, sizeof(sin6));
                char ipv6[INET6_ADDRSTRLEN];
                inet_ntop(AF_INET6, &sin6.sin6_addr, ipv6, sizeof(ipv6));
                //log("wkw sendto ipv6:%s", ipv6);
                if (!isIpV6Enable(ipv6)) {
                    errno = EACCES;
                    return ret;
                }
            }
        }
    }
    ret = syscall(__NR_sendto, fd, buf, n, flags, dst_addr, dst_addr_length);
    return ret;
}

HOOK_DEF(int, connect, int sd, struct sockaddr *addr, socklen_t socklen) {
    if (is_limbus_forked_child_process()) {
        return static_cast<int>(limbus_raw_syscall_errno6(
                __NR_connect, sd, reinterpret_cast<long>(addr), static_cast<long>(socklen)));
    }
    int ret = -1;
    if (is_limbus_container_process()) {
        char target[INET6_ADDRSTRLEN + 24] = {};
        format_limbus_socket_target(addr, target, sizeof(target));
        ret = static_cast<int>(syscall(__NR_connect, sd, addr, socklen));
        int error = ret < 0 ? errno : 0;
        log_limbus_network_io("connect", target, ret, error);
        return ret;
    }
    if (getNetWorkState()) {
        if (addr->sa_family == AF_INET) {
            sockaddr_in *pSin = (sockaddr_in *) addr;
            char *ipv4 = inet_ntoa(pSin->sin_addr);
            //int port = pSin->sin_port;
            //log("wkw connect [ipv4 %s]", ipv4);
            if (!isIpV4Enable(ipv4)) {
                //log("return [ret %d] ENETUNREACH",ret);
                errno = ENETUNREACH;//无法传送数据包至指定的主机.
                return ret;
            }
        } else if (addr->sa_family == AF_INET6) {
            sockaddr_in6 sin6;
            memcpy(&sin6, addr, sizeof(sin6));
            char ipv6[INET6_ADDRSTRLEN];
            inet_ntop(AF_INET6, &sin6.sin6_addr, ipv6, sizeof(ipv6));
            //log("wkw connect ipv6:%s", ipv6);
            if (!isIpV6Enable(ipv6)) {
                errno = ENETUNREACH;//无法传送数据包至指定的主机.
                return ret;
            }
        }
    }
    ret = static_cast<int>(syscall(__NR_connect, sd, addr, socklen));
    return ret;
}

HOOK_DEF(void, xlogger_Write, void* _info, const char* _log)
{
    slog_wx("%s", _log);

    orig_xlogger_Write(_info, _log);
}


__END_DECLS
// end IO DEF

bool on_found_syscall_aarch64(const char *path, int num, void *func) {
    static int pass = 0;
    switch (num) {
        case __NR_fchmodat:
            MSHookFunction(func, (void *) new_fchmodat, (void **) &orig_fchmodat);
            pass++;
            break;
        case __NR_faccessat:
            MSHookFunction(func, (void *) new_faccessat, (void **) &orig_faccessat);
            pass++;
            break;
        case __NR_statfs:
            MSHookFunction(func, (void *) new___statfs, (void **) &orig___statfs);
            pass++;
            break;
        case __NR_getcwd:
            MSHookFunction(func, (void *) new_getcwd, (void **) &orig_getcwd);
            pass++;
            break;
        case __NR_openat:
            MSHookFunction(func, (void *) new_openat, (void **) &orig_openat);
            pass++;
            break;
    }
    if (pass == 5) {
        return BREAK_FIND_SYSCALL;
    }
    return CONTINUE_FIND_SYSCALL;
}

bool on_found_linker_syscall_arch64(const char *path, int num, void *func) {
    switch (num) {
        case __NR_openat:
            MSHookFunction(func, (void *) new_openat, (void **) &orig_openat);
            return BREAK_FIND_SYSCALL;
    }
    return CONTINUE_FIND_SYSCALL;
}

static void patch_limbus_syscall_return_zero(void *func) {
    if (func == nullptr) {
        return;
    }
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    uintptr_t page_start = reinterpret_cast<uintptr_t>(func) & ~static_cast<uintptr_t>(page_size - 1);
    if (mprotect(reinterpret_cast<void *>(page_start),
                 static_cast<size_t>(page_size),
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        ALOGE("Limbus syscall patch >>> mprotect failed func=%p errno=%d", func, errno);
        return;
    }
    *reinterpret_cast<uint32_t *>(func) = 0xD2800000; // mov x0, #0
    __builtin___clear_cache(reinterpret_cast<char *>(func),
                            reinterpret_cast<char *>(func) + sizeof(uint32_t));
    mprotect(reinterpret_cast<void *>(page_start),
             static_cast<size_t>(page_size),
             PROT_READ | PROT_EXEC);
}

static long limbus_direct_openat(int dirfd, const char *pathname, int flags, mode_t mode) {
    char temp[PATH_MAX];
    const char *relocated_path = relocate_path(pathname, temp, sizeof(temp));
    if (relocated_path == nullptr) {
        errno = EACCES;
        return -1;
    }
    int fake_fd = redirect_proc_file_guarded(relocated_path, flags, mode, __builtin_return_address(0));
    if (fake_fd != 0) {
        ALOGE("Limbus direct openat >>> redirected path=%s fd=%d", pathname, fake_fd);
        limbus_record_localize_open("direct_openat_fake", pathname, relocated_path, fake_fd, flags, __builtin_return_address(0));
        return fake_fd;
    }
    long ret = syscall(__NR_openat, dirfd, relocated_path, flags, mode);
    limbus_record_localize_open("direct_openat", pathname, relocated_path, static_cast<int>(ret), flags, __builtin_return_address(0));
    return ret;
}

static long limbus_direct_read(int fd, void *buf, size_t count) {
    long ret = syscall(__NR_read, fd, buf, count);
    limbus_record_localize_read("direct_read",
                                fd,
                                count,
                                static_cast<ssize_t>(ret),
                                0,
                                false);
    return ret;
}

#ifdef __NR_pread64
static long limbus_direct_pread64(int fd, void *buf, size_t count, off64_t offset) {
    long ret = syscall(__NR_pread64, fd, buf, count, offset);
    limbus_record_localize_read("direct_pread64",
                                fd,
                                count,
                                static_cast<ssize_t>(ret),
                                offset,
                                true);
    return ret;
}
#endif

static void *allocate_limbus_branch_trampoline(void *source, size_t size) {
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    uintptr_t source_page = reinterpret_cast<uintptr_t>(source)
            & ~static_cast<uintptr_t>(page_size - 1);
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    const uintptr_t step = 0x100000;
    for (uintptr_t distance = step; distance <= 0x07000000; distance += step) {
        uintptr_t candidates[] = {
                source_page + distance,
                source_page > distance ? source_page - distance : 0,
        };
        for (uintptr_t candidate : candidates) {
            if (candidate == 0) {
                continue;
            }
            void *result = mmap(reinterpret_cast<void *>(candidate),
                                size,
                                PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                                -1,
                                0);
            if (result != MAP_FAILED) {
                return result;
            }
        }
    }
    return MAP_FAILED;
}

static bool patch_limbus_direct_syscall(void *svc, void *handler, const char *label) {
    if (svc == nullptr) {
        return false;
    }
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    void *trampoline = allocate_limbus_branch_trampoline(svc, static_cast<size_t>(page_size));
    if (trampoline == MAP_FAILED) {
        ALOGE("Limbus direct %s >>> unable to allocate near trampoline errno=%d",
              label != nullptr ? label : "(null)",
              errno);
        return false;
    }

    auto *code = reinterpret_cast<uint32_t *>(trampoline);
    code[0] = 0x58000050; // ldr x16, #8
    code[1] = 0xD61F0200; // br x16
    *reinterpret_cast<uint64_t *>(code + 2) = reinterpret_cast<uint64_t>(handler);
    __builtin___clear_cache(reinterpret_cast<char *>(trampoline),
                            reinterpret_cast<char *>(trampoline) + 16);
    if (mprotect(trampoline, static_cast<size_t>(page_size), PROT_READ | PROT_EXEC) != 0) {
        ALOGE("Limbus direct %s >>> trampoline mprotect failed errno=%d",
              label != nullptr ? label : "(null)",
              errno);
        munmap(trampoline, static_cast<size_t>(page_size));
        return false;
    }

    intptr_t delta = reinterpret_cast<uintptr_t>(trampoline) - reinterpret_cast<uintptr_t>(svc);
    if ((delta & 3) != 0 || delta < -0x08000000LL || delta >= 0x08000000LL) {
        ALOGE("Limbus direct %s >>> trampoline out of branch range delta=%ld",
              label != nullptr ? label : "(null)",
              static_cast<long>(delta));
        munmap(trampoline, static_cast<size_t>(page_size));
        return false;
    }
    uint32_t branch = 0x94000000
            | (static_cast<uint32_t>(delta >> 2) & 0x03ffffff); // bl trampoline
    uintptr_t source_page = reinterpret_cast<uintptr_t>(svc)
            & ~static_cast<uintptr_t>(page_size - 1);
    if (mprotect(reinterpret_cast<void *>(source_page),
                 static_cast<size_t>(page_size),
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        ALOGE("Limbus direct %s >>> source mprotect failed errno=%d",
              label != nullptr ? label : "(null)",
              errno);
        munmap(trampoline, static_cast<size_t>(page_size));
        return false;
    }
    *reinterpret_cast<uint32_t *>(svc) = branch;
    __builtin___clear_cache(reinterpret_cast<char *>(svc),
                            reinterpret_cast<char *>(svc) + sizeof(uint32_t));
    mprotect(reinterpret_cast<void *>(source_page),
             static_cast<size_t>(page_size),
             PROT_READ | PROT_EXEC);
    ALOGE("Limbus direct %s >>> patched svc=%p trampoline=%p handler=%p",
          label != nullptr ? label : "(null)",
          svc,
          trampoline,
          handler);
    return true;
}

static bool patch_limbus_direct_openat(void *svc) {
    return patch_limbus_direct_syscall(
            svc,
            reinterpret_cast<void *>(&limbus_direct_openat),
            "openat");
}

static bool patch_limbus_direct_read(void *svc) {
    return patch_limbus_direct_syscall(
            svc,
            reinterpret_cast<void *>(&limbus_direct_read),
            "read");
}

#ifdef __NR_pread64
static bool patch_limbus_direct_pread64(void *svc) {
    return patch_limbus_direct_syscall(
            svc,
            reinterpret_cast<void *>(&limbus_direct_pread64),
            "pread64");
}
#endif

static bool patch_limbus_relative_branch(uintptr_t base,
                                         uintptr_t from_offset,
                                         uintptr_t to_offset,
                                         const char *reason,
                                         uint32_t expected_original) {
    void *from = reinterpret_cast<void *>(base + from_offset);
    intptr_t delta = static_cast<intptr_t>(to_offset) - static_cast<intptr_t>(from_offset);
    if ((delta & 3) != 0 || delta < -0x08000000LL || delta >= 0x08000000LL) {
        ALOGE("Limbus branch patch >>> invalid range reason=%s from=0x%lx to=0x%lx",
              reason,
              static_cast<unsigned long>(from_offset),
              static_cast<unsigned long>(to_offset));
        return false;
    }
    uint32_t branch = 0x14000000
            | (static_cast<uint32_t>(delta >> 2) & 0x03ffffff);
    uint32_t current = *reinterpret_cast<volatile uint32_t *>(from);
    if (current == branch) {
        return true;
    }
    if (current != expected_original) {
        ALOGE("Limbus branch patch >>> refuse unexpected instruction reason=%s offset=0x%lx expected=0x%08x actual=0x%08x",
              reason,
              static_cast<unsigned long>(from_offset),
              expected_original,
              current);
        return false;
    }
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    uintptr_t page_start = reinterpret_cast<uintptr_t>(from)
            & ~static_cast<uintptr_t>(page_size - 1);
    if (mprotect(reinterpret_cast<void *>(page_start),
                 static_cast<size_t>(page_size),
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        ALOGE("Limbus branch patch >>> mprotect failed reason=%s errno=%d", reason, errno);
        return false;
    }
    *reinterpret_cast<uint32_t *>(from) = branch;
    __builtin___clear_cache(reinterpret_cast<char *>(from),
                            reinterpret_cast<char *>(from) + sizeof(uint32_t));
    mprotect(reinterpret_cast<void *>(page_start),
             static_cast<size_t>(page_size),
             PROT_READ | PROT_EXEC);
    ALOGE("Limbus branch patch >>> patched reason=%s from=%p to=%p old=0x%08x new=0x%08x",
          reason,
          from,
          reinterpret_cast<void *>(base + to_offset),
          current,
          branch);
    return true;
}

static bool patch_limbus_nop(uintptr_t base,
                             uintptr_t offset,
                             const char *reason,
                             uint32_t expected_original) {
    void *target = reinterpret_cast<void *>(base + offset);
    constexpr uint32_t kNop = 0xd503201f;
    uint32_t current = *reinterpret_cast<volatile uint32_t *>(target);
    if (current == kNop) {
        return true;
    }
    if (current != expected_original) {
        ALOGE("Limbus nop patch >>> refuse unexpected instruction reason=%s offset=0x%lx expected=0x%08x actual=0x%08x",
              reason,
              static_cast<unsigned long>(offset),
              expected_original,
              current);
        return false;
    }
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    uintptr_t page_start = reinterpret_cast<uintptr_t>(target)
            & ~static_cast<uintptr_t>(page_size - 1);
    if (mprotect(reinterpret_cast<void *>(page_start),
                 static_cast<size_t>(page_size),
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        ALOGE("Limbus nop patch >>> mprotect failed reason=%s offset=0x%lx errno=%d",
              reason,
              static_cast<unsigned long>(offset),
              errno);
        return false;
    }
    *reinterpret_cast<uint32_t *>(target) = kNop;
    __builtin___clear_cache(reinterpret_cast<char *>(target),
                            reinterpret_cast<char *>(target) + sizeof(uint32_t));
    mprotect(reinterpret_cast<void *>(page_start),
             static_cast<size_t>(page_size),
             PROT_READ | PROT_EXEC);
    ALOGE("Limbus nop patch >>> patched reason=%s target=%p old=0x%08x",
          reason,
          target,
          current);
    return true;
}

static void patch_limbus_appsealing_70034(uintptr_t base) {
    static pthread_mutex_t patch_lock = PTHREAD_MUTEX_INITIALIZER;
    static uintptr_t expected_base = 0;
    static uint32_t expected_original[5] = {};
    pthread_mutex_lock(&patch_lock);
    if (expected_base != base) {
        expected_base = base;
        expected_original[0] = *reinterpret_cast<volatile uint32_t *>(base + 0x4e6b0);
        expected_original[1] = *reinterpret_cast<volatile uint32_t *>(base + 0x99820);
        expected_original[2] = *reinterpret_cast<volatile uint32_t *>(base + 0x54488);
        expected_original[3] = *reinterpret_cast<volatile uint32_t *>(base + 0x545e4);
        expected_original[4] = *reinterpret_cast<volatile uint32_t *>(base + 0x4e564);
        __sync_synchronize();
        g_limbus_appsealing_base = base;
        maintain_limbus_sigill_guard();
        ALOGE("Limbus AppSealing patch >>> captured verified offsets base=%p instructions=%08x/%08x/%08x/%08x/%08x",
              reinterpret_cast<void *>(base),
              expected_original[0],
              expected_original[1],
              expected_original[2],
              expected_original[3],
              expected_original[4]);
    }
    // Skip the two AppSealing actions that report code 70034 after host /data path checks.
    bool first = patch_limbus_relative_branch(base, 0x4e6b0, 0x4e998,
                                              "70034-data-path", expected_original[0]);
    bool second = patch_limbus_relative_branch(base, 0x99820, 0x99878,
                                               "70034-path-scan", expected_original[1]);
    // Keep the map audit running, but suppress the two confirmed 50040 report calls.
    bool third = patch_limbus_nop(base, 0x54488, "50040-map-report", expected_original[2]);
    bool fourth = patch_limbus_nop(base, 0x545e4, "50040-map-summary", expected_original[3]);
    // Runtime backtrace returns to +0x4e568 after the 50048 report call. Reuse the
    // verified cleanup target for this function instead of continuing with stale state.
    bool fifth = patch_limbus_relative_branch(base, 0x4e564, 0x4e998,
                                              "50048-report-cleanup", expected_original[4]);
    if (!first || !second || !third || !fourth || !fifth) {
        ALOGE("Limbus AppSealing patch >>> incomplete base=%p results=%d/%d/%d/%d/%d",
              reinterpret_cast<void *>(base),
              first,
              second,
              third,
              fourth,
              fifth);
    }
    pthread_mutex_unlock(&patch_lock);
}

int maintainLimbusAppSealingPatches() {
    uintptr_t base = g_limbus_appsealing_base;
    if (base == 0) {
        return 0;
    }
    maintain_limbus_sigill_guard();
    maintain_limbus_sigsegv_guard();
    maintain_limbus_fatal_signal_recorders();
    limbus_prepare_child_path_relocation();
    maintain_limbus_hook_integrity();
    constexpr uint32_t k50048CleanupBranch = 0x1400010d;
    auto *target = reinterpret_cast<volatile uint32_t *>(base + 0x4e564);
    uint32_t before = *target;
    if (before == k50048CleanupBranch) {
        return 1;
    }
    // AppSealing rewrites this confirmed 50048 site with a transient instruction
    // shortly before execution. The exact PC and cleanup target are version-verified;
    // do not broaden this exception to the other guarded offsets.
    patch_limbus_relative_branch(base,
                                 0x4e564,
                                 0x4e998,
                                 "50048-maintain-transient-cleanup",
                                 before);
    uint32_t after = *target;
    if (after == k50048CleanupBranch) {
        ALOGE("Limbus AppSealing patch maintainer >>> restored confirmed offsets old=0x%08x",
              before);
        return 2;
    }
    return -1;
}

bool on_found_limbus_syscall_arch64(const char *path, int num, void *func) {
    bool key_library = path != nullptr
            && (strstr(path, "libil2cpp.so") != nullptr
            || strstr(path, "libunity.so") != nullptr
            || strstr(path, "libmain.so") != nullptr);
    uintptr_t offset = 0;
    if (key_library) {
        Dl_info info;
        memset(&info, 0, sizeof(info));
        if (dladdr(func, &info) != 0 && info.dli_fbase != nullptr) {
            offset = reinterpret_cast<uintptr_t>(func)
                    - reinterpret_cast<uintptr_t>(info.dli_fbase);
        }
    }
    pthread_mutex_lock(&g_limbus_syscall_hook_lock);
    if (g_limbus_seen_syscall_nums.insert(num).second) {
        ALOGE("Limbus syscall scan >>> num=%d path=%s func=%p", num, path, func);
    }
    if (key_library) {
        char site_key[256];
        snprintf(site_key, sizeof(site_key), "%s:%d:%lx",
                 path != nullptr ? path : "(null)",
                 num,
                 static_cast<unsigned long>(offset));
        if (g_limbus_seen_syscall_sites.insert(site_key).second) {
            ALOGE("Limbus syscall scan detail >>> num=%d path=%s func=%p offset=0x%lx",
                  num,
                  path,
                  func,
                  static_cast<unsigned long>(offset));
        }
    }
    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
    switch (num) {
        case __NR_openat:
            if (path != nullptr && strstr(path, "libcovault-appsec.so") != nullptr) {
                Dl_info info;
                memset(&info, 0, sizeof(info));
                if (dladdr(func, &info) == 0 || info.dli_fbase == nullptr
                        || reinterpret_cast<uintptr_t>(func)
                        - reinterpret_cast<uintptr_t>(info.dli_fbase) != 0x18bf8) {
                    break;
                }
                patch_limbus_appsealing_70034(
                        reinterpret_cast<uintptr_t>(info.dli_fbase));
                pthread_mutex_lock(&g_limbus_syscall_hook_lock);
                if (!g_limbus_hooked_syscalls.insert(func).second) {
                    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                    break;
                }
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                patch_limbus_direct_openat(func);
            }
            break;
#ifdef __NR_read
        case __NR_read:
            if (path != nullptr
                    && (strstr(path, "libil2cpp.so") != nullptr
                    || strstr(path, "libunity.so") != nullptr
                    || strstr(path, "libmain.so") != nullptr)) {
                pthread_mutex_lock(&g_limbus_syscall_hook_lock);
                if (!g_limbus_hooked_syscalls.insert(func).second) {
                    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                    break;
                }
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                ALOGE("Limbus syscall patch >>> direct read path=%s func=%p", path, func);
                patch_limbus_direct_read(func);
            }
            break;
#endif
#ifdef __NR_pread64
        case __NR_pread64:
            if (path != nullptr
                    && (strstr(path, "libil2cpp.so") != nullptr
                    || strstr(path, "libunity.so") != nullptr
                    || strstr(path, "libmain.so") != nullptr)) {
                pthread_mutex_lock(&g_limbus_syscall_hook_lock);
                if (!g_limbus_hooked_syscalls.insert(func).second) {
                    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                    break;
                }
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                ALOGE("Limbus syscall patch >>> direct pread64 path=%s func=%p", path, func);
                patch_limbus_direct_pread64(func);
            }
            break;
#endif
        case __NR_kill:
            pthread_mutex_lock(&g_limbus_syscall_hook_lock);
            if (!g_limbus_hooked_syscalls.insert(func).second) {
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                break;
            }
            pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
            ALOGE("Limbus syscall patch >>> kill path=%s func=%p", path, func);
            patch_limbus_syscall_return_zero(func);
            break;
#ifdef __NR_tkill
        case __NR_tkill:
            pthread_mutex_lock(&g_limbus_syscall_hook_lock);
            if (!g_limbus_hooked_syscalls.insert(func).second) {
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                break;
            }
            pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
            ALOGE("Limbus syscall patch >>> tkill path=%s func=%p", path, func);
            patch_limbus_syscall_return_zero(func);
            break;
#endif
#ifdef __NR_tgkill
        case __NR_tgkill:
            pthread_mutex_lock(&g_limbus_syscall_hook_lock);
            if (!g_limbus_hooked_syscalls.insert(func).second) {
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                break;
            }
            pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
            ALOGE("Limbus syscall patch >>> tgkill path=%s func=%p", path, func);
            patch_limbus_syscall_return_zero(func);
            break;
#endif
#ifdef __NR_exit
        case __NR_exit:
            pthread_mutex_lock(&g_limbus_syscall_hook_lock);
            if (!g_limbus_hooked_syscalls.insert(func).second) {
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                break;
            }
            pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
            /*
             * 仅修改已由指令扫描确认的 Limbus/AppSealing 直接 exit 站点，避免主线程
             * 被单独结束后留下僵尸进程；返回 0 保持保护库调用方的成功返回约定。
             */
            ALOGE("Limbus syscall patch >>> exit path=%s func=%p", path, func);
            patch_limbus_syscall_return_zero(func);
            break;
#endif
#ifdef __NR_exit_group
        case __NR_exit_group:
            pthread_mutex_lock(&g_limbus_syscall_hook_lock);
            if (!g_limbus_hooked_syscalls.insert(func).second) {
                pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
                break;
            }
            pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
            ALOGE("Limbus syscall patch >>> exit_group path=%s func=%p", path, func);
            patch_limbus_syscall_return_zero(func);
            break;
#endif
    }
    return CONTINUE_FIND_SYSCALL;
}

static bool is_limbus_native_path(const char *name) {
    if (name == nullptr) {
        return false;
    }
    return strstr(name, "com.ProjectMoon.LimbusCompany") != nullptr
            || strstr(name, "libcovault-appsec.so") != nullptr
            || strstr(name, "libil2cpp.so") != nullptr
            || strstr(name, "libunity.so") != nullptr
            || strstr(name, "libmain.so") != nullptr
            || strstr(name, "libAppSealing") != nullptr
            || strstr(name, "appsealing") != nullptr
            || strstr(name, "AppSealing") != nullptr;
}

static bool is_limbus_lib_already_scanned(const char *lib_name) {
    if (lib_name == nullptr || lib_name[0] == '\0') {
        return false;
    }
    const char *base = strrchr(lib_name, '/');
    base = base != nullptr ? base + 1 : lib_name;
    pthread_mutex_lock(&g_limbus_syscall_hook_lock);
    bool scanned = g_limbus_scanned_libs.find(base) != g_limbus_scanned_libs.end();
    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
    return scanned;
}

static bool mark_limbus_lib_scanned(const char *lib_name) {
    if (lib_name == nullptr || lib_name[0] == '\0') {
        return false;
    }
    const char *base = strrchr(lib_name, '/');
    base = base != nullptr ? base + 1 : lib_name;
    if (strcmp(base, "libcovault-appsec.so") == 0 && g_limbus_appsealing_base == 0) {
        return false;
    }
    pthread_mutex_lock(&g_limbus_syscall_hook_lock);
    bool inserted = g_limbus_scanned_libs.insert(base).second;
    pthread_mutex_unlock(&g_limbus_syscall_hook_lock);
    return inserted;
}

static bool hook_limbus_native_syscalls(const char *name, bool allow_loaded_fallback) {
    if (!is_limbus_container_process() || is_limbus_forked_child_process() || !is_limbus_native_path(name)) {
        return false;
    }
    int matched_maps = findSyscallsCount(name, on_found_limbus_syscall_arch64);
    if (matched_maps == 0 && allow_loaded_fallback) {
        /*
         * Android 16 上，原先读取到的文件列表会漏掉已经装入的游戏文件。
         * 后台扫描不处于文件装载回调中，可以改从装载器记录读取实际代码段。
         */
        matched_maps = findLoadedSyscallsCount(name, on_found_limbus_syscall_arch64);
        if (matched_maps > 0) {
            ALOGE("Limbus syscall hook >>> loaded-module fallback name=%s matchedSegments=%d",
                  name,
                  matched_maps);
        }
    }
    bool newly_scanned = false;
    if (matched_maps > 0) {
        newly_scanned |= mark_limbus_lib_scanned(name);
        probe_limbus_translation_runtime(name);
    }
    if (newly_scanned || (matched_maps == 0 && g_limbus_syscall_scan_log_count.fetch_add(1, std::memory_order_relaxed) < 8)) {
        ALOGE("Limbus syscall hook >>> scan native map name=%s matchedMaps=%d", name, matched_maps);
    }

    const char *real_lib_dir = getenv("V_LIMBUS_REAL_LIB_DIR");
    if (real_lib_dir != nullptr && name != nullptr && matched_maps == 0) {
        const char *lib_name = strrchr(name, '/');
        lib_name = lib_name == nullptr ? name : lib_name + 1;
        if (strstr(lib_name, ".so") != nullptr) {
            char real_path[PATH_MAX];
            snprintf(real_path, sizeof(real_path), "%s/%s", real_lib_dir, lib_name);
            if (strcmp(real_path, name) != 0) {
                int real_matched_maps = findSyscallsCount(real_path, on_found_limbus_syscall_arch64);
                if (real_matched_maps == 0 && allow_loaded_fallback) {
                    real_matched_maps = findLoadedSyscallsCount(
                            real_path, on_found_limbus_syscall_arch64);
                }
                if (real_matched_maps > 0) {
                    newly_scanned |= mark_limbus_lib_scanned(lib_name);
                    probe_limbus_translation_runtime(real_path);
                    ALOGE("Limbus syscall hook >>> scan real native map path=%s matchedMaps=%d",
                          real_path,
                          real_matched_maps);
                }
            }
        }
    }
    return newly_scanned;
}

void scanLimbusNativeSyscalls(const char *nativeLibraryDir) {
    if (!is_limbus_container_process() || is_limbus_forked_child_process()) {
        return;
    }
    const char *libs[] = {
            "libcovault-appsec.so",
            "libil2cpp.so",
            "libunity.so",
            "libmain.so",
    };
    bool any_newly_scanned = false;
    for (const char *lib : libs) {
        if (is_limbus_lib_already_scanned(lib)) {
            continue;
        }
        /*
         * 优先使用完整路径接管真实映射。只按文件名查找时会先经过伪装后的 maps，
         * 同一库可能被拆成很多段，首轮处理耗时过长；完整路径能让 AppSealing 的
         * 固定结束进程位置更早被接管。仅在完整路径未命中时再按文件名补查动态映射。
         */
        if (nativeLibraryDir != nullptr && nativeLibraryDir[0] != '\0') {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", nativeLibraryDir, lib);
            any_newly_scanned |= hook_limbus_native_syscalls(path, true);
        }
        if (!is_limbus_lib_already_scanned(lib)) {
            any_newly_scanned |= hook_limbus_native_syscalls(lib, true);
        }
    }
    if (g_limbus_appsealing_base != 0) {
        maintainLimbusAppSealingPatches();
    } else {
        // 原生保护库可能绕过 libc 直接替换信号处理器，因此每轮加载扫描结束后都校正一次。
        maintain_limbus_sigsegv_guard();
        maintain_limbus_fatal_signal_recorders();
        limbus_prepare_child_path_relocation();
        maintain_limbus_hook_integrity();
    }
    int active = g_limbus_signal_module_active == 0 ? 0 : 1;
    if (any_newly_scanned || g_limbus_signal_module_counts[active] == 0) {
        // This entry point runs outside the linker callback after the game libraries are loaded.
        // Refreshing from onSoLoaded would re-enter dl_iterate_phdr while bionic is mutating its
        // module list and can itself cause a synchronous SIGSEGV on Android 12/13.
        refresh_limbus_signal_modules();
    }
}

bool preloadLimbusAppSealing(const char *nativeLibraryDir) {
    if (!is_limbus_container_process() || is_limbus_forked_child_process()) {
        return false;
    }
    /*
     * libcovault-appsec.so 必须由游戏自身的 PathClassLoader 在游戏 linker namespace 中装入，
     * 避免宿主侧直接 dlopen 产生双份映射。此处仅在主线程同步扫描已装入的唯一映射并刷新守卫。
     */
    char path[PATH_MAX];
    const char *target = "libcovault-appsec.so";
    if (nativeLibraryDir != nullptr && nativeLibraryDir[0] != '\0') {
        size_t len = strlen(nativeLibraryDir);
        if (len > 3 && strcmp(nativeLibraryDir + len - 3, ".so") == 0) {
            target = nativeLibraryDir;
        } else {
            snprintf(path, sizeof(path), "%s/libcovault-appsec.so", nativeLibraryDir);
            target = path;
        }
        hook_limbus_native_syscalls(target, true);
    }
    if (g_limbus_appsealing_base == 0) {
        hook_limbus_native_syscalls("libcovault-appsec.so", true);
    }
    if (g_limbus_appsealing_base != 0) {
        maintainLimbusAppSealingPatches();
    }
    maintain_limbus_sigsegv_guard();
    maintain_limbus_sigill_guard();
    refresh_limbus_signal_modules();
    ALOGE("Limbus AppSealing preload >>> synced base=%p path=%s",
          reinterpret_cast<void *>(g_limbus_appsealing_base),
          target);
    return g_limbus_appsealing_base != 0;
}

void onSoLoaded(const char *name, void *handle) {
    if (handle != nullptr) {
        // 文件装载回调中只能使用旧的轻量查找，避免在系统更新列表时再次遍历。
        hook_limbus_native_syscalls(name, false);
        on_limbus_translation_library_loaded(name, handle);
    }
}

bool relocate_linker(const char* LINKER_PATH) {
    intptr_t linker_addr, dlopen_off, symbol;
    if ((linker_addr = get_addr(LINKER_PATH)) == 0) {
        ALOGE("Cannot found linker addr.");
        return false;
    }
    if (resolve_symbol(LINKER_PATH, "__dl__Z9do_dlopenPKciPK17android_dlextinfoPKv",
                       &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIVV,
                       (void **) &orig_do_dlopen_CIVV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl__Z9do_dlopenPKciPK17android_dlextinfoPv",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIVV,
                       (void **) &orig_do_dlopen_CIVV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl__ZL10dlopen_extPKciPK17android_dlextinfoPv",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIVV,
                       (void **) &orig_do_dlopen_CIVV);
        return true;
    } else if (
            resolve_symbol(LINKER_PATH, "__dl__Z20__android_dlopen_extPKciPK17android_dlextinfoPKv",
                           &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIVV,
                       (void **) &orig_do_dlopen_CIVV);
        return true;
    } else if (
            resolve_symbol(LINKER_PATH, "__dl___loader_android_dlopen_ext",
                           &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIVV,
                       (void **) &orig_do_dlopen_CIVV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl__Z9do_dlopenPKciPK17android_dlextinfo",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIV,
                       (void **) &orig_do_dlopen_CIV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl__Z8__dlopenPKciPKv",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIV,
                       (void **) &orig_do_dlopen_CIV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl___loader_dlopen",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_do_dlopen_CIV,
                       (void **) &orig_do_dlopen_CIV);
        return true;
    } else if (resolve_symbol(LINKER_PATH, "__dl_dlopen",
                              &dlopen_off) == 0) {
        symbol = linker_addr + dlopen_off;
        MSHookFunction((void *) symbol, (void *) new_dlopen_CI,
                       (void **) &orig_dlopen_CI);
        return true;
    }
    return false;
}

static bool is_arm64_short_branch_stub(void *fn) {
#if defined(__aarch64__)
    if (fn == nullptr) {
        return false;
    }
    const auto *insns = reinterpret_cast<const uint32_t *>(fn);
    // 检测前 3 条指令内是否包含无条件分支 b <imm26>（例如 bti c; mov w4, wzr; b renameat2@plt），
    // 此类 8~12 字节短跳板不可被 16 字节 inline hook 改写，否则会越界破坏相邻函数。
    for (int i = 0; i < 3; ++i) {
        if ((insns[i] & 0xFC000000U) == 0x14000000U) {
            return true;
        }
    }
#else
    (void) fn;
#endif
    return false;
}

void startIOHook(int api_level) {
    void *handle = dlopen("libc.so", RTLD_NOW);

    if (handle) {
        init_limbus_container_process_flag();
        init_limbus_liblog_range();
        if (is_limbus_container_process()) {
            // 提前启用 PR_SET_DUMPABLE，避免 isDebuggable=false 导致启动初期在 HyperOS 等
            // 系统上 /proc/self/maps 读空及 crash_dump64 权限拒绝（AppSealing 自身随后也会设置）。
            int dumpable_ret = prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
            ALOGI("Limbus container >>> prctl(PR_SET_DUMPABLE, 1) ret=%d errno=%d",
                  dumpable_ret, dumpable_ret == 0 ? 0 : errno);
        }
        ignore_limbus_sigalrm_if_needed();
        HOOK_SYMBOL(handle, fchownat);
        void *renameat2_addr = dlsym(handle, "renameat2");
        if (renameat2_addr != nullptr) {
            /*
             * Android 11+ (API 30+) bionic 的 rename()/renameat() 均直接跳转 renameat2；
             * 此前仅在 api_level >= 36 上挂钩 renameat2，导致 Android 11~15 的 UnityCache
             * Temp -> Shared 重命名完全绕过重定向、重复下载且空间不涨。这里对全部导出
             * renameat2 的系统统一挂钩 renameat2。
             */
            HOOK_SYMBOL(handle, renameat2);
            void *renameat_addr = dlsym(handle, "renameat");
            bool skip_renameat = api_level >= 35 || is_arm64_short_branch_stub(renameat_addr);
            if (skip_renameat) {
                ALOGE("IO hook >>> hooked libc renameat2 and skipped short renameat stub api=%d", api_level);
            } else {
                HOOK_SYMBOL(handle, renameat);
                ALOGE("IO hook >>> hooked both libc renameat2 and renameat api=%d", api_level);
            }
        } else {
            HOOK_SYMBOL(handle, renameat);
        }
        HOOK_SYMBOL(handle, mkdirat);
        HOOK_SYMBOL(handle, mknodat);
        HOOK_SYMBOL(handle, truncate);
        HOOK_SYMBOL(handle, linkat);
        HOOK_SYMBOL(handle, readlinkat);
        HOOK_SYMBOL(handle, unlinkat);
        HOOK_SYMBOL(handle, symlinkat);
        HOOK_SYMBOL(handle, utimensat);
        HOOK_SYMBOL(handle, chdir);
        HOOK_SYMBOL(handle, execve);
        HOOK_SYMBOL(handle, statfs64);
        HOOK_SYMBOL(handle, kill);
        HOOK_SYMBOL(handle, alarm);
        HOOK_SYMBOL(handle, setitimer);
        HOOK_SYMBOL(handle, raise);
        HOOK_SYMBOL(handle, tkill);
        HOOK_SYMBOL(handle, tgkill);
        HOOK_SYMBOL(handle, pthread_kill);
        HOOK_SYMBOL(handle, exit);
        HOOK_SYMBOL(handle, _exit);
        HOOK_SYMBOL(handle, abort);
        HOOK_SYMBOL(handle, sigaction);
        install_limbus_sigsegv_guard();
        HOOK_SYMBOL(handle, syscall);
        HOOK_SYMBOL(handle, opendir);
        HOOK_SYMBOL(handle, open);
        HOOK_SYMBOL(handle, open64);
        HOOK_SYMBOL(handle, __open_2);
        HOOK_SYMBOL(handle, openat64);
        HOOK_SYMBOL(handle, fopen);
        HOOK_SYMBOL(handle, fopen64);
        HOOK_SYMBOL(handle, fread);
        HOOK_SYMBOL(handle, fread_unlocked);
        HOOK_SYMBOL(handle, fgets);
        if (is_limbus_container_process()) {
            // 保留原生 bionic vfork()，避免多线程 ART/Unity 进程中被强转为 fork() 引发
            // pthread_atfork 与互斥锁继承死锁（UNIXProcess_forkAndExec 卡死在 pipe_read）。
            ALOGE("IO hook >>> skip libc vfork hook for Limbus container to keep native vfork");
        } else {
            HOOK_SYMBOL(handle, vfork);
        }
        HOOK_SYMBOL(handle, faccessat);
        HOOK_SYMBOL(handle, openat);
        HOOK_SYMBOL(handle, fchmodat);
        HOOK_SYMBOL(handle, fstatat64);
        HOOK_SYMBOL(handle, statfs);
        HOOK_SYMBOL(handle, __statfs);
        HOOK_SYMBOL(handle, __statfs64);
        HOOK_SYMBOL(handle, getcwd);
        HOOK_SYMBOL(handle, stat);
        HOOK_SYMBOL(handle, lstat);
        HOOK_SYMBOL(handle, fstatat);
        HOOK_SYMBOL(handle, close);
        // Android 12's arm64 bionic read stub is not safe for this legacy inline
        // hook implementation.  A virtual package may replace its process title
        // (GMS does this with "com.google.android.gms"), so process-name based
        // exemptions are insufficient and leave read+8 containing a broken
        // trampoline instruction.  Keep libc read untouched for every arm64
        // virtual process; path routing is handled at open/openat/syscall.
        ALOGE("IO hook >>> skip arm64 libc read hook to avoid bionic read+8 SIGILL");
        HOOK_SYMBOL(handle, write);
        HOOK_SYMBOL(handle, mmap);
        HOOK_SYMBOL(handle, munmap);
        HOOK_SYMBOL(handle, pread64);
        HOOK_SYMBOL(handle, pwrite64);
        HOOK_SYMBOL(handle, fstat);
        HOOK_SYMBOL(handle, __llseek);
        HOOK_SYMBOL(handle, lseek);
        HOOK_SYMBOL(handle, ftruncate64);
        HOOK_SYMBOL(handle, sendfile);
        HOOK_SYMBOL(handle, sendfile64);
        HOOK_SYMBOL(handle, dup);
        HOOK_SYMBOL(handle, dup3);
        HOOK_SYMBOL(handle, fcntl);
        HOOK_SYMBOL(handle, getaddrinfo);
        HOOK_SYMBOL(handle, sendto);
#if defined(__x86_64__)
#else
        HOOK_SYMBOL(handle, connect);
#endif
        HOOK_SYMBOL(handle, msync);

        // Do not double-hook libc.so syscall sites that HOOK_SYMBOL already hooked.
        findSyscalls("/system/bin/linker64", on_found_linker_syscall_arch64);
        hook_limbus_native_syscalls("libcovault-appsec.so", true);
        hook_limbus_native_syscalls("libil2cpp.so", true);
        hook_limbus_native_syscalls("libunity.so", true);
        hook_limbus_native_syscalls("libmain.so", true);
        dlclose(handle);
    }
    originalInterface::original_lseek = orig_lseek;
    originalInterface::original_llseek = orig___llseek;
    originalInterface::original_fstat = orig_fstat;
    originalInterface::original_pwrite64 = orig_pwrite64;
    originalInterface::original_pread64 = orig_pread64;
    originalInterface::original_ftruncate64 = orig_ftruncate64;
    originalInterface::original_sendfile = orig_sendfile;
    originalInterface::original_getaddrinfo = orig_getaddrinfo;
}


void
IOUniformer::startUniformer(const char *so_path, const char *so_path_64, const char *native_path,
                            int api_level,
                            int preview_api_level) {
    bool ret = ff_Recognizer::getFFR().init(getMagicPath());
    LOGE("FFR path %s init %s", getMagicPath(), ret ? "success" : "fail");
    char api_level_chars[56];
    char pre_api_level_chars[56];
    setenv("V_SO_PATH", so_path, 1);
//    setenv("V_SO_PATH_64", so_path_64, 1);
    sprintf(api_level_chars, "%i", api_level);
    setenv("V_API_LEVEL", api_level_chars, 1);
    sprintf(pre_api_level_chars, "%i", preview_api_level);
    setenv("V_PREVIEW_API_LEVEL", pre_api_level_chars, 1);
    setenv("V_API_LEVEL", api_level_chars, 1);
    setenv("V_NATIVE_PATH", native_path, 1);
    startIOHook(api_level);
    // The legacy IO layer inline-hooks a number of bionic entry points.  Install
    // the translation dlsym lifecycle hook only after that pass has finished;
    // otherwise A64HookFunction tries to relocate an already patched prologue
    // and can crash in __fix_instructions during process startup.
    activate_limbus_translation_lifecycle_hook();
}

#if defined(__aarch64__)
namespace {

constexpr int kLimbusDumpMaxFpFrames = 16;
constexpr int kLimbusDumpMaxStackWords = 64;

struct LimbusThreadDumpCapture {
    uintptr_t pc = 0;
    uintptr_t lr = 0;
    uintptr_t sp = 0;
    uintptr_t fp = 0;
    uintptr_t x0 = 0;
    uintptr_t x1 = 0;
    uintptr_t x2 = 0;
    uintptr_t x3 = 0;
    int fp_frame_count = 0;
    uintptr_t fp_frames[kLimbusDumpMaxFpFrames] = {};
    int stack_word_count = 0;
    uintptr_t stack_words[kLimbusDumpMaxStackWords] = {};
};

struct LimbusDumpMapEntry {
    uintptr_t start = 0;
    uintptr_t end = 0;
    uintptr_t file_offset = 0;
    bool executable = false;
    std::string path;
};

static std::atomic_flag g_limbus_thread_dump_busy = ATOMIC_FLAG_INIT;
static std::atomic<pid_t> g_limbus_dump_target_tid{0};
static std::atomic<int> g_limbus_dump_done{0};
static LimbusThreadDumpCapture g_limbus_dump_capture;

static void limbus_thread_dump_signal_handler(int, siginfo_t *, void *ucontext_ptr) {
    pid_t current_tid = static_cast<pid_t>(limbus_signal_raw_syscall4(__NR_gettid, 0, 0, 0, 0));
    if (current_tid <= 0 || current_tid != g_limbus_dump_target_tid.load(std::memory_order_acquire)) {
        return;
    }
    if (ucontext_ptr == nullptr) {
        g_limbus_dump_done.store(1, std::memory_order_release);
        return;
    }

    const auto *uc = reinterpret_cast<const ucontext_t *>(ucontext_ptr);
    LimbusThreadDumpCapture &cap = g_limbus_dump_capture;
    cap.pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
    cap.lr = static_cast<uintptr_t>(uc->uc_mcontext.regs[30]);
    cap.sp = static_cast<uintptr_t>(uc->uc_mcontext.sp);
    cap.fp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]);
    cap.x0 = static_cast<uintptr_t>(uc->uc_mcontext.regs[0]);
    cap.x1 = static_cast<uintptr_t>(uc->uc_mcontext.regs[1]);
    cap.x2 = static_cast<uintptr_t>(uc->uc_mcontext.regs[2]);
    cap.x3 = static_cast<uintptr_t>(uc->uc_mcontext.regs[3]);
    cap.fp_frame_count = 0;
    cap.stack_word_count = 0;

    // 沿 ARM64 帧指针链安全回溯；仅读取当前栈区间内、8 字节对齐且经 mincore 验证已映射的地址。
    uintptr_t stack_low = cap.sp;
    uintptr_t stack_high = (stack_low <= UINTPTR_MAX - (512U * 1024U))
            ? (stack_low + (512U * 1024U))
            : UINTPTR_MAX;
    uintptr_t walk_fp = cap.fp;
    for (int depth = 0; depth < kLimbusDumpMaxFpFrames; ++depth) {
        if (walk_fp == 0
                || (walk_fp & 0x7U) != 0
                || walk_fp < stack_low
                || walk_fp > stack_high - 16U
                || !limbus_signal_is_mapped(walk_fp)
                || !limbus_signal_is_mapped(walk_fp + 8U)) {
            break;
        }
        const auto *frame = reinterpret_cast<const uintptr_t *>(walk_fp);
        uintptr_t next_fp = frame[0];
        uintptr_t ret_addr = frame[1];
        if (ret_addr == 0) {
            break;
        }
        cap.fp_frames[cap.fp_frame_count++] = ret_addr;
        if (next_fp <= walk_fp || next_fp > stack_high - 16U) {
            break;
        }
        walk_fp = next_fp;
    }

    // 拷贝栈顶 512 字节槽位，供外部线程对照可执行映射段补充无帧指针驱动库（如 GLES/Codec）的返回地址。
    uintptr_t aligned_sp = cap.sp & ~static_cast<uintptr_t>(0x7U);
    for (int i = 0; i < kLimbusDumpMaxStackWords; ++i) {
        uintptr_t slot = aligned_sp + static_cast<uintptr_t>(i) * sizeof(uintptr_t);
        if (slot < aligned_sp || !limbus_signal_is_mapped(slot)) {
            break;
        }
        cap.stack_words[cap.stack_word_count++] = *reinterpret_cast<const uintptr_t *>(slot);
    }

    g_limbus_dump_done.store(1, std::memory_order_release);
}

static std::string limbus_dump_read_proc_text(const char *path) {
    long fd = limbus_signal_raw_syscall4(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>(path),
            O_RDONLY | O_CLOEXEC,
            0);
    if (fd < 0) {
        return "";
    }
    char buf[256];
    long n = limbus_signal_raw_syscall4(
            __NR_read,
            fd,
            reinterpret_cast<long>(buf),
            static_cast<long>(sizeof(buf) - 1),
            0);
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
    if (n <= 0) {
        return "";
    }
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == '\0')) {
        buf[--n] = '\0';
    }
    return std::string(buf);
}

static char limbus_dump_parse_stat_state(const std::string &stat_text) {
    size_t rparen = stat_text.rfind(')');
    if (rparen == std::string::npos || rparen + 2 >= stat_text.size()) {
        return '?';
    }
    return stat_text[rparen + 2];
}

static std::string limbus_dump_read_status_summary(const char *status_path) {
    long fd = limbus_signal_raw_syscall4(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>(status_path),
            O_RDONLY | O_CLOEXEC,
            0);
    if (fd < 0) {
        return "";
    }
    char buf[4096];
    long n = limbus_signal_raw_syscall4(
            __NR_read,
            fd,
            reinterpret_cast<long>(buf),
            static_cast<long>(sizeof(buf) - 1),
            0);
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
    if (n <= 0) {
        return "";
    }
    buf[n] = '\0';
    static const char *const kKeys[] = {
            "State:",
            "Pid:",
            "PPid:",
            "TracerPid:",
            "Threads:",
            "SigBlk:",
            "SigIgn:",
            "SigCgt:",
    };
    std::string summary;
    const char *cursor = buf;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        size_t line_len = nl != nullptr ? static_cast<size_t>(nl - cursor) : strlen(cursor);
        for (const char *key : kKeys) {
            size_t klen = strlen(key);
            if (line_len >= klen && memcmp(cursor, key, klen) == 0) {
                const char *val = cursor + klen;
                const char *line_end = cursor + line_len;
                while (val < line_end && (*val == ' ' || *val == '\t')) {
                    ++val;
                }
                if (!summary.empty()) {
                    summary.push_back(' ');
                }
                summary.append(key);
                summary.append(val, static_cast<size_t>(line_end - val));
                break;
            }
        }
        if (nl == nullptr) {
            break;
        }
        cursor = nl + 1;
    }
    return summary;
}

static std::string limbus_dump_read_tracer_pid(const char *status_path) {
    long fd = limbus_signal_raw_syscall4(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>(status_path),
            O_RDONLY | O_CLOEXEC,
            0);
    if (fd < 0) {
        return "?";
    }
    char buf[2048];
    long n = limbus_signal_raw_syscall4(
            __NR_read,
            fd,
            reinterpret_cast<long>(buf),
            static_cast<long>(sizeof(buf) - 1),
            0);
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
    if (n <= 0) {
        return "?";
    }
    buf[n] = '\0';
    const char *pos = strstr(buf, "TracerPid:");
    if (pos == nullptr) {
        return "?";
    }
    pos += 10;
    while (*pos == ' ' || *pos == '\t') {
        ++pos;
    }
    const char *end = pos;
    while (*end >= '0' && *end <= '9') {
        ++end;
    }
    return end > pos ? std::string(pos, static_cast<size_t>(end - pos)) : "?";
}

static bool limbus_dump_should_sample_thread(pid_t pid, pid_t tid, const std::string &comm, char state) {
    if (tid == pid) {
        return true;
    }
    if (state == 'D' || state == 't' || state == 'T') {
        return true;
    }
    static const char *const kKeywords[] = {
            "Unity",
            "RenderThread",
            "FMOD",
            "Audio",
            "MediaCodec",
            "Codec",
            "GLThread",
            "Adreno",
            "Swappy",
            "Surface",
            "Binder:intercep",
            "Thread-18",
            "Thread-26",
            "Thread-27",
    };
    for (const char *kw : kKeywords) {
        if (comm.find(kw) != std::string::npos) {
            return true;
        }
    }
    return false;
}

static std::vector<LimbusDumpMapEntry> limbus_dump_load_proc_maps() {
    std::vector<LimbusDumpMapEntry> entries;
    long fd = limbus_signal_raw_syscall4(
            __NR_openat,
            AT_FDCWD,
            reinterpret_cast<long>("/proc/self/maps"),
            O_RDONLY | O_CLOEXEC,
            0);
    if (fd < 0) {
        return entries;
    }
    std::string content;
    char buf[4096];
    for (;;) {
        long n = limbus_signal_raw_syscall4(
                __NR_read,
                fd,
                reinterpret_cast<long>(buf),
                static_cast<long>(sizeof(buf)),
                0);
        if (n <= 0) {
            break;
        }
        content.append(buf, static_cast<size_t>(n));
        if (content.size() > 2 * 1024 * 1024) {
            break;
        }
    }
    limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);

    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        if (nl == std::string::npos) {
            nl = content.size();
        }
        std::string line = content.substr(pos, nl - pos);
        pos = nl + 1;

        unsigned long long start = 0;
        unsigned long long end = 0;
        unsigned long long offset = 0;
        char perms[8] = {};
        int path_offset = 0;
        if (sscanf(line.c_str(), "%llx-%llx %7s %llx %*x:%*x %*u %n",
                   &start, &end, perms, &offset, &path_offset) >= 4) {
            LimbusDumpMapEntry entry;
            entry.start = static_cast<uintptr_t>(start);
            entry.end = static_cast<uintptr_t>(end);
            entry.file_offset = static_cast<uintptr_t>(offset);
            entry.executable = (perms[2] == 'x');
            if (path_offset > 0 && static_cast<size_t>(path_offset) < line.size()) {
                const char *p = line.c_str() + path_offset;
                while (*p == ' ') {
                    ++p;
                }
                entry.path = p;
            }
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

static const LimbusDumpMapEntry *limbus_dump_find_map_exact(
        const std::vector<LimbusDumpMapEntry> &maps,
        uintptr_t addr) {
    if (addr == 0) {
        return nullptr;
    }
    size_t lo = 0;
    size_t hi = maps.size();
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (addr < maps[mid].start) {
            hi = mid;
        } else if (addr >= maps[mid].end) {
            lo = mid + 1;
        } else {
            return &maps[mid];
        }
    }
    return nullptr;
}

static const LimbusDumpMapEntry *limbus_dump_find_map(
        const std::vector<LimbusDumpMapEntry> &maps,
        uintptr_t addr,
        uintptr_t *resolved_addr = nullptr) {
    const LimbusDumpMapEntry *entry = limbus_dump_find_map_exact(maps, addr);
    if (entry != nullptr) {
        if (resolved_addr != nullptr) {
            *resolved_addr = addr;
        }
        return entry;
    }
    // Android 15+ ARM64 系统库启用 PAC 后，栈上保存的返回地址高位会携带签名标签；
    // 按 48-bit VA 与 39-bit VA 顺序剥离高位标签后重新匹配 /proc/self/maps。
    if ((addr >> 39U) != 0) {
        static const uintptr_t kVaMasks[] = {
                static_cast<uintptr_t>(0x0000FFFFFFFFFFFFULL),
                static_cast<uintptr_t>(0x0000007FFFFFFFFFULL),
        };
        for (uintptr_t mask : kVaMasks) {
            uintptr_t stripped = addr & mask;
            if (stripped != addr && stripped != 0) {
                entry = limbus_dump_find_map_exact(maps, stripped);
                if (entry != nullptr) {
                    if (resolved_addr != nullptr) {
                        *resolved_addr = stripped;
                    }
                    return entry;
                }
            }
        }
    }
    return nullptr;
}

static std::string limbus_dump_format_addr(
        const std::vector<LimbusDumpMapEntry> &maps,
        uintptr_t addr) {
    char hex[32];
    if (addr == 0) {
        return "0x0";
    }
    uintptr_t resolved = addr;
    const LimbusDumpMapEntry *entry = limbus_dump_find_map(maps, addr, &resolved);
    if (entry == nullptr) {
        snprintf(hex, sizeof(hex), "0x%lx", static_cast<unsigned long>(addr));
        return std::string(hex);
    }
    const char *label = "<anon>";
    if (!entry->path.empty()) {
        const char *slash = strrchr(entry->path.c_str(), '/');
        label = (slash != nullptr && slash[1] != '\0') ? (slash + 1) : entry->path.c_str();
    }
    uintptr_t file_rel = entry->file_offset + (resolved - entry->start);
    snprintf(hex, sizeof(hex), "%s+0x%lx", label, static_cast<unsigned long>(file_rel));
    return std::string(hex);
}

static void limbus_persist_thread_dump(const std::string &payload) {
    if (payload.empty()) {
        return;
    }
    static const char *const kPaths[] = {
            "/data/user/0/io.limbuspe.box/no_backup/diagnostics/runtime-thread_dump.log",
            "/data/data/io.limbuspe.box/no_backup/diagnostics/runtime-thread_dump.log",
    };
    for (const char *path : kPaths) {
        long fd = limbus_signal_raw_syscall4(
                __NR_openat,
                AT_FDCWD,
                reinterpret_cast<long>(path),
                O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
                0600);
        if (fd >= 0) {
            size_t written = 0;
            while (written < payload.size()) {
                long n = limbus_signal_raw_syscall4(
                        __NR_write,
                        fd,
                        reinterpret_cast<long>(payload.data() + written),
                        static_cast<long>(payload.size() - written),
                        0);
                if (n <= 0) {
                    break;
                }
                written += static_cast<size_t>(n);
            }
            limbus_signal_raw_syscall4(__NR_close, fd, 0, 0, 0);
            break;
        }
    }
}

static int limbus_raw_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (orig_sigaction != nullptr) {
        return orig_sigaction(signum, act, oldact);
    }
    return sigaction(signum, act, oldact);
}

} // namespace
#endif

int dumpLimbusThreadBacktraces(const char *reason) {
#if !defined(__aarch64__)
    (void) reason;
    return 0;
#else
    if (g_limbus_thread_dump_busy.test_and_set(std::memory_order_acquire)) {
        return 0;
    }

    pid_t pid = getpid();
    pid_t self_tid = static_cast<pid_t>(syscall(__NR_gettid));
    const char *safe_reason = (reason != nullptr && reason[0] != '\0') ? reason : "unspecified";

    struct timespec now = {};
    clock_gettime(CLOCK_REALTIME, &now);

    std::vector<LimbusDumpMapEntry> maps = limbus_dump_load_proc_maps();

    struct TargetThread {
        pid_t tid;
        std::string comm;
        char state;
        std::string wchan;
    };
    std::vector<TargetThread> targets;
    std::string all_threads_report;
    int all_thread_count = 0;

    DIR *dir = opendir("/proc/self/task");
    if (dir != nullptr) {
        struct dirent *de = nullptr;
        while ((de = readdir(dir)) != nullptr) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') {
                continue;
            }
            pid_t tid = static_cast<pid_t>(atoi(de->d_name));
            if (tid <= 0 || tid == self_tid) {
                continue;
            }
            char path[96];
            snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
            std::string comm = limbus_dump_read_proc_text(path);
            snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
            char state = limbus_dump_parse_stat_state(limbus_dump_read_proc_text(path));
            snprintf(path, sizeof(path), "/proc/self/task/%d/wchan", tid);
            std::string wchan = limbus_dump_read_proc_text(path);
            ++all_thread_count;
            if (all_thread_count <= 256) {
                char brief[192];
                snprintf(brief, sizeof(brief), "  all_thread tid=%d comm=%s state=%c wchan=%s\n",
                         tid,
                         comm.empty() ? "<unknown>" : comm.c_str(),
                         state,
                         wchan.empty() ? "<none>" : wchan.c_str());
                all_threads_report.append(brief);
            }
            if (!limbus_dump_should_sample_thread(pid, tid, comm, state)) {
                continue;
            }
            targets.push_back(TargetThread{tid, std::move(comm), state, std::move(wchan)});
            if (targets.size() >= 48) {
                break;
            }
        }
        closedir(dir);
    }

    int dump_sig = -1;
    struct sigaction prev_act = {};
    int sig_start = SIGRTMIN + 6;
    int sig_end = SIGRTMAX - 2;
    for (int candidate = sig_start; candidate <= sig_end; ++candidate) {
        struct sigaction probe = {};
        if (limbus_raw_sigaction(candidate, nullptr, &probe) == 0) {
            if ((probe.sa_flags & SA_SIGINFO) == 0
                    && (probe.sa_handler == SIG_DFL || probe.sa_handler == SIG_IGN)) {
                struct sigaction install = {};
                sigemptyset(&install.sa_mask);
                install.sa_flags = SA_SIGINFO | SA_RESTART;
                install.sa_sigaction = limbus_thread_dump_signal_handler;
                if (limbus_raw_sigaction(candidate, &install, &prev_act) == 0) {
                    dump_sig = candidate;
                    break;
                }
            }
        }
    }

    std::string report;
    char header[256];
    snprintf(header, sizeof(header),
             "=== LimbusThreadDump ts=%ld.%03ld pid=%d self_tid=%d reason=%s targets=%zu sig=%d maps=%zu ===\n",
             static_cast<long>(now.tv_sec),
             static_cast<long>(now.tv_nsec / 1000000L),
             pid,
             self_tid,
             safe_reason,
             targets.size(),
             dump_sig,
             maps.size());
    report.append(header);
    ALOGE("%s", header);
    std::string self_status = limbus_dump_read_status_summary("/proc/self/status");
    if (!self_status.empty()) {
        std::string status_line = "  self_status: " + self_status + "\n";
        report.append(status_line);
        ALOGE("LimbusThreadDump:%s", status_line.c_str());
    }

    int sampled = 0;
    for (const TargetThread &target : targets) {
        bool captured = false;
        LimbusThreadDumpCapture snapshot = {};
        if (dump_sig > 0) {
            g_limbus_dump_done.store(0, std::memory_order_relaxed);
            g_limbus_dump_target_tid.store(target.tid, std::memory_order_release);
            long rc = syscall(__NR_tgkill, pid, target.tid, dump_sig);
            if (rc == 0) {
                for (int wait_step = 0; wait_step < 60; ++wait_step) {
                    if (g_limbus_dump_done.load(std::memory_order_acquire) != 0) {
                        captured = true;
                        snapshot = g_limbus_dump_capture;
                        break;
                    }
                    struct timespec ts = {0, 2000000L}; // 2ms
                    nanosleep(&ts, nullptr);
                }
            }
            g_limbus_dump_target_tid.store(0, std::memory_order_release);
        }

        std::string line;
        char prefix[256];
        snprintf(prefix, sizeof(prefix),
                 "  tid=%d comm=%s state=%c wchan=%s",
                 target.tid,
                 target.comm.empty() ? "<unknown>" : target.comm.c_str(),
                 target.state,
                 target.wchan.empty() ? "<none>" : target.wchan.c_str());
        line.append(prefix);

        if (captured) {
            ++sampled;
            line.append(" pc=");
            line.append(limbus_dump_format_addr(maps, snapshot.pc));
            line.append(" lr=");
            line.append(limbus_dump_format_addr(maps, snapshot.lr));
            if (snapshot.fp_frame_count > 0) {
                line.append(" bt=[");
                for (int i = 0; i < snapshot.fp_frame_count; ++i) {
                    if (i > 0) {
                        line.append(" <- ");
                    }
                    line.append(limbus_dump_format_addr(maps, snapshot.fp_frames[i]));
                }
                line.append("]");
            }
            if (snapshot.fp_frame_count < 3 && snapshot.stack_word_count > 0) {
                int added = 0;
                std::string stack_rets;
                for (int i = 0; i < snapshot.stack_word_count && added < 8; ++i) {
                    uintptr_t w = snapshot.stack_words[i];
                    const LimbusDumpMapEntry *m = limbus_dump_find_map(maps, w);
                    if (m != nullptr && m->executable && !m->path.empty()) {
                        if (added > 0) {
                            stack_rets.append(", ");
                        }
                        stack_rets.append(limbus_dump_format_addr(maps, w));
                        ++added;
                    }
                }
                if (added > 0) {
                    line.append(" stack_exec=[");
                    line.append(stack_rets);
                    line.append("]");
                }
            }
        } else {
            line.append(" capture=timeout");
        }
        line.push_back('\n');
        report.append(line);
        ALOGE("LimbusThreadDump:%s", line.c_str());
    }

    if (dump_sig > 0) {
        limbus_raw_sigaction(dump_sig, &prev_act, nullptr);
    }

    // 全量扫描本 UID 在 /proc 下可见的全部进程（不再只限 c_ppid == pid），
    // 完整记录 pid/ppid/state/tracer/wchan/comm/cmdline 及 stat 读取失败统计，彻底消除子进程盲区。
    DIR *proc_dir = opendir("/proc");
    if (proc_dir != nullptr) {
        struct dirent *de = nullptr;
        int listed_count = 0;
        int total_numeric = 0;
        int stat_ok = 0;
        int stat_fail = 0;
        while ((de = readdir(proc_dir)) != nullptr) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') {
                continue;
            }
            pid_t cand_pid = static_cast<pid_t>(atoi(de->d_name));
            if (cand_pid <= 0) {
                continue;
            }
            ++total_numeric;
            if (cand_pid == pid) {
                continue;
            }
            char stat_path[64];
            snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", cand_pid);
            std::string stat_text = limbus_dump_read_proc_text(stat_path);
            size_t rparen = stat_text.rfind(')');
            if (rparen == std::string::npos || rparen + 2 >= stat_text.size()) {
                ++stat_fail;
                continue;
            }
            char c_state = '?';
            int c_ppid = 0;
            if (sscanf(stat_text.c_str() + rparen + 1, " %c %d", &c_state, &c_ppid) != 2) {
                ++stat_fail;
                continue;
            }
            ++stat_ok;
            if (listed_count >= 32) {
                continue;
            }
            char path_buf[64];
            snprintf(path_buf, sizeof(path_buf), "/proc/%d/comm", cand_pid);
            std::string c_comm = limbus_dump_read_proc_text(path_buf);
            snprintf(path_buf, sizeof(path_buf), "/proc/%d/wchan", cand_pid);
            std::string c_wchan = limbus_dump_read_proc_text(path_buf);
            snprintf(path_buf, sizeof(path_buf), "/proc/%d/status", cand_pid);
            std::string c_tracer = limbus_dump_read_tracer_pid(path_buf);
            snprintf(path_buf, sizeof(path_buf), "/proc/%d/cmdline", cand_pid);
            std::string c_cmdline;
            long cfd = limbus_signal_raw_syscall4(
                    __NR_openat, AT_FDCWD, reinterpret_cast<long>(path_buf), O_RDONLY | O_CLOEXEC, 0);
            if (cfd >= 0) {
                char cbuf[256];
                long cn = limbus_signal_raw_syscall4(
                        __NR_read, cfd, reinterpret_cast<long>(cbuf), static_cast<long>(sizeof(cbuf) - 1), 0);
                limbus_signal_raw_syscall4(__NR_close, cfd, 0, 0, 0);
                if (cn > 0) {
                    for (long ci = 0; ci < cn; ++ci) {
                        if (cbuf[ci] == '\0') {
                            cbuf[ci] = ' ';
                        }
                    }
                    cbuf[cn] = '\0';
                    c_cmdline.assign(cbuf);
                }
            }
            char proc_line[768];
            snprintf(proc_line, sizeof(proc_line),
                     "  proc_pid=%d ppid=%d state=%c tracer=%s comm=%s wchan=%s cmdline=%s\n",
                     cand_pid,
                     c_ppid,
                     c_state,
                     c_tracer.c_str(),
                     c_comm.empty() ? "<unknown>" : c_comm.c_str(),
                     c_wchan.empty() ? "<none>" : c_wchan.c_str(),
                     c_cmdline.empty() ? "<empty>" : c_cmdline.c_str());
            report.append(proc_line);
            ALOGE("LimbusThreadDump:%s", proc_line);
            ++listed_count;
        }
        closedir(proc_dir);
        char summary_line[160];
        snprintf(summary_line, sizeof(summary_line),
                 "  proc_scan_summary total_numeric=%d stat_ok=%d stat_fail=%d listed=%d\n",
                 total_numeric, stat_ok, stat_fail, listed_count);
        report.append(summary_line);
        ALOGE("LimbusThreadDump:%s", summary_line);
    }

    {
        char fake_proc_line[256];
        if (limbus_format_fake_proc_stats(fake_proc_line, sizeof(fake_proc_line)) > 0) {
            report.append(fake_proc_line);
            ALOGE("LimbusThreadDump:%s", fake_proc_line);
        }
        char liblog_line[96];
        snprintf(liblog_line, sizeof(liblog_line), "  liblog_proc_bypass=%d\n",
                 limbus_liblog_proc_bypass_count());
        report.append(liblog_line);
        char all_summary[96];
        snprintf(all_summary, sizeof(all_summary), "  all_threads_summary total=%d listed=%d\n",
                 all_thread_count, all_thread_count < 256 ? all_thread_count : 256);
        report.append(all_summary);
        report.append(all_threads_report);
    }

    limbus_persist_thread_dump(report);
    g_limbus_thread_dump_busy.clear(std::memory_order_release);
    return sampled;
#endif
}
