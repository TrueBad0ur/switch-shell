#include "ssh.hpp"
#include <libssh2.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace shell;
using Clock = std::chrono::steady_clock;
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
template<class F> void until(F f, SSH& ssh) {
    auto deadline = Clock::now() + std::chrono::seconds(40);
    while (!f()) {
        require(Clock::now() < deadline,"Test timeout: " + ssh.message());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
int main(int argc, char** argv) {
    try {
        require(argc == 3,"usage: ssh-test CASE DIR");
        require(!libssh2_init(0),"libssh2 init failed");
        std::string mode = argv[1], dir = argv[2];
        SSH ssh; Profile p; p.host = "127.0.0.1"; p.port = 2222; p.user = "tester";
        std::string secret = "test-password";
        if (mode == "key" || mode == "encrypted" || mode == "key-openssh" || mode == "ed25519" || mode == "ed25519-encrypted") {
            p.key = mode == "key" ? "id_rsa" : (mode == "encrypted" ? "id_rsa_encrypted" : "id_rsa_openssh");
            if (mode == "ed25519" || mode == "ed25519-encrypted") p.key = mode == "ed25519" ? "id_ed25519" : "id_ed25519_encrypted";
            secret = (mode == "encrypted" || mode == "ed25519-encrypted") ? "key-passphrase" : "";
        }
        if (mode == "auth-failure") secret = "wrong-password";
        if (mode == "proxy" || mode == "proxy-auth" || mode == "proxy-failure" || mode == "cancel") {
            p.proxyHost = "127.0.0.1";
            p.proxyPort = mode == "proxy" ? 2223 : (mode == "cancel" ? 2225 : 2224);
            p.host = "only-via-proxy.invalid";
            if (mode != "proxy") p.proxyUser = "proxy-user";
        }
        require(!ssh.send("ignored"), "Idle connection accepted input");
        ssh.start({p,secret,mode == "proxy-failure" ? "wrong" : "proxy-password",dir,80,24});
        if (mode == "cancel") {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            auto start = Clock::now(); ssh.stop();
            require(Clock::now()-start < std::chrono::seconds(2),"Cancellation blocked");
        } else {
            int trustPrompts = 0;
            const bool changedKey = mode == "mismatch" || mode == "mismatch-reject";
            const bool acceptTrust = mode != "reject" && mode != "mismatch-reject";
            until([&] {
                auto s = ssh.state();
                if (s == SSH::State::Trust) {
                    ++trustPrompts;
                    require(ssh.message().find("SHA256:") != std::string::npos,"No SHA256 fingerprint");
                    require(ssh.hostKeyChanged() == changedKey,"Wrong host key change flag: " + mode);
                    if (changedKey) require(ssh.message().find("HOST KEY CHANGED") != std::string::npos,"No host key change warning");
                    ssh.trust(acceptTrust);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
                return s == SSH::State::Connected || s == SSH::State::Error || s == SSH::State::Closed;
            },ssh);
            bool failure = mode == "reject" || mode == "mismatch-reject" || mode == "auth-failure" || mode == "proxy-failure";
            if (failure) {
                require(ssh.state() == SSH::State::Error,"Expected error: " + mode);
                if (mode == "reject" || mode == "mismatch-reject") require(ssh.message().find("not accepted") != std::string::npos,"Missing rejection error");
            } else {
                require(ssh.state() == SSH::State::Connected,"Connect failed: " + ssh.message());
                if (mode == "known") require(trustPrompts == 0,"Known host prompted again");
                if (changedKey) require(trustPrompts == 1,"Changed key did not prompt exactly once");
                require(!ssh.send(std::string(1024 * 1024 + 1, 'x')), "Oversized input accepted");
                std::string output;
                ssh.send("printf '\\123\\127\\111\\124\\103\\110\\137\\117\\113\\n'\r");
                until([&] { output += ssh.receive(); return output.find("SWITCH_OK") != std::string::npos; },ssh);
                ssh.resize(100,30);
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                output.clear(); ssh.send("stty size\r");
                until([&] { output += ssh.receive(); return output.find("30 100") != std::string::npos; },ssh);
                if (mode == "transfer") {
                    output.clear();
                    ssh.send("stty raw -echo; python3 -c 'import sys,hashlib; print(\"\\nREADY\",flush=True); d=sys.stdin.buffer.read(131072); print(hashlib.sha256(d).hexdigest(),flush=True)'\r");
                    // The marker must be on its own line, rather than in the echoed command.
                    until([&] { output += ssh.receive(); return output.find("\nREADY\n") != std::string::npos; },ssh);
                    ssh.send(std::string(131072,'x')); output.clear();
                    until([&] { output += ssh.receive(); return output.find("15601535eca4a38b7e31ad6494861121cb9f84ccf55d4beb6a707d4f7a87813d") != std::string::npos; },ssh);
                }
                ssh.stop();
                require(!ssh.send("ignored"), "Closed connection accepted input");
            }
        }
        std::cout << "PASS " << mode << '\n';
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
