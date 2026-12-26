#pragma once
#include <android/log.h>
#define RADIAL_LOG(level, ...) __android_log_print(ANDROID_LOG_##level, "RadialCommandMod", __VA_ARGS__)
