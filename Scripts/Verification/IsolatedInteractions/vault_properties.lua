function QAPropertyAvailable(slot, title)
    local link = GetGuildBankItemLink(1, slot)
    return link and link:find(title, 1, true) and GetGuildBankItemInfo(1, slot)
end

function QAPropertyShow(slot, attributes, title)
    local link = assert(GetGuildBankItemLink(1, slot))
    local fields, label = link:match("|H(item:[^|]+)|h%[([^%]]+)%]|h")
    assert(fields == attributes .. UnitLevel("player"), link)
    assert(label == title, link)
    local button = _G["GuildBankColumn1Button" .. slot]
    assert(button:IsVisible())
    local item, shown = GameTooltip:GetItem()
    assert(GameTooltip:IsVisible() and GameTooltip:IsOwned(button))
    assert(shown == link and item == title)
    assert(GameTooltipTextLeft1:GetText() == title)
end

function QAPropertyLine(expected)
    for row = 1, GameTooltip:NumLines() do
        local label = _G["GameTooltipTextLeft" .. row]
        local text = label and label:GetText()
        if text then
            text = text:gsub("|T.-|t%s*", ""):gsub("|c%x%x%x%x%x%x%x%x", ""):gsub("|r", "")
            text = text:gsub("|4Charge:Charges;", "Charges")
            if text:match("^%s*(.-)%s*$") == expected then return true end
        end
    end
    return false
end
