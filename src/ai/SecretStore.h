#pragma once

#include <string>

namespace tamado {

bool WriteSecretToCredentialManager(const std::wstring& keyName, const std::string& secretUtf8);
bool ReadSecretFromCredentialManager(const std::wstring& keyName, std::string& outSecretUtf8);
bool DeleteSecretFromCredentialManager(const std::wstring& keyName);

bool DpapiProtectUserSecret(const std::string& plainUtf8, std::string& outBlobBytes);
bool DpapiUnprotectUserSecret(const std::string& blobBytes, std::string& outPlainUtf8);

} // namespace tamado
