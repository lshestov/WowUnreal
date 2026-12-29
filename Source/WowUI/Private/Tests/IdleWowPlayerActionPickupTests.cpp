#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/CanvasPanel.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPlayerActionPickupTest, "WowUnreal.Hud.PlayerActionPickup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPlayerActionPickupTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Client->WorldSocket;
    auto& Handler = Client->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    auto& Buttons = Handler.ActionButtons;
    constexpr uint32 Tunic = (0x80u << 24) | 1367;
    constexpr uint32 Macro = (0x40u << 24) | 57;
    Buttons.SetNumZeroed(144);
    Buttons[4] = 78;
    Buttons[5] = Tunic;
    Buttons[6] = Macro;
    Buttons[11] = 139;
    Buttons[120] = 67442;
    Buttons[131] = 68068;

    FWowLuaContext Context;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Context.ConnectionManager = Client.Get();
    Context.EntityManager = &Handler.EntityManager;

    int32 SlotUpdates = 0;
    const FDelegateHandle Update = Handler.OnActionButtonsUpdated.AddLambda([&]() { ++SlotUpdates; });
    ON_SCOPE_EXIT { Handler.OnActionButtonsUpdated.Remove(Update); };

    const auto PacketEquals = [&](uint8 Slot, uint32 PackedAction)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Socket.SendQueue.Dequeue(Packet) || Packet.Opcode != WowOpcode::CMSG_SET_ACTION_BUTTON ||
            Packet.Frame.Num() != 11) return false;
        const TArray<uint8> Payload(Packet.Frame.GetData() + 6, 5);
        FPacketReader Reader(Payload);
        const uint8 ObservedSlot = Reader.ReadU8();
        return ObservedSlot == Slot && Reader.ReadU32() == PackedAction && !Reader.Remaining();
    };

    TestTrue(TEXT("Picking up immediately clears and persists the source while the spell is held"),
        Lua.ExecuteString(TEXT("PickupAction(12); assert(not HasAction(12) and CursorHasSpell() and GetCursorInfo()=='spell')")));
    TestTrue(TEXT("Source removal is exactly one 0128 with a zero action"),
        PacketEquals(11, 0) && SlotUpdates == 1 && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Clearing the cursor leaves the source empty without another packet"),
        Lua.ExecuteString(TEXT("ClearCursor(); assert(not HasAction(12) and not GetCursorInfo())")) &&
        Socket.SendQueue.IsEmpty() && SlotUpdates == 1);

    TestTrue(TEXT("Placing back into the vacated slot restores the original action"),
        Lua.ExecuteString(TEXT("PickupAction(5); assert(not HasAction(5)); PlaceAction(5); assert(select(2,GetActionInfo(5))==78 and not GetCursorInfo())")));
    TestTrue(TEXT("Restoring writes the source clear followed by the exact replacement"),
        PacketEquals(4, 0) && PacketEquals(4, 78) && Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("Picking a populated button with a held spell places it and picks up the displaced item"),
        Lua.ExecuteString(TEXT(R"LUA(
            PickupAction(5); PickupAction(6)
            assert(not HasAction(5) and select(2,GetActionInfo(6))==78)
            local kind,id=GetCursorInfo()
            assert(kind=='item' and id==1367 and not CursorHasItem())
            PlaceAction(5)
            assert(select(1,GetActionInfo(5))=='item' and select(2,GetActionInfo(5))==1367 and not GetCursorInfo())
        )LUA")));
    TestTrue(TEXT("Swap preserves packed item type and sends no repeat source clear"),
        PacketEquals(4, 0) && PacketEquals(5, 78) && PacketEquals(4, Tunic) && Socket.SendQueue.IsEmpty());

    Buttons[11] = 139;
    TestTrue(TEXT("Detach the spell before a later server action list"),
        Lua.ExecuteString(TEXT("PickupAction(12); assert(not HasAction(12) and CursorHasSpell())")) &&
        PacketEquals(11, 0) && Socket.SendQueue.IsEmpty());
    const auto RefreshSource = [&](uint32 SourceAction)
    {
        TArray<uint8> Snapshot{0};
        for (int32 Slot = 0; Slot < Buttons.Num(); ++Slot)
        {
            const uint32 Packed = Slot == 11 ? SourceAction : Buttons[Slot];
            Snapshot.Append(reinterpret_cast<const uint8*>(&Packed), sizeof(Packed));
        }
        Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, Snapshot);
    };
    RefreshSource(133);
    const int32 BeforeDrop = SlotUpdates;
    TestTrue(TEXT("An off-bar drop leaves the newer server action untouched"),
        Client->DropActionCursor() && Buttons[11] == 133 && !Client->HasCursorPayload() &&
        SlotUpdates == BeforeDrop && Socket.SendQueue.IsEmpty());
    TestFalse(TEXT("Dropping an empty cursor reports no action"), Client->DropActionCursor());

    TestTrue(TEXT("A subsequent pickup removes the fresh slot value"),
        Lua.ExecuteString(TEXT("PickupAction(12); local kind,slot,book=GetCursorInfo(); assert(not HasAction(12) and kind=='spell' and slot==0 and book=='spell')")) &&
        PacketEquals(11, 0) && Socket.SendQueue.IsEmpty());
    RefreshSource(2061);
    TestTrue(TEXT("Moving the carried spell leaves the more recent source value intact"),
        Lua.ExecuteString(TEXT("PlaceAction(4); assert(select(2,GetActionInfo(4))==133 and select(2,GetActionInfo(12))==2061)")) &&
        PacketEquals(3, 133) && Socket.SendQueue.IsEmpty());

    Buttons[0] = 139;
    Buttons[1] = 139;
    TestTrue(TEXT("Dropping the same kind and ID into an occupied slot solely releases the cursor"),
        Lua.ExecuteString(TEXT("PickupAction(1); PlaceAction(2); assert(not HasAction(1) and HasAction(2) and not GetCursorInfo())")) &&
        PacketEquals(0, 0) && Socket.SendQueue.IsEmpty());

    TestTrue(TEXT("Reserved vehicle buttons cannot be detached or replaced"),
        Lua.ExecuteString(TEXT(R"LUA(
            IdleWowCharacterMacros = {rows={{uid=57, name='Test', body='/wave'}}}
            PickupAction(121); PickupAction(132)
            assert(HasAction(121) and HasAction(132) and not GetCursorInfo())
            PickupAction(7); PlaceAction(121); PlaceAction(132)
            assert(not HasAction(7) and HasAction(121) and HasAction(132))
            assert(GetCursorInfo() == 'macro' and select(2,GetCursorInfo()) == 37)
        )LUA")) && PacketEquals(6, 0) && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("An off-bar macro drop only discards the held action"),
        Client->DropActionCursor() && !Client->HasCursorPayload() && !Buttons[6] && Socket.SendQueue.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowMultiCastActionSlotTest, "WowUnreal.Hud.MultiCastActionSlot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowMultiCastActionSlotTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
        {
            AddError(TEXT("This test requires the original Spell.dbc from -wowdata."));
            return false;
        }
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    constexpr uint32 SearingTotem = 3599;
    constexpr uint32 StoneskinTotem = 8071;
    constexpr uint32 WindfuryTotem = 8512;
    constexpr uint32 Renew = 139;
    constexpr uint32 PassiveDodge = 81;
    constexpr uint32 Tunic = (0x80u << 24) | 1367;
    const auto* Passive = Dbc.Spells().GetById(PassiveDodge);
    if (!TestTrue(TEXT("Original Dodge is passive"), Passive && (Passive->Attributes & 0x40))) return false;

    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Queue = Client->WorldSocket->SendQueue;
    auto& Buttons = Client->PacketHandler.ActionButtons;
    Buttons.SetNumZeroed(144);
    Buttons[0] = Tunic;
    Buttons[1] = Renew;
    Buttons[132] = SearingTotem;
    Buttons[133] = StoneskinTotem;

    const auto CursorEquals = [&](const TCHAR* WantedType, uint32 WantedId)
    {
        FString Kind, Detail;
        int32 Id = 0;
        return Client->GetCursorInfo(Kind, Id, Detail) && Kind == WantedType && Id == int32(WantedId);
    };
    const auto PacketEquals = [&](uint8 Slot, uint32 Packed)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        if (!Queue.Dequeue(Packet) || Packet.Opcode != WowOpcode::CMSG_SET_ACTION_BUTTON || Packet.Frame.Num() != 11)
            return false;
        const TArray<uint8> Payload(Packet.Frame.GetData() + 6, 5);
        FPacketReader Reader(Payload);
        return Reader.ReadU8() == Slot && Reader.ReadU32() == Packed;
    };

    Client->PickupActionCursor(0);
    Client->PickupActionCursor(132);
    TestTrue(TEXT("Pickup cannot put an item over a Fire totem"), Buttons[132] == SearingTotem &&
        CursorEquals(TEXT("item"), 1367) && PacketEquals(0, 0) && Queue.IsEmpty());
    TestTrue(TEXT("Item can be restored to an ordinary button"), Client->PlaceCursorIntoActionSlot(0) &&
        Buttons[0] == Tunic && PacketEquals(0, Tunic) && Queue.IsEmpty());

    Client->PickupMacroCursor(37);
    TestTrue(TEXT("Macro cannot replace a totem or alter its cursor"), !Client->PlaceCursorIntoActionSlot(132) &&
        Buttons[132] == SearingTotem && CursorEquals(TEXT("macro"), 37) && Queue.IsEmpty());
    Client->PickupSpellCursor(Renew, TEXT("spell"));
    TestTrue(TEXT("An ordinary spell cannot replace a totem"), !Client->PlaceCursorIntoActionSlot(132) &&
        Buttons[132] == SearingTotem && CursorEquals(TEXT("spell"), Renew) && Queue.IsEmpty());
    Client->PickupSpellCursor(PassiveDodge, TEXT("spell"));
    TestTrue(TEXT("Passive spells do not replace ordinary buttons"), !Client->PlaceCursorIntoActionSlot(1) &&
        Buttons[1] == Renew && CursorEquals(TEXT("spell"), PassiveDodge) && Queue.IsEmpty());

    Client->PickupSpellCursor(SearingTotem, TEXT("spell"));
    TestTrue(TEXT("Fire totem is rejected on Earth but accepted on Fire in the second row"),
        !Client->PlaceCursorIntoActionSlot(133) && Buttons[133] == StoneskinTotem && Queue.IsEmpty() &&
        Client->PlaceCursorIntoActionSlot(136) && Buttons[136] == SearingTotem && !Client->HasCursorPayload() &&
        PacketEquals(136, SearingTotem) && Queue.IsEmpty());
    Client->PickupSpellCursor(WindfuryTotem, TEXT("spell"));
    TestTrue(TEXT("Last Air slot is editable while the vehicle and upper bounds are protected"),
        !Client->PlaceCursorIntoActionSlot(131) && !Client->PlaceCursorIntoActionSlot(144) && Queue.IsEmpty() &&
        Client->PlaceCursorIntoActionSlot(143) && Buttons[143] == WindfuryTotem && !Client->HasCursorPayload() &&
        PacketEquals(143, WindfuryTotem) && Queue.IsEmpty());

    // Exercise the Lua flyout and automatic initialization through the real packet writer.
    auto& Handler = Client->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 11u | (7u << 8));
    Player.SetField(UnitField::LEVEL, 40);
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the stock multicast Lua fixture"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    FWowEventSystem Events;
    FWowFrameManager Frames;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Context.ConnectionManager = Client.Get();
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

    FString DataPath;
    FMpqManager Mpq;
    TArray<uint8> ScriptBytes;
    if (!TestTrue(TEXT("Read the original action-page calculation"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\ActionButton.lua"), ScriptBytes))) return false;
    ScriptBytes.Add(0);
    const FString Script = UTF8_TO_TCHAR(reinterpret_cast<const char*>(ScriptBytes.GetData()));
    const int32 ScriptStart = Script.Find(TEXT("function ActionButton_CalculateAction ("));
    const int32 ScriptEnd = Script.Find(TEXT("function ActionButton_UpdateAction ("));
    if (!TestTrue(TEXT("Load the original action-page calculation"), ScriptStart != INDEX_NONE && ScriptEnd > ScriptStart &&
        Lua.ExecuteString(Script.Mid(ScriptStart, ScriptEnd - ScriptStart)))) return false;
    if (!TestTrue(TEXT("The stock FrameXML addresses multicast slots on all three pages"), Lua.ExecuteString(TEXT(R"LUA(
        SecureButton_GetModifiedAttribute=function() return nil end
        NUM_ACTIONBAR_PAGES=6
        NUM_ACTIONBAR_BUTTONS=12
        assert(GetMultiCastBarOffset()==6)
        for id=1,12 do
            local action={buttonType='MULTICASTACTIONBUTTON',GetID=function() return id end}
            assert(ActionButton_CalculateAction(action,'LeftButton')==132+id)
        end
        QAEvents=0
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:RegisterEvent('UPDATE_MULTI_CAST_ACTIONBAR')
        listener:SetScript('OnEvent',function() QAEvents=QAEvents+1 end)
    )LUA")))) return false;

    const auto Append = [](TArray<uint8>& Data, auto Value)
    {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    constexpr uint32 EarthbindTotem = 2484;
    TArray<uint8> Spells = {0};
    const uint32 Known[] = {SearingTotem, 6363u, StoneskinTotem, EarthbindTotem, WindfuryTotem};
    Append(Spells, uint16(UE_ARRAY_COUNT(Known)));
    for (const uint32 Spell : Known)
    {
        Append(Spells, Spell);
        Append(Spells, uint16(0));
    }
    Append(Spells, uint16(0));
    Handler.HandlePacket(WowOpcode::SMSG_INITIAL_SPELLS, Spells);
    WowLuaApi::UpdateMultiCastBar(Lua.GetState());
    TestTrue(TEXT("Flyouts use known spells, keep the highest rank and repeat the element on every page"),
        Lua.ExecuteString(TEXT(R"LUA(
        assert(select('#',GetMultiCastTotemSpells(1))==1 and GetMultiCastTotemSpells(133)==6363)
        assert(GetMultiCastTotemSpells(134)==8071 and select(2,GetMultiCastTotemSpells(138))==2484)
        assert(select('#',GetMultiCastTotemSpells(135))==0 and GetMultiCastTotemSpells(144)==8512)
        assert(QAEvents==1)
    )LUA")));
    TestTrue(TEXT("Known totems alone do not send an action update"), Queue.IsEmpty());

    auto& EarthTotemItem = Handler.EntityManager.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    EarthTotemItem.Entry = 5175;
    Player.SetField(PlayerField::PACK_SLOT_START, 2);
    Handler.OnPlayerInventoryUpdate.Broadcast();
    WowLuaApi::UpdateMultiCastBar(Lua.GetState());
    FWowWorldSocket::FQueuedPacket Query;
    TestTrue(TEXT("The unknown totem component requests its template once"),
        Queue.Dequeue(Query) && Query.Opcode == WowOpcode::CMSG_ITEM_QUERY_SINGLE && Queue.IsEmpty());
    TestTrue(TEXT("An unresolved component cannot activate the element"),
        Lua.ExecuteString(TEXT("assert(not GetTotemInfo(2) and QAEvents==1)")));

    TArray<uint8> Template;
    Append(Template, uint32(5175));
    Template.AddZeroed(12); // Class, subclass and sound override.
    const FTCHARToUTF8 ItemName(TEXT("Earth Totem"));
    Template.Append(reinterpret_cast<const uint8*>(ItemName.Get()), ItemName.Length() + 1);
    Template.AddZeroed(3 + 88 + 196 + 1); // Alternate names, fixed fields and empty description.
    Template.AddZeroed(15 * 4); // Page text through bag family.
    Append(Template, uint32(2)); // Required tool category for Earth.
    Template.AddZeroed(52); // Socket fields and the remaining item-query fields.
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Template);
    WowLuaApi::UpdateMultiCastBar(Lua.GetState());
    TestTrue(TEXT("The item template updates the stock panel before action edits become safe"),
        Lua.ExecuteString(TEXT("assert(GetTotemInfo(2) and QAEvents==2 and (not IdleWowUIState or not IdleWowUIState.autoFilledMultiCastSlots))")) && Queue.IsEmpty());

    const auto ActionSnapshot = [&](uint32 FirstEarth, uint32 SecondEarth, uint32 ThirdEarth)
    {
        TArray<uint8> Data = {1};
        for (int32 Slot = 0; Slot < 144; ++Slot)
            Append(Data, Slot == 133 ? FirstEarth : Slot == 137 ? SecondEarth : Slot == 141 ? ThirdEarth : 0u);
        return Data;
    };
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, ActionSnapshot(0, EarthbindTotem, 0));
    WowLuaApi::UpdateMultiCastBar(Lua.GetState());
    TestTrue(TEXT("Autofill follows book order, skips occupied rows and includes spells without a component"),
        Buttons[133] == StoneskinTotem && Buttons[137] == EarthbindTotem && Buttons[141] == StoneskinTotem &&
        PacketEquals(132, 6363) && PacketEquals(136, 6363) && PacketEquals(140, 6363) &&
        PacketEquals(133, StoneskinTotem) && PacketEquals(141, StoneskinTotem) &&
        PacketEquals(135, WindfuryTotem) && PacketEquals(139, WindfuryTotem) && PacketEquals(143, WindfuryTotem) &&
        Queue.IsEmpty());
    TestTrue(TEXT("The character stores all three one-shot bits and receives a single slot update"),
        Lua.ExecuteString(TEXT("assert(IdleWowUIState.autoFilledMultiCastSlots==11 and QAEvents==3)")));

    Client->PickupSpellCursor(Renew, TEXT("spell"));
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, {2});
    TestTrue(TEXT("Pending specialization layouts reject flyout writes"),
        Lua.ExecuteString(TEXT("SetMultiCastSpell(134,2484)")) && Buttons[133] == StoneskinTotem && Queue.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, ActionSnapshot(EarthbindTotem, StoneskinTotem, EarthbindTotem));
    TestTrue(TEXT("The flyout rejects other elements, normal slots, unknown and invalid spell IDs"),
        Lua.ExecuteString(TEXT("SetMultiCastSpell(134,3599); SetMultiCastSpell(134,8160); SetMultiCastSpell(12,8071); SetMultiCastSpell(145,8071); SetMultiCastSpell(134,-1)")) &&
        Buttons[133] == EarthbindTotem && Queue.IsEmpty());
    TestTrue(TEXT("Flyout replacement and clear write exact actions without swapping or releasing the cursor"),
        Lua.ExecuteString(TEXT("SetMultiCastSpell(134,8071); SetMultiCastSpell(134,0)")) &&
        Buttons[133] == 0 && CursorEquals(TEXT("spell"), Renew) &&
        PacketEquals(133, StoneskinTotem) && PacketEquals(133, 0) && Queue.IsEmpty());
    Context.MultiCast.Reset();
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, ActionSnapshot(0, StoneskinTotem, EarthbindTotem));
    WowLuaApi::UpdateMultiCastBar(Lua.GetState());
    TestTrue(TEXT("Reloading the view never reapplies a manually cleared slot"), Buttons[133] == 0 && Queue.IsEmpty());
    // Both direct edits and automatic filling require the current player to be a shaman.
    Handler.EntityManager.GetLocalPlayer()->SetField(UnitField::BYTES_0, 11u | (1u << 8));
    TestTrue(TEXT("Other classes cannot clear or assign any saved multicast action"),
        Lua.ExecuteString(TEXT("SetMultiCastSpell(138,0); SetMultiCastSpell(134,8071)")) &&
        !Client->FillEmptyMultiCastActions(1, StoneskinTotem) &&
        Buttons[133] == 0 && Buttons[137] == StoneskinTotem && Queue.IsEmpty());
    return true;
}
#endif
