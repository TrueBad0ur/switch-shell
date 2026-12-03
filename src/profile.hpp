#pragma once
#include <string>
#include <vector>

namespace shell {
struct Profile {
    std::string name = "New server", host, user, key;
    int port = 22;
    bool noPassphrase = false;
    std::string proxyHost, proxyUser;
    int proxyPort = 8080;
};
bool validHost(const std::string& value);
bool validPort(const std::string& value);
bool validKey(const std::string& value);
std::vector<Profile> loadProfiles(const std::string& path);
bool saveProfiles(const std::string& path, const std::vector<Profile>& profiles);
std::string base64(const std::string& value);
std::string connectRequest(const Profile& profile, const std::string& proxyPassword);
bool proxySuccess(const std::string& header);
}
