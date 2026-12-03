#include "ssh.hpp"
#include "storage.hpp"
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace shell {
struct SSH::FileWorker {
    SSH& owner;
    LIBSSH2_SESSION* session;
    int socket;
    LIBSSH2_SFTP* raw = nullptr;
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(30);
    bool inJob = false, broken = false;
    ~FileWorker() {
        if (raw) {
            shutdown(socket, SHUT_RDWR);
            libssh2_sftp_shutdown(raw);
        }
    }
    void check(bool allowFileCancel = true) {
        if (owner.cancel_) {
            throw std::runtime_error("Disconnected");
        }
        if (allowFileCancel && inJob && owner.cancelFile_) {
            throw std::runtime_error("Operation cancelled");
        }
        if (Clock::now() > deadline) {
            throw std::runtime_error("SFTP timed out");
        }
    }
    void wait() {
        // Finish a pending nonblocking request before honouring a file-only cancellation.
        check(false);
        int directions = libssh2_session_block_directions(session);
        fd_set read, write;
        FD_ZERO(&read);
        FD_ZERO(&write);
        if (directions & LIBSSH2_SESSION_BLOCK_INBOUND) {
            FD_SET(socket, &read);
        }
        if (directions & LIBSSH2_SESSION_BLOCK_OUTBOUND) {
            FD_SET(socket, &write);
        }
        timeval timeout{0, 100000};
        select(socket+1, &read, &write, nullptr, &timeout);
    }
    template<class Operation> auto retry(Operation operation, const char* message) {
        decltype(operation()) result;
        check();
        do {
            result = operation();
            if (result == LIBSSH2_ERROR_EAGAIN) {
                wait();
            }
        } while (result == LIBSSH2_ERROR_EAGAIN);
        if (result < 0) {
            char* detail = nullptr;
            libssh2_session_last_error(session, &detail, nullptr, 0);
            throw std::runtime_error(std::string(message) + " (SSH " + std::to_string(result) + ", SFTP " + std::to_string(libssh2_sftp_last_error(raw)) + "): " + (detail ? detail : ""));
        }
        return result;
    }
    void closeHandle(LIBSSH2_SFTP_HANDLE* handle) {
        auto end = Clock::now()+std::chrono::seconds(2);
        int result;
        while ((result = libssh2_sftp_close_handle(handle)) == LIBSSH2_ERROR_EAGAIN && Clock::now() < end && !owner.cancel_) {
            timeval pause{0, 10000};
            select(0, nullptr, nullptr, nullptr, &pause);
        }
        if (result) {
            broken = true;
        }
    }
    struct HandleCloser {
        FileWorker* worker;
        void operator()(LIBSSH2_SFTP_HANDLE* handle) const {
            worker->closeHandle(handle);
        }
    };
    using Handle = std::unique_ptr<LIBSSH2_SFTP_HANDLE, HandleCloser>;
    Handle open(const std::string& path, unsigned long flags, int type) {
        LIBSSH2_SFTP_HANDLE* handle;
        check();
        while (!(handle = libssh2_sftp_open_ex(raw, path.c_str(), unsigned(path.size()), flags, 0644, type))) {
            if (libssh2_session_last_errno(session) != LIBSSH2_ERROR_EAGAIN) {
                throw std::runtime_error("Cannot open remote path (SFTP " + std::to_string(libssh2_sftp_last_error(raw)) + ")");
            }
            wait();
        }
        return Handle(handle, HandleCloser{this});
    }
    void progress(uint64_t done, uint64_t total) {
        std::lock_guard<std::mutex> lock(owner.mutex_);
        owner.files_.done = done;
        owner.files_.total = total;
        deadline = Clock::now()+std::chrono::seconds(30);
    }
    void list(const Job& job) {
        std::array<char, 4096> path{};
        int length = retry([&] {
            return libssh2_sftp_realpath(raw, job.remote.c_str(), path.data(), path.size()-1);
        }, "Cannot resolve remote directory");
        std::string canonical(path.data(), size_t(length));
        auto handle = open(canonical, 0, LIBSSH2_SFTP_OPENDIR);
        constexpr size_t directoryEntryLimit = 20000;
        std::vector<File> entries;
        for (;;) {
            std::array<char, 4096> name{};
            LIBSSH2_SFTP_ATTRIBUTES attributes{};
            int n = retry([&] {
                return libssh2_sftp_readdir_ex(handle.get(), name.data(), name.size(), nullptr, 0, &attributes);
            }, "Cannot read directory");
            if (!n) {
                break;
            }
            std::string filename(name.data(), size_t(n));
            if (filename == "." || filename == ".." || filename.find('/') != std::string::npos) {
                continue;
            }
            if (attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS && LIBSSH2_SFTP_S_ISLNK(attributes.permissions)) {
                auto full = canonical + "/" + filename;
                LIBSSH2_SFTP_ATTRIBUTES target{};
                int result;
                check();
                do {
                    result = libssh2_sftp_stat(raw, full.c_str(), &target);
                    if (result == LIBSSH2_ERROR_EAGAIN) {
                        wait();
                    }
                } while (result == LIBSSH2_ERROR_EAGAIN);
                if (!result) {
                    attributes = target;
                }
            }
            entries.push_back({filename, bool((attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attributes.permissions)), attributes.filesize});
            if (entries.size() > directoryEntryLimit) {
                throw std::runtime_error("Directory exceeds 20000 entries");
            }
            progress(0, 0);
        }
        std::sort(entries.begin(), entries.end(), [](const File& a, const File& b) {
            return a.directory != b.directory ? a.directory > b.directory : a.name < b.name;
        });
        std::lock_guard<std::mutex> lock(owner.mutex_);
        owner.files_.path = canonical;
        owner.files_.entries = std::move(entries);
    }
    void download(const Job& job, std::string& localTemp) {
        auto handle = open(job.remote, LIBSSH2_FXF_READ, LIBSSH2_SFTP_OPENFILE);
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        retry([&] {
            return libssh2_sftp_fstat(handle.get(), &attributes);
        }, "Cannot stat remote file");

        std::ofstream output(localTemp, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("Cannot create local download");
        }
        std::array<char, 32768> buffer{};
        uint64_t done = 0;
        for (;;) {
            auto n = retry([&] {
                return libssh2_sftp_read(handle.get(), buffer.data(), buffer.size());
            }, "Download failed");
            if (!n) {
                break;
            }
            output.write(buffer.data(), n);
            if (!output) {
                throw std::runtime_error("Cannot write to SD card");
            }
            done += uint64_t(n);
            progress(done, attributes.filesize);
        }
        output.close();
        if (!output) {
            throw std::runtime_error("Cannot finish local download");
        }
        if (job.overwrite) {
            if (!replaceFile(localTemp, job.local)) {
                throw std::runtime_error("Cannot replace local file");
            }
        } else {
#ifdef __SWITCH__
            if (std::rename(localTemp.c_str(), job.local.c_str())) {
                throw std::runtime_error("Local destination exists or rename failed");
            }
#else
            if (link(localTemp.c_str(), job.local.c_str())) {
                throw std::runtime_error("Local destination exists or install failed");
            }
            std::remove(localTemp.c_str());
#endif
        }
        localTemp.clear();
    }
    void upload(const Job& job, const std::string& uploadPath, std::string& remoteTemp) {
        std::ifstream input(job.local, std::ios::binary | std::ios::ate);
        if (!input) {
            throw std::runtime_error("Cannot open local file");
        }
        auto size = input.tellg();
        if (size < 0) {
            throw std::runtime_error("Cannot determine file size");
        }
        input.seekg(0);

        {
            auto handle = open(uploadPath, LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_EXCL, LIBSSH2_SFTP_OPENFILE);
            remoteTemp = uploadPath;
            std::array<char, 32768> buffer{};
            uint64_t done = 0;
            while (input) {
                input.read(buffer.data(), buffer.size());
                auto bytes = input.gcount();
                size_t offset = 0;
                while (offset < size_t(bytes)) {
                    auto n = retry([&] {
                        return libssh2_sftp_write(handle.get(), buffer.data()+offset, size_t(bytes)-offset);
                    }, "Upload failed");
                    if (!n) {
                        wait();
                        continue;
                    }
                    offset += size_t(n);
                    done += uint64_t(n);
                    progress(done, uint64_t(size));
                }
            }
            if (!input.eof()) {
                throw std::runtime_error("Local file read failed");
            }
        }
        if (job.overwrite) {
            retry([&] {
                return libssh2_sftp_posix_rename_ex(raw, remoteTemp.c_str(), unsigned(remoteTemp.size()), job.remote.c_str(), unsigned(job.remote.size()));
            }, "Server cannot safely replace destination");
        } else {
            retry([&] {
                return libssh2_sftp_rename_ex(raw, remoteTemp.c_str(), unsigned(remoteTemp.size()), job.remote.c_str(), unsigned(job.remote.size()), 0);
            }, "Destination exists or rename failed");
        }
        remoteTemp.clear();
    }
    void execute(const Job& job) {
        inJob = true;
        deadline = Clock::now()+std::chrono::seconds(30);
        static std::atomic<uint64_t> nextTransfer{0};
        auto suffix = ".switch-shell-" + std::to_string(Clock::now().time_since_epoch().count()) + "-" + std::to_string(++nextTransfer) + ".part";
        std::string localTemp, remoteTemp;
        try {
            if (job.type == Job::List) {
                list(job);
            } else if (job.type == Job::Download) {
                localTemp = job.local + suffix;
                download(job, localTemp);
            } else {
                // Set only after the exclusive open succeeds, so cleanup never
                // unlinks a path this operation did not create.
                upload(job, job.remote + suffix, remoteTemp);
            }
            {
                std::lock_guard<std::mutex> lock(owner.mutex_);
                owner.files_.status = job.type == Job::List ? "Directory loaded" : "Transfer complete";
            }
        } catch (const std::exception& e) {
            int sessionError = libssh2_session_last_errno(session);
            if (sessionError == LIBSSH2_ERROR_SOCKET_SEND || sessionError == LIBSSH2_ERROR_SOCKET_RECV ||
            sessionError == LIBSSH2_ERROR_SOCKET_DISCONNECT || sessionError == LIBSSH2_ERROR_CHANNEL_CLOSED || Clock::now() > deadline) {
                broken = true;
            }
            if (!localTemp.empty()) {
                std::remove(localTemp.c_str());
            }
            // Only remove the temporary file created by this upload, never the destination.
            if (!remoteTemp.empty()) {
                auto end = Clock::now()+std::chrono::seconds(2);
                int result;
                while ((result = libssh2_sftp_unlink(raw, remoteTemp.c_str())) == LIBSSH2_ERROR_EAGAIN && Clock::now() < end && !owner.cancel_) {
                    timeval pause{0, 10000};
                    select(0, nullptr, nullptr, nullptr, &pause);
                }
                if (result == LIBSSH2_ERROR_EAGAIN) {
                    broken = true;
                }
            }
            std::lock_guard<std::mutex> lock(owner.mutex_);
            owner.files_.error = e.what();
            owner.files_.status = "Operation failed";
        }
        inJob = false;
        {
            std::lock_guard<std::mutex> lock(owner.mutex_);
            owner.files_.busy = false;
        }
    }
    void run() {
        while (!(raw = libssh2_sftp_init(session))) {
            if (libssh2_session_last_errno(session) != LIBSSH2_ERROR_EAGAIN) {
                throw std::runtime_error("Server does not provide SFTP");
            }
            wait();
        }
        owner.setState(State::Connected, "SFTP ready");
        while (!owner.cancel_) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(owner.mutex_);
                if (owner.jobs_.empty()) {
                    owner.changed_.wait_for(lock, std::chrono::milliseconds(100));
                    continue;
                }
                job = std::move(owner.jobs_.front());
                owner.jobs_.pop_front();
                owner.files_.status = job.type == Job::List ? "Loading directory..." : (job.type == Job::Download ? "Downloading..." : "Uploading...");
            }
            execute(job);
            if (broken && !owner.cancel_) {
                throw std::runtime_error("SFTP channel closed; reopen Files to reconnect");
            }
        }
    }
};
void SSH::runFiles(LIBSSH2_SESSION* session, int socket) {
    FileWorker worker{*this, session, socket};
    worker.run();
}
}
