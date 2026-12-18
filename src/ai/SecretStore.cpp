#include "ai/SecretStore.h"

#include <windows.h>
#include <wincred.h>
#include <wincrypt.h>

namespace tamado {

namespace {

constexpr wchar_t kCredTargetPrefix[] = L"Tamado/AiQuota/";

std::wstring BuildTargetName(const std::wstring& keyName) {
    return std::wstring(kCredTargetPrefix) + keyName;
}

} // namespace

bool WriteSecretToCredentialManager(const std::wstring& keyName, const std::string& secretUtf8) {
    if (keyName.empty()) return false;
    const std::wstring target = BuildTargetName(keyName);

    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(target.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(secretUtf8.size());
    cred.CredentialBlob = secretUtf8.empty()
                              ? nullptr
                              : reinterpret_cast<LPBYTE>(const_cast<char*>(secretUtf8.data()));
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&cred, 0) != FALSE;
}

bool ReadSecretFromCredentialManager(const std::wstring& keyName, std::string& outSecretUtf8) {
    outSecretUtf8.clear();
    if (keyName.empty()) return false;
    PCREDENTIALW cred = nullptr;
    const std::wstring target = BuildTargetName(keyName);
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) || !cred) {
        return false;
    }

    if (cred->CredentialBlob && cred->CredentialBlobSize > 0) {
        outSecretUtf8.assign(
            reinterpret_cast<const char*>(cred->CredentialBlob),
            static_cast<size_t>(cred->CredentialBlobSize));
    }
    SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
    CredFree(cred);
    return !outSecretUtf8.empty();
}

bool DeleteSecretFromCredentialManager(const std::wstring& keyName) {
    if (keyName.empty()) return false;
    return CredDeleteW(BuildTargetName(keyName).c_str(), CRED_TYPE_GENERIC, 0) != FALSE;
}

bool DpapiProtectUserSecret(const std::string& plainUtf8, std::string& outBlobBytes) {
    outBlobBytes.clear();
    DATA_BLOB inBlob{};
    inBlob.cbData = static_cast<DWORD>(plainUtf8.size());
    inBlob.pbData = plainUtf8.empty()
                        ? nullptr
                        : reinterpret_cast<BYTE*>(const_cast<char*>(plainUtf8.data()));

    DATA_BLOB outBlob{};
    // Строго область текущего пользователя (без CRYPTPROTECT_LOCAL_MACHINE)
    if (!CryptProtectData(&inBlob, L"Tamado", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }

    if (outBlob.pbData && outBlob.cbData > 0) {
        outBlobBytes.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    }
    LocalFree(outBlob.pbData);
    return !outBlobBytes.empty();
}

bool DpapiUnprotectUserSecret(const std::string& blobBytes, std::string& outPlainUtf8) {
    outPlainUtf8.clear();
    if (blobBytes.empty()) return false;

    DATA_BLOB inBlob{};
    inBlob.cbData = static_cast<DWORD>(blobBytes.size());
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blobBytes.data()));

    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }

    if (outBlob.pbData && outBlob.cbData > 0) {
        outPlainUtf8.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
        SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    }
    LocalFree(outBlob.pbData);
    return true;
}

} // namespace tamado
