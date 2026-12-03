#include "ssh.hpp"
#include "storage.hpp"
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <netdb.h>
#include <stdexcept>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace shell {
namespace {
using Clock = std::chrono::steady_clock;
std::mutex hostsMutex;
void wipe(std::string& s) {
    volatile char* p = s.empty() ? nullptr : &s[0];
    for (size_t i = 0; i < s.size(); ++i) p[i] = 0;
    s.clear();
}
struct Secrets {
    std::string& a; std::string& b;
    ~Secrets() { wipe(a); wipe(b); }
};
struct Connection {
    int socket = -1;
    LIBSSH2_SESSION* session = nullptr;
    LIBSSH2_CHANNEL* channel = nullptr;
    ~Connection() {
        // All SSH operations remain nonblocking, including teardown after a lost network.
        if (session) {
            libssh2_session_disconnect(session, "Switch Shell closed");
            if (socket >= 0) shutdown(socket, SHUT_RDWR);
            libssh2_session_free(session);
        }
        if (socket >= 0) close(socket);
    }
};
bool waitSocket(int socket, bool read, bool write, int ms = 100) {
    fd_set r, w; FD_ZERO(&r); FD_ZERO(&w);
    if (read) FD_SET(socket, &r);
    if (write) FD_SET(socket, &w);
    timeval timeout{ms / 1000, (ms % 1000) * 1000};
    return select(socket + 1, &r, &w, nullptr, &timeout) > 0;
}
std::string sessionError(LIBSSH2_SESSION* session, const char* label) {
    char* text = nullptr;
    libssh2_session_last_error(session, &text, nullptr, 0);
    return std::string(label) + (text ? ": " + std::string(text) : "");
}
int keyType(int type) {
    switch (type) {
    case LIBSSH2_HOSTKEY_TYPE_RSA: return LIBSSH2_KNOWNHOST_KEY_SSHRSA;
    case LIBSSH2_HOSTKEY_TYPE_DSS: return LIBSSH2_KNOWNHOST_KEY_SSHDSS;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256: return LIBSSH2_KNOWNHOST_KEY_ECDSA_256;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384: return LIBSSH2_KNOWNHOST_KEY_ECDSA_384;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521: return LIBSSH2_KNOWNHOST_KEY_ECDSA_521;
    case LIBSSH2_HOSTKEY_TYPE_ED25519: return LIBSSH2_KNOWNHOST_KEY_ED25519;
    default: throw std::runtime_error("Unsupported server host key type");
    }
}
}
SSH::~SSH() { stop(); }
void SSH::setState(State s, const std::string& m) {
    std::lock_guard<std::mutex> lock(mutex_); state_ = s; message_ = m;
}
SSH::State SSH::state() { std::lock_guard<std::mutex> lock(mutex_); return state_; }
std::string SSH::message() { std::lock_guard<std::mutex> lock(mutex_); return message_; }
void SSH::start(Profile p, std::string secret, std::string proxyPassword, std::string dir, int cols, int rows, Mode mode) {
    stop();
    { std::lock_guard<std::mutex> lock(mutex_);
      incoming_.clear(); outgoing_.clear(); approval_ = 0; cols_ = cols; rows_ = rows; jobs_.clear(); files_ = {}; mode_ = mode; }
    cancel_ = false;
    setState(State::Connecting, "Connecting...");
    try {
        worker_ = std::thread(&SSH::run, this, std::move(p), std::move(secret), std::move(proxyPassword), std::move(dir));
    } catch (const std::exception& e) {
        setState(State::Error, "Cannot start SSH worker: " + std::string(e.what()));
    }
}
void SSH::stop() {
    cancel_ = true; changed_.notify_all();
    if (worker_.joinable()) worker_.join();
}
void SSH::trust(bool accept) {
    std::lock_guard<std::mutex> lock(mutex_); approval_ = accept ? 1 : -1; changed_.notify_all();
}
void SSH::send(const std::string& bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == State::Connected && outgoing_.size() + bytes.size() <= 1024 * 1024) outgoing_ += bytes;
}
std::string SSH::receive() {
    std::lock_guard<std::mutex> lock(mutex_); std::string data; data.swap(incoming_); return data;
}
void SSH::resize(int c, int r) { std::lock_guard<std::mutex> lock(mutex_); cols_ = c; rows_ = r; }
void SSH::queue(Job job) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (files_.busy || state_ != State::Connected) return;
    cancelFile_ = false; files_.busy = true; files_.error.clear(); files_.done = 0; files_.total = 0;
    jobs_.push_back(std::move(job));
}
void SSH::list(const std::string& path) { queue({Job::List,path,"",false}); }
void SSH::download(const std::string& remote, const std::string& local, bool overwrite) { queue({Job::Download,remote,local,overwrite}); }
void SSH::upload(const std::string& local, const std::string& remote, bool overwrite) { queue({Job::Upload,remote,local,overwrite}); }
void SSH::cancelFile() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!files_.busy) return;
    cancelFile_ = true;
    files_.status = "Cancelling... waiting for the current SFTP request";
}
SSH::Files SSH::files() { std::lock_guard<std::mutex> lock(mutex_); return files_; }
void SSH::run(Profile p, std::string secret, std::string proxyPassword, std::string dir) {
    Secrets secrets{secret, proxyPassword};
    Connection connection;
    try {
        auto deadline = Clock::now() + std::chrono::seconds(20);
        auto check = [&] {
            if (cancel_) throw std::runtime_error("Cancelled");
            if (Clock::now() >= deadline) throw std::runtime_error("Connection timed out");
        };
        auto host = p.proxyHost.empty() ? p.host : p.proxyHost;
        auto port = std::to_string(p.proxyHost.empty() ? p.port : p.proxyPort);
        setState(State::Connecting, "Resolving " + host);
        // Switch pthreads do not support detach; resolve inside the joinable SSH worker.
        addrinfo hints{}; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
        addrinfo* addresses = nullptr;
        int result = getaddrinfo(host.c_str(), port.c_str(), &hints, &addresses);
        if (result) throw std::runtime_error("DNS lookup failed");
        std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addressList(addresses, freeaddrinfo);
        check();
        for (auto* a = addresses; a; a = a->ai_next) {
            check();
            int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (fd < 0) continue;
            if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) { close(fd); continue; }
            int result = connect(fd, a->ai_addr, a->ai_addrlen);
            if (result < 0 && errno != EINPROGRESS) { close(fd); continue; }
            connection.socket = fd;
            if (result < 0) {
                while (!waitSocket(fd, false, true)) check();
                int error = 0; socklen_t len = sizeof(error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) || error) {
                    close(fd); connection.socket = -1; continue;
                }
            }
            break;
        }
        if (connection.socket < 0) throw std::runtime_error("TCP connection failed");
        auto fd = connection.socket;
        if (!p.proxyHost.empty()) {
            setState(State::Connecting, "HTTP CONNECT...");
            auto request = connectRequest(p, proxyPassword);
            size_t offset = 0;
            while (offset < request.size()) {
                check();
                auto n = ::send(fd, request.data() + offset, request.size() - offset, 0);
                if (n > 0) offset += size_t(n);
                else if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)) waitSocket(fd, false, true);
                else throw std::runtime_error("Proxy send failed");
            }
            wipe(request); wipe(proxyPassword);
            // Read only the header, leaving any SSH banner in the socket for libssh2.
            std::string header;
            while (header.size() < 16384 && (header.size() < 4 || header.compare(header.size() - 4, 4, "\r\n\r\n"))) {
                check(); char c;
                auto n = recv(fd, &c, 1, 0);
                if (n == 1) header += c;
                else if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)) waitSocket(fd, true, false);
                else throw std::runtime_error("Proxy disconnected");
            }
            if (header.size() >= 16384 || !proxySuccess(header)) throw std::runtime_error("HTTP proxy rejected CONNECT (check auth / allowed ports)");
        }
        connection.session = libssh2_session_init();
        if (!connection.session) throw std::runtime_error("SSH allocation failed");
        auto* session = connection.session;
        libssh2_session_set_blocking(session, 0);
        auto waitSSH = [&] {
            check(); int d = libssh2_session_block_directions(session);
            waitSocket(fd, d & LIBSSH2_SESSION_BLOCK_INBOUND, d & LIBSSH2_SESSION_BLOCK_OUTBOUND);
        };
        auto retry = [&](auto operation, const char* label) {
            int result;
            while ((result = operation()) == LIBSSH2_ERROR_EAGAIN) waitSSH();
            if (result) throw std::runtime_error(sessionError(session, label));
        };
        setState(State::Connecting, "SSH handshake...");
        retry([&] { return libssh2_session_handshake(session, fd); }, "SSH handshake failed");
        size_t keyLen = 0; int type = 0;
        const char* key = libssh2_session_hostkey(session, &keyLen, &type);
        if (!key) throw std::runtime_error("Missing server host key");
        const char* digest = libssh2_hostkey_hash(session, LIBSSH2_HOSTKEY_HASH_SHA256);
        if (!digest)
            throw std::runtime_error("SHA256 failed");
        std::string fp = base64(std::string(digest, 32));
        while (!fp.empty() && fp.back() == '=') fp.pop_back();
        std::unique_lock<std::mutex> hostLock(hostsMutex);
        auto* hosts = libssh2_knownhost_init(session);
        if (!hosts) throw std::runtime_error("known_hosts allocation failed");
        std::unique_ptr<LIBSSH2_KNOWNHOSTS, decltype(&libssh2_knownhost_free)> hostList(hosts, libssh2_knownhost_free);
        auto knownPath = dir + "/known_hosts";
        if (!recoverFile(knownPath)) throw std::runtime_error("Cannot recover known_hosts: " + std::string(std::strerror(errno)));
        { std::ifstream existing(knownPath);
          if (existing.good() && libssh2_knownhost_readfile(hosts, knownPath.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) < 0)
              throw std::runtime_error("Cannot parse known_hosts; refusing connection"); }
        int mask = LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | keyType(type);
        struct libssh2_knownhost* match = nullptr;
        int known = libssh2_knownhost_checkp(hosts, p.host.c_str(), p.port, key, keyLen, mask, &match);
        if (known == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) throw std::runtime_error("HOST KEY CHANGED! Verify server and update known_hosts on SD.");
        if (known == LIBSSH2_KNOWNHOST_CHECK_FAILURE) throw std::runtime_error("Host key check failed");
        if (known == LIBSSH2_KNOWNHOST_CHECK_NOTFOUND) {
            hostLock.unlock();
            setState(State::Trust, p.host + ":" + std::to_string(p.port) + "\nSHA256:" + fp);
            { std::unique_lock<std::mutex> lock(mutex_);
              changed_.wait(lock, [&] { return approval_ || cancel_; });
              if (cancel_ || approval_ != 1) throw std::runtime_error("Server key not accepted"); }
            hostLock.lock();
            // Another tab may have saved a different host while this prompt was open.
            hostList.reset(libssh2_knownhost_init(session)); hosts = hostList.get();
            if (!hosts) throw std::runtime_error("known_hosts allocation failed");
            { std::ifstream existing(knownPath);
              if (existing.good() && libssh2_knownhost_readfile(hosts, knownPath.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) < 0)
                  throw std::runtime_error("Cannot parse known_hosts"); }
            int current = libssh2_knownhost_checkp(hosts, p.host.c_str(), p.port, key, keyLen, mask, &match);
            if (current == LIBSSH2_KNOWNHOST_CHECK_MISMATCH || current == LIBSSH2_KNOWNHOST_CHECK_FAILURE)
                throw std::runtime_error("Server key changed while awaiting confirmation");
            std::string name = p.port == 22 ? p.host : "[" + p.host + "]:" + std::to_string(p.port);
            if (current != LIBSSH2_KNOWNHOST_CHECK_MATCH && libssh2_knownhost_addc(hosts, name.c_str(), nullptr, key, keyLen, nullptr, 0, mask, nullptr))
                throw std::runtime_error("Cannot add server key");
            auto temp = knownPath + ".tmp";
            if (libssh2_knownhost_writefile(hosts, temp.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) || !replaceFile(temp, knownPath))
                throw std::runtime_error("Cannot save known_hosts: " + std::string(std::strerror(errno)));
        }
        hostLock.unlock();
        deadline = Clock::now() + std::chrono::seconds(30);
        setState(State::Connecting, "Authenticating...");
        if (p.key.empty()) {
            retry([&] { return libssh2_userauth_password(session, p.user.c_str(), secret.c_str()); }, "Password authentication failed");
        } else {
            auto keyPath = dir + "/keys/" + p.key;
            retry([&] { return libssh2_userauth_publickey_fromfile(session, p.user.c_str(), nullptr, keyPath.c_str(), secret.c_str()); }, "Key authentication failed (check key format / passphrase)");
        }
        wipe(secret);
        if (mode_ == Mode::Files) {
            setState(State::Connecting, "Opening SFTP...");
            runFiles(session, fd);
            setState(State::Closed, "SFTP closed");
            return;
        }
        while (!(connection.channel = libssh2_channel_open_session(session))) {
            if (libssh2_session_last_errno(session) != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error(sessionError(session, "Open channel failed"));
            waitSSH();
        }
        auto* channel = connection.channel;
        int cols, rows;
        { std::lock_guard<std::mutex> lock(mutex_); cols = cols_; rows = rows_; }
        retry([&] { return libssh2_channel_request_pty_ex(channel, "xterm-256color", 14, nullptr, 0, cols, rows, 0, 0); }, "PTY failed");
        retry([&] { return libssh2_channel_shell(channel); }, "Shell failed");
        setState(State::Connected, p.user + "@" + p.host);
        std::string pending;
        size_t sent = 0;
        auto lastSend = Clock::now();
        libssh2_keepalive_config(session, 1, 15);
        auto keepaliveAt = Clock::now() + std::chrono::seconds(15);
        int resizingCols = 0, resizingRows = 0;
        while (!cancel_) {
            int nextCols, nextRows;
            { std::lock_guard<std::mutex> lock(mutex_);
              nextCols = cols_; nextRows = rows_;
              if (sent == pending.size()) { pending.clear(); pending.swap(outgoing_); sent = 0; lastSend = Clock::now(); } }
            if (!resizingCols && (cols != nextCols || rows != nextRows)) { resizingCols = nextCols; resizingRows = nextRows; }
            if (resizingCols) {
                int result = libssh2_channel_request_pty_size(channel, resizingCols, resizingRows);
                if (!result) { cols = resizingCols; rows = resizingRows; resizingCols = 0; }
                else if (result != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error("PTY resize failed");
            }
            if (sent < pending.size()) {
                auto n = libssh2_channel_write(channel, pending.data() + sent, pending.size() - sent);
                if (n > 0) { sent += size_t(n); lastSend = Clock::now(); }
                else if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error("SSH write failed");
                if (Clock::now() - lastSend > std::chrono::seconds(30)) throw std::runtime_error("SSH write timed out");
            }
            for (int stream = 0; stream < 2; ++stream) {
                char buffer[8192];
                auto n = libssh2_channel_read_ex(channel, stream, buffer, sizeof(buffer));
                if (n > 0) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (incoming_.size() + size_t(n) > 4 * 1024 * 1024) throw std::runtime_error("Terminal output buffer full");
                    incoming_.append(buffer, size_t(n));
                } else if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error("SSH read failed");
            }
            if (libssh2_channel_eof(channel)) break;
            if (Clock::now() >= keepaliveAt) {
                int seconds = 15; int result = libssh2_keepalive_send(session, &seconds);
                if (result && result != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error("SSH keepalive failed");
                keepaliveAt = Clock::now() + std::chrono::seconds(std::max(1, seconds));
            }
            waitSocket(fd, true, sent < pending.size(), 10);
        }
        setState(State::Closed, "Session closed");
    } catch (const std::exception& e) {
        setState(cancel_ ? State::Closed : State::Error, cancel_ ? "Cancelled" : e.what());
    }
}
}
