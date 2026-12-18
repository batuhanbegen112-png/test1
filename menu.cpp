#include <jni.h>
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <unistd.h>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <android/log.h>
#include "dobby.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "GOBMenu", __VA_ARGS__)
#define LIB_NAME "libil2cpp.so"

static constexpr uintptr_t RVA_UPDATE       = 0x27E6D10;
static constexpr uintptr_t RVA_READ_INPUT   = 0x27E70B4;
static constexpr uintptr_t RVA_SERVER_SPEED = 0x27E59FC;

static constexpr uintptr_t OFF_MOVE_SPEED = 0xB0;
static constexpr uintptr_t OFF_MAX_HSPEED = 0xB4;
static constexpr uintptr_t OFF_GRAVITY    = 0xB8;
static constexpr uintptr_t OFF_JUMP_SPEED = 0xBC;

static constexpr float FB_SPEED = 6.0f;
static constexpr float FB_JUMP  = 5.0f;
static constexpr float FB_GRAV  = -20.0f;

static volatile bool g_speed = false, g_jump = false, g_grav = false;
static volatile float g_speedMul = 2.5f, g_jumpMul = 2.0f, g_gravMul = 0.45f;

struct Field { float orig = 0.f; float last = 0.f; };
static Field fSpeed, fHSpeed, fGrav, fJump;

static uintptr_t g_base = 0;

static void* (*orig_Update)(void*, float) = nullptr;
static void* (*orig_ReadInput)(void*, void*, void*, void*) = nullptr;
static float (*orig_ServerSpeed)(void*) = nullptr;

static int cb_phdr(dl_phdr_info* info, size_t, void*) {
    if (info->dlpi_name && strstr(info->dlpi_name, LIB_NAME)) {
        g_base = (uintptr_t) info->dlpi_addr;
        return 1;
    }
    return 0;
}
static uintptr_t findBase() {
    g_base = 0;
    dl_iterate_phdr(cb_phdr, nullptr);
    return g_base;
}

static inline void applyOne(uintptr_t addr, Field& f, float fallback, float mult) {
    float cur = *(volatile float*) addr;
    if (!(cur > 0.f || cur < 0.f)) return;
    if (f.orig == 0.f || std::fabs(cur - f.last) > std::fabs(f.last) * 0.02f + 0.001f) {
        f.orig = (cur == 0.f) ? fallback : cur;
    }
    float v = f.orig * mult;
    f.last = v;
    *(volatile float*) addr = v;
}

static void applyFields(void* thiz) {
    if (!thiz) return;
    uintptr_t m = (uintptr_t) thiz;
    if (g_speed) { applyOne(m + OFF_MOVE_SPEED, fSpeed, FB_SPEED, g_speedMul);
                   applyOne(m + OFF_MAX_HSPEED, fHSpeed, FB_SPEED, g_speedMul); }
    if (g_jump)  applyOne(m + OFF_JUMP_SPEED, fJump, FB_JUMP, g_jumpMul);
    if (g_grav)  applyOne(m + OFF_GRAVITY, fGrav, FB_GRAV, g_gravMul);
}

static void* hook_Update(void* thiz, float dt) {
    applyFields(thiz);
    return orig_Update(thiz, dt);
}

static void* hook_ReadInput(void* thiz, void* a, void* b, void* c) {
    applyFields(thiz);
    return orig_ReadInput(thiz, a, b, c);
}

static float hook_ServerSpeed(void* thiz) {
    float v = orig_ServerSpeed(thiz);
    return g_speed ? v * g_speedMul : v;
}

static void* hookThread(void*) {
    while (!findBase()) usleep(100000);
    LOG("base = %p", (void*) g_base);
    if (DobbyHook((void*)(g_base + RVA_UPDATE), (void*) hook_Update, (void**) &orig_Update) != 0)
        LOG("Update hook FAIL");
    if (DobbyHook((void*)(g_base + RVA_READ_INPUT), (void*) hook_ReadInput, (void**) &orig_ReadInput) != 0)
        LOG("ReadLocalInput hook FAIL");
    if (DobbyHook((void*)(g_base + RVA_SERVER_SPEED), (void*) hook_ServerSpeed, (void**) &orig_ServerSpeed) != 0)
        LOG("ServerTopSpeed hook FAIL");
    return nullptr;
}

static void nSetFeature(JNIEnv*, jclass, jint id, jboolean on) {
    switch (id) {
        case 1: g_speed = on; break;
        case 2: g_jump  = on; break;
        case 9: g_grav  = on; break;
        default: break;
    }
}

extern "C" __attribute__((visibility("default")))
JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv((void**) &env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = env->FindClass("com/packline/modmenu/ModMenuService");
    if (c) {
        JNINativeMethod m[] = {{ "setFeature", "(IZ)V", (void*) nSetFeature }};
        env->RegisterNatives(c, m, 1);
        env->DeleteLocalRef(c);
    }
    pthread_t t;
    pthread_create(&t, nullptr, hookThread, nullptr);
    pthread_detach(t);
    return JNI_VERSION_1_6;
}
