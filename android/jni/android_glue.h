// Berry Burst Radio for Android: what the JNI bridge gives the platform code.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <jni.h>
#include <string>

namespace wd {
void androidSetPaths(const std::string& dataDir, const std::string& musicDir, const std::string& country);
void androidInitJava(JavaVM* vm, JNIEnv* env, jclass netClass);
}  // namespace wd
