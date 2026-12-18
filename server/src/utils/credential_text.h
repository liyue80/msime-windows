#pragma once
#include <string>
namespace CredentialText
{
std::string TrimSecret(const std::string &value);
bool IsUsableSecret(const std::string &value);
} // namespace CredentialText
