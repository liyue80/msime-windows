#include "credential_text.h"
#include <cctype>
namespace CredentialText
{
namespace
{
bool IsAsciiSpace(unsigned char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}
} // namespace
std::string TrimSecret(const std::string &value)
{
    size_t begin = 0;
    while (begin < value.size() && IsAsciiSpace(static_cast<unsigned char>(value[begin])))
        ++begin;
    size_t end = value.size();
    while (end > begin && IsAsciiSpace(static_cast<unsigned char>(value[end - 1])))
        --end;
    return value.substr(begin, end - begin);
}
bool IsUsableSecret(const std::string &value)
{
    const std::string trimmed = TrimSecret(value);
    if (trimmed.empty())
        return false;
    if (trimmed.front() == '<' && trimmed.back() == '>')
        return false;
    return trimmed.find("FAKESECRET_") != 0;
}
} // namespace CredentialText
