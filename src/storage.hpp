#pragma once
#include <cerrno>
#include <cstdio>
#include <string>
#include <sys/stat.h>

namespace shell {
inline bool recoverFile(const std::string& path) {
    struct stat info{};
    if (!stat(path.c_str(), &info)) {
        return true;
    }
    if (errno != ENOENT) {
        return false;
    }
    const auto backup = path + ".bak";
    if (!stat(backup.c_str(), &info)) {
        return std::rename(backup.c_str(), path.c_str()) == 0;
    }
    return errno == ENOENT;
}
inline bool replaceFile(const std::string& temp, const std::string& path) {
    if (!recoverFile(path)) {
        return false;
    }
    if (!std::rename(temp.c_str(), path.c_str())) {
        return true;
    }
    if (errno != EEXIST && errno != ENOTEMPTY) {
        return false;
    }
    // Horizon cannot rename over an existing file. Keep the old contents until installation succeeds.
    const auto backup = path + ".bak";
    if (std::remove(backup.c_str()) && errno != ENOENT) {
        return false;
    }
    if (std::rename(path.c_str(), backup.c_str())) {
        return false;
    }
    if (std::rename(temp.c_str(), path.c_str())) {
        int error = errno;
        std::rename(backup.c_str(), path.c_str());
        errno = error;
        return false;
    }
    std::remove(backup.c_str());
    return true;
}
}
