#ifndef MMRL_MMRL_H
#define MMRL_MMRL_H

#if defined(_WIN32) && defined(MMRL_BUILD_SHARED)
#define MMRL_API __declspec(dllexport)
#elif defined(_WIN32) && defined(MMRL_USE_SHARED)
#define MMRL_API __declspec(dllimport)
#else
#define MMRL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the bootstrap C ABI revision. No discovery APIs are available yet. */
MMRL_API unsigned int mmrl_abi_version(void);

#ifdef __cplusplus
}
#endif
#endif
