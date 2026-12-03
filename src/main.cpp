#include "app.hpp"
#include <switch.h>
#include <libssh2.h>
#include <openssl/rand.h>
#include <sys/stat.h>

using namespace shell;
using namespace shell::ui;

int main(int, char**) {
    romfsInit();
    if (R_FAILED(socketInitializeDefault())) {
        return 1;
    }
    Result rngResult = csrngInitialize();
    if (R_SUCCEEDED(rngResult)) {
        std::array<unsigned char, 32> probe{};
        rngResult = csrngGetRandomBytes(probe.data(), probe.size());
        if (R_SUCCEEDED(rngResult) && RAND_bytes(probe.data(), int(probe.size())) != 1) {
            rngResult = MAKERESULT(Module_Libnx, LibnxError_IoError);
        }
        if (R_FAILED(rngResult)) {
            csrngExit();
        }
    }
    if (R_FAILED(rngResult)) {
        consoleInit(nullptr);
        printf("Cannot initialize secure random service: 0x%08x\nPress + to exit\n", rngResult);
        PadState pad;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad)&HidNpadButton_Plus) {
                break;
            }
            consoleUpdate(nullptr);
        }
        consoleExit(nullptr);
        socketExit();
        romfsExit();
        return 1;
    }
    if (libssh2_init(0)) {
        csrngExit();
        socketExit();
        romfsExit();
        return 1;
    }
    mkdir("sdmc:/switch", 0777);
    mkdir(directory.c_str(), 0777);
    mkdir((directory+"/keys").c_str(), 0777);
    mkdir((directory+"/downloads").c_str(), 0777);
    {
        Graphics graphics;
        if (!graphics.initialize()) {
            consoleInit(nullptr);
            printf("Switch Shell initialization failed: %s\n", SDL_GetError());
            printf("%s\nPress + to exit\n", TTF_GetError());
            PadState pad;
            padConfigureInput(1, HidNpadStyleSet_NpadStandard);
            padInitializeDefault(&pad);
            while (appletMainLoop()) {
                padUpdate(&pad);
                if (padGetButtonsDown(&pad)&HidNpadButton_Plus) {
                    break;
                }
                consoleUpdate(nullptr);
            }
            consoleExit(nullptr);
            return 1;
        }
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        PadState pad;
        padInitializeDefault(&pad);
        makeKeys();
        {
            App app;
            while (app.isRunning() && appletMainLoop()) {
                app.pump();
                padUpdate(&pad);
                app.buttons(padGetButtonsDown(&pad));
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (event.type == SDL_QUIT) {
                        app.quit();
                    }
                    if (event.type == SDL_FINGERDOWN) {
                        app.tap(int(event.tfinger.x*W), int(event.tfinger.y*H));
                    }
                    if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID) {
                        app.tap(event.button.x, event.button.y);
                    }
                    if (event.type == SDL_FINGERMOTION) {
                        app.move(int(event.tfinger.x*W), int(event.tfinger.y*H));
                    }
                    if (event.type == SDL_MOUSEMOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
                        app.move(event.motion.x, event.motion.y);
                    }
                    if (event.type == SDL_FINGERUP || event.type == SDL_MOUSEBUTTONUP) {
                        app.release();
                    }
                }
                app.draw();
                SDL_RenderPresent(renderer);
            }
        }
    }
    libssh2_exit();
    csrngExit();
    socketExit();
    romfsExit();
    return 0;
}
