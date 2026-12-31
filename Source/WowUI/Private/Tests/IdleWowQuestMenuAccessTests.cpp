#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "HAL/PlatformTime.h"
#include "Layout/Children.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWowQuestDialog.h"
#include "Widgets/Text/STextBlock.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowQuestMenuUi.h"
#include "WowUpdateFields.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
TArray<uint8> QuestMenuPacket(const FWowGossipMenu& Menu)
{
    TArray<uint8> Bytes;
    const auto Write = [&Bytes](auto Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
    const auto WriteText = [&Bytes](const FString& Text)
    {
        FTCHARToUTF8 Utf8(*Text);
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length() + 1);
    };
    Write(Menu.Guid);
    if (Menu.bQuestList)
    {
        WriteText(Menu.Greeting);
        Write(uint32(0));
        Write(uint32(0));
        Write(uint8(Menu.Quests.Num()));
    }
    else
    {
        Write(Menu.MenuId);
        Write(Menu.TextId);
        Write(uint32(Menu.Options.Num()));
        for (const auto& Row : Menu.Options)
        {
            Write(Row.Id);
            Write(Row.Icon);
            Write(uint8(Row.bCoded));
            Write(Row.Money);
            WriteText(Row.Text);
            WriteText(Row.Confirmation);
        }
        Write(uint32(Menu.Quests.Num()));
    }
    for (const auto& Row : Menu.Quests)
    {
        Write(Row.Id);
        Write(Row.Icon);
        Write(Row.Level);
        Write(Row.Flags);
        Write(uint8(Row.bRepeatable));
        WriteText(Row.Title);
    }
    return Bytes;
}

TSharedPtr<SButton> FindConfirmationButton(const TSharedRef<SWidget>& Widget)
{
    if (!Widget->GetVisibility().IsVisible()) return nullptr;
    if (Widget->GetType() == TEXT("STextBlock") &&
        StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString() == TEXT("Accept"))
        for (auto Parent = Widget->GetParentWidget(); Parent; Parent = Parent->GetParentWidget())
            if (Parent->GetType() == TEXT("SButton")) return StaticCastSharedPtr<SButton>(Parent);
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Index < Children->Num(); ++Index)
        if (auto Found = FindConfirmationButton(Children->GetChildAt(Index))) return Found;
    return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestMenuAccessTest, "WowUnreal.Hud.QuestMenuAccess",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestMenuAccessTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 28);
    Player.SetField(PlayerField::COINAGE, 99999);
    Handler.QuestLog.AddDefaulted_GetRef().QuestId = 9156;
    Handler.QuestTemplates.Add(9156).ItemId[0] = 22894;
    auto& Daily = Handler.QuestLog.AddDefaulted_GetRef();
    Daily.QuestId = 11945;
    Daily.State = 1;
    Handler.QuestLog.AddDefaulted_GetRef().QuestId = 56;
    auto& NoObjectives = Handler.QuestTemplates.Add(56);
    NoObjectives.SourceItemId = 99;
    NoObjectives.ItemId[0] = 99;
    NoObjectives.ItemCount[0] = 1;

    TArray<TArray<uint8>> Selections;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        if (Opcode == WowOpcode::CMSG_GOSSIP_SELECT_OPTION) Selections.Add(Bytes);
    });

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    FWowGossipMenu Packet;
    Packet.Guid = 0xF130008A250158B1ULL;
    Packet.MenuId = 10638;
    Packet.Greeting = TEXT("Quest greeting from 0185");
    Packet.Options = {
        {21, 0, false, 100000, TEXT("Paid option"), TEXT("Pay now?")},
        {9, 1, false, 0, TEXT("Browse"), FString()},
        {30, 14, true, 0, TEXT("Coded option"), FString()}
    };
    Packet.Quests = {
        {9156, 4, 0, 21, false, TEXT("In progress")},
        {9155, 2, 0, 14, false, TEXT("Available quest")},
        {11945, 4, 0x1000, 72, false, TEXT("Ready daily")},
        {56, 4, 0, -1, false, TEXT("Delivery")}
    };

    TArray<uint32> ClaimedQuests;
    double SelectionTime = FPlatformTime::Seconds();
    TSharedPtr<SWowQuestDialog> Dialog;
    SAssignNew(Dialog, SWowQuestDialog)
        .OnGossipQuest_Lambda([&](uint32 Id)
        {
            if (Handler.ClaimGossipQuestSelection(Context.ShownQuestMenuRevision, Id, SelectionTime)) ClaimedQuests.Add(Id);
        })
        .OnGossipOption_Lambda([&](uint32 Id, uint64 Revision)
        {
            const auto* Option = Handler.GossipMenu.Options.FindByPredicate([Id](const FWowGossipOption& Row) { return Row.Id == Id; });
            if (!Option || Option->bCoded || !Handler.GossipMenu.CanSelectRow(Revision, SelectionTime)) return;
            if (Option->RequiresConfirmation())
                Dialog->ShowGossipConfirmation(Option->Confirmation, Option->Money, FSimpleDelegate::CreateLambda([&, Id, Revision]
                {
                    Handler.SubmitGossipOption(Revision, Id, true);
                }));
            else Handler.SubmitGossipOption(Revision, Id, false);
        });
    const auto ShowPacket = [&]
    {
        Handler.HandlePacket(Packet.bQuestList ? WowOpcode::SMSG_QUESTGIVER_QUEST_LIST : WowOpcode::SMSG_GOSSIP_MESSAGE,
            QuestMenuPacket(Packet));
        if (!Packet.bQuestList) Handler.GossipMenu.Greeting = TEXT("Gossip greeting from NPC text");
        Dialog->ShowGossip(Handler.GossipMenu, 28);
        Context.ShownQuestMenuRevision = Handler.GossipMenu.Revision;
        Context.ShownQuestMenuWidget = Dialog;
    };

    TestTrue(TEXT("No open menu gives neutral values"), Lua.ExecuteString(TEXT(
        "assert(GetNumActiveQuests()==0 and GetNumGossipActiveQuests()==0 and GetNumGossipOptions()==0 and "
        "GetGossipText()=='' and GetGreetingText()=='' and select('#',GetGossipOptions())==0)")));
    ShowPacket();
    TestTrue(TEXT("Wire icon 4 alone does not establish local completion, and option types preserve nil slots"),
        Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumActiveQuests()==0 and GetNumGossipActiveQuests()==3 and GetNumGossipAvailableQuests()==1)
        assert(select('#', GetGossipActiveQuests())==12)
        local a,al,at,ac,b,bl,bt,bc,c,cl,ct,cc=GetGossipActiveQuests()
        assert(a=='In progress' and al==21 and at==1 and ac==nil)
        assert(b=='Ready daily' and bl==72 and bt==nil and bc==1)
        assert(c=='Delivery' and cl==-1 and ct==nil and cc==1)
        assert(GetNumGossipOptions()==3 and select('#',GetGossipOptions())==6)
        local label,kind, vendor,vendorType, unknown,unknownType=GetGossipOptions()
        assert(label=='Paid option' and kind=='gossip' and vendor=='Browse' and vendorType=='vendor')
        assert(unknown=='Coded option' and unknownType==nil)
        assert(GetGreetingText()=='' and GetGossipText()=='Gossip greeting from NPC text')
    )LUA")));

    NoObjectives.ObjectiveFactionId[0] = 72;
    TestTrue(TEXT("A faction objective in the first wire slot is not an objective-free delivery"),
        Lua.ExecuteString(TEXT("assert(select(12, GetGossipActiveQuests())==nil)")));
    NoObjectives.ObjectiveFactionId[0] = 0;
    NoObjectives.ObjectiveFactionId[1] = 76;
    TestTrue(TEXT("The second faction objective also prevents that fallback"),
        Lua.ExecuteString(TEXT("assert(select(12, GetGossipActiveQuests())==nil)")));
    NoObjectives.ObjectiveFactionId[1] = 0;
    NoObjectives.RequiredPlayerKills = 7;
    TestTrue(TEXT("Player kills are real objectives even without a creature objective"),
        Lua.ExecuteString(TEXT("assert(select(12, GetGossipActiveQuests())==nil)")));
    NoObjectives.RequiredPlayerKills = 0;
    TestTrue(TEXT("The starting item alone restores the objective-free delivery fallback"),
        Lua.ExecuteString(TEXT("assert(select(12, GetGossipActiveQuests())==1)")));

    TestTrue(TEXT("Untrusted confirmation and code arguments only request the visible native dialog"),
        Lua.ExecuteString(TEXT("SelectGossipOption(3,'ignored',true); SelectGossipOption(1,nil,true); SelectGossipOption(2)")) &&
        Dialog->IsConfirmingGossip() && Selections.IsEmpty());
    const auto FirstAccept = FindConfirmationButton(Dialog.ToSharedRef());
    if (!TestTrue(TEXT("The actual consent button is shown"), FirstAccept.IsValid())) return false;
    FirstAccept->SimulateClick();
    TestTrue(TEXT("The visible confirmation also rejects insufficient funds"), Selections.IsEmpty());
    Player.SetField(PlayerField::COINAGE, 100000);
    TestTrue(TEXT("After an insufficient balance the confirmation can be reopened in the same revision"),
        Lua.ExecuteString(TEXT("SelectGossipOption(1); SelectGossipActiveQuest(1)")) &&
        Dialog->IsConfirmingGossip() && ClaimedQuests.IsEmpty());
    const auto ConfirmedAccept = FindConfirmationButton(Dialog.ToSharedRef());
    if (!TestTrue(TEXT("The replacement confirmation has a consent button"), ConfirmedAccept.IsValid())) return false;
    ConfirmedAccept->SimulateClick();
    ConfirmedAccept->SimulateClick();
    const TArray<uint8> PaidBytes{0xB1,0x58,0x01,0x25,0x8A,0,0x30,0xF1,0x8E,0x29,0,0,21,0,0,0};
    TestTrue(TEXT("A confirmed selection sends the exact wire ID once and consumes the choices"),
        Lua.ExecuteString(TEXT("assert(GetNumGossipOptions()==0 and GetNumGossipActiveQuests()==0); "
            "SelectGossipOption(2); SelectGossipActiveQuest(1)")) &&
        Selections.Num()==1 && Selections[0]==PaidBytes && ClaimedQuests.IsEmpty() &&
        Handler.GossipMenu.Guid == Packet.Guid);

    ShowPacket();
    TestTrue(TEXT("An ordinary option also locks before the server replies"),
        Lua.ExecuteString(TEXT("SelectGossipOption(2); SelectGossipOption(2); SelectGossipActiveQuest(1)")) &&
        Selections.Num()==2 && Selections.Last().Num()==16 && Selections.Last()[12]==9 && ClaimedQuests.IsEmpty());
    ShowPacket();
    TestTrue(TEXT("The second active gossip index sends its original quest once"),
        Lua.ExecuteString(TEXT("SelectGossipActiveQuest(2); SelectGossipAvailableQuest(1)")) &&
        ClaimedQuests.Num()==1 && ClaimedQuests[0]==11945);

    Packet.bQuestList = true;
    ShowPacket();
    TestTrue(TEXT("0185 exposes a separate list, boolean readiness, and the original greeting"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumActiveQuests()==3 and GetNumAvailableQuests()==1 and GetNumGossipOptions()==0)
        assert(GetGreetingText()=='Quest greeting from 0185' and GetGossipText()=='')
        local title,ready=GetActiveTitle(1); assert(title=='In progress' and ready==false)
        title,ready=GetActiveTitle(2); assert(title=='Ready daily' and ready==true)
        title,ready=GetActiveTitle(4); assert(title==nil and ready==false)
        assert(select('#',GetActiveTitle(4))==2)
        SelectGossipActiveQuest(1); SelectActiveQuest(1); SelectActiveQuest(1)
    )LUA")) && ClaimedQuests.Num()==2 && ClaimedQuests.Last()==9156);
    ShowPacket();
    Dialog->CloseDialog();
    TestTrue(TEXT("A widget closed before the Lua call rejects its stale selection"),
        Lua.ExecuteString(TEXT("SelectAvailableQuest(1)")) && ClaimedQuests.Num()==2);

    ShowPacket();
    const uint64 Revision = Handler.GossipMenu.Revision;
    const int32 BeforeRecovery = ClaimedQuests.Num();
    TestTrue(TEXT("A silent 0186 suppresses rapid repeats and other rows"),
        Lua.ExecuteString(TEXT("SelectAvailableQuest(1); SelectAvailableQuest(1); SelectActiveQuest(1)")) &&
        ClaimedQuests.Num() == BeforeRecovery + 1 && ClaimedQuests.Last() == 9155);
    SelectionTime += 1.0;
    TestTrue(TEXT("A quest choice cannot be retried while the same request is pending"),
        Lua.ExecuteString(TEXT("SelectAvailableQuest(1)")) && ClaimedQuests.Num() == BeforeRecovery + 1);
    SelectionTime += 1.0;
    TestTrue(TEXT("A manual retry succeeds after silence without a new menu"),
        Lua.ExecuteString(TEXT("SelectAvailableQuest(1); SelectActiveQuest(1)")) &&
        ClaimedQuests.Num() == BeforeRecovery + 2 && ClaimedQuests.Last() == 9155 && Handler.GossipMenu.Revision == Revision);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_INVALID, {1, 0, 0});
    TestTrue(TEXT("A truncated refusal cannot reopen the menu gate"),
        Lua.ExecuteString(TEXT("SelectActiveQuest(1)")) && ClaimedQuests.Num() == BeforeRecovery + 2);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_INVALID, {1, 0, 0, 0});
    TestTrue(TEXT("An explicit 018F allows another quest row immediately"),
        Lua.ExecuteString(TEXT("SelectActiveQuest(1)")) && ClaimedQuests.Num() == BeforeRecovery + 3 && ClaimedQuests.Last() == 9156);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_FAILED, {0xC3, 0x23, 0, 0, 1, 0, 0, 0}); // 9155
    TestTrue(TEXT("0192 for a different quest keeps the 018A gate intact"),
        Lua.ExecuteString(TEXT("SelectActiveQuest(1)")) && ClaimedQuests.Num() == BeforeRecovery + 3);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_FAILED, {0xC4, 0x23, 0, 0, 1, 0, 0, 0}); // 9156
    TestTrue(TEXT("A matching 0192 permits a new 018A in the same revision"),
        Lua.ExecuteString(TEXT("SelectActiveQuest(1)")) && ClaimedQuests.Num() == BeforeRecovery + 4 &&
        ClaimedQuests.Last() == 9156 && Handler.GossipMenu.Revision == Revision);

    Packet.bQuestList = false;
    ShowPacket();
    TestTrue(TEXT("The previous revision cannot select in a fresh menu"),
        !Handler.ClaimGossipQuestSelection(Revision, 9156, SelectionTime));
    TestTrue(TEXT("Paying in the replacement menu still sends just once"),
        Lua.ExecuteString(TEXT("SelectGossipOption(1)")) && Dialog->IsConfirmingGossip());
    const auto ReplacementAccept = FindConfirmationButton(Dialog.ToSharedRef());
    if (!TestTrue(TEXT("Replacement confirmation has a consent button"), ReplacementAccept.IsValid())) return false;
    ReplacementAccept->SimulateClick();
    SelectionTime += 60.0;
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_INVALID, {1, 0, 0, 0});
    TestTrue(TEXT("A quest rejection and elapsed time never unlock a sent 017C"),
        Handler.SubmitGossipOption(Handler.GossipMenu.Revision, 21, true) == EWowGossipSelectionResult::Rejected &&
        !Handler.ClaimGossipQuestSelection(Handler.GossipMenu.Revision, 9156, SelectionTime) &&
        Selections.Num() == 3 && Selections.Last() == PaidBytes);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAutomaticGossipTest, "WowUnreal.Hud.AutomaticGossip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowAutomaticGossipTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    FWowGossipMenu Packet;
    Packet.Guid = 0xF130004DC7000021ULL;
    Packet.MenuId = 8218;
    Packet.Options = {{0, 9, false, 0, TEXT("I would like to fight in an arena."), FString()}};
    auto& Unit = Handler.EntityManager.PromoteToTyped(Packet.Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Unit.Entry = 19911;
    const auto Receive = [&]
    {
        Handler.HandlePacket(Packet.bQuestList ? WowOpcode::SMSG_QUESTGIVER_QUEST_LIST : WowOpcode::SMSG_GOSSIP_MESSAGE,
            QuestMenuPacket(Packet));
    };
    const auto Open = [&]
    {
        Handler.ExpectInitialGossipMenu(Packet.Guid);
        Receive();
    };
    const auto Automatic = [&](uint64 Guid)
    {
        return Handler.GetAutomaticGossipOption(Handler.GossipMenu.Revision, Guid, FPlatformTime::Seconds());
    };
    const auto AutomaticForNpc = [&] { return Automatic(Packet.Guid); };
    const auto GreetingReply = [&](bool bEmpty = false)
    {
        TArray<uint8> Greeting;
        const auto Write = [&](auto Value) { Greeting.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Write(Packet.TextId);
        for (int32 Row = 0; Row < 8; ++Row)
        {
            Write(Row == 0 ? 1.f : 0.f);
            if (!bEmpty && Row == 0) Greeting.Add('A');
            Greeting.Add(0);
            Greeting.Add(0);
            for (int32 Field = 0; Field < 7; ++Field) Write(uint32(0));
        }
        Handler.HandlePacket(WowOpcode::SMSG_NPC_TEXT_UPDATE, Greeting);
    };
    Packet.TextId = 498;
    GreetingReply();

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    TestTrue(TEXT("ForceGossip returns one false boolean with no open menu"),
        Lua.ExecuteString(TEXT("assert(select('#',ForceGossip())==1 and ForceGossip()==false)")));

    Open();
    TestFalse(TEXT("Unknown creature type flags leave a manually usable menu"), AutomaticForNpc().IsSet());
    auto& Creature = Handler.CreatureQueryDetails.Add(Unit.Entry);
    TestFalse(TEXT("Loading flags does not automatically select an already visible menu"), AutomaticForNpc().IsSet());

    Creature.TypeFlags = 0x08000000;
    Open();
    Context.ShownQuestMenuRevision = Handler.GossipMenu.Revision;
    TestTrue(TEXT("A forced single option is reported to Lua and left for manual selection"),
        Lua.ExecuteString(TEXT("assert(ForceGossip()==true and GetNumGossipOptions()==1)")) &&
        !AutomaticForNpc().IsSet());

    Creature.TypeFlags = 0;
    Open();
    TestEqual(TEXT("A loaded greeting authorizes a fresh service"), AutomaticForNpc().Get(MAX_uint32), 0u);
    for (uint8 Icon = 1; Icon <= 10; ++Icon)
    {
        Packet.Options[0].Icon = Icon;
        Open();
        TestTrue(TEXT("All service types are eligible"), AutomaticForNpc().IsSet());
    }
    Packet.Options[0].Icon = 9;
    TestTrue(TEXT("Service rows use FrameXML texture names and fall back for absent icons"),
        WowQuestMenuUi::OptionIconPath(1) == TEXT("Interface\\GossipFrame\\vendorGossipIcon") &&
        WowQuestMenuUi::OptionIconPath(3) == TEXT("Interface\\GossipFrame\\trainerGossipIcon") &&
        WowQuestMenuUi::OptionIconPath(5) == TEXT("Interface\\GossipFrame\\binderGossipIcon") &&
        WowQuestMenuUi::OptionIconPath(10) == WowQuestMenuUi::OptionIconPath(0) &&
        WowQuestMenuUi::OptionIconPath(255) == WowQuestMenuUi::OptionIconPath(0));
    Packet.Options[0].Money = 5000;
    Open();
    TestFalse(TEXT("A paid option is never automatic"), AutomaticForNpc().IsSet());
    Packet.Options[0].Money = 0;
    Packet.Options[0].Confirmation = TEXT("Are you sure?");
    Open();
    TestFalse(TEXT("A free option with a confirmation is never automatic"), AutomaticForNpc().IsSet());
    Packet.Options[0].Confirmation.Reset();
    Packet.Options[0].bCoded = true;
    Open();
    TestFalse(TEXT("A coded option is never automatic"), AutomaticForNpc().IsSet());
    Packet.Options[0].bCoded = false;
    Packet.Options[0].Icon = 0;
    Open();
    TestFalse(TEXT("An ordinary conversation is never automatic"), AutomaticForNpc().IsSet());
    Packet.Options[0].Icon = 14;
    Open();
    TestFalse(TEXT("A reserved icon is never automatic"), AutomaticForNpc().IsSet());
    Packet.Options[0].Icon = 9;
    Packet.Options.Add({1, 3, false, 0, TEXT("Train me."), FString()});
    Open();
    TestFalse(TEXT("Several services require a choice"), AutomaticForNpc().IsSet());
    Packet.Options.Pop();
    Packet.Quests.Add({123, 2, 0, 14, false, TEXT("An available quest")});
    Open();
    TestFalse(TEXT("An available quest keeps the menu"), AutomaticForNpc().IsSet());
    Packet.Quests[0].Icon = 3;
    Open();
    TestFalse(TEXT("An active quest keeps the menu"), AutomaticForNpc().IsSet());
    Packet.Quests.Reset();
    Packet.bQuestList = true;
    Open();
    Packet.bQuestList = false;
    Receive();
    TestFalse(TEXT("A quest list consumes the opening response"), AutomaticForNpc().IsSet());

    Packet.TextId = 0;
    Open();
    TestFalse(TEXT("A missing greeting id does not authorize an automatic choice"), AutomaticForNpc().IsSet());
    Packet.TextId = 499;
    Open();
    GreetingReply(true);
    TestFalse(TEXT("An all-empty NPC text reply is not a greeting"), AutomaticForNpc().IsSet());

    Packet.TextId = 500;
    Open();
    const uint64 Revision = Handler.GossipMenu.Revision;
    TestFalse(TEXT("The initial menu waits for its greeting text"), AutomaticForNpc().IsSet());
    GreetingReply();
    TestTrue(TEXT("Known unforced service selects row zero only while the same NPC and revision are current"),
        AutomaticForNpc().Get(MAX_uint32) == 0 && !Automatic(1).IsSet() &&
        !Handler.GetAutomaticGossipOption(Revision - 1, Packet.Guid, FPlatformTime::Seconds()).IsSet() &&
        !Handler.GetAutomaticGossipOption(Revision, Packet.Guid, Handler.GossipMenu.AutoSelectDeadline + 1.0).IsSet());

    TArray<TArray<uint8>> Selections;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        if (Opcode == WowOpcode::CMSG_GOSSIP_SELECT_OPTION)
        {
            Selections.Add(Bytes);
            if (Selections.Num() == 1) Receive(); // The server immediately sends another menu.
        }
    });
    TestTrue(TEXT("The common gateway sends once and lets the replacement menu render manually"),
        Handler.SubmitGossipOption(Revision, AutomaticForNpc().Get(MAX_uint32), false) == EWowGossipSelectionResult::Sent &&
        Selections.Num() == 1 && Selections[0].Num() == 16 &&
        Handler.GossipMenu.Revision != Revision && !AutomaticForNpc().IsSet() && Handler.GossipMenu.Options.Num() == 1);
    TestTrue(TEXT("The follow-up option is still selectable manually"),
        Handler.SubmitGossipOption(Handler.GossipMenu.Revision, 0, false) == EWowGossipSelectionResult::Sent &&
        Selections.Num() == 2 && Selections[0] == Selections[1]);

    Handler.ExpectInitialGossipMenu(Packet.Guid);
    Handler.CloseGossip();
    Receive();
    TestFalse(TEXT("Closing the NPC interaction cancels a late initial response"), AutomaticForNpc().IsSet());
    Connection->SendSetSelection(Packet.Guid);
    Handler.ExpectInitialGossipMenu(Packet.Guid);
    Handler.CloseGossip();
    Handler.ExpectInitialGossipMenu(Packet.Guid);
    Receive();
    TestFalse(TEXT("An older response cannot borrow a new click on the same NPC"), AutomaticForNpc().IsSet());
    Receive();
    TestFalse(TEXT("The overlapping response stays manual too"), AutomaticForNpc().IsSet());
    Open();
    TestEqual(TEXT("A fresh interaction with the same NPC can select again"), AutomaticForNpc().Get(MAX_uint32), 0u);
    Connection->SendSetSelection(1);
    Connection->SendSetSelection(Packet.Guid);
    TestFalse(TEXT("Selecting away and back invalidates the first interaction"), AutomaticForNpc().IsSet());

    const uint64 NewNpc = Packet.Guid;
    const uint64 OldNpc = Packet.Guid + 1;
    auto& PreviousUnit = Handler.EntityManager.PromoteToTyped(OldNpc, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    PreviousUnit.Entry = 19911;
    Connection->SendSetSelection(OldNpc);
    Handler.ExpectInitialGossipMenu(OldNpc);
    Connection->SendSetSelection(NewNpc);
    Handler.ExpectInitialGossipMenu(NewNpc);
    Packet.Guid = OldNpc;
    Receive();
    TestFalse(TEXT("An older NPC cannot borrow the newer click"), Automatic(OldNpc).IsSet());
    Packet.Guid = NewNpc;
    Receive();
    TestEqual(TEXT("An older reply cannot cancel the newer NPC's service"), Automatic(NewNpc).Get(MAX_uint32), 0u);
    TArray<uint8> ExpectedChoice;
    ExpectedChoice.Append(reinterpret_cast<const uint8*>(&NewNpc), sizeof(NewNpc));
    ExpectedChoice.Append(reinterpret_cast<const uint8*>(&Packet.MenuId), sizeof(Packet.MenuId));
    ExpectedChoice.AddZeroed(sizeof(uint32));
    const uint64 LastRevision = Handler.GossipMenu.Revision;
    TestTrue(TEXT("Only the newer speaker receives a single service request"),
        Handler.SubmitGossipOption(LastRevision, AutomaticForNpc().Get(MAX_uint32), false) == EWowGossipSelectionResult::Sent &&
        Handler.SubmitGossipOption(LastRevision, 0, false) == EWowGossipSelectionResult::Rejected &&
        Selections.Num() == 3 && Selections.Last() == ExpectedChoice);
    return true;
}
#endif
