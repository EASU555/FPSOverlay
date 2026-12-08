#pragma once
#include <windows.h>
#include <sddl.h>
#include <cmath>
#include <cstdint>
#include "FeatureContext.h"

namespace BrimDeckTelemetry {
struct alignas(8) Snapshot {
    volatile LONG sequence;
    uint32_t version;
    uint32_t flags;
    uint32_t processId;
    uint64_t timestamp;
    float fps, cpuTemp, gpuTemp, cpuPower, gpuPower, systemPower;
};
static_assert(sizeof(Snapshot) == 48);

class Publisher {
    HANDLE mapping_ = nullptr;
    Snapshot* view_ = nullptr;
    ULONGLONG last_ = 0;
public:
    ~Publisher() { Close(); }
    void Close() {
        if (view_) UnmapViewOfFile(view_);
        if (mapping_) CloseHandle(mapping_);
        view_ = nullptr; mapping_ = nullptr;
    }
    void Update(const FeatureContext& c) {
        const ULONGLONG now = GetTickCount64();
        if (last_ && now >= last_ && now - last_ < 1000) return;
        last_ = now;
        if (!view_) {
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    L"D:P(A;;GR;;;AU)(A;;GA;;;SY)(A;;GA;;;OW)S:(ML;;NW;;;LW)",
                    SDDL_REVISION_1, &descriptor, nullptr)) return;
            SECURITY_ATTRIBUTES attributes = { sizeof(attributes), descriptor, FALSE };
            SetLastError(ERROR_SUCCESS);
            mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE,
                                           0, sizeof(Snapshot), L"Local\\FPSOverlay.Telemetry.v1");
            const DWORD status = GetLastError();
            LocalFree(descriptor);
            if (!mapping_) return;
            if (status == ERROR_ALREADY_EXISTS) { Close(); return; }
            view_ = static_cast<Snapshot*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, sizeof(Snapshot)));
            if (!view_) { Close(); return; }
        }
        auto valid = [](float v, bool available) { return available && std::isfinite(v) && v > 0; };
        uint32_t flags = 0;
        if (valid(c.fps, c.gameProcessId != 0)) flags |= 1;
        if (valid(c.cpuTempC, c.hasCpuTemp && !c.hardwareSensorDataStale)) flags |= 2;
        if (valid(c.gpuTempC, c.hasGpuTemp && !c.hardwareSensorDataStale)) flags |= 4;
        if (valid(c.cpuPackagePowerW, c.hasCpuPackagePower && !c.hardwareSensorDataStale)) flags |= 8;
        if (valid(c.gpuPowerW, c.hasGpuPower && !c.hardwareSensorDataStale)) flags |= 16;
        if (valid(c.estimatedSystemPowerW, c.hasEstimatedSystemPower)) flags |= 32;
        if ((flags & 32) && c.systemPowerEstimated) flags |= 64;
        InterlockedIncrement(&view_->sequence);
        MemoryBarrier();
        view_->version = 1; view_->flags = flags; view_->processId = c.gameProcessId;
        view_->timestamp = now;
        view_->fps = c.fps; view_->cpuTemp = c.cpuTempC; view_->gpuTemp = c.gpuTempC;
        view_->cpuPower = c.cpuPackagePowerW; view_->gpuPower = c.gpuPowerW;
        view_->systemPower = c.estimatedSystemPowerW;
        MemoryBarrier();
        InterlockedIncrement(&view_->sequence);
    }
};
}
