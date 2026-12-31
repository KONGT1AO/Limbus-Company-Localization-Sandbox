#pragma once

#include <deque>
#include <fcntl.h>
#include <pthread.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

// Private to the translation runtime. Only formatted diagnostic text crosses
// the thread boundary. Never retain a Unity object for the writer.
namespace limbus_trace {
constexpr size_t kFileLimit = 1024 * 1024;
constexpr size_t kQueueLimit = 48;

struct Writer {
    const char *const tag;
    const char *const current;
    const char *const previous;
    Writer(const char *label, const char *file, const char *backup)
        : tag(label), current(file), previous(backup) {}
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t available = PTHREAD_COND_INITIALIZER;
    std::deque<std::string> pending;
    std::string directory;
    bool running = false;
};

static Writer ego("Ego337", "ego337.log", "ego337.previous.log");
static Writer status("Font353", "font353.log", "font353.previous.log");
static Writer voice("Voice365", "voice364.log", "voice364.previous.log");
static Writer extract("Extract366", "extract366.log", "extract366.previous.log");

inline void configure(const char *pointer) {
    const std::string path(pointer);
    const std::string suffix = "/files/translation-cache/translation-index/active-index.path";
    if (path.size() <= suffix.size() ||
        path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        LT_LOGW("[Ego337/Font353/Voice365/Extract366] unrecognized host files path");
        return;
    }
    const auto directory = path.substr(0, path.size() - suffix.size()) + "/no_backup/diagnostics";
    for (Writer *writer : {&ego, &status, &voice, &extract}) {
        pthread_mutex_lock(&writer->lock);
        writer->directory = directory;
        pthread_mutex_unlock(&writer->lock);
    }
}

inline bool append(const Writer &writer, const std::string &directory, const std::string &record) {
    if (directory.empty() || record.empty() || record.size() > kFileLimit) return false;
    if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) return false;
    // A second game process can start while the first is shutting down.
    int dir = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0) return false;
    bool ok = false;
    if (flock(dir, LOCK_EX) == 0) {
        const char *current = writer.current;
        struct stat st = {};
        const int stat_result = fstatat(dir, current, &st, AT_SYMLINK_NOFOLLOW);
        bool ready = stat_result == 0 ? S_ISREG(st.st_mode) : errno == ENOENT;
        if (ready && st.st_size > static_cast<off_t>(kFileLimit - record.size())) {
            ready = renameat(dir, current, dir, writer.previous) == 0;
        }
        if (ready) {
            int fd = openat(dir, current, O_WRONLY | O_CREAT | O_APPEND |
                            O_NOFOLLOW | O_CLOEXEC, 0600);
            if (fd >= 0) {
                size_t done = 0;
                while (done < record.size()) {
                    ssize_t n = write(fd, record.data() + done, record.size() - done);
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) break;
                    done += static_cast<size_t>(n);
                }
                ok = close(fd) == 0 && done == record.size();
            }
        }
    }
    close(dir);
    return ok;
}

inline void *drain(void *context) {
    auto &writer = *static_cast<Writer *>(context);
    bool warned = false;
    for (;;) {
        pthread_mutex_lock(&writer.lock);
        if (writer.pending.empty()) {
            timespec deadline = {};
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_sec += 15;
            while (writer.pending.empty() &&
                   pthread_cond_timedwait(&writer.available, &writer.lock, &deadline) == 0) {}
        }
        if (writer.pending.empty()) {
            writer.running = false;
            pthread_mutex_unlock(&writer.lock);
            return nullptr;
        }
        const std::string dir = writer.directory;
        std::string record;
        record.swap(writer.pending.front());
        writer.pending.pop_front();
        pthread_mutex_unlock(&writer.lock);
        if (!append(writer, dir, record) && !warned) {
            warned = true;
            LT_LOGW("[%s] private log write failed errno=%d", writer.tag, errno);
        }
    }
}

inline void persist(Writer &writer, std::string record) {
    unsigned dropped = 0;
    pthread_mutex_lock(&writer.lock);
    if (writer.pending.size() >= kQueueLimit) {
        writer.pending.pop_front();
        ++dropped;
    }
    writer.pending.emplace_back();
    writer.pending.back().swap(record);
    if (writer.running) {
        pthread_cond_signal(&writer.available);
    } else {
        pthread_t thread;
        if (pthread_create(&thread, nullptr, drain, &writer) == 0) {
            writer.running = true;
            pthread_detach(thread);
        } else {
            ++dropped;
            writer.pending.pop_back();
        }
    }
    pthread_mutex_unlock(&writer.lock);
    if (dropped) LT_LOGW("[%s] writer lost %u record(s)", writer.tag, dropped);
}
} // namespace limbus_trace
