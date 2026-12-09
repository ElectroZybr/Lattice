#pragma once

#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(MESSAGES_BUILDING_LIBRARY)
#define LT_MESSAGES __declspec(dllexport)
#else
#define LT_MESSAGES __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define LT_MESSAGES __attribute__((visibility("default")))
#else
#define LT_MESSAGES
#endif
