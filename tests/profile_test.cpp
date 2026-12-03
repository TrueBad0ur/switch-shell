#include "profile.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <cerrno>
#include <sys/stat.h>

#ifdef PROFILE_SD
static bool failInstall = false;
extern "C" int __real_rename(const char*, const char*);
extern "C" int __wrap_rename(const char* from, const char* to) {
    struct stat info{};
    // Horizon refuses to rename onto an existing destination.
    if (!stat(to, &info)) { errno = EEXIST; return -1; }
    if (failInstall && std::string(from).find(".tmp") != std::string::npos) {
        failInstall = false; errno = EIO; return -1;
    }
    return __real_rename(from, to);
}
#endif

int main() {
    using namespace shell;
    assert(validHost("example.com") && validHost("::1"));
    assert(!validHost("server\r\nHeader: value") && !validHost("x/y"));
    assert(!validPort("0") && !validPort("65536") && validPort("22"));
    assert(validKey("id_ed25519") && !validKey("../private") && !validKey(".."));
    assert(base64("user:pass") == "dXNlcjpwYXNz");
    assert(base64("f") == "Zg==" && base64("fo") == "Zm8=" && base64("foo") == "Zm9v");
    Profile p; p.host = "::1"; p.user = "test"; p.proxyUser = "user";
    auto request = connectRequest(p, "pass");
    assert(request.find("CONNECT [::1]:22 HTTP/1.1\r\n") == 0);
    assert(request.find("Proxy-Authorization: Basic dXNlcjpwYXNz\r\n") != std::string::npos);
    assert(proxySuccess("HTTP/1.1 200 Connection established\r\n\r\n"));
    assert(!proxySuccess("HTTP/1.1 407 Proxy auth required\r\n\r\n"));
    assert(!proxySuccess("HTTP/1.1 2000 Bad\r\n\r\n"));
    const std::string path = "/tmp/switch-shell-profile-test.ini";
    std::remove(path.c_str());
    p.name = "Test"; p.proxyHost = "proxy.local";
    assert(saveProfiles(path, {p}));
    assert(loadProfiles(path)[0].key.empty());
    p.key = "id_rsa";
    p.noPassphrase = true;
    assert(saveProfiles(path, {p}));
    auto loaded = loadProfiles(path);
    assert(loaded.size() == 1 && loaded[0].host == "::1" && loaded[0].key == "id_rsa");
    assert(loaded[0].noPassphrase);
    std::ifstream file(path); std::string content((std::istreambuf_iterator<char>(file)), {});
    assert(content.find("\npassword=") == std::string::npos && content.find("\npassphrase=") == std::string::npos);
    file.close();
    p.name = "Edited";
    assert(saveProfiles(path, {p}));
    assert(loadProfiles(path)[0].name == "Edited");
#ifdef PROFILE_SD
    failInstall = true;
    p.name = "Must not replace previous profile on error";
    assert(!saveProfiles(path, {p}));
    assert(errno == EIO);
    assert(loadProfiles(path)[0].name == "Edited");
    // Simulate interruption between moving the old file aside and installing the new one.
    assert(__real_rename(path.c_str(), (path + ".bak").c_str()) == 0);
    assert(loadProfiles(path)[0].name == "Edited");
#endif
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
    std::remove((path + ".bak").c_str());
}
