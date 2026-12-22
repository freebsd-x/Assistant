#include "store.h"
#include "shared/app_data.h"

#include <xserver/unique_fd.h>

#include <fcntl.h>
#include <sys/capsicum.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace assistant {

namespace {
int g_store = -1;
}

void openStore() {
    const std::string root = fbx::shared::appdata::data("com.freebsdx.assistant", "assistant");   // (was ~/.freebsdx-assistant)
    (void)::mkdir(root.c_str(), 0700);
    (void)::chmod(root.c_str(), 0700);
    g_store = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (g_store < 0) {
        std::cerr << "[Assistant] can't open " << root << ": " << std::strerror(errno) << "\n";
        return;
    }
    cap_rights_t rights;
    cap_rights_init(&rights, CAP_LOOKUP, CAP_CREATE, CAP_READ, CAP_WRITE, CAP_SEEK, CAP_FTRUNCATE, CAP_FSTAT,
                    CAP_FSTATAT, CAP_FCNTL, CAP_FSYNC, CAP_RENAMEAT_SOURCE, CAP_RENAMEAT_TARGET, CAP_UNLINKAT);
    (void)cap_rights_limit(g_store, &rights);
}

int storeDir() { return g_store; }

bool storeRead(const char* name, std::string& out) {
    if (g_store < 0) return false;
    fbx::xserver::UniqueFd fd(::openat(g_store, name, O_RDONLY | O_CLOEXEC));
    if (!fd) return false;
    out.clear();
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(fd.get(), buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return false;
        if (n == 0) return true;
        out.append(buf, static_cast<size_t>(n));
    }
}

bool storeWrite(const char* name, const std::string& data) {
    if (g_store < 0) return false;
    const std::string tmp = std::string(name) + ".tmp";
    {
        fbx::xserver::UniqueFd fd(::openat(g_store, tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
        if (!fd) return false;
        for (size_t done = 0; done < data.size();) {
            const ssize_t n = ::write(fd.get(), data.data() + done, data.size() - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            done += static_cast<size_t>(n);
        }
        if (::fsync(fd.get()) != 0) return false;
    }
    return ::renameat(g_store, tmp.c_str(), g_store, name) == 0;
}

bool storeRemove(const char* name) {
    return g_store >= 0 && ::unlinkat(g_store, name, 0) == 0;
}

std::string trim(std::string s) {
    const char* ws = " \t\r\n";
    s.erase(0, s.find_first_not_of(ws));
    const size_t end = s.find_last_not_of(ws);
    s.erase(end == std::string::npos ? 0 : end + 1);
    return s;
}

}  // namespace assistant
