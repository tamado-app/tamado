#include "sensors/SensorFormat.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

#include "app/I18n.h"

namespace tamado {

MetricLevel EvaluateUsageLevel(int percent) {
    if (percent >= 88) return MetricLevel::Critical;
    if (percent >= 70) return MetricLevel::Warning;
    return MetricLevel::Normal;
}

MetricLevel EvaluateGpuThermalLevel(int tempC) {
    if (tempC >= 92) return MetricLevel::Critical;
    if (tempC >= 83) return MetricLevel::Warning;
    return MetricLevel::Normal;
}

MetricLevel EvaluateCpuThermalLevel(int tempC) {
    if (tempC >= 95) return MetricLevel::Critical;
    if (tempC >= 85) return MetricLevel::Warning;
    return MetricLevel::Normal;
}

std::wstring FormatCpuTempSource(CpuTempSource source) {
    switch (source) {
    case CpuTempSource::CoreTemp:             return L"Core Temp";
    case CpuTempSource::LibreHardwareMonitor: return L"LibreHardwareMonitor";
    case CpuTempSource::MsiAfterburner:       return L"MSI Afterburner";
    case CpuTempSource::HWiNFO:               return L"HWiNFO";
    case CpuTempSource::Aida64:               return L"AIDA64";
    case CpuTempSource::AcpiThermalZone:      return Tr("sensor.cpu_temp.acpi_platform");
    case CpuTempSource::None:
    default:                                  return {};
    }
}

std::wstring FormatCpuTempSourceKey(CpuTempSource source) {
    switch (source) {
    case CpuTempSource::CoreTemp:             return L"core_temp";
    case CpuTempSource::LibreHardwareMonitor: return L"libre_hardware_monitor";
    case CpuTempSource::MsiAfterburner:       return L"msi_afterburner";
    case CpuTempSource::HWiNFO:               return L"hwinfo";
    case CpuTempSource::Aida64:               return L"aida64";
    case CpuTempSource::AcpiThermalZone:      return L"acpi_thermal_zone";
    case CpuTempSource::None:
    default:                                  return L"none";
    }
}

std::wstring FormatNetworkSpeed(double bytesPerSec) {
    const double safe = std::max(0.0, bytesPerSec);
    const double kbPerSec = safe / 1024.0;
    std::wostringstream oss;
    if (kbPerSec < 1.0) {
        return L"0 " + Tr("unit.kb_s");
    }
    if (kbPerSec < 1024.0) {
        oss << static_cast<int>(kbPerSec + 0.5) << L" " << Tr("unit.kb_s");
        return oss.str();
    }
    const double mbPerSec = kbPerSec / 1024.0;
    oss << std::fixed << std::setprecision(1) << mbPerSec << L" " << Tr("unit.mb_s");
    return oss.str();
}

std::wstring FormatRamSummary(double usedGb, double totalGb) {
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(1)
        << std::max(0.0, usedGb) << L" / " << std::max(0.0, totalGb) << L" " << Tr("unit.gb");
    return oss.str();
}

std::wstring FormatTempC(int tempC) {
    if (tempC <= 0) {
        return Tr("common.na");
    }
    return std::to_wstring(tempC) + L"°C";
}

std::wstring ShortenDeviceName(const std::wstring& rawName) {
    std::wstring s = rawName;
    auto trim = [](std::wstring& str) {
        while (!str.empty() && str.front() == L' ') str.erase(str.begin());
        while (!str.empty() && str.back() == L' ') str.pop_back();
    };
    trim(s);

    const size_t paren = s.find(L" (");
    if (paren != std::wstring::npos && paren >= 3) {
        s = s.substr(0, paren);
        trim(s);
    }

    if (s.size() > 8 && s.size() >= 4 && s[0] >= L'0' && s[0] <= L'9' &&
        s[1] == L' ' && s[2] == L'-' && s[3] == L' ') {
        s = s.substr(4);
        trim(s);
    }
    return s;
}

} // namespace tamado
