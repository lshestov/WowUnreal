local events = CreateFrame("Frame")
events:RegisterEvent("GUILDBANKLOG_UPDATE")
events:RegisterEvent("GUILDBANK_UPDATE_TABS")
QAJournalUpdates = 0
QAJournalTabUpdates = 0
events:SetScript("OnEvent", function(_, event)
    if event == "GUILDBANKLOG_UPDATE" then
        QAJournalUpdates = QAJournalUpdates + 1
    else
        QAJournalTabUpdates = QAJournalTabUpdates + 1
    end
end)

function QAJournalSelectBank()
    QAJournalTabBefore = nil
    if GuildBankFrame.mode ~= "bank" then
        QAJournalTabBefore = QAJournalTabUpdates
        GuildBankFrameTab1:Click()
        assert(GuildBankFrame.mode == "bank")
    end
end

function QAJournalSelectTab(tab)
    assert(GuildBankFrame.mode == "bank" and select(3, GetGuildBankTabInfo(tab)))
    QAJournalTabBefore = nil
    if GetCurrentGuildBankTab() ~= tab then
        QAJournalTabBefore = QAJournalTabUpdates
        _G["GuildBankTab" .. tab .. "Button"]:Click()
        assert(GetCurrentGuildBankTab() == tab)
    end
end

function QAJournalTabReady()
    return not QAJournalTabBefore or QAJournalTabUpdates > QAJournalTabBefore
end

function QAJournalBegin()
    QAJournalBefore = QAJournalUpdates
end

function QAJournalReady(mode, rows, tab)
    if QAJournalUpdates <= QAJournalBefore or not GuildBankFrame:IsVisible()
        or GuildBankFrame.mode ~= mode or not GuildBankFrameLog:IsVisible() then
        return false
    end
    local count
    if mode == "log" then
        if GetCurrentGuildBankTab() ~= tab then return false end
        if GuildBankTabTitle:GetText() ~= format(GUILDBANK_LOG_TITLE_FORMAT, GetGuildBankTabInfo(tab)) then return false end
        count = GetNumGuildBankTransactions(tab)
    else
        if GuildBankTabTitle:GetText() ~= GUILD_BANK_MONEY_LOG then return false end
        count = GetNumGuildBankMoneyTransactions()
    end
    local balance = GetGuildBankMoney()
    return count == rows and GuildBankMessageFrame:GetNumMessages() == rows
        and GuildBankMoneyFrame:IsVisible()
        and tonumber(GuildBankMoneyFrameGoldButton:GetText()) == math.floor(balance / 10000)
        and tonumber(GuildBankMoneyFrameSilverButton:GetText()) == math.floor(balance / 100) % 100
        and tonumber(GuildBankMoneyFrameCopperButton:GetText()) == balance % 100
end

function QAJournalCopper(index, kind)
    local operation, player, amount, years, months, days, hours = GetGuildBankMoneyTransaction(index)
    return operation == kind and player == "Bankkeeper" and amount == 123
        and years == 0 and months == 0 and days == 0 and hours == 0
end

function QAJournalTransfer(from, to, index, size)
    index = index or 1
    size = size or 7
    local operation, player, item, count, source, destination, years, months, days, hours =
        GetGuildBankTransaction(from, index)
    if operation ~= "move" or player ~= "Bankkeeper" or count ~= size or source ~= from or destination ~= to
        or years ~= 0 or months ~= 0 or days ~= 0 or hours ~= 0
        or not item or not item:find("item:2592:", 1, true) then
        return false
    end
    local expected = GUILDBANK_MOVE_FORMAT:format(NORMAL_FONT_COLOR_CODE .. "Bankkeeper" .. FONT_COLOR_CODE_CLOSE,
        item, size, GetGuildBankTabInfo(from), GetGuildBankTabInfo(to))
    for row = 1, GuildBankMessageFrame:GetNumMessages() do
        if GuildBankMessageFrame:GetMessageInfo(row):find(expected, 1, true) then return true end
    end
    return false
end

function QAJournalClosed()
    return not GuildBankFrame:IsVisible()
        and GetNumGuildBankTransactions(1) == 0
        and GetNumGuildBankTransactions(2) == 0
        and GetGuildBankTransaction(1, 1) == nil
        and GetNumGuildBankMoneyTransactions() == 0
        and GetGuildBankMoneyTransaction(1) == nil
end
