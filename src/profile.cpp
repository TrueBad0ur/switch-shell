#include "profile.hpp"
#include "storage.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace shell {
bool validHost(const std::string& v) {
    return !v.empty() && v.size() <= 253 && std::all_of(v.begin(), v.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '.' || c == '-' || c == ':' || c == '_';
    });
}
bool validPort(const std::string& v) {
    if (v.empty() || v.size() > 5 || v.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    int n = std::stoi(v);
    return n >= 1 && n <= 65535;
}
bool validKey(const std::string& v) {
    return v.empty() || (v != "." && v != ".." && v.size() < 128 &&
    std::all_of(v.begin(), v.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-' || c == '.';
    }));
}
std::vector<Profile> loadProfiles(const std::string& path) {
    if (!recoverFile(path)) {
        return {};
    }
    std::ifstream file(path);
    std::vector<Profile> result;
    Profile p;
    bool active = false;
    std::string line;
    auto append = [&] {
        if (active && validHost(p.host) && !p.user.empty() && validKey(p.key) &&
        (p.proxyHost.empty() || validHost(p.proxyHost))) {
            result.push_back(p);
        }
    };
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line == "[server]") {
            append();
            p = Profile{};
            active = true;
            continue;
        }
        auto pos = line.find('=');
        if (!active || pos == std::string::npos) {
            continue;
        }
        auto k = line.substr(0, pos), v = line.substr(pos + 1);
        if (k == "name") {
            p.name = v;
        } else if (k == "host") {
            p.host = v;
        } else if (k == "user") {
            p.user = v;
        } else if (k == "key") {
            p.key = v;
        } else if (k == "key_no_passphrase") {
            p.noPassphrase = v == "1";
        } else if (k == "port") {
            p.port = validPort(v) ? std::stoi(v) : 0;
        } else if (k == "proxy_host") {
            p.proxyHost = v;
        } else if (k == "proxy_port") {
            p.proxyPort = validPort(v) ? std::stoi(v) : 0;
        } else if (k == "proxy_user") {
            p.proxyUser = v;
        }
    }
    append();
    result.erase(std::remove_if(result.begin(), result.end(), [](const Profile& item) {
        return !item.port || (!item.proxyHost.empty() && !item.proxyPort);
    }), result.end());
    return result;
}
bool saveProfiles(const std::string& path, const std::vector<Profile>& profiles) {
    if (!recoverFile(path)) {
        return false;
    }
    const auto temp = path + ".tmp";
    std::ofstream f(temp, std::ios::trunc);
    auto clean = [](std::string s) {
        s.erase(std::remove_if(s.begin(), s.end(), [](char c) {
            return c == '\r' || c == '\n';
        }), s.end());
        return s;
    };
    for (const auto& p : profiles) {
        f << "[server]\nname=" << clean(p.name) << "\nhost=" << clean(p.host)
        << "\nport=" << p.port << "\nuser=" << clean(p.user) << "\nkey=" << clean(p.key)
        << "\nkey_no_passphrase=" << (p.noPassphrase ? 1 : 0)
        << "\nproxy_host=" << clean(p.proxyHost) << "\nproxy_port=" << p.proxyPort
        << "\nproxy_user=" << clean(p.proxyUser) << "\n\n";
    }
    f.close();
    if (f.fail()) {
        if (!errno) {
            errno = EIO;
        }
        return false;
    }
    return replaceFile(temp, path);
}
std::string base64(const std::string& s) {
    const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    unsigned value = 0;
    int bits = -6;
    for (unsigned char c : s) {
        value = (value << 8) | c;
        bits += 8;
        while (bits >= 0) {
            result += alphabet[(value >> bits) & 63];
            bits -= 6;
        }
    }
    if (bits > -6) {
        result += alphabet[((value << 8) >> (bits + 8)) & 63];
    }
    while (result.size() % 4) {
        result += '=';
    }
    return result;
}
std::string connectRequest(const Profile& p, const std::string& password) {
    if (!validHost(p.host)) {
        return {};
    }
    std::string host = p.host.find(':') == std::string::npos ? p.host : "[" + p.host + "]";
    auto authority = host + ":" + std::to_string(p.port);
    std::string result = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n";
    if (!p.proxyUser.empty()) {
        result += "Proxy-Authorization: Basic " + base64(p.proxyUser + ":" + password) + "\r\n";
    }
    return result + "\r\n";
}
bool proxySuccess(const std::string& header) {
    return (header.compare(0, 9, "HTTP/1.0 ") == 0 || header.compare(0, 9, "HTTP/1.1 ") == 0) &&
    header.size() >= 13 && header[9] == '2' && std::isdigit(static_cast<unsigned char>(header[10])) &&
    std::isdigit(static_cast<unsigned char>(header[11])) && (header[12] == ' ' || header[12] == '\r');
}
}
