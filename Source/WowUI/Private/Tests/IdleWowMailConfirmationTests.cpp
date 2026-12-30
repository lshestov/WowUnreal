#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/ScopeExit.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowMailConfirmationUiTest, "WowUnreal.Hud.MailConfirmations",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowMailConfirmationUiTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection->WorldSocket;
    auto& Handler = Connection->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::COINAGE, 10000);
    constexpr uint64 MailboxGuid = 0xF110000012345678ull;
    Connection->OpenMail(MailboxGuid);
    FWowMailMessage A;
    A.MessageId = 700;
    A.COD = 200;
    FWowMailAttachment Item;
    Item.ItemGuidLow = 900;
    A.Attachments.Add(Item);
    FWowMailMessage B = A;
    B.MessageId = 701;
    B.COD = 500;
    B.Attachments[0].ItemGuidLow = 901;
    Handler.MailInbox = {A, B};

    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    if (!Lua.ExecuteString(TEXT(R"LUA(
        MailFrame = CreateFrame("Frame", "MailFrame", UIParent)
        MailFrame:RegisterEvent("MAIL_INBOX_UPDATE")
        MailFrame:RegisterEvent("MAIL_CLOSED")
        MailFrame:SetScript("OnEvent", function() QASeenIndex = InboxFrame.openMailID end)
        InboxFrame = {}
        OpenMailFrame = CreateFrame("Frame", "OpenMailFrame", UIParent)
        OpenMailFrame:Show()
        OpenMailFrame.lastTakeAttachment = 1
        function InboxFrame_OnClick(_, index)
            InboxFrame.openMailID = index
            OpenMailFrame:Show()
        end
        function HideUIPanel(frame) frame:Hide() end
        function StaticPopup_Hide(which)
            if QADialog and QADialog.which == which then
                QADialog.which = nil
                local hide = StaticPopupDialogs[which].OnHide
                if hide then hide(QADialog) end
            end
        end
        StaticPopupDialogs = {COD_CONFIRMATION={}, DELETE_MAIL={}, DELETE_MONEY={}, SEND_MONEY={}, CONFIRM_REPORT_SPAM_MAIL={}}
        SendMailFrame = CreateFrame("Frame", "SendMailFrame", UIParent)
        SendMailFrame:Show()
        SendMailSendMoneyButton = {GetChecked=function() return true end}
        SendMailNameEditBox = {GetText=function() return QARecipient end}
        SendMailSubjectEditBox = {GetText=function() return "Subject" end}
        SendMailBodyEditBox = {GetText=function() return "Body" end}
        function MoneyInputFrame_GetCopper() return QAAmount end
        function SendMailFrame_CanSend() QARejected = (QARejected or 0) + 1 end
        QAButton = {GetChecked=function() return true end}
        QADialog = {}
    )LUA"))) return false;
    WowLuaApi::InstallMailConfirmations(Lua);

    if (!Lua.ExecuteString(TEXT("InboxFrame_OnClick(QAButton,1); StaticPopupDialogs.COD_CONFIRMATION.OnShow(QADialog)"))) return false;
    Swap(Handler.MailInbox[0], Handler.MailInbox[1]);
    Events.FireEvent(TEXT("MAIL_INBOX_UPDATE"));
    TestTrue(TEXT("A resorted inbox keeps the open view and confirmation bound to their original message"),
        Lua.ExecuteString(TEXT("assert(QASeenIndex==2); StaticPopupDialogs.COD_CONFIRMATION.OnAccept(QADialog)")));
    FWowWorldSocket::FQueuedPacket Wire;
    if (!TestTrue(TEXT("The accepted COD action sends exactly one 0246"), Socket.SendQueue.Dequeue(Wire) &&
        Wire.Opcode == 0x0246 && Wire.Frame.Num() == 22 && Socket.SendQueue.IsEmpty())) return false;
    FPacketReader Take(Wire.Frame.GetData() + 6, 16);
    TestTrue(TEXT("The request carries the original mailbox, message ID and attachment GUID"),
        Take.ReadU64() == MailboxGuid && Take.ReadU32() == 700 && Take.ReadU32() == 900);
    Handler.HandlePacket(0x0239, {0xBC, 2, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 50, 0, 0, 0});
    if (!Lua.ExecuteString(TEXT("StaticPopupDialogs.COD_CONFIRMATION.OnShow(QADialog)"))) return false;
    Handler.MailInbox[1].COD = 400;
    TestTrue(TEXT("The same message at a different price cannot use the old confirmation"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.COD_CONFIRMATION.OnAccept(QADialog)")) && Socket.SendQueue.IsEmpty());
    if (!Lua.ExecuteString(TEXT("StaticPopupDialogs.COD_CONFIRMATION.OnShow(QADialog)"))) return false;
    Connection->OpenMail(MailboxGuid + 1);
    TestTrue(TEXT("Changing mailbox scope discards the old COD action"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.COD_CONFIRMATION.OnAccept(QADialog)")) && Socket.SendQueue.IsEmpty());
    Connection->OpenMail(MailboxGuid);
    if (!Lua.ExecuteString(TEXT("InboxFrame_OnClick(QAButton,2); StaticPopupDialogs.COD_CONFIRMATION.OnShow(QADialog)"))) return false;
    Handler.MailInbox.RemoveAt(1);
    Events.FireEvent(TEXT("MAIL_INBOX_UPDATE"));
    TestTrue(TEXT("A disappeared message closes its view before the prior confirmation can act"),
        Lua.ExecuteString(TEXT("assert(not QASeenIndex and not OpenMailFrame:IsVisible()); StaticPopupDialogs.COD_CONFIRMATION.OnAccept(QADialog)")) &&
        Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Closing just the open letter retires the COD popup even if the same letter reopens immediately"),
        Lua.ExecuteString(TEXT(R"LUA(
            InboxFrame_OnClick(QAButton,1)
            local cod = StaticPopupDialogs.COD_CONFIRMATION
            QADialog.which = "COD_CONFIRMATION"
            cod.OnShow(QADialog)
            assert(QADialog.IdleWowMailConsent)
            OpenMailFrame:Hide()
            assert(not QADialog.which and not QADialog.IdleWowMailConsent)
            InboxFrame_OnClick(QAButton,1)
            cod.OnAccept(QADialog)
        )LUA")) && Socket.SendQueue.IsEmpty());

    auto& Returned = Handler.MailInbox[0];
    Returned.Checked = 2;
    Returned.COD = 0;
    Returned.Attachments[0].Count = 1;
    FWowMailAttachment Remaining = Returned.Attachments[0];
    Remaining.AttachmentIndex = 1;
    Remaining.ItemGuidLow = 903;
    Returned.Attachments.Add(Remaining);
    if (!Lua.ExecuteString(TEXT("InboxFrame_OnClick(QAButton,1); StaticPopupDialogs.DELETE_MAIL.OnShow(QADialog)"))) return false;
    if (!TestTrue(TEXT("Take the first attachment through the pending deletion prompt"),
        Connection->SendMailAction(701, 2, 901) && Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == 0x0246)) return false;
    Handler.HandlePacket(0x0239, {0xBD, 2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0x85, 3, 0, 0, 1, 0, 0, 0});
    Events.FireEvent(TEXT("MAIL_INBOX_UPDATE"));
    TestTrue(TEXT("The old confirmation cannot delete a different set of attachments in the same letter"),
        Handler.MailInbox[0].Attachments.Num() == 1 && Handler.MailInbox[0].Attachments[0].ItemGuidLow == 903 &&
        Lua.ExecuteString(TEXT("StaticPopupDialogs.DELETE_MAIL.OnAccept(QADialog); assert(OpenMailFrame:IsVisible())")) &&
        Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("A fresh deletion confirmation can delete the remaining attachment"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.DELETE_MAIL.OnShow(QADialog); StaticPopupDialogs.DELETE_MAIL.OnAccept(QADialog)")) &&
        Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == 0x0249 && Wire.Frame.Num() == 22 && Socket.SendQueue.IsEmpty());
    Handler.HandlePacket(0x0239, {0xBD, 2, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0});

    // Keep reports on the unattached test socket and examine their queued payloads.
    constexpr uint64 FirstReporterTarget = 0x0200000000000100ull;
    constexpr uint64 OtherReporterTarget = 0x0200000000000120ull;
    FWowMailMessage ReportA;
    ReportA.MessageId = 702;
    ReportA.SenderGuid = FirstReporterTarget;
    FWowMailMessage ReportB = ReportA;
    ReportB.MessageId = 703;
    ReportB.SenderGuid = OtherReporterTarget;
    Handler.MailInbox = {ReportA, ReportB};

    const auto ShowReport = [&Lua](const TCHAR* Open)
    {
        return Lua.ExecuteString(FString(Open) + TEXT(
            "; QADialog.which = 'CONFIRM_REPORT_SPAM_MAIL'; "
            "StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL.OnShow(QADialog); assert(QADialog.IdleWowMailConsent)"));
    };
    if (!ShowReport(TEXT("InboxFrame_OnClick(QAButton,1)"))) return false;
    Swap(Handler.MailInbox[0], Handler.MailInbox[1]);
    Events.FireEvent(TEXT("MAIL_INBOX_UPDATE"));
    if (!TestTrue(TEXT("Reordered mail sends one complaint using the originally opened letter, ignoring the old row number"),
        Lua.ExecuteString(TEXT(
            "assert(QASeenIndex==2); local report=StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL; "
            "report.OnAccept(QADialog,1); report.OnAccept(QADialog,1)")) &&
        Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == WowOpcode::CMSG_COMPLAIN &&
        Wire.Frame.Num() == 27 && Socket.SendQueue.IsEmpty())) return false;
    FPacketReader Complaint(Wire.Frame.GetData() + 6, 21);
    TestTrue(TEXT("The simulated 03C7 identifies the original sender and message ID"),
        Complaint.ReadU8() == 0 && Complaint.ReadU64() == FirstReporterTarget && Complaint.ReadU32() == 0 &&
        Complaint.ReadU32() == ReportA.MessageId && Complaint.ReadU32() == 0);

    if (!ShowReport(TEXT("InboxFrame_OnClick(QAButton,2)"))) return false;
    // Preserve the message ID but change one low bit of a GUID beyond Lua's integer precision.
    Handler.MailInbox[1].SenderGuid ^= 1;
    TestTrue(TEXT("A changed sender cannot use the existing report consent"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL.OnAccept(QADialog,2)")) && Socket.SendQueue.IsEmpty());
    Handler.MailInbox[1].SenderGuid = FirstReporterTarget;

    if (!ShowReport(TEXT("InboxFrame_OnClick(QAButton,2)"))) return false;
    TestTrue(TEXT("Closing and reopening the same letter retires the complaint"),
        Lua.ExecuteString(TEXT(R"LUA(
            OpenMailFrame:Hide()
            assert(not QADialog.which and not QADialog.IdleWowMailConsent)
            InboxFrame_OnClick(QAButton,2)
            StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL.OnAccept(QADialog,2)
        )LUA")) && Socket.SendQueue.IsEmpty());

    if (!ShowReport(TEXT("InboxFrame_OnClick(QAButton,2)"))) return false;
    TestTrue(TEXT("Selecting a different letter also retires the prior complaint"),
        Lua.ExecuteString(TEXT(
            "InboxFrame_OnClick(QAButton,1); assert(not QADialog.IdleWowMailConsent); "
            "StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL.OnAccept(QADialog,2)")) && Socket.SendQueue.IsEmpty());

    if (!ShowReport(TEXT("InboxFrame_OnClick(QAButton,1)"))) return false;
    Connection->CloseMail();
    if (!TestTrue(TEXT("Closing the fake mailbox queues only its ordinary status query"),
        Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == 0x0284 && Socket.SendQueue.IsEmpty())) return false;
    Events.FireEvent(TEXT("MAIL_CLOSED"));
    Connection->OpenMail(MailboxGuid);
    TestTrue(TEXT("Reopening the mailbox cannot revive a previous complaint"),
        Lua.ExecuteString(TEXT(
            "assert(not QADialog.IdleWowMailConsent); InboxFrame_OnClick(QAButton,1); "
            "StaticPopupDialogs.CONFIRM_REPORT_SPAM_MAIL.OnAccept(QADialog,1)")) && Socket.SendQueue.IsEmpty());

    Handler.MailComposer.Showing = true;
    TestTrue(TEXT("Recipient changes and amount changes each require a new money confirmation"),
        Lua.ExecuteString(TEXT(R"LUA(
            local gift = StaticPopupDialogs.SEND_MONEY
            QARecipient, QAAmount = "Original", 300
            gift.OnShow(QADialog)
            QARecipient = "Replacement"
            gift.OnAccept(QADialog)
            gift.OnShow(QADialog)
            QAAmount = 800
            gift.OnAccept(QADialog)
            assert(QARejected == 2)
        )LUA")) && Socket.SendQueue.IsEmpty() && Handler.MailComposer.Money == 0);
    constexpr uint64 DraftItemGuid = 104;
    auto& DraftItem = Handler.EntityManager.PromoteToTyped(DraftItemGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    DraftItem.Entry = 117;
    DraftItem.SetField(ItemField::STACK_COUNT, 2);
    Player.SetField(PlayerField::PACK_SLOT_START, uint32(DraftItemGuid));
    const auto ShowGift = [&]
    {
        return Lua.ExecuteString(TEXT("StaticPopupDialogs.SEND_MONEY.OnShow(QADialog); assert(QADialog.IdleWowMailConsent)"));
    };
    const auto RejectGift = [&]
    {
        return Lua.ExecuteString(TEXT("StaticPopupDialogs.SEND_MONEY.OnAccept(QADialog)")) &&
            Socket.SendQueue.IsEmpty() && Handler.MailComposer.Money == 0;
    };
    if (!ShowGift()) return false;
    Handler.MailComposer.Items[0] = DraftItemGuid;
    TestTrue(TEXT("Adding an attachment to a money gift requires fresh consent"), RejectGift());
    if (!ShowGift()) return false;
    Handler.MailComposer.Items[0] = 0;
    TestTrue(TEXT("Removing an attachment from a money gift requires fresh consent"), RejectGift());
    Handler.MailComposer.Items[0] = DraftItemGuid;
    if (!ShowGift()) return false;
    DraftItem.SetField(ItemField::STACK_COUNT, 3);
    TestTrue(TEXT("Changing the quantity of the same stacked attachment also requires fresh consent"), RejectGift());

    TestTrue(TEXT("A fresh confirmation submits the intended gift exactly once"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.SEND_MONEY.OnShow(QADialog); StaticPopupDialogs.SEND_MONEY.OnAccept(QADialog); StaticPopupDialogs.SEND_MONEY.OnAccept(QADialog)")));
    if (!TestTrue(TEXT("The gift sends exactly one 0238"), Socket.SendQueue.Dequeue(Wire) &&
        Wire.Opcode == WowOpcode::CMSG_SEND_MAIL && Wire.Frame.Num() > 6 && Socket.SendQueue.IsEmpty())) return false;
    FPacketReader Gift(Wire.Frame.GetData() + 6, Wire.Frame.Num() - 6);
    return TestTrue(TEXT("The accepted gift carries the confirmed recipient, attachment and 800 copper"),
        Gift.ReadU64() == MailboxGuid && Gift.ReadCString() == TEXT("Replacement") &&
        Gift.ReadCString() == TEXT("Subject") && Gift.ReadCString() == TEXT("Body") &&
        Gift.ReadU32() == 41 && Gift.ReadU32() == 0 && Gift.ReadU8() == 1 &&
        Gift.ReadU8() == 0 && Gift.ReadU64() == DraftItemGuid && Gift.ReadU32() == 800 && Gift.ReadU32() == 0);
}
#endif
