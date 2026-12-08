#pragma once

#include <windows.h>

#include <cstddef>
#include <string>
#include <utility>

namespace fpsoverlay::win32 {

struct Win32Status {
    DWORD value = ERROR_SUCCESS;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return value == ERROR_SUCCESS;
    }
};

struct HResultStatus {
    HRESULT value = S_OK;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return SUCCEEDED(value);
    }
};

class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE value) noexcept : value_(value) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept
        : value_(std::exchange(other.value_, nullptr)) {}

    UniqueHandle& operator=(UniqueHandle&& other) noexcept
    {
        if (this != &other)
            reset(std::exchange(other.value_, nullptr));
        return *this;
    }

    [[nodiscard]] HANDLE get() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return value_ != nullptr && value_ != INVALID_HANDLE_VALUE;
    }

    void reset(HANDLE value = nullptr) noexcept
    {
        if (value_ == value)
            return;
        if (value_ != nullptr && value_ != INVALID_HANDLE_VALUE)
            CloseHandle(value_);
        value_ = value;
    }

    [[nodiscard]] HANDLE release() noexcept
    {
        return std::exchange(value_, nullptr);
    }

private:
    HANDLE value_ = nullptr;
};

class UniqueHKey {
public:
    UniqueHKey() = default;
    explicit UniqueHKey(HKEY value) noexcept : value_(value) {}
    ~UniqueHKey() { reset(); }

    UniqueHKey(const UniqueHKey&) = delete;
    UniqueHKey& operator=(const UniqueHKey&) = delete;

    UniqueHKey(UniqueHKey&& other) noexcept
        : value_(std::exchange(other.value_, nullptr)) {}

    UniqueHKey& operator=(UniqueHKey&& other) noexcept
    {
        if (this != &other)
            reset(std::exchange(other.value_, nullptr));
        return *this;
    }

    [[nodiscard]] HKEY get() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return value_ != nullptr;
    }

    void reset(HKEY value = nullptr) noexcept
    {
        if (value_ == value)
            return;
        if (value_ != nullptr)
            RegCloseKey(value_);
        value_ = value;
    }

    [[nodiscard]] HKEY release() noexcept
    {
        return std::exchange(value_, nullptr);
    }

private:
    HKEY value_ = nullptr;
};

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T* value) noexcept : value_(value) {}
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept
        : value_(std::exchange(other.value_, nullptr)) {}

    ComPtr& operator=(ComPtr&& other) noexcept
    {
        if (this != &other)
            reset(std::exchange(other.value_, nullptr));
        return *this;
    }

    [[nodiscard]] T* get() const noexcept { return value_; }
    [[nodiscard]] T* operator->() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return value_ != nullptr;
    }

    T** put() noexcept
    {
        reset();
        return &value_;
    }

    void reset(T* value = nullptr) noexcept
    {
        if (value_ == value)
            return;
        if (value_ != nullptr)
            value_->Release();
        value_ = value;
    }

    [[nodiscard]] T* release() noexcept
    {
        return std::exchange(value_, nullptr);
    }

private:
    T* value_ = nullptr;
};

class ScopedComApartment {
public:
    ScopedComApartment() = default;
    ~ScopedComApartment() { reset(); }

    ScopedComApartment(const ScopedComApartment&) = delete;
    ScopedComApartment& operator=(const ScopedComApartment&) = delete;

    HResultStatus initialize(DWORD model = COINIT_MULTITHREADED) noexcept;
    [[nodiscard]] bool usable() const noexcept;
    [[nodiscard]] bool ownsInitialization() const noexcept { return owns_; }
    [[nodiscard]] HRESULT result() const noexcept { return result_; }
    void reset() noexcept;

private:
    HRESULT result_ = CO_E_NOTINITIALIZED;
    bool attempted_ = false;
    bool owns_ = false;
};

enum class WmiObjectResult {
    Ready,
    TimedOut,
    Failed,
};

[[nodiscard]] bool IsAcceptedComSecurityResult(HRESULT result) noexcept;
[[nodiscard]] HResultStatus InitializeComSecurityForWmi() noexcept;
[[nodiscard]] WmiObjectResult ClassifyWmiObjectResult(
    HRESULT result, bool hasObject) noexcept;

[[nodiscard]] bool ValidateRegistryStringA(
    DWORD type, const char* data, DWORD actualBytes, DWORD capacity) noexcept;
[[nodiscard]] bool QueryRegistryStringA(
    HKEY key, const char* valueName, char* buffer, DWORD capacity) noexcept;

[[nodiscard]] std::wstring GetModuleFilePath(
    Win32Status* status = nullptr);
[[nodiscard]] bool CopyWideString(
    wchar_t* destination, size_t capacity, const wchar_t* source) noexcept;

}  // namespace fpsoverlay::win32
