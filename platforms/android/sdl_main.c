// Android: SDL's activity loads the game's library and calls SDL_main in it (cmake/game_program.cmake). The game keeps
// its ordinary main(), written in C++; this file is C because C may call main.

// SDL_main.h without its renaming of main(), for SDL_SetMainReady.
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv);

__attribute__((visibility("default"))) int SDL_main(int argc, char **argv) {
    SDL_SetMainReady();
    // Landscape whatever the window's size: SDL would otherwise turn the screen to match it.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    // The app (GameActivity, ToolService) says where the game runs, as the desktop's launcher does with the working
    // folder of the game's process (its fonts are there), and where its output goes.
    const char *cwd = getenv("MHF_CWD");
    if (cwd != NULL && *cwd != '\0' && chdir(cwd) != 0) perror("chdir");
    const char *log = getenv("MHF_LOG");
    if (log != NULL && *log != '\0') {
        if (freopen(log, "w", stdout) != NULL) {
            setvbuf(stdout, NULL, _IOLBF, 0);
            dup2(fileno(stdout), fileno(stderr));
            setvbuf(stderr, NULL, _IONBF, 0);
        }
    }
    const int code = main(argc, argv);
    fflush(stdout);
    fflush(stderr);
    return code;
}
