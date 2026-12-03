#include "ssh.hpp"
#include <libssh2.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <sys/stat.h>
using namespace shell;
void require(bool ok,const std::string& message) { if (!ok) throw std::runtime_error(message); }
template<class F> void until(F operation) {
    auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while (!operation()) { require(std::chrono::steady_clock::now()<deadline,"Test timeout"); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
}
void connected(SSH& ssh) {
    until([&] {
        if (ssh.state() == SSH::State::Trust) ssh.trust(true);
        require(ssh.state() != SSH::State::Error,ssh.message());
        return ssh.state() == SSH::State::Connected;
    });
}
void complete(SSH& ssh,bool success=true) {
    until([&] { return !ssh.files().busy || ssh.state() == SSH::State::Error; });
    require(ssh.state()==SSH::State::Connected,ssh.message());
    require(success == ssh.files().error.empty(),ssh.files().error);
}
std::string read(const std::string& path) { std::ifstream f(path,std::ios::binary); return {(std::istreambuf_iterator<char>(f)),{}}; }
int main(int argc,char** argv) {
    try {
        require(argc==2,"usage: files-test DIR"); libssh2_init(0);
        std::string dir=argv[1], root="/home/tester/switch-shell-test", local=dir+"/payload", downloaded=dir+"/downloaded";
        Profile p; p.host="127.0.0.1"; p.port=2222; p.user="tester";
        std::string trustDir=dir+"/multi-trust"; mkdir(trustDir.c_str(),0755);
        Profile other=p; other.host="localhost";
        SSH a,b,files;
        a.start({p,"test-password","",trustDir,80,24});
        b.start({other,"test-password","",trustDir,100,30});
        until([&] {
            require(a.state()!=SSH::State::Error,a.message()); require(b.state()!=SSH::State::Error,b.message());
            return a.state()==SSH::State::Trust && b.state()==SSH::State::Trust;
        });
        a.trust(true); b.trust(true);
        connected(a); connected(b);
        auto known=read(trustDir+"/known_hosts");
        require(known.find("[127.0.0.1]:2222")!=std::string::npos && known.find("[localhost]:2222")!=std::string::npos,"Concurrent trust save lost a host");
        files.start({p,"test-password","",trustDir,80,24,SSH::Mode::Files});
        connected(a); connected(b); connected(files);
        a.send("printf '\\101\\137\\117\\113\\n'\r"); b.send("printf '\\102\\137\\117\\113\\n'\r");
        std::string first,second;
        until([&] { first+=a.receive(); second+=b.receive(); return first.find("A_OK")!=std::string::npos && second.find("B_OK")!=std::string::npos; });
        a.stop(); require(b.state()==SSH::State::Connected,"Closing one tab closed another");
        files.list(root); complete(files); require(files.files().path==root,"Canonical directory mismatch");
        std::string payload; for (int i=0;i<131072;++i) payload+=char(i%251);
        { std::ofstream f(local,std::ios::binary); f.write(payload.data(),payload.size()); }
        files.upload(local,root+"/space name.bin",false); complete(files);
        files.list(root); complete(files);
        bool found=false; for (auto& f:files.files().entries) if (f.name=="space name.bin" && f.size==payload.size()) found=true;
        require(found,"Uploaded file missing from listing");
        files.download(root+"/space name.bin",downloaded); complete(files); require(read(downloaded)==payload,"Download corrupted");
        files.upload(local,root+"/space name.bin",false); complete(files,false);
        payload="replacement payload"; payload.push_back('\0'); payload+="with binary";
        { std::ofstream f(local,std::ios::binary); f.write(payload.data(),payload.size()); }
        files.upload(local,root+"/space name.bin",true); complete(files);
        files.download(root+"/space name.bin",downloaded,true); complete(files); require(read(downloaded)==payload,"Overwrite corrupted");
        files.upload(local,root+"/space name.bin",true); files.cancelFile(); complete(files,false);
        files.download(root+"/space name.bin",downloaded,true); complete(files); require(read(downloaded)==payload,"Cancellation damaged destination");
        files.list(root+"/does-not-exist"); complete(files,false);
        files.list(root); complete(files);
        files.download(root+"/missing-file",downloaded); complete(files,false); require(read(downloaded)==payload,"Failed download damaged local file");
        require(b.state()==SSH::State::Connected,"File operation blocked terminal");
        std::cout << "PASS multiple sessions / SFTP listing, binary upload, download, overwrite, cancel, recovery\n";
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
