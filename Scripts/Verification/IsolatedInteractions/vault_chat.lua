QAVaultChatLinks = {}
local witness = CreateFrame("Frame")
witness:RegisterEvent("CHAT_MSG_WHISPER")
witness:SetScript("OnEvent", function(_, event, message, sender)
    if sender == UnitName("player") and message == QAVaultChatMessage then
        QAVaultChatReceived = true
    end
end)

function QAVaultChatRead(slot, title)
    local link = GetGuildBankItemLink(1, slot)
    if not link or not link:find("[" .. title .. "]", 1, true) then return false end
    QAVaultChatLinks[slot] = link
    return true
end

function QAVaultChatSend(slot)
    assert(not GuildBankFrame:IsVisible() and ChatFrame1:GetHyperlinksEnabled())
    ItemRefTooltip:Hide()
    local link = assert(QAVaultChatLinks[slot])
    QAVaultChatPayload = assert(link:match("|H(item:[^|]+)|h"))
    QAVaultChatMarker = "Vault link " .. slot
    QAVaultChatMessage = QAVaultChatMarker .. " " .. link
    QAVaultChatReceived = false
    SendChatMessage(QAVaultChatMessage, "WHISPER", nil, UnitName("player"))
end

function QAVaultChatVisible()
    if not QAVaultChatReceived then return false end
    for row = 1, ChatFrame1:GetNumMessages() do
        local text = ChatFrame1:GetMessageInfo(row)
        if text:find(QAVaultChatMarker, 1, true) and text:find("|H" .. QAVaultChatPayload .. "|h", 1, true) then
            return true
        end
    end
    return false
end

function QAVaultChatLine(needle)
    for row = 1, ItemRefTooltip:NumLines() do
        local label = _G["ItemRefTooltipTextLeft" .. row]
        local line = label and label:GetText()
        if line and line:find(needle, 1, true) then return line end
    end
end

function QAVaultChatAssert(slot, title)
    local name, link = ItemRefTooltip:GetItem()
    assert(ItemRefTooltip:IsVisible() and name == title and link == QAVaultChatLinks[slot])
    assert(not QAVaultChatLine("Durability") and not QAVaultChatLine("Charge:Charges;")
        and not QAVaultChatLine("No charges") and not QAVaultChatLine("3 Charges"))
end
