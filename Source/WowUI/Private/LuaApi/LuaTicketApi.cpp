#include "LuaTicketApi.h"
#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
FWowPacketHandler* Handler(lua_State* L)
{
    const auto* C = WowLuaApi::GetContext(L);
    return C && C->ConnectionManager ? &C->ConnectionManager->PacketHandler : nullptr;
}

int QueryStatus(lua_State* L)
{
    if (auto* H = Handler(L)) H->RequestTicketStatus();
    return 0;
}

int QueryTicket(lua_State* L)
{
    if (auto* H = Handler(L)) H->RequestTicket();
    return 0;
}

int Snapshot(lua_State* L)
{
    const auto* C = WowLuaApi::GetContext(L);
    const auto* H = Handler(L);
    const bool bActive = H && H->Tickets.bStatusKnown && H->Tickets.bEnabled;
    lua_pushboolean(L, bActive);
    if (H && H->Tickets.bTicketKnown && C->VisibleTicketRevision.IsSet() &&
        C->VisibleTicketRevision.GetValue() == H->Tickets.Revision)
        lua_pushnumber(L, H->Tickets.Revision);
    else lua_pushnil(L);
    lua_pushnumber(L, C ? C->TicketActionsSent : 0);
    return 3;
}

const FWowGMSurveyQuestion* SurveyQuestion(lua_State* L)
{
    const lua_Integer Index = luaL_checkinteger(L, 1);
    const auto* Survey = FDbcStore::Get().GMSurveys().ForLocale(0);
    return Survey && Index >= 1 && Index <= Survey->Questions.Num() ? &Survey->Questions[int32(Index - 1)] : nullptr;
}

int QuerySurveyQuestion(lua_State* L)
{
    const auto* Question = SurveyQuestion(L);
    if (Question) lua_pushstring(L, TCHAR_TO_UTF8(*Question->Text));
    else lua_pushnil(L);
    return 1;
}

int QuerySurveyNumAnswers(lua_State* L)
{
    const auto* Question = SurveyQuestion(L);
    int32 Count = 0;
    if (Question)
        for (const FString& Answer : Question->Answers) Count += !Answer.IsEmpty();
    lua_pushinteger(L, Count);
    return 1;
}

int QuerySurveyAnswer(lua_State* L)
{
    const auto* Question = SurveyQuestion(L);
    const lua_Integer Index = luaL_checkinteger(L, 2);
    if (Question && Index >= 1 && Index <= Question->Answers.Num() && !Question->Answers[int32(Index - 1)].IsEmpty())
        lua_pushstring(L, TCHAR_TO_UTF8(*Question->Answers[int32(Index - 1)]));
    else lua_pushnil(L);
    return 1;
}

TOptional<FString> ReadSurveyComment(lua_State* L, int32 Index)
{
    size_t Size = 0;
    const char* Bytes = luaL_checklstring(L, Index, &Size);
    if (Size > 2000 || size_t(FCStringAnsi::Strlen(Bytes)) != Size) return {};
    if (!Size) return FString();
    const FUTF8ToTCHAR Decoded(Bytes, int32(Size));
    const FTCHARToUTF8 RoundTrip(Decoded.Get(), Decoded.Length());
    if (RoundTrip.Length() != int32(Size) || FMemory::Memcmp(Bytes, RoundTrip.Get(), Size) != 0) return {};
    return FString(Decoded.Length(), Decoded.Get());
}

int StageSurveyAnswer(lua_State* L)
{
    const lua_Integer Index = luaL_checkinteger(L, 1);
    const lua_Integer Rank = luaL_checkinteger(L, 2);
    const auto Comment = ReadSurveyComment(L, 3);
    const auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    if (H && C->VisibleSurveyRevision.IsSet() && Index >= 1 && Index <= FWowGMSurvey::MaxQuestions &&
        Rank >= 0 && Rank < FWowGMSurveyQuestion::MaxAnswers && Comment.IsSet())
        H->SetTicketSurveyAnswer(C->VisibleSurveyRevision.GetValue(), int32(Index - 1), int32(Rank), Comment.GetValue());
    return 0;
}

template<bool ReportResult>
int StageSurveyComment(lua_State* L)
{
    const auto Comment = ReadSurveyComment(L, 1);
    const auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    const bool bAccepted = H && C->VisibleSurveyRevision.IsSet() && Comment.IsSet() &&
        H->SetTicketSurveyComment(C->VisibleSurveyRevision.GetValue(), Comment.GetValue());
    if constexpr (ReportResult)
    {
        lua_pushboolean(L, bAccepted);
        return 1;
    }
    else return 0;
}

int SurveyAvailable(lua_State* L)
{
    const auto* C = WowLuaApi::GetContext(L);
    const auto* H = Handler(L);
    lua_pushboolean(L, H && C->VisibleSurveyRevision.IsSet() && H->CanUseTicketSurvey(C->VisibleSurveyRevision.GetValue()));
    return 1;
}

template<bool ReportResult>
int SendSurvey(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    const bool bSent = H && C->VisibleSurveyRevision.IsSet() && H->SubmitTicketSurvey(C->VisibleSurveyRevision.GetValue());
    if (bSent) C->VisibleSurveyRevision.Reset();
    if constexpr (ReportResult)
    {
        lua_pushboolean(L, bSent);
        return 1;
    }
    else return 0;
}

int DismissSurvey(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    if (H && C->VisibleSurveyRevision.IsSet())
    {
        H->DismissTicketSurvey(C->VisibleSurveyRevision.GetValue());
        C->VisibleSurveyRevision.Reset();
    }
    return 0;
}

enum class ETicketAction { Create, Update, MoreHelp, Resolve, Delete };

template<ETicketAction Action>
int SendTicketAction(lua_State* L)
{
    constexpr bool bHasMessage = Action == ETicketAction::Create || Action == ETicketAction::Update ||
        Action == ETicketAction::MoreHelp;
    if constexpr (Action == ETicketAction::Create)
    {
        if (!lua_isstring(L, 1) || !lua_isboolean(L, 2))
            return luaL_error(L, "Usage: NewGMTicket(ticketDescription, needResponse)");
    }
    else if constexpr (bHasMessage)
        luaL_checkstring(L, 1);

    auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    if (!H || !C->VisibleTicketRevision.IsSet()) return 0;
    const uint32 Revision = C->VisibleTicketRevision.GetValue();
    bool bSent = false;
    if constexpr (bHasMessage)
    {
        size_t Size = 0;
        const char* Bytes = lua_tolstring(L, 1, &Size);
        if (Size > 2000 || size_t(FCStringAnsi::Strlen(Bytes)) != Size)
        {
            if (C->EventSystem)
                C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {C->EventSystem->ResolveText(
                    Size > 2000 ? TEXT("ERR_TICKET_TEXT_TOO_LONG") : TEXT("ERR_TICKET_NO_TEXT"))});
            return 0;
        }
        const FString Message = UTF8_TO_TCHAR(Bytes);
        if constexpr (Action == ETicketAction::Create)
            bSent = H->CreateTicket(Message, lua_toboolean(L, 2) != 0, Revision);
        else if constexpr (Action == ETicketAction::Update)
            bSent = H->UpdateTicket(Message, Revision);
        else
            bSent = H->RequestMoreTicketHelp(Message, Revision);
    }
    else if constexpr (Action == ETicketAction::Resolve)
        bSent = H->ResolveTicket(Revision);
    else
        bSent = H->DeleteTicket(Revision);
    if (bSent) ++C->TicketActionsSent;
    return 0;
}
}

void WowLuaTickets::Register(lua_State* L)
{
    lua_register(L, "GetGMStatus", QueryStatus);
    lua_register(L, "GetGMTicket", QueryTicket);
    lua_register(L, "NewGMTicket", SendTicketAction<ETicketAction::Create>);
    lua_register(L, "UpdateGMTicket", SendTicketAction<ETicketAction::Update>);
    lua_register(L, "DeleteGMTicket", SendTicketAction<ETicketAction::Delete>);
    lua_register(L, "GMResponseNeedMoreHelp", SendTicketAction<ETicketAction::MoreHelp>);
    lua_register(L, "GMResponseResolve", SendTicketAction<ETicketAction::Resolve>);
    lua_register(L, "IdleWowTicketSnapshot", Snapshot);
    lua_register(L, "GMSurveyQuestion", QuerySurveyQuestion);
    lua_register(L, "GMSurveyNumAnswers", QuerySurveyNumAnswers);
    lua_register(L, "GMSurveyAnswer", QuerySurveyAnswer);
    lua_register(L, "GMSurveyAnswerSubmit", StageSurveyAnswer);
    lua_register(L, "GMSurveyCommentSubmit", StageSurveyComment<false>);
    lua_register(L, "IdleWowStageSurveyComment", StageSurveyComment<true>);
    lua_register(L, "GMSurveySubmit", SendSurvey<false>);
    lua_register(L, "IdleWowCanSubmitSurvey", SurveyAvailable);
    lua_register(L, "IdleWowTrySubmitSurvey", SendSurvey<true>);
    lua_register(L, "IdleWowDismissSurvey", DismissSurvey);
}

void WowLuaTickets::Update(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    auto* H = Handler(L);
    if (!H || !C->EventSystem) return;
    H->UpdateTickets();
    // A withdrawn invitation can arrive with no change to the ticket itself.
    // Retire that specific revision before publishing any replacement.
    if (C->VisibleSurveyRevision.IsSet() && !H->CanUseTicketSurvey(C->VisibleSurveyRevision.GetValue()))
    {
        C->VisibleSurveyRevision.Reset();
        lua_getglobal(L, "IdleWowRetireSurvey");
        if (lua_isfunction(L, -1))
        {
            if (lua_pcall(L, 0, 0, 0) != 0)
            {
                UE_LOG(LogTemp, Warning, TEXT("Failed to retire the previous GM survey panel"));
                lua_pop(L, 1);
            }
        }
        else lua_pop(L, 1);
    }
    if (H->Tickets.Events.IsEmpty()) return;
    auto& UI = *C->EventSystem;
    const auto Batch = MoveTemp(H->Tickets.Events);
    for (const auto& Event : Batch)
    {
        switch (Event.Kind)
        {
        case EWowTicketEvent::Status:
            UI.FireEventNumbers(TEXT("UPDATE_GM_STATUS"), {double(Event.Status)});
            break;
        case EWowTicketEvent::Ticket:
            C->VisibleTicketRevision = Event.Revision;
            UI.FireEventTyped(TEXT("UPDATE_TICKET"), [&Event](lua_State* State) {
                lua_pushinteger(State, Event.Category);
                lua_pushstring(State, TCHAR_TO_UTF8(*Event.Text));
                lua_pushnumber(State, Event.Age);
                lua_pushnumber(State, Event.Oldest);
                lua_pushnumber(State, Event.Update);
                lua_pushinteger(State, Event.Assigned);
                lua_pushinteger(State, Event.Opened);
                return 7;
            });
            break;
        case EWowTicketEvent::Empty:
            C->VisibleTicketRevision = Event.Revision;
            UI.FireEvent(TEXT("UPDATE_TICKET"));
            break;
        case EWowTicketEvent::Response:
            C->VisibleTicketRevision = Event.Revision;
            UI.FireEventTyped(TEXT("GMRESPONSE_RECEIVED"), [&Event](lua_State* State) {
                lua_pushstring(State, TCHAR_TO_UTF8(*Event.Text));
                lua_pushstring(State, TCHAR_TO_UTF8(*Event.Response));
                return 2;
            });
            break;
        case EWowTicketEvent::Survey:
            C->VisibleTicketRevision = Event.Revision;
            if (H->CanUseTicketSurvey(Event.Revision))
            {
                C->VisibleSurveyRevision = Event.Revision;
                UI.FireEvent(TEXT("GMSURVEY_DISPLAY"));
            }
            break;
        case EWowTicketEvent::Error:
            UI.FireEvent(TEXT("UI_ERROR_MESSAGE"), {UI.ResolveText(Event.ErrorKey)});
            break;
        }
    }
}

void WowLuaTickets::InstallGuards(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        local loadSurvey = GMSurveyFrame_LoadUI
        if loadSurvey then
            local setup
            function IdleWowRetireSurvey()
                if TicketStatusFrame and TicketStatusFrame.hasGMSurvey then
                    TicketStatusFrame.hasGMSurvey = false
                    TicketStatusFrame:Hide()
                end
                if GMSurveyFrame and GMSurveyFrame:IsShown() then HideUIPanel(GMSurveyFrame) end
                if GMSurveyFrameComment then GMSurveyFrameComment:SetText("") end
            end
            GMSurveyFrame_LoadUI = function()
                loadSurvey()
                if not GMSurveyFrame or setup == GMSurveyFrame then return end
                setup = GMSurveyFrame
                local function cancelSurvey()
                    IdleWowDismissSurvey()
                    IdleWowRetireSurvey()
                end
                GMSurveyCloseButton:HookScript("OnClick", cancelSurvey)
                GMSurveyCancelButton:HookScript("OnClick", cancelSurvey)
                GMSurveyFrame:HookScript("OnHide", function()
                    if TicketStatusFrame.hasGMSurvey and IdleWowCanSubmitSurvey() then
                        TicketStatusFrame:Show()
                    end
                end)
                GMSurveySubmitButton:SetScript("OnClick", function()
                    if not IdleWowCanSubmitSurvey() then return end
                    for i = 1, GMSurveyFrame.numQuestions do
                        GMSurveyAnswerSubmit(i, _G["GMSurveyQuestion"..i].selectedRadioButton, "")
                    end
                    if not IdleWowStageSurveyComment(GMSurveyFrameComment:GetText()) then return end
                    if not IdleWowTrySubmitSurvey() then return end
                    IdleWowRetireSurvey()
                    UIErrorsFrame:AddMessage(GMSURVEY_SUBMITTED, NORMAL_FONT_COLOR.r, NORMAL_FONT_COLOR.g, NORMAL_FONT_COLOR.b, 1)
                end)
            end
        end
        if not (HelpFrame and HelpFrameOpenTicket and HelpFrame_ShowFrame and StaticPopupDialogs) then return end
        local state = IdleWowTicketSnapshot
        local show = HelpFrame_ShowFrame
        local needReply, editRevision, followUp = true, nil, false
        local savedText = ""
        local function setAvailable(button, enabled)
            if not button then return end
            if enabled then button:Enable() else button:Disable() end
        end
        local function refresh()
            local active, revision = state()
            setAvailable(KnowledgeBaseFrameGMTalk, active)
            setAvailable(KnowledgeBaseFrameReportIssue, active)
            setAvailable(HelpFrameStuckOpenTicket, active)
            setAvailable(KnowledgeBaseFrameEditTicket, active)
            setAvailable(HelpFrameOpenTicketSubmit, active and revision and revision == editRevision)
        end
        local function disabled()
            StaticPopup_Show("HELP_TICKET_QUEUE_DISABLED")
        end
        HelpFrame_IsGMTicketQueueActive = function()
            local active = state()
            return active
        end
        HelpFrame_ShowFrame = function(key)
            if key == "OpenTicket" or key == "NeedMoreHelp" then
                local active, revision = state()
                if not active then return disabled() end
                if not revision then
                    GetGMTicket()
                    UIErrorsFrame:AddMessage(ERR_TICKET_DB_ERROR, 1, 0.1, 0.1)
                    return
                end
                if key == "NeedMoreHelp" and not HelpFrame_HaveGMResponse() then return end
                if HelpFrameOpenTicket:IsVisible() then return end
                editRevision, followUp = revision, key == "NeedMoreHelp"
            elseif key == "GMTalk" or key == "Stuck" or key == "ReportIssue" then
                needReply = key ~= "ReportIssue"
            end
            show(key)
            refresh()
        end
        -- Cancel returns to the server's last description immediately. The next
        -- read may arrive after the player has already reopened the editor.
        local cancel = HelpFrameOpenTicketCancel_OnClick
        HelpFrameOpenTicketCancel_OnClick = function(...)
            HelpFrameOpenTicketEditBox:SetText(savedText)
            editRevision = nil
            return cancel(...)
        end
        HelpFrameOpenTicketSubmit_OnClick = function()
            local active, revision, sent = state()
            if not active then return disabled() end
            if not revision or revision ~= editRevision or not HelpFrameOpenTicket:IsVisible() then return end
            local message = HelpFrameOpenTicketEditBox:GetText()
            if followUp then
                GMResponseNeedMoreHelp(message)
            elseif HelpFrame_HaveGMTicket() then
                UpdateGMTicket(message)
            else
                NewGMTicket(message, needReply)
            end
            if select(3, state()) ~= sent then HideUIPanel(HelpFrame) end
        end

        -- A background refresh must not replace the draft or make it apply
        -- to a different ticket. Still allow the stock status UI to update.
        local onEvent = HelpFrame:GetScript("OnEvent")
        HelpFrame:SetScript("OnEvent", function(self, event, ...)
            local draft
            if event == "UPDATE_TICKET" or event == "GMRESPONSE_RECEIVED" then
                savedText = event == "UPDATE_TICKET" and select(2, ...) or ""
                if editRevision and HelpFrameOpenTicket:IsVisible() then
                    draft = HelpFrameOpenTicketEditBox:GetText()
                end
            end
            if onEvent then onEvent(self, event, ...) end
            if draft then HelpFrameOpenTicketEditBox:SetText(draft) end
            refresh()
        end)
        local function protect(which)
            local def = StaticPopupDialogs[which]
            if not def then return end
            local onShow, onAccept = def.OnShow, def.OnAccept
            local revision
            def.OnShow = function(self, ...)
                revision = select(2, state())
                if onShow then return onShow(self, ...) end
            end
            def.OnAccept = function(self, ...)
                if revision and revision == select(2, state()) then return onAccept(self, ...) end
            end
        end
        protect("HELP_TICKET_ABANDON_CONFIRM")
        protect("GM_RESPONSE_RESOLVE_CONFIRM")
        protect("GM_RESPONSE_NEED_MORE_HELP")
        refresh()
    )LUA"), TEXT("=idlewow_ticket_controls"));
}
#else
void WowLuaTickets::Register(lua_State*) {}
void WowLuaTickets::InstallGuards(FWowLuaVM&) {}
void WowLuaTickets::Update(lua_State*) {}
#endif
