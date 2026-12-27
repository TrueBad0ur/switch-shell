#include "ssh.hpp"
#include "storage.hpp"
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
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
    for (size_t i = 0; i < s.size(); ++i) {
        p[i] = 0;
    }
    s.clear();
}
struct Secrets {
    std::string& secret;
    std::string& proxyPassword;
    ~Secrets() {
        wipe(secret);
        wipe(proxyPassword);
    }
};
bool waitSocket(int socket, bool read, bool write, int ms = 100) {
    fd_set r, w;
    FD_ZERO(&r);
    FD_ZERO(&w);
    if (read) {
        FD_SET(socket, &r);
    }
    if (write) {
        FD_SET(socket, &w);
    }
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
struct HostKey {
    const char* data;
    size_t length;
    int mask;
    std::string fingerprint;
};
HostKey hostKey(LIBSSH2_SESSION* session) {
    size_t length = 0;
    int type = 0;
    const char* data = libssh2_session_hostkey(session, &length, &type);
    if (!data) {
        throw std::runtime_error("Missing server host key");
    }
    const char* digest = libssh2_hostkey_hash(session, LIBSSH2_HOSTKEY_HASH_SHA256);
    if (!digest) {
        throw std::runtime_error("SHA256 failed");
    }
    std::string fingerprint = base64(std::string(digest, 32));
    while (!fingerprint.empty() && fingerprint.back() == '=') {
        fingerprint.pop_back();
    }
    return {data, length, LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | keyType(type), fingerprint};
}
class KnownHosts {
    std::unique_ptr<LIBSSH2_KNOWNHOSTS, decltype(&libssh2_knownhost_free)> hosts_{nullptr, libssh2_knownhost_free};
    LIBSSH2_SESSION* session_;
    std::string path_;
public:
    KnownHosts(LIBSSH2_SESSION* session, const std::string& path) : session_(session), path_(path) {
        reload();
    }
    void reload() {
        hosts_.reset(libssh2_knownhost_init(session_));
        if (!hosts_) {
            throw std::runtime_error("known_hosts allocation failed");
        }
        if (!recoverFile(path_)) {
            throw std::runtime_error("Cannot recover known_hosts: " + std::string(std::strerror(errno)));
        }
        if (access(path_.c_str(), F_OK) == 0) {
            if (libssh2_knownhost_readfile(hosts_.get(), path_.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) < 0) {
                throw std::runtime_error("Cannot read known_hosts; refusing connection");
            }
        } else if (errno != ENOENT) {
            throw std::runtime_error("Cannot access known_hosts: " + std::string(std::strerror(errno)));
        }
    }
    int check(const Profile& profile, const HostKey& key, libssh2_knownhost** matched = nullptr) {
        int result = libssh2_knownhost_checkp(hosts_.get(), profile.host.c_str(), profile.port,
        key.data, key.length, key.mask, matched);
        if (result == LIBSSH2_KNOWNHOST_CHECK_FAILURE) {
            throw std::runtime_error("Host key check failed");
        }
        return result;
    }
    void save(const Profile& profile, const HostKey& key, bool replace) {
        if (check(profile, key) == LIBSSH2_KNOWNHOST_CHECK_MATCH) {
            return;
        }
        if (replace) {
            libssh2_knownhost* entry = nullptr;
            while (check(profile, key, &entry) == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
                if (libssh2_knownhost_del(hosts_.get(), entry)) {
                    throw std::runtime_error("Cannot replace server key");
                }
            }
            if (check(profile, key) == LIBSSH2_KNOWNHOST_CHECK_MATCH) {
                return;
            }
        } else if (check(profile, key) == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
            throw std::runtime_error("Server key changed while verifying; try again");
        }
        const std::string name = profile.port == 22 ? profile.host : "[" + profile.host + "]:" + std::to_string(profile.port);
        if (libssh2_knownhost_addc(hosts_.get(), name.c_str(), nullptr, key.data, key.length, nullptr, 0, key.mask, nullptr)) {
            throw std::runtime_error("Cannot add server key");
        }
        const auto temp = path_ + ".tmp";
        if (libssh2_knownhost_writefile(hosts_.get(), temp.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) || !replaceFile(temp, path_)) {
            throw std::runtime_error("Cannot save known_hosts: " + std::string(std::strerror(errno)));
        }
    }
};

}
struct SSH::Connection {
    std::atomic<bool>& cancel;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(20);
    explicit Connection(std::atomic<bool>& cancelled) : cancel(cancelled) {}
    void check() {
        if (cancel) {
            throw std::runtime_error("Cancelled");
        }
        if (Clock::now() >= deadline) {
            throw std::runtime_error("Connection timed out");
        }
    }
    void wait() {
        check();
        int directions = libssh2_session_block_directions(session);
        waitSocket(socket, directions & LIBSSH2_SESSION_BLOCK_INBOUND,
        directions & LIBSSH2_SESSION_BLOCK_OUTBOUND);
    }
    template<class Operation> void retry(Operation operation, const char* label) {
        int result;
        while ((result = operation()) == LIBSSH2_ERROR_EAGAIN) {
            wait();
        }
        if (result) {
            throw std::runtime_error(sessionError(session, label));
        }
    }
    int socket = -1;
    LIBSSH2_SESSION* session = nullptr;
    LIBSSH2_CHANNEL* channel = nullptr;
    int cols = 80, rows = 24, resizingCols = 0, resizingRows = 0;
    std::string pending;
    size_t sent = 0;
    Clock::time_point lastSend = Clock::now();
    ~Connection() {
        // All SSH operations remain nonblocking, including teardown after a lost network.
        if (session) {
            libssh2_session_disconnect(session, "Switch Shell closed");
            if (socket >= 0) {
                shutdown(socket, SHUT_RDWR);
            }
            libssh2_session_free(session);
        }
        if (socket >= 0) {
            close(socket);
        }
    }
};
SSH::~SSH() {
    stop();
}
void SSH::setState(State s, const std::string& m) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = s;
    message_ = m;
}
SSH::State SSH::state() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}
std::string SSH::message() {
    std::lock_guard<std::mutex> lock(mutex_);
    return message_;
}
bool SSH::hostKeyChanged() {
    std::lock_guard<std::mutex> lock(mutex_);
    return keyChanged_;
}
void SSH::start(Options options) {
    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        incoming_.clear();
        outgoing_.clear();
        approval_ = 0;
        keyChanged_ = false;
        cols_ = options.cols;
        rows_ = options.rows;
        jobs_.clear();
        files_ = {};
        mode_ = options.mode;
    }
    cancel_ = false;
    setState(State::Connecting, "Connecting...");
    try {
        worker_ = std::thread(&SSH::run, this, std::move(options));
    } catch (const std::exception& e) {
        setState(State::Error, "Cannot start SSH worker: " + std::string(e.what()));
    }
}
void SSH::stop() {
    cancel_ = true;
    changed_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}
void SSH::trust(bool accept) {
    std::lock_guard<std::mutex> lock(mutex_);
    approval_ = accept ? 1 : -1;
    changed_.notify_all();
}
bool SSH::send(const std::string& bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    constexpr size_t outgoingLimit = 1024 * 1024;
    if (state_ != State::Connected || bytes.size() > outgoingLimit - outgoing_.size()) {
        return false;
    }
    outgoing_ += bytes;
    return true;
}
std::string SSH::receive() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string data;
    data.swap(incoming_);
    return data;
}
void SSH::resize(int c, int r) {
    std::lock_guard<std::mutex> lock(mutex_);
    cols_ = c;
    rows_ = r;
}
void SSH::queue(Job job) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (files_.busy || state_ != State::Connected) {
        return;
    }
    cancelFile_ = false;
    files_.busy = true;
    files_.error.clear();
    files_.done = 0;
    files_.total = 0;
    jobs_.push_back(std::move(job));
}
void SSH::list(const std::string& path) {
    queue({Job::List, path, "", false});
}
void SSH::download(const std::string& remote, const std::string& local, bool overwrite) {
    queue({Job::Download, remote, local, overwrite});
}
void SSH::upload(const std::string& local, const std::string& remote, bool overwrite) {
    queue({Job::Upload, remote, local, overwrite});
}
void SSH::cancelFile() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!files_.busy) {
        return;
    }
    cancelFile_ = true;
    files_.status = "Cancelling... waiting for the current SFTP request";
}
SSH::Files SSH::files() {
    std::lock_guard<std::mutex> lock(mutex_);
    return files_;
}
void SSH::connectTCP(Connection& connection, const Profile& p) {
    auto host = p.proxyHost.empty() ? p.host : p.proxyHost;
    auto port = std::to_string(p.proxyHost.empty() ? p.port : p.proxyPort);
    setState(State::Connecting, "Resolving " + host);
    // Switch pthreads do not support detach; resolve inside the joinable SSH worker.
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    addrinfo* addresses = nullptr;
    int result = getaddrinfo(host.c_str(), port.c_str(), &hints, &addresses);
    if (result) {
        throw std::runtime_error("DNS lookup failed");
    }
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addressList(addresses, freeaddrinfo);
    connection.check();
    for (auto* a = addresses; a; a = a->ai_next) {
        connection.check();
        int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            close(fd);
            continue;
        }
        int result = connect(fd, a->ai_addr, a->ai_addrlen);
        if (result < 0 && errno != EINPROGRESS) {
            close(fd);
            continue;
        }
        connection.socket = fd;
        if (result < 0) {
            while (!waitSocket(fd, false, true)) {
                connection.check();
            }
            int error = 0;
            socklen_t len = sizeof(error);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) || error) {
                close(fd);
                connection.socket = -1;
                continue;
            }
        }
        break;
    }
    if (connection.socket < 0) {
        throw std::runtime_error("TCP connection failed");
    }
}
void SSH::connectProxy(Connection& connection, const Profile& p, std::string& password) {
    auto fd = connection.socket;
    setState(State::Connecting, "HTTP CONNECT...");
    auto request = connectRequest(p, password);
    size_t offset = 0;
    while (offset < request.size()) {
        connection.check();
        auto n = ::send(fd, request.data() + offset, request.size() - offset, 0);
        if (n > 0) {
            offset += size_t(n);
        } else if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)) {
            waitSocket(fd, false, true);
        } else {
            throw std::runtime_error("Proxy send failed");
        }
    }
    wipe(request);
    wipe(password);
    // Read only the header, leaving any SSH banner in the socket for libssh2.
    constexpr size_t proxyHeaderLimit = 16 * 1024;
    std::string header;
    while (header.size() < proxyHeaderLimit && (header.size() < 4 || header.compare(header.size() - 4, 4, "\r\n\r\n"))) {
        connection.check();
        char c;
        auto n = recv(fd, &c, 1, 0);
        if (n == 1) {
            header += c;
        } else if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)) {
            waitSocket(fd, true, false);
        } else {
            throw std::runtime_error("Proxy disconnected");
        }
    }
    if (header.size() >= proxyHeaderLimit || !proxySuccess(header)) {
        throw std::runtime_error("HTTP proxy rejected CONNECT (check auth / allowed ports)");
    }
}
void SSH::verifyHost(Connection& connection, const Profile& profile, const std::string& directory) {
    const auto key = hostKey(connection.session);
    std::unique_lock<std::mutex> hostLock(hostsMutex);
    KnownHosts hosts(connection.session, directory + "/known_hosts");
    const int check = hosts.check(profile, key);
    if (check == LIBSSH2_KNOWNHOST_CHECK_MATCH) {
        return;
    }
    const bool changed = check == LIBSSH2_KNOWNHOST_CHECK_MISMATCH;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        keyChanged_ = changed;
    }
    hostLock.unlock();
    std::string prompt = profile.host + ":" + std::to_string(profile.port) + "\nSHA256:" + key.fingerprint;
    if (changed) {
        prompt = "HOST KEY CHANGED! Verify server and update known_hosts on SD.\n" + prompt;
    }
    setState(State::Trust, prompt);
    {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] {
            return approval_ || cancel_;
        });
        if (cancel_ || approval_ != 1) {
            throw std::runtime_error("Server key not accepted");
        }
    }
    hostLock.lock();
    // Another tab may have saved a different host while this prompt was open.
    // Reload and recheck under the same lock before updating the file.
    hosts.reload();
    hosts.save(profile, key, changed);
}
void SSH::authenticate(Connection& connection, const Options& options) {
    const auto& p = options.profile;
    const auto& secret = options.secret;
    const auto& dir = options.directory;
    auto* session = connection.session;
    connection.deadline = Clock::now() + std::chrono::seconds(30);
    setState(State::Connecting, "Authenticating...");
    if (p.key.empty()) {
        connection.retry([&] {
            return libssh2_userauth_password(session, p.user.c_str(), secret.c_str());
        }, "Password authentication failed");
    } else {
        auto keyPath = dir + "/keys/" + p.key;
        connection.retry([&] {
            return libssh2_userauth_publickey_fromfile(session, p.user.c_str(), nullptr, keyPath.c_str(), secret.c_str());
        }, "Key authentication failed (check key format / passphrase)");
    }
}
void SSH::openShell(Connection& connection) {
    auto* session = connection.session;
    while (!(connection.channel = libssh2_channel_open_session(session))) {
        if (libssh2_session_last_errno(session) != LIBSSH2_ERROR_EAGAIN) {
            throw std::runtime_error(sessionError(session, "Open channel failed"));
        }
        connection.wait();
    }
    auto* channel = connection.channel;
    int cols, rows;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cols = cols_;
        rows = rows_;
        connection.cols = cols;
        connection.rows = rows;
    }
    connection.retry([&] {
        return libssh2_channel_request_pty_ex(channel, "xterm-256color", 14, nullptr, 0, cols, rows, 0, 0);
    }, "PTY failed");
    connection.retry([&] {
        return libssh2_channel_shell(channel);
    }, "Shell failed");
}
void SSH::resizeShell(Connection& connection) {
    int nextCols, nextRows;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        nextCols = cols_;
        nextRows = rows_;
    }
    if (!connection.resizingCols && (connection.cols != nextCols || connection.rows != nextRows)) {
        connection.resizingCols = nextCols;
        connection.resizingRows = nextRows;
    }
    if (connection.resizingCols) {
        int result = libssh2_channel_request_pty_size(connection.channel, connection.resizingCols, connection.resizingRows);
        if (!result) {
            connection.cols = connection.resizingCols;
            connection.rows = connection.resizingRows;
            connection.resizingCols = 0;
        } else if (result != LIBSSH2_ERROR_EAGAIN) {
            throw std::runtime_error("PTY resize failed");
        }
    }
}
void SSH::writeShell(Connection& connection) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connection.sent == connection.pending.size()) {
            connection.pending.clear();
            connection.pending.swap(outgoing_);
            connection.sent = 0;
            connection.lastSend = Clock::now();
        }
    }
    if (connection.sent < connection.pending.size()) {
        auto n = libssh2_channel_write(connection.channel, connection.pending.data() + connection.sent, connection.pending.size() - connection.sent);
        if (n > 0) {
            connection.sent += size_t(n);
            connection.lastSend = Clock::now();
        } else if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
            throw std::runtime_error("SSH write failed");
        }
        if (Clock::now() - connection.lastSend > std::chrono::seconds(30)) {
            throw std::runtime_error("SSH write timed out");
        }
    }
}
void SSH::readShell(Connection& connection) {
    constexpr size_t incomingLimit = 4 * 1024 * 1024;
    for (int stream = 0; stream < 2; ++stream) {
        char buffer[8192];
        auto n = libssh2_channel_read_ex(connection.channel, stream, buffer, sizeof(buffer));
        if (n > 0) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (incoming_.size() + size_t(n) > incomingLimit) {
                throw std::runtime_error("Terminal output buffer full");
            }
            incoming_.append(buffer, size_t(n));
        } else if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
            throw std::runtime_error("SSH read failed");
        }
    }
}
void SSH::runShell(Connection& connection) {
    constexpr int keepaliveSeconds = 15;
    libssh2_keepalive_config(connection.session, 1, keepaliveSeconds);
    auto keepaliveAt = Clock::now() + std::chrono::seconds(keepaliveSeconds);
    while (!cancel_) {
        resizeShell(connection);
        writeShell(connection);
        readShell(connection);
        if (libssh2_channel_eof(connection.channel)) {
            break;
        }
        if (Clock::now() >= keepaliveAt) {
            int seconds = keepaliveSeconds;
            int result = libssh2_keepalive_send(connection.session, &seconds);
            if (result && result != LIBSSH2_ERROR_EAGAIN) {
                throw std::runtime_error("SSH keepalive failed");
            }
            keepaliveAt = Clock::now() + std::chrono::seconds(std::max(1, seconds));
        }
        waitSocket(connection.socket, true, connection.sent < connection.pending.size(), 10);
    }
}
void SSH::run(Options options) {
    Secrets secrets{options.secret, options.proxyPassword};
    Connection connection(cancel_);
    try {
        connectTCP(connection, options.profile);
        if (!options.profile.proxyHost.empty()) {
            connectProxy(connection, options.profile, options.proxyPassword);
        }
        connection.session = libssh2_session_init();
        if (!connection.session) {
            throw std::runtime_error("SSH allocation failed");
        }
        libssh2_session_set_blocking(connection.session, 0);
        setState(State::Connecting, "SSH handshake...");
        connection.retry([&] {
            return libssh2_session_handshake(connection.session, connection.socket);
        }, "SSH handshake failed");
        verifyHost(connection, options.profile, options.directory);
        authenticate(connection, options);
        wipe(options.secret);
        if (mode_ == Mode::Files) {
            setState(State::Connecting, "Opening SFTP...");
            runFiles(connection.session, connection.socket);
            setState(State::Closed, "SFTP closed");
            return;
        }
        openShell(connection);
        setState(State::Connected, options.profile.user + "@" + options.profile.host);
        runShell(connection);
        setState(State::Closed, "Session closed");
    } catch (const std::exception& e) {
        setState(cancel_ ? State::Closed : State::Error, cancel_ ? "Cancelled" : e.what());
    }
}
}
