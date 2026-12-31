// Android: the on-screen touch controls (TouchControls.java) as a virtual SDL gamepad, in every game's library
// (cmake/game_program.cmake). The game and its menu then see one more controller, with the same bindings and menu
// navigation as a real one. It also carries the back buttons of handhelds such as the AYN Odin, which SDL's Android
// gamepads leave out, as the paddles.

#include "host/touch_buttons.hpp"

#include <SDL3/SDL.h>

#include <jni.h>

#include <mutex>
#include <string>
#include <vector>

// The game's menu is open (platforms/psp/frontend/psp_frontend.cpp): it takes touches itself, as the mouse. Weak, so a
// program without that menu links too.
extern "C" bool mhf_android_menu_open() __attribute__((weak));
// The game's camera follows the mouse's motion now: a finger's drag goes to it as that (same file, weak as well).
extern "C" bool mhf_android_mouse_look() __attribute__((weak));
// The game is of the PlayStation 2 (platforms/ps2/player.cpp): its controller has L2, R2, L3 and R3 too.
extern "C" bool mhf_android_ps2_pad() __attribute__((weak));
// The game is of the 3DS (platforms/3ds/runtime/play_main.cpp): its buttons are letters, and part of the window is its touch
// screen. Points are fractions of the window, from its top left.
extern "C" bool mhf_android_3ds_pad() __attribute__((weak));
extern "C" bool mhf_android_wiiu_pad() __attribute__((weak)); // the same for the Wii U and its GamePad (platforms/wiiu/runtime/play_host.cpp)
extern "C" bool mhf_android_touch_screen_at(float x, float y) __attribute__((weak));
extern "C" void mhf_android_touch_screen(float x, float y, bool down) __attribute__((weak));
// The menu's "Edit touch controls" was chosen since the last call.
extern "C" bool mhf_android_take_touch_edit() __attribute__((weak));

namespace {

std::mutex g_mutex;
SDL_Joystick *g_pad = nullptr;

// Buttons in SDL_GamepadButton order, south up to the left paddle: with every bit of the mask set, SDL maps virtual
// button i to gamepad button i (SDL_virtualjoystick.c).
constexpr int kButtons = SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 + 1;
constexpr int kAxes = SDL_GAMEPAD_AXIS_RIGHT_TRIGGER + 1; // both sticks and the triggers
constexpr int kLeftTrigger = kButtons, kRightTrigger = kButtons + 1; // their bits next to the buttons' (TouchArt.java)

SDL_Joystick *pad() {
    if (g_pad != nullptr) return g_pad;
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return nullptr; // the game has not opened its window yet
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = kAxes;
    desc.nbuttons = kButtons;
    desc.button_mask = (1u << kButtons) - 1u;
    desc.axis_mask = (1u << kAxes) - 1u;
    desc.name = "Touch controls";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    if (id == 0) return nullptr;
    g_pad = SDL_OpenJoystick(id);
    return g_pad;
}

Sint16 axis(float v) {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return static_cast<Sint16>(v * 32767.0f);
}

Sint16 trigger(bool down) { return down ? SDL_JOYSTICK_AXIS_MAX : SDL_JOYSTICK_AXIS_MIN; }

// One string for the Java side: a line for each.
jstring lines(JNIEnv *env, const std::vector<std::string> &list) {
    std::string all;
    for (const std::string &one : list) all += one + '\n';
    return env->NewStringUTF(all.c_str());
}

} // namespace

// buttons: bit i is SDL gamepad button i, and the triggers' after them. The sticks go from -1 to 1 (y down).
extern "C" JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeSetState(JNIEnv *, jclass, jint buttons,
                                                                                                 jfloat lx, jfloat ly, jfloat rx,
                                                                                                 jfloat ry) {
    std::lock_guard lock(g_mutex);
    SDL_Joystick *j = pad();
    if (j == nullptr) return;
    for (int i = 0; i < kButtons; ++i) SDL_SetJoystickVirtualButton(j, i, (buttons >> i) & 1);
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, axis(lx));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTY, axis(ly));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTX, axis(rx));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTY, axis(ry));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, trigger(((buttons >> kLeftTrigger) & 1) != 0));
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, trigger(((buttons >> kRightTrigger) & 1) != 0));
}

// Creates the pad as soon as the game's SDL is up (polled by the Java side), so that the game has opened it before the
// first press comes.
extern "C" JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeAttach(JNIEnv *, jclass) {
    std::lock_guard lock(g_mutex);
    (void)pad();
}

// The console whose buttons the controls have (TouchArt.java): 0 the PSP, 1 the PlayStation 2, 2 the 3DS, 3 the Wii U.
extern "C" JNIEXPORT jint JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeConsole(JNIEnv *, jclass) {
    if (mhf_android_ps2_pad != nullptr && mhf_android_ps2_pad()) return 1;
    if (mhf_android_wiiu_pad != nullptr && mhf_android_wiiu_pad()) return 3;
    return mhf_android_3ds_pad != nullptr && mhf_android_3ds_pad() ? 2 : 0;
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeTouchScreenAt(JNIEnv *, jclass, jfloat x,
                                                                                                           jfloat y) {
    return mhf_android_touch_screen_at != nullptr && mhf_android_touch_screen_at(x, y) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeTouchScreen(JNIEnv *, jclass, jfloat x, jfloat y,
                                                                                                    jboolean down) {
    if (mhf_android_touch_screen != nullptr) mhf_android_touch_screen(x, y, down == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeDragCamera(JNIEnv *, jclass) {
    return mhf_android_mouse_look != nullptr && mhf_android_mouse_look() ? JNI_TRUE : JNI_FALSE;
}

// A drag that turns the camera, as the motion of the mouse the game holds (SdlHost::set_relative_mouse).
extern "C" JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeDrag(JNIEnv *, jclass, jfloat dx, jfloat dy) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.xrel = dx;
    e.motion.yrel = dy;
    SDL_PushEvent(&e);
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeTakeEdit(JNIEnv *, jclass) {
    return mhf_android_take_touch_edit != nullptr && mhf_android_take_touch_edit() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeMenuShown(JNIEnv *, jclass) {
    return mhf_android_menu_open != nullptr && mhf_android_menu_open() ? JNI_TRUE : JNI_FALSE;
}

// The buttons that do an action: their names, what each does now (an empty line: nothing) and which are held.
extern "C" JNIEXPORT jstring JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeActionNames(JNIEnv *env, jclass) {
    return lines(env, mhf::host::TouchButtons::shared().names());
}

extern "C" JNIEXPORT jstring JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeActionLabels(JNIEnv *env, jclass) {
    return lines(env, mhf::host::TouchButtons::shared().labels());
}

extern "C" JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_TouchControls_nativeHoldAction(JNIEnv *, jclass, jint button,
                                                                                                   jboolean down) {
    if (button >= 0) mhf::host::TouchButtons::shared().hold(static_cast<std::size_t>(button), down == JNI_TRUE);
}
