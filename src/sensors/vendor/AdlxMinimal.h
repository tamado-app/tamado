// Minimal subset of the AMD ADLX SDK headers needed to read the GPU temperature:
// SDK/Include/ADLXDefines.h, ADLX.h, ICollections.h, ISystem.h, IPerformanceMonitoring.h
// from https://github.com/GPUOpen-LibrariesAndSDKs/ADLX (SDK version 2.0.0.125).
//
// Copyright Advanced Micro Devices, Inc. All rights reserved.
// SPDX-License-Identifier: MIT (full text: THIRD_PARTY_LICENSES.txt)
//
// The vtable of every interface is the ABI: each class below repeats the SDK's virtual methods in the
// SDK's exact order up to the last method Tamado calls (later methods are simply not declared).
// Parameter types Tamado never passes are reduced to `int` / opaque pointers of the same size.
#pragma once

#include <cstdint>
#include <cwchar>

namespace adlx_min {

typedef int64_t adlx_int64;
typedef uint64_t adlx_uint64;
typedef int32_t adlx_int;
typedef uint32_t adlx_uint;
typedef long adlx_long;
typedef double adlx_double;
typedef bool adlx_bool;  // C++ build of the SDK

#define ADLX_MIN_STD_CALL __stdcall
#define ADLX_MIN_CDECL_CALL __cdecl
#define ADLX_MIN_NO_VTABLE __declspec(novtable)

enum ADLX_RESULT : int {
    ADLX_OK = 0,
    ADLX_ALREADY_ENABLED = 1,
    ADLX_ALREADY_INITIALIZED = 2,
};

inline bool AdlxSucceeded(ADLX_RESULT r) {
    return r == ADLX_OK || r == ADLX_ALREADY_ENABLED || r == ADLX_ALREADY_INITIALIZED;
}

// ADLX_MAKE_FULL_VER and the SDK version these declarations were taken from.
constexpr adlx_uint64 AdlxMakeFullVersion(adlx_uint64 major, adlx_uint64 minor, adlx_uint64 release, adlx_uint64 build) {
    return (major << 48ull) | (minor << 32ull) | (release << 16ull) | build;
}
constexpr adlx_uint64 kAdlxHeaderFullVersion = AdlxMakeFullVersion(2, 0, 0, 125);

constexpr wchar_t kAdlxDllName[] = L"amdadlx64.dll";
constexpr char kAdlxQueryFullVersionName[] = "ADLXQueryFullVersion";
constexpr char kAdlxInitializeName[] = "ADLXInitialize";
constexpr char kAdlxTerminateName[] = "ADLXTerminate";

// ADLXDefines.h: all ref-counted interfaces derive from IADLXInterface.
class ADLX_MIN_NO_VTABLE IADLXInterface {
public:
    virtual adlx_long ADLX_MIN_STD_CALL Acquire() = 0;
    virtual adlx_long ADLX_MIN_STD_CALL Release() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL QueryInterface(const wchar_t* interfaceId, void** ppInterface) = 0;
};

// ICollections.h
class ADLX_MIN_NO_VTABLE IADLXList : public IADLXInterface {
public:
    virtual adlx_uint ADLX_MIN_STD_CALL Size() = 0;
    virtual adlx_bool ADLX_MIN_STD_CALL Empty() = 0;
    virtual adlx_uint ADLX_MIN_STD_CALL Begin() = 0;
    virtual adlx_uint ADLX_MIN_STD_CALL End() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL At(const adlx_uint location, IADLXInterface** ppItem) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Clear() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Remove_Back() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Add_Back(IADLXInterface* pItem) = 0;
};

// ISystem.h
class ADLX_MIN_NO_VTABLE IADLXGPU : public IADLXInterface {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL VendorId(const char** vendorId) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL ASICFamilyType(int* asicFamilyType) const = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Type(int* gpuType) const = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL IsExternal(adlx_bool* isExternal) const = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Name(const char** name) const = 0;
};

class ADLX_MIN_NO_VTABLE IADLXGPUList : public IADLXList {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL At(const adlx_uint location, IADLXGPU** ppItem) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Add_Back(IADLXGPU* pItem) = 0;
};

class IADLXPerformanceMonitoringServices;

// Not ref-counted: owned by ADLX until ADLXTerminate.
class ADLX_MIN_NO_VTABLE IADLXSystem {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL HybridGraphicsType(int* hgType) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetGPUs(IADLXGPUList** ppGPUs) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL QueryInterface(const wchar_t* interfaceId, void** ppInterface) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetDisplaysServices(void** ppDispServices) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetDesktopsServices(void** ppDeskServices) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetGPUsChangedHandling(void** ppGPUsChangedHandling) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL EnableLog(int mode, int severity, void* pLogger, const wchar_t* fileName) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL Get3DSettingsServices(void** pp3DSettingsServices) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetGPUTuningServices(void** ppGPUTuningServices) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetPerformanceMonitoringServices(
        IADLXPerformanceMonitoringServices** ppPerformanceMonitoringServices) = 0;
};

// IPerformanceMonitoring.h
class ADLX_MIN_NO_VTABLE IADLXGPUMetricsSupport : public IADLXInterface {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL IsSupportedGPUUsage(adlx_bool* supported) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL IsSupportedGPUClockSpeed(adlx_bool* supported) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL IsSupportedGPUVRAMClockSpeed(adlx_bool* supported) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL IsSupportedGPUTemperature(adlx_bool* supported) = 0;
};

class ADLX_MIN_NO_VTABLE IADLXGPUMetrics : public IADLXInterface {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL TimeStamp(adlx_int64* ms) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GPUUsage(adlx_double* data) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GPUClockSpeed(adlx_int* data) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GPUVRAMClockSpeed(adlx_int* data) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GPUTemperature(adlx_double* data) = 0;
};

class ADLX_MIN_NO_VTABLE IADLXPerformanceMonitoringServices : public IADLXInterface {
public:
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetSamplingIntervalRange(void* range) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL SetSamplingInterval(adlx_int askedIntervalMs) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetSamplingInterval(adlx_int* intervalMs) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetMaxPerformanceMetricsHistorySizeRange(void* range) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL SetMaxPerformanceMetricsHistorySize(adlx_int sizeSec) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetMaxPerformanceMetricsHistorySize(adlx_int* sizeSec) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL ClearPerformanceMetricsHistory() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetCurrentPerformanceMetricsHistorySize(adlx_int* sizeSec) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL StartPerformanceMetricsTracking() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL StopPerformanceMetricsTracking() = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetAllMetricsHistory(adlx_int startMs, adlx_int stopMs, void** ppMetricsList) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetGPUMetricsHistory(IADLXGPU* pGPU, adlx_int startMs, adlx_int stopMs, void** ppMetricsList) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetSystemMetricsHistory(adlx_int startMs, adlx_int stopMs, void** ppMetricsList) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetFPSHistory(adlx_int startMs, adlx_int stopMs, void** ppMetricsList) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetCurrentAllMetrics(void** ppMetrics) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetCurrentGPUMetrics(IADLXGPU* pGPU, IADLXGPUMetrics** ppMetrics) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetCurrentSystemMetrics(void** ppMetrics) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetCurrentFPS(void** ppMetrics) = 0;
    virtual ADLX_RESULT ADLX_MIN_STD_CALL GetSupportedGPUMetrics(IADLXGPU* pGPU, IADLXGPUMetricsSupport** ppMetricsSupported) = 0;
};

// ADLX.h entry points.
typedef ADLX_RESULT(ADLX_MIN_CDECL_CALL* ADLXQueryFullVersion_Fn)(adlx_uint64* fullVersion);
typedef ADLX_RESULT(ADLX_MIN_CDECL_CALL* ADLXInitialize_Fn)(adlx_uint64 version, IADLXSystem** ppSystem);
typedef ADLX_RESULT(ADLX_MIN_CDECL_CALL* ADLXTerminate_Fn)();

} // namespace adlx_min
