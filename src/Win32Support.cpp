#include "Win32Support.h"

#include <wbemidl.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <vector>

namespace fpsoverlay::win32 {

HResultStatus ScopedComApartment::initialize(DWORD model) noexcept
{
    if (attempted_)
        return {result_};

    attempted_ = true;
    result_ = CoInitializeEx(nullptr, model);
    owns_ = SUCCEEDED(result_);
    return {result_};
}

bool ScopedComApartment::usable() const noexcept
{
    return attempted_ && (SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE);
}

void ScopedComApartment::reset() noexcept
{
    if (owns_)
        CoUninitialize();
    result_ = CO_E_NOTINITIALIZED;
    attempted_ = false;
    owns_ = false;
}

bool IsAcceptedComSecurityResult(HRESULT result) noexcept
{
    return SUCCEEDED(result) || result == RPC_E_TOO_LATE;
}

HResultStatus InitializeComSecurityForWmi() noexcept
{
    return {CoInitializeSecurity(
        nullptr, -1, nullptr, nullptr,
        RPC_C_AUTHN_LEVEL_DEFAULT,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr, EOAC_NONE, nullptr)};
}

WmiObjectResult ClassifyWmiObjectResult(
    HRESULT result, bool hasObject) noexcept
{
    const auto numericResult = static_cast<std::uint32_t>(result);
    const auto numericTimeout = static_cast<std::uint32_t>(WBEM_S_TIMEDOUT);
    if (numericResult == numericTimeout)
        return WmiObjectResult::TimedOut;
    if (SUCCEEDED(result) && hasObject)
        return WmiObjectResult::Ready;
    return WmiObjectResult::Failed;
}

bool ValidateRegistryStringA(
    DWORD type, const char* data, DWORD actualBytes, DWORD capacity) noexcept
{
    if (data == nullptr || capacity == 0 || actualBytes == 0 ||
        actualBytes > capacity ||
        (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return false;
    }
    return data[actualBytes - 1] == '\0';
}

bool QueryRegistryStringA(
    HKEY key, const char* valueName, char* buffer, DWORD capacity) noexcept
{
    if (key == nullptr || buffer == nullptr || capacity == 0)
        return false;

    buffer[0] = '\0';
    DWORD actualBytes = capacity;
    DWORD type = REG_NONE;
    const LSTATUS result = RegQueryValueExA(
        key, valueName, nullptr, &type,
        reinterpret_cast<LPBYTE>(buffer), &actualBytes);
    if (result != ERROR_SUCCESS ||
        !ValidateRegistryStringA(type, buffer, actualBytes, capacity)) {
        buffer[0] = '\0';
        buffer[capacity - 1] = '\0';
        return false;
    }
    return buffer[0] != '\0';
}

std::wstring GetModuleFilePath(Win32Status* status)
{
    if (status != nullptr)
        status->value = ERROR_SUCCESS;

    constexpr DWORD kMaximumPathCharacters = 32768;
    DWORD capacity = MAX_PATH;
    while (capacity <= kMaximumPathCharacters) {
        std::vector<wchar_t> buffer(capacity, L'\0');
        SetLastError(ERROR_SUCCESS);
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), capacity);
        if (length == 0) {
            if (status != nullptr)
                status->value = GetLastError();
            return {};
        }
        if (length < capacity) {
            buffer.resize(length);
            return std::wstring(buffer.begin(), buffer.end());
        }
        if (capacity == kMaximumPathCharacters)
            break;
        capacity = (std::min)(capacity * 2, kMaximumPathCharacters);
    }

    if (status != nullptr)
        status->value = ERROR_INSUFFICIENT_BUFFER;
    return {};
}

bool CopyWideString(
    wchar_t* destination, size_t capacity, const wchar_t* source) noexcept
{
    if (destination == nullptr || capacity == 0)
        return false;
    destination[0] = L'\0';
    if (source == nullptr)
        return false;

    size_t length = 0;
    while (length < capacity && source[length] != L'\0')
        ++length;
    const bool fits = length < capacity;
    const size_t copyLength = fits ? length : capacity - 1;
    if (copyLength != 0)
        std::wmemcpy(destination, source, copyLength);
    destination[copyLength] = L'\0';
    return fits;
}

}  // namespace fpsoverlay::win32
