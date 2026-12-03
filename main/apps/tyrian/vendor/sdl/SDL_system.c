#include "SDL_system.h"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "SDL_video.h"
#include "tyrian_host.h"

struct SDL_mutex {
    SemaphoreHandle_t handle;
};

void SDL_ClearError(void)
{
}

void SDL_Delay(Uint32 ms)
{
    if (tyrian_host_quit_requested()) {
        tyrian_host_soft_exit(0);
    }
    vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
}

char *SDL_GetError(void)
{
    return (char *)"";
}

int SDL_Init(Uint32 flags)
{
    if (flags & SDL_INIT_VIDEO) {
        SDL_InitSubSystem(SDL_INIT_VIDEO);
    }
    return 0;
}

void SDL_Quit(void)
{
}

void SDL_InitSD(void)
{
    /* Solana OS already mounts FAT at /sdcard. */
}

const SDL_version *SDL_Linked_Version(void)
{
    static SDL_version vers = { SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL };
    return &vers;
}

SDL_mutex *SDL_CreateMutex(void)
{
    SDL_mutex *m = calloc(1, sizeof(*m));
    if (m) {
        m->handle = xSemaphoreCreateMutex();
        if (!m->handle) {
            free(m);
            return NULL;
        }
    }
    return m;
}

void SDL_DestroyMutex(SDL_mutex *mutex)
{
    if (!mutex) {
        return;
    }
    if (mutex->handle) {
        vSemaphoreDelete(mutex->handle);
    }
    free(mutex);
}

int SDL_LockMutex(SDL_mutex *mutex)
{
    if (!mutex || !mutex->handle) {
        return -1;
    }
    return xSemaphoreTake(mutex->handle, portMAX_DELAY) == pdTRUE ? 0 : -1;
}

int SDL_UnlockMutex(SDL_mutex *mutex)
{
    if (!mutex || !mutex->handle) {
        return -1;
    }
    return xSemaphoreGive(mutex->handle) == pdTRUE ? 0 : -1;
}

char ***allocateTwoDimenArrayOnHeapUsingMalloc(int row, int col)
{
    char ***ptr = malloc((size_t)row * sizeof(*ptr) + (size_t)row * ((size_t)col * sizeof(**ptr)));
    if (!ptr) {
        return NULL;
    }
    char **data = (char **)(ptr + row);
    for (int i = 0; i < row; i++) {
        ptr[i] = data + i * col;
    }
    return ptr;
}
