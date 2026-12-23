// Minimal subset of the oneAPI Level Zero Sysman headers needed to read the GPU temperature:
// include/ze_api.h and include/zes_api.h from https://github.com/oneapi-src/level-zero (v1.22).
//
// Copyright (C) 2019-2026 Intel Corporation
// SPDX-License-Identifier: MIT (full text: THIRD_PARTY_LICENSES.txt)
//
// Only handle-based C functions and one plain struct are used; their layout matches the SDK.
#pragma once

#include <cstdint>

namespace ze_min {

#define ZE_MIN_APICALL __cdecl

enum ze_result_t : int32_t {
    ZE_RESULT_SUCCESS = 0,
};

typedef uint8_t ze_bool_t;
typedef uint32_t zes_init_flags_t;
typedef struct _ze_driver_handle_t* zes_driver_handle_t;
typedef struct _ze_device_handle_t* zes_device_handle_t;
typedef struct _zes_temp_handle_t* zes_temp_handle_t;

enum zes_structure_type_t : uint32_t {
    ZES_STRUCTURE_TYPE_TEMP_PROPERTIES = 0x14,
};

enum zes_temp_sensors_t : uint32_t {
    ZES_TEMP_SENSORS_GLOBAL = 0,
    ZES_TEMP_SENSORS_GPU = 1,
    ZES_TEMP_SENSORS_MEMORY = 2,
};

struct zes_temp_properties_t {
    zes_structure_type_t stype;
    void* pNext;
    zes_temp_sensors_t type;
    ze_bool_t onSubdevice;
    uint32_t subdeviceId;
    double maxTemperature;
    ze_bool_t isCriticalTempSupported;
    ze_bool_t isThreshold1Supported;
    ze_bool_t isThreshold2Supported;
};

constexpr wchar_t kLevelZeroDllName[] = L"ze_loader.dll";

typedef ze_result_t(ZE_MIN_APICALL* zesInit_Fn)(zes_init_flags_t flags);
typedef ze_result_t(ZE_MIN_APICALL* zesDriverGet_Fn)(uint32_t* pCount, zes_driver_handle_t* phDrivers);
typedef ze_result_t(ZE_MIN_APICALL* zesDeviceGet_Fn)(zes_driver_handle_t hDriver, uint32_t* pCount, zes_device_handle_t* phDevices);
typedef ze_result_t(ZE_MIN_APICALL* zesDeviceEnumTemperatureSensors_Fn)(zes_device_handle_t hDevice, uint32_t* pCount,
                                                                        zes_temp_handle_t* phTemperature);
typedef ze_result_t(ZE_MIN_APICALL* zesTemperatureGetProperties_Fn)(zes_temp_handle_t hTemperature,
                                                                    zes_temp_properties_t* pProperties);
typedef ze_result_t(ZE_MIN_APICALL* zesTemperatureGetState_Fn)(zes_temp_handle_t hTemperature, double* pTemperature);

} // namespace ze_min
