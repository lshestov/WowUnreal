#include "WowPetActionUi.h"
#include "WowLuaVM.h"

bool WowPetActionUi::InstallTooltipRefresh(FWowLuaVM& Lua)
{
    // Both PET_BAR_UPDATE and the stock drag handlers update the button data here.
    // Use the stock tooltip renderer without dispatching another mouse event.
    return Lua.ExecuteString(TEXT(R"lua(
        local updateBar = PetActionBar_Update
        local showTooltip = PetActionButton_OnEnter
        if not updateBar or not showTooltip then return end

        function PetActionBar_Update(...)
            updateBar(...)
            if not GameTooltip or not GameTooltip:IsVisible() then return end

            local owner = GameTooltip:GetOwner()
            if not owner then return end

            for slot = 1, NUM_PET_ACTION_SLOTS do
                if owner == _G['PetActionButton'..slot] then
                    if owner:IsVisible() and owner.tooltipName then
                        showTooltip(owner)
                    else
                        GameTooltip:Hide()
                    end
                    return
                end
            end
        end
    )lua"), TEXT("=PetActionTooltipRefresh"));
}
