#pragma once

#include <atomic>
#include <string>

#include "ai/AiQuotaTypes.h"

namespace tamado {

class IAiQuotaProvider {
public:
    virtual ~IAiQuotaProvider() = default;
    virtual std::string ProviderId() const = 0;
    virtual ProviderFetchResult Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) = 0;
};

} // namespace tamado
