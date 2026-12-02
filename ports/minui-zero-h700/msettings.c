#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static struct {
    void (*init)(void);
    void (*quit)(void);
    int (*get_volume)(void);
    void (*set_volume)(int);
    void (*set_raw_volume)(int);
    int (*get_brightness)(void);
    void (*set_brightness)(int);
    void (*set_raw_brightness)(int);
    int (*get_night_alpha)(void);
} zero;

static pthread_mutex_t audio_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t input_thread;
static int thread_started;
static int speaker_ready;
static atomic_int initialized;

void InitSettings(void);

static int resolve_settings(void) {
    // Use the firmware's existing mixer code. DEEPBIND also keeps its own
    // internal SetVolume -> SetRawVolume calls local to that library.
    void *lib = dlopen("/mnt/mmc/.system/h700/lib/libmsettings.so",
                     RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
    if (!lib) {
        fprintf(stderr, "MinUI Zero settings library: %s\n", dlerror());
        return 0;
    }
    zero.init = dlsym(lib, "InitSettings");
    zero.quit = dlsym(lib, "QuitSettings");
    zero.get_volume = dlsym(lib, "GetVolume");
    zero.set_volume = dlsym(lib, "SetVolume");
    zero.set_raw_volume = dlsym(lib, "SetRawVolume");
    zero.get_brightness = dlsym(lib, "GetBrightness");
    zero.set_brightness = dlsym(lib, "SetBrightness");
    zero.set_raw_brightness = dlsym(lib, "SetRawBrightness");
    zero.get_night_alpha = dlsym(lib, "GetNightAlpha");
    if (!zero.init || !zero.quit || !zero.get_volume || !zero.set_volume ||
        !zero.set_raw_volume || !zero.get_brightness || !zero.set_brightness ||
        !zero.set_raw_brightness || zero.init == InitSettings) {
        fprintf(stderr, "MinUI Zero settings library has an unexpected interface\n");
        memset(&zero, 0, sizeof(zero));
        dlclose(lib);
        return 0;
    }
    return 1;
}

// On the RG35XX Plus, BTN_TL2 is the physical Menu button. KEY_GOTO is
// a synthetic pulse at release and must not act as the modifier.
static int has_key(const unsigned char *keys, unsigned int code) {
    return keys[code / 8] & (1U << (code % 8));
}

static int supports_controls(int fd) {
    unsigned char keys[(KEY_MAX + 8) / 8] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0) return 0;
    return has_key(keys, KEY_VOLUMEUP) || has_key(keys, KEY_VOLUMEDOWN) ||
           has_key(keys, BTN_TL2);
}

static int menu_is_held(const struct pollfd *inputs, size_t count) {
    unsigned char keys[(KEY_MAX + 8) / 8];
    for (size_t i = 0; i < count; ++i) {
        memset(keys, 0, sizeof(keys));
        if (ioctl(inputs[i].fd, EVIOCGKEY(sizeof(keys)), keys) >= 0 && has_key(keys, BTN_TL2))
            return 1;
    }
    return 0;
}

static void *watch_controls(void *unused) {
    (void)unused;
    struct pollfd inputs[32];
    size_t count = 0;
    for (unsigned int i = 0; i < 32; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%u", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (supports_controls(fd)) inputs[count++] = (struct pollfd){fd, POLLIN, 0};
        else close(fd);
    }
    fprintf(stderr, "MinUI Zero volume and brightness controls: %zu input device(s)\n", count);
    // The Plus may report the same press on both input nodes.
    uint64_t last_time[2] = {0, 0};
    size_t last_source[2] = {0, 0};
    while (count && atomic_load(&initialized)) {
        if (poll(inputs, count, 100) <= 0) continue;
        for (size_t i = 0; i < count; ++i) {
            if (!(inputs[i].revents & POLLIN)) continue;
            struct input_event event;
            while (read(inputs[i].fd, &event, sizeof(event)) == sizeof(event)) {
                if (event.type != EV_KEY || event.value == 0) continue;
                if (event.code != KEY_VOLUMEUP && event.code != KEY_VOLUMEDOWN) continue;
                size_t key = event.code == KEY_VOLUMEUP ? 0U : 1U;
                uint64_t when = (uint64_t)event.time.tv_sec * 1000000U + event.time.tv_usec;
                uint64_t delta = when > last_time[key] ? when - last_time[key] : last_time[key] - when;
                if (last_time[key] && last_source[key] != i && delta < 30000U) continue;
                last_time[key] = when;
                last_source[key] = i;
                int direction = key == 0 ? 1 : -1;
                if (menu_is_held(inputs, count)) {
                    pthread_mutex_lock(&brightness_lock);
                    zero.set_brightness(zero.get_brightness() + direction);
                    pthread_mutex_unlock(&brightness_lock);
                } else {
                    pthread_mutex_lock(&audio_lock);
                    zero.set_volume(zero.get_volume() + direction);
                    pthread_mutex_unlock(&audio_lock);
                }
            }
        }
    }
    for (size_t i = 0; i < count; ++i) close(inputs[i].fd);
    return NULL;
}

void InitSettings(void) {
    if (!resolve_settings()) return;
    zero.init();
    atomic_store(&initialized, 1);
    fprintf(stderr, "MinUI Zero mixer initial volume: %d/20\n", zero.get_volume());
    thread_started = pthread_create(&input_thread, NULL, watch_controls, NULL) == 0;
    if (!thread_started) fprintf(stderr, "Could not start MinUI Zero volume and brightness controls\n");
}

int InitializedSettings(void) { return atomic_load(&initialized); }

void QuitSettings(void) {
    atomic_store(&initialized, 0);
    if (thread_started) pthread_join(input_thread, NULL);
    if (zero.quit) zero.quit();
}

int GetVolume(void) {
    pthread_mutex_lock(&audio_lock);
    int value = zero.get_volume ? zero.get_volume() : 10;
    pthread_mutex_unlock(&audio_lock);
    return value;
}

static void restore_speaker_output(void) {
    // The original Pak set lineout gain alongside digital volume. Restore the
    // Zero image's codec baseline once, after SDL has opened its PCM device.
    int result = system("/opt/minui-zero/zero-codec set 0 'lineout volume' 31 || "
                        "amixer -c 0 -q cset name='lineout volume' 31");
    int speaker = system("/opt/minui-zero/zero-codec set 0 'SPK Switch' 1 || "
                         "amixer -c 0 -q sset SPK on");
    int lineout = system("/opt/minui-zero/zero-codec set 0 'LINEOUT Switch' 1 || "
                         "amixer -c 0 -q sset LINEOUT on");
    fprintf(stderr, "MinUI Zero speaker output: lineout=%d speaker=%d switch=%d\n",
            result, speaker, lineout);
}

void SetVolume(int value) {
    pthread_mutex_lock(&audio_lock);
    if (zero.set_volume) {
        if (!speaker_ready) {
            restore_speaker_output();
            speaker_ready = 1;
        }
        zero.set_volume(value);
    }
    pthread_mutex_unlock(&audio_lock);
}

void SetRawVolume(int value) {
    pthread_mutex_lock(&audio_lock);
    if (zero.set_raw_volume) zero.set_raw_volume(value);
    pthread_mutex_unlock(&audio_lock);
}

int GetBrightness(void) {
    pthread_mutex_lock(&brightness_lock);
    int value = zero.get_brightness ? zero.get_brightness() : 5;
    pthread_mutex_unlock(&brightness_lock);
    return value;
}

void SetBrightness(int value) {
    pthread_mutex_lock(&brightness_lock);
    if (zero.set_brightness) zero.set_brightness(value);
    pthread_mutex_unlock(&brightness_lock);
}

void SetRawBrightness(int value) {
    pthread_mutex_lock(&brightness_lock);
    if (zero.set_raw_brightness) zero.set_raw_brightness(value);
    pthread_mutex_unlock(&brightness_lock);
}

int GetNightAlpha(void) {
    pthread_mutex_lock(&brightness_lock);
    int alpha = zero.get_night_alpha ? zero.get_night_alpha() : 255;
    pthread_mutex_unlock(&brightness_lock);
    return alpha;
}
int GetAudioSink(void) { return 0; }
int GetColortemp(void) { return 20; }
int GetHDMI(void) { return 0; }
void SetHDMI(int value) { (void)value; }

// NextUI ignores "ANBERNIC-keys" in SDL because it already reads that pad
// via evdev. Zero's kernel calls the same pad "muOS-Keys" instead.
struct _SDL_Joystick;
struct _SDL_Joystick *SDL_JoystickOpen(int index) {
    const char *(*name_at)(int) = dlsym(RTLD_NEXT, "SDL_JoystickNameForIndex");
    struct _SDL_Joystick *(*open_at)(int) = dlsym(RTLD_NEXT, "SDL_JoystickOpen");
    const char *name = name_at ? name_at(index) : NULL;
    if (name && strcmp(name, "muOS-Keys") == 0) {
        fprintf(stderr, "MinUI Zero controls: using evdev for muOS-Keys\n");
        return NULL;
    }
    return open_at ? open_at(index) : NULL;
}
