#pragma once

#include <string>

#include "app/AppConfig.h"

namespace tamado {

std::wstring FindHandyExecutable(const std::wstring& customPath = {});
bool IsCapsuleActionAvailable(const CapsuleActionSlot& slot);
std::wstring CapsuleActionDisplayLabel(const CapsuleActionSlot& slot);
bool LaunchCapsuleAction(const CapsuleActionSlot& slot);
bool LaunchHandyInstaller();

std::wstring QuickActionDefaultLabel(QuickActionType type);
bool IsFactoryQuickActionLabel(QuickActionType type, const std::wstring& label);
std::wstring QuickSlotDisplayLabel(const PopupQuickSlot& slot);
std::wstring QuickActionSystemTarget(QuickActionType type);
QuickActionType QuickActionTypeFromLegacyTarget(const std::wstring& target);
std::vector<PopupQuickSlot> MigrateLegacyQuickButtons(const std::vector<QuickButtonConfig>& legacyButtons);
bool LaunchPopupQuickSlot(const PopupQuickSlot& slot);

} // namespace tamado
