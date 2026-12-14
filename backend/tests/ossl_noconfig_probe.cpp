/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A process of its own for test_openssl_noconfig.cpp: it starts OpenSSL the
 * way main() does (OpensslNoConfig.h), first thing, then asks for SHA-256.
 * The test runs it with a configuration file in its environment that would
 * make that request fail if it were read.
 *
 * Exit code: 0 SHA-256 found, 3 not found, 2 OpenSSL did not start.
 * On Windows, stdout holds the path of the libcrypto it loaded.
 */
#include "common/OpensslNoConfig.h"

#include <openssl/evp.h>

#include <cstdio>
#include <cwchar>

#ifdef _WIN32
#include <windows.h>
#endif

int main()
{
    if (!mw::opensslcfg::refuseConfigFile()) return 2;

#ifdef _WIN32
    // By name: the address of an imported function is a stub in this exe.
    HMODULE crypto = GetModuleHandleW(L"libcrypto-3-x64.dll");
    if (!crypto) crypto = GetModuleHandleW(L"libcrypto-3-arm64.dll");
    if (crypto) {
        wchar_t path[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameW(crypto, path, MAX_PATH);
        if (n > 0 && n < MAX_PATH) std::fwprintf(stdout, L"%ls\n", path);
    }
    std::fflush(stdout);
#endif

    EVP_MD* sha256 = EVP_MD_fetch(nullptr, "SHA256", nullptr);
    if (!sha256) return 3;
    EVP_MD_free(sha256);
    return 0;
}
