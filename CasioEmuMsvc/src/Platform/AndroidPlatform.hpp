#pragma once
#ifdef __ANDROID__
#include <jni.h>
#include <filesystem>
#include <string>

namespace casioemu::android {
// Native threads use a scoped JVM attachment; the application's class
// loader is captured from JNI_OnLoad rather than FindClass on a worker.
JNIEnv* Env();
jclass GameClass(JNIEnv*);
void Vibrate(unsigned milliseconds);
std::string PickShortcutIcon();
bool CreateShortcut(const std::filesystem::path& model,const std::string& name,const std::string& icon);
const std::filesystem::path& PluginsDirectory();
}
#endif
