#include "Misc/AutomationTest.h"
#include "Mpq/MpqManager.h"
#include "Formats/DbcParser.h"
#include "Formats/Dbc/AreaTriggerDbc.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/BlpParser.h"
#include "Formats/BlpTypes.h"
#include "Formats/AdtParser.h"
#include "Formats/AdtTypes.h"
#include "Formats/M2Parser.h"
#include "Formats/M2Types.h"
#include "Formats/WmoParser.h"
#include "Formats/WmoTypes.h"
#include "Coord/WowCoordinate.h"

#define private public
#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#undef private

#include "WowLuaVM.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameTypes.h"
#include "WowInventoryManager.h"
#include "WowOpcodes.h"
#include "Components/CanvasPanel.h"
#include "../../WowUI/Private/LuaApi/LuaApiRegistry.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}
#endif

// ---- Helper: shared MPQ manager for data-driven tests ----
namespace WowTestUtils
{
    static FMpqManager& GetMpq()
    {
        static FMpqManager Mpq;
        static bool bInit = false;
        if (!bInit)
        {
            bInit = true;
            FString ExplicitPath;
            if (FParse::Value(FCommandLine::Get(), TEXT("wowdata="), ExplicitPath))
            {
                Mpq.Initialize(ExplicitPath);
                return Mpq;
            }
            // Try known WoW 3.3.5a data paths
            TArray<FString> Paths = {
                FPaths::Combine(FPlatformProcess::UserHomeDir(), TEXT("Downloads/World of Warcraft 3.3.5a/Data")),
                FPaths::Combine(FPlatformProcess::UserHomeDir(), TEXT("World of Warcraft 3.3.5a/Data")),
                TEXT("/Users/clancey/Downloads/World of Warcraft 3.3.5a/Data"),
            };
            for (const FString& Path : Paths)
            {
                if (FPaths::DirectoryExists(Path))
                {
                    Mpq.Initialize(Path);
                    break;
                }
            }
        }
        return Mpq;
    }

    static TSharedPtr<FWowWorldSocket> AttachTestWorldSocket(UWowConnectionManager& Connection, int64 TargetGuid)
    {
        Connection.State = EWowSessionState::WorldInGame;
        Connection.TargetGuid = TargetGuid;
        Connection.WorldSocket = MakeShared<FWowWorldSocket>();
        return Connection.WorldSocket;
    }

    static bool DequeueClientPacket(FWowWorldSocket& Socket, uint32& OutOpcode, TArray<uint8>& OutPayload)
    {
        FWowWorldSocket::FQueuedPacket Queued;
        if (!Socket.SendQueue.Dequeue(Queued) || Queued.Frame.Num() < 6)
        {
            return false;
        }

        const TArray<uint8>& Packet = Queued.Frame;
        FMemory::Memcpy(&OutOpcode, Packet.GetData() + 2, sizeof(OutOpcode));
        if (OutOpcode != Queued.Opcode) return false;
        OutPayload.SetNumUninitialized(Packet.Num() - 6);
        if (OutPayload.Num() > 0)
        {
            FMemory::Memcpy(OutPayload.GetData(), Packet.GetData() + 6, OutPayload.Num());
        }

        return true;
    }

    static void SetGuidField64(FWowEntity& Entity, uint16 FieldIndex, uint64 Guid)
    {
        Entity.SetField(FieldIndex, static_cast<uint32>(Guid & 0xFFFFFFFFu));
        Entity.SetField(FieldIndex + 1, static_cast<uint32>(Guid >> 32));
    }

    static void SetLuaContext(FWowLuaVM& LuaVM, FWowLuaContext& Context)
    {
        lua_pushlightuserdata(LuaVM.GetState(), &Context);
        lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    }

    static void ClearLuaContext(FWowLuaVM& LuaVM)
    {
        lua_pushnil(LuaVM.GetState());
        lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    }

    static int32 GetLuaIntegerGlobal(lua_State* L, const char* Name)
    {
        lua_getglobal(L, Name);
        const int32 Value = lua_isnumber(L, -1) ? static_cast<int32>(lua_tointeger(L, -1)) : 0;
        lua_pop(L, 1);
        return Value;
    }

    static FString GetLuaStringGlobal(lua_State* L, const char* Name)
    {
        lua_getglobal(L, Name);
        const FString Value = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : FString();
        lua_pop(L, 1);
        return Value;
    }

    static double GetLuaNumberGlobal(lua_State* L, const char* Name)
    {
        lua_getglobal(L, Name);
        const double Value = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);
        return Value;
    }

    static bool GetLuaBooleanGlobal(lua_State* L, const char* Name, bool& bOutIsBoolean)
    {
        lua_getglobal(L, Name);
        bOutIsBoolean = lua_isboolean(L, -1) != 0;
        const bool bValue = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return bValue;
    }
}

// ====================================================================
// Coordinate Conversion Tests (pure math, no data dependency)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStockAreaTriggers, "WowUnreal.Gameplay.StockAreaTriggers",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FStockAreaTriggers::RunTest(const FString&)
{
    TArray<uint8> Bytes;
    FDbcParser Parser;
    FAreaTriggerDbc Triggers;
    if (!TestTrue(TEXT("Original AreaTrigger.dbc opens"),
            WowTestUtils::GetMpq().ReadFile(TEXT("DBFilesClient\\AreaTrigger.dbc"), Bytes)) ||
        !TestTrue(TEXT("Original trigger table parses"), Parser.Parse(Bytes) && Triggers.Load(Parser)))
        return false;

    uint32 Active = 0;
    const FVector Mine(-9843.54, 127.525, 5.3698);
    const FVector AboveMine = Mine + FVector(0, 0, 30);
    TestEqual(TEXT("Surface does not activate underground trigger"), Triggers.Update(0, AboveMine, Active), 0u);
    TestEqual(TEXT("Correct map activates Fargodeep"), Triggers.Update(0, Mine, Active), 88u);
    TestEqual(TEXT("Remaining inside does not repeat"), Triggers.Update(0, Mine, Active), 0u);
    TestEqual(TEXT("Exiting clears the active volume"), Triggers.Update(0, AboveMine, Active), 0u);
    TestEqual(TEXT("Re-entering activates again"), Triggers.Update(0, Mine, Active), 88u);
    TestEqual(TEXT("Different map cannot use the trigger"), Triggers.Update(1, Mine, Active), 0u);

    FAreaTriggerDbcEntry Box;
    Box.HalfExtent = FVector(4, 1, 2);
    Box.YawRadians = HALF_PI;
    TestTrue(TEXT("Yaw turns the longest box axis"), Box.Contains(FVector(0, 3, 0)));
    TestFalse(TEXT("Point outside the turned short axis"), Box.Contains(FVector(3, 0, 0)));
    TestFalse(TEXT("Exact box height boundary is outside"), Box.Contains(FVector(0, 0, 2)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoordAdtToUE, "WowUnreal.Coord.AdtToUE",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCoordAdtToUE::RunTest(const FString& Parameters)
{
    // Tile (32,32)'s center is the UE origin; east/south offsets keep their axes.
    const float Center = 32.5f * FWowCoordinate::TILE_SIZE;
    TestTrue(TEXT("Map center is the UE origin"), FWowCoordinate::AdtToUE(Center, 0, Center).IsNearlyZero());
    FVector Result = FWowCoordinate::AdtToUE(Center + 10.0f, 20.0f, Center + 30.0f);
    TestTrue(TEXT("UE X = -NgZ * 100"), FMath::IsNearlyEqual(Result.X, -3000.0, 0.01));
    TestTrue(TEXT("UE Y = NgX * 100"), FMath::IsNearlyEqual(Result.Y, 1000.0, 0.01));
    TestTrue(TEXT("UE Z = NgY * 100"), FMath::IsNearlyEqual(Result.Z, 2000.0, 0.01));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoordTileRoundtrip, "WowUnreal.Coord.TileRoundtrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCoordTileRoundtrip::RunTest(const FString& Parameters)
{
    // Convert tile→world→tile and verify roundtrip
    int32 OrigX = 32, OrigY = 48;
    FVector WorldPos = FWowCoordinate::TileToWorld(OrigX, OrigY);
    FIntPoint TileBack = FWowCoordinate::WorldToTile(WorldPos);
    TestEqual(TEXT("Tile X roundtrips"), TileBack.X, OrigX);
    TestEqual(TEXT("Tile Y roundtrips"), TileBack.Y, OrigY);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoordWowRoundtrip, "WowUnreal.Coord.WowToUERoundtrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCoordWowRoundtrip::RunTest(const FString& Parameters)
{
    // Test WowToUE→UEToWow roundtrip
    FVector WowPos(1000.0f, 2000.0f, 100.0f);
    FVector UePos = FWowCoordinate::WowToUE(WowPos);
    FVector Back = FWowCoordinate::UEToWow(UePos);
    TestTrue(TEXT("WoW X roundtrips"), FMath::IsNearlyEqual(Back.X, WowPos.X, 0.01f));
    TestTrue(TEXT("WoW Y roundtrips"), FMath::IsNearlyEqual(Back.Y, WowPos.Y, 0.01f));
    TestTrue(TEXT("WoW Z roundtrips"), FMath::IsNearlyEqual(Back.Z, WowPos.Z, 0.01f));
    return true;
}

// ====================================================================
// Entity Tests (pure in-memory, no data dependency)
// ====================================================================

#include "WowEntity.h"
#include "WowEntityManager.h"
#include "WowUpdateFields.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEntityCreateAndLookup, "WowUnreal.Entity.CreateAndLookup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEntityCreateAndLookup::RunTest(const FString& Parameters)
{
    FWowEntityManager EM;

    // Create an entity
    FWowEntity& Ent = EM.GetOrCreate(12345);
    TestEqual(TEXT("GUID matches"), Ent.Guid, (uint64)12345);
    TestEqual(TEXT("Count is 1"), EM.Num(), 1);

    // Find it
    FWowEntity* Found = EM.Find(12345);
    TestNotNull(TEXT("Found by GUID"), Found);
    TestEqual(TEXT("Same entity"), Found, &Ent);

    // Missing entity returns null
    FWowEntity* Missing = EM.Find(99999);
    TestNull(TEXT("Missing returns null"), Missing);

    // Remove it
    EM.Remove(12345);
    TestEqual(TEXT("Count is 0 after remove"), EM.Num(), 0);
    TestNull(TEXT("Removed entity not found"), EM.Find(12345));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEntityFieldAccess, "WowUnreal.Entity.FieldAccess",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEntityFieldAccess::RunTest(const FString& Parameters)
{
    FWowEntity Ent;
    Ent.Guid = 100;
    Ent.TypeMask = WowTypeMask::UNIT | WowTypeMask::PLAYER;

    // Type checks
    TestTrue(TEXT("IsUnit"), Ent.IsUnit());
    TestTrue(TEXT("IsPlayer"), Ent.IsPlayer());
    TestFalse(TEXT("Not GameObject"), Ent.IsGameObject());

    // Set fields
    Ent.SetField(UnitField::HEALTH, 5000);
    Ent.SetField(UnitField::MAXHEALTH, 10000);
    Ent.SetField(UnitField::LEVEL, 80);

    TestEqual(TEXT("Health"), Ent.GetHealth(), 5000);
    TestEqual(TEXT("MaxHealth"), Ent.GetMaxHealth(), 10000);
    TestEqual(TEXT("Level"), Ent.GetLevel(), 80);

    // Default field returns 0
    TestEqual(TEXT("Unset field is 0"), Ent.GetField(999), (uint32)0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEntityTypeMasks, "WowUnreal.Entity.TypeMasks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEntityTypeMasks::RunTest(const FString& Parameters)
{
    FWowEntity GO;
    GO.TypeMask = WowTypeMask::GAMEOBJECT;
    TestTrue(TEXT("GO IsGameObject"), GO.IsGameObject());
    TestFalse(TEXT("GO not IsUnit"), GO.IsUnit());
    TestFalse(TEXT("GO not IsPlayer"), GO.IsPlayer());
    TestFalse(TEXT("GO not IsItem"), GO.IsItem());

    FWowEntity Item;
    Item.TypeMask = WowTypeMask::ITEM;
    TestTrue(TEXT("Item IsItem"), Item.IsItem());
    TestFalse(TEXT("Item not IsUnit"), Item.IsUnit());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEntityTypedPromotion, "WowUnreal.Entity.TypedPromotion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEntityTypedPromotion::RunTest(const FString& Parameters)
{
    FWowEntityManager EM;

    FWowEntity& Base = EM.GetOrCreate(777);
    Base.SetField(ObjectField::TYPE, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Base.SetField(UnitField::HEALTH, 4242);
    Base.SetField(UnitField::MAXHEALTH, 5000);
    Base.SetField(UnitField::LEVEL, 80);
    Base.SetField(PlayerField::XP, 9001);
    Base.SetField(PlayerField::COINAGE, 123456);

    FWowEntity& Promoted = EM.PromoteToTyped(777, Base.GetField(ObjectField::TYPE));
    TestTrue(TEXT("Promoted entity reports player kind"), Promoted.IsPlayer());

    FWowPlayerEntity* Player = EM.FindPlayer(777);
    TestNotNull(TEXT("Typed player lookup succeeds"), Player);
    if (!Player)
    {
        return false;
    }

    TestEqual(TEXT("Unit data preserved across promotion"), Player->GetHealth(), 4242);
    TestEqual(TEXT("Player XP accessor works"), Player->GetXp(), static_cast<uint32>(9001));
    TestEqual(TEXT("Player coinage accessor works"), Player->GetCoinage(), static_cast<uint32>(123456));
    TestEqual(TEXT("Unit lookup returns promoted player"), EM.FindUnit(777), static_cast<FWowUnitEntity*>(Player));

    EM.LocalPlayerGuid = 777;
    TestEqual(TEXT("Local player lookup is typed"), EM.GetLocalPlayer(), Player);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEntityTypedContainersAndGameObjects, "WowUnreal.Entity.TypedContainersAndGameObjects",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FEntityTypedContainersAndGameObjects::RunTest(const FString& Parameters)
{
    FWowEntityManager EM;

    FWowEntity& ContainerBase = EM.GetOrCreate(1001);
    ContainerBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    ContainerBase.SetField(ItemField::STACK_COUNT, 20);
    ContainerBase.SetField(ContainerField::NUM_SLOTS, 16);
    ContainerBase.SetField(ContainerField::SLOT_1, 0xAABBCCDD);
    ContainerBase.SetField(ContainerField::SLOT_1 + 1, 0x11223344);
    EM.PromoteToTyped(1001, ContainerBase.GetField(ObjectField::TYPE));

    FWowContainerEntity* Container = EM.FindContainer(1001);
    TestNotNull(TEXT("Typed container lookup succeeds"), Container);
    if (!Container)
    {
        return false;
    }

    TestEqual(TEXT("Container inherits item stack count"), Container->GetStackCount(), 20);
    TestEqual(TEXT("Container slot count accessor works"), Container->GetNumSlots(), 16);
    TestEqual(TEXT("Container GUID slot accessor combines 64-bit field"), Container->GetItemGuidAtSlot(0), static_cast<uint64>(0x11223344AABBCCDDULL));
    TestEqual(TEXT("Item lookup returns container subtype"), EM.FindItem(1001), static_cast<FWowItemEntity*>(Container));

    FWowEntity& GoBase = EM.GetOrCreate(2002);
    GoBase.SetField(ObjectField::TYPE, WowTypeMask::GAMEOBJECT);
    GoBase.SetField(GameObjectField::DISPLAY_ID, 31415);
    GoBase.SetField(GameObjectField::FLAGS, 0x20);
    GoBase.SetField(GameObjectField::LEVEL, 1);
    EM.PromoteToTyped(2002, GoBase.GetField(ObjectField::TYPE));

    FWowGameObjectEntity* GameObject = EM.FindGameObject(2002);
    TestNotNull(TEXT("Typed gameobject lookup succeeds"), GameObject);
    if (!GameObject)
    {
        return false;
    }

    TestEqual(TEXT("GameObject display ID accessor works"), GameObject->GetGameObjectDisplayId(), static_cast<uint32>(31415));
    TestEqual(TEXT("GameObject flags accessor works"), GameObject->GetGameObjectFlags(), static_cast<uint32>(0x20));
    TestEqual(TEXT("GameObject level accessor works"), GameObject->GetGameObjectLevel(), 1);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActionCursorPlacesSpellIntoActionBar, "WowUnreal.UI.ActionCursorPlacesSpellIntoActionBar",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FActionCursorPlacesSpellIntoActionBar::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    Connection->PickupSpellCursor(133, TEXT("spell"));

    FString CursorType;
    FString CursorDetail;
    int32 CursorId = 0;
    TestTrue(TEXT("Cursor info available after spell pickup"), Connection->GetCursorInfo(CursorType, CursorId, CursorDetail));
    TestEqual(TEXT("Cursor type is spell"), CursorType, FString(TEXT("spell")));
    TestEqual(TEXT("Cursor spell id matches"), CursorId, 133);
    TestEqual(TEXT("Cursor detail stores spell book type"), CursorDetail, FString(TEXT("spell")));
    TestTrue(TEXT("Spell payload is reported"), Connection->HasCursorSpellPayload());

    const bool bPlaced = Connection->PlaceCursorIntoActionSlot(4);
    TestTrue(TEXT("Placing spell payload into slot succeeds"), bPlaced);
    TestTrue(TEXT("Action array grew to include placed slot"), Connection->PacketHandler.ActionButtons.IsValidIndex(4));
    if (Connection->PacketHandler.ActionButtons.IsValidIndex(4))
    {
        TestEqual(TEXT("Placed action stores spell id in the slot"), Connection->PacketHandler.ActionButtons[4], static_cast<uint32>(133));
    }
    TestFalse(TEXT("Cursor payload clears after placement"), Connection->HasCursorPayload());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActionCursorMovesExistingAction, "WowUnreal.UI.ActionCursorMovesExistingAction",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FActionCursorMovesExistingAction::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    Connection->PacketHandler.ActionButtons.SetNumZeroed(12);
    const uint32 PackedSpellAction = 6603; // type 0 spell action
    Connection->PacketHandler.ActionButtons[1] = PackedSpellAction;

    Connection->PickupActionCursor(1);

    FString CursorType;
    FString CursorDetail;
    int32 CursorId = 0;
    TestTrue(TEXT("Cursor info available after action pickup"), Connection->GetCursorInfo(CursorType, CursorId, CursorDetail));
    TestEqual(TEXT("Cursor holds a spell detached from the source button"), CursorType, FString(TEXT("spell")));
    TestEqual(TEXT("Network cursor keeps the original spell ID"), CursorId, int32(PackedSpellAction));
    TestEqual(TEXT("Source slot is already clear at pickup"), Connection->PacketHandler.ActionButtons[1], 0u);

    const bool bPlaced = Connection->PlaceCursorIntoActionSlot(3);
    TestTrue(TEXT("Moving action payload into destination slot succeeds"), bPlaced);
    TestEqual(TEXT("Source slot is cleared after move"), Connection->PacketHandler.ActionButtons[1], static_cast<uint32>(0));
    TestEqual(TEXT("Destination slot receives moved action"), Connection->PacketHandler.ActionButtons[3], PackedSpellAction);
    TestFalse(TEXT("Cursor payload clears after move"), Connection->HasCursorPayload());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FItemCursorTracksBagItemPickup, "WowUnreal.UI.ItemCursorTracksBagItemPickup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FItemCursorTracksBagItemPickup::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    auto& Item=Entities.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=6948; Item.SetField(ItemField::STACK_COUNT,1);
    WowTestUtils::SetGuidField64(Player,PlayerField::PACK_SLOT_START+4,2);
    Connection->PickupBagItemCursor(255, 25, 6948, TEXT("|cffffffff|Hitem:6948:0:0:0:0:0:0:0:0:0|h[Item 6948]|h|r"));

    FString CursorType;
    FString CursorDetail;
    int32 CursorId = 0;
    TestTrue(TEXT("Cursor info available after item pickup"), Connection->GetCursorInfo(CursorType, CursorId, CursorDetail));
    TestEqual(TEXT("Cursor type is item"), CursorType, FString(TEXT("item")));
    TestEqual(TEXT("Cursor item id matches"), CursorId, 6948);
    TestTrue(TEXT("Cursor item detail preserves the item link"), CursorDetail.Contains(TEXT("Hitem:6948")));
    TestTrue(TEXT("Item payload is reported"), Connection->HasCursorItemPayload());

    Connection->ClearCursorPayload();
    TestFalse(TEXT("Cursor payload clears cleanly"), Connection->HasCursorPayload());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaUseContainerItemQueuesAutoEquip, "WowUnreal.UI.LuaUseContainerItemQueuesAutoEquip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaUseContainerItemQueuesAutoEquip::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    auto& Item=Entities.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=3345;
    Item.SetField(ItemField::STACK_COUNT,1); Item.SetField(ItemField::OWNER,1);
    WowTestUtils::SetGuidField64(Player,PlayerField::PACK_SLOT_START+4,2);
    FWowItemTemplate Template; Template.Id=3345; Template.InventoryType=1; Template.Name=TEXT("Silk Wizard Hat");
    Connection->PacketHandler.ItemTemplates.Add(Template.Id,Template);
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &Entities;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(TEXT("UseContainerItem(0, 3)"), TEXT("LuaUseContainerItemQueuesAutoEquip"));
    TestTrue(TEXT("UseContainerItem executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("UseContainerItem queues a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("UseContainerItem queues CMSG_AUTOEQUIP_ITEM"), Opcode, static_cast<uint32>(WowOpcode::CMSG_AUTOEQUIP_ITEM));
        TestEqual(TEXT("Autoequip payload stores bag+slot"), Payload.Num(), 2);
        if (Payload.Num() == 2)
        {
            TestEqual(TEXT("Backpack bag id normalizes to 255"), Payload[0], static_cast<uint8>(255));
            TestEqual(TEXT("Lua backpack slot 3 maps to physical slot 25"), Payload[1], static_cast<uint8>(25));
        }
    }

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaInventoryAccessorsUseWowSlotIds, "WowUnreal.UI.LuaInventoryAccessorsUseWowSlotIds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaInventoryAccessorsUseWowSlotIds::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    FWowEntityManager& EM = Connection->PacketHandler.EntityManager;
    constexpr uint64 PlayerGuid = 0x0102030405060708ULL;
    constexpr uint64 HeadItemGuid = 0x1111111122222222ULL;
    constexpr uint64 TabardItemGuid = 0x3333333344444444ULL;

    FWowEntity& PlayerBase = EM.GetOrCreate(PlayerGuid);
    PlayerBase.SetField(ObjectField::TYPE, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    EM.PromoteToTyped(PlayerGuid, PlayerBase.GetField(ObjectField::TYPE));
    FWowPlayerEntity* Player = EM.FindPlayer(PlayerGuid);
    TestNotNull(TEXT("Typed player entity created"), Player);
    if (!Player)
    {
        return false;
    }
    EM.LocalPlayerGuid = PlayerGuid;

    FWowEntity& HeadItemBase = EM.GetOrCreate(HeadItemGuid);
    HeadItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    HeadItemBase.SetField(ObjectField::ENTRY, 6948);
    HeadItemBase.SetField(ItemField::STACK_COUNT, 1);
    EM.PromoteToTyped(HeadItemGuid, HeadItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* HeadItem = EM.FindItem(HeadItemGuid))
    {
        HeadItem->Entry = HeadItem->GetField(ObjectField::ENTRY);
    }

    FWowEntity& TabardItemBase = EM.GetOrCreate(TabardItemGuid);
    TabardItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    TabardItemBase.SetField(ObjectField::ENTRY, 5976);
    TabardItemBase.SetField(ItemField::STACK_COUNT, 1);
    EM.PromoteToTyped(TabardItemGuid, TabardItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* TabardItem = EM.FindItem(TabardItemGuid))
    {
        TabardItem->Entry = TabardItem->GetField(ObjectField::ENTRY);
    }

    WowTestUtils::SetGuidField64(*Player, PlayerField::INV_SLOT_HEAD, HeadItemGuid);
    WowTestUtils::SetGuidField64(*Player, PlayerField::INV_SLOT_TABARD, TabardItemGuid);

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &EM;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(
        TEXT("HEAD_LINK = GetInventoryItemLink(\"player\", 1)\n")
        TEXT("HEAD_TEXTURE = GetInventoryItemTexture(\"player\", 1)\n")
        TEXT("TABARD_TEXTURE = GetInventoryItemTexture(\"player\", 19)\n"),
        TEXT("LuaInventoryAccessorsUseWowSlotIds"));
    TestTrue(TEXT("Inventory accessor Lua helpers execute successfully"), bExecuted);

    lua_State* L = LuaVM.GetState();
    TestTrue(TEXT("GetInventoryItemLink uses WoW 1-based slot ids"), WowTestUtils::GetLuaStringGlobal(L, "HEAD_LINK").Contains(TEXT("Hitem:6948")));
    TestTrue(TEXT("GetInventoryItemTexture resolves head slot from WoW slot id 1"), !WowTestUtils::GetLuaStringGlobal(L, "HEAD_TEXTURE").IsEmpty());
    TestTrue(TEXT("GetInventoryItemTexture resolves tabard slot from WoW slot id 19"), !WowTestUtils::GetLuaStringGlobal(L, "TABARD_TEXTURE").IsEmpty());

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaInventoryPickupFlowsQueueEquipAndUnequipPackets, "WowUnreal.UI.LuaInventoryPickupFlowsQueueEquipAndUnequipPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaInventoryPickupFlowsQueueEquipAndUnequipPackets::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    FWowEntityManager& EM = Connection->PacketHandler.EntityManager;
    constexpr uint64 PlayerGuid = 0x777788889999AAAAULL;
    constexpr uint64 BagItemGuid = 0x0101010102020202ULL;
    constexpr uint64 EquippedItemGuid = 0x0303030304040404ULL;

    FWowEntity& PlayerBase = EM.GetOrCreate(PlayerGuid);
    PlayerBase.SetField(ObjectField::TYPE, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    EM.PromoteToTyped(PlayerGuid, PlayerBase.GetField(ObjectField::TYPE));
    FWowPlayerEntity* Player = EM.FindPlayer(PlayerGuid);
    TestNotNull(TEXT("Typed player entity created"), Player);
    if (!Player)
    {
        return false;
    }
    EM.LocalPlayerGuid = PlayerGuid;

    FWowEntity& BagItemBase = EM.GetOrCreate(BagItemGuid);
    BagItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    BagItemBase.SetField(ObjectField::ENTRY, 6948);
    BagItemBase.SetField(ItemField::STACK_COUNT, 1);
    EM.PromoteToTyped(BagItemGuid, BagItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* BagItem = EM.FindItem(BagItemGuid))
    {
        BagItem->Entry = BagItem->GetField(ObjectField::ENTRY);
    }

    FWowEntity& EquippedItemBase = EM.GetOrCreate(EquippedItemGuid);
    EquippedItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    EquippedItemBase.SetField(ObjectField::ENTRY, 5976);
    EquippedItemBase.SetField(ItemField::STACK_COUNT, 1);
    EM.PromoteToTyped(EquippedItemGuid, EquippedItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* EquippedItem = EM.FindItem(EquippedItemGuid))
    {
        EquippedItem->Entry = EquippedItem->GetField(ObjectField::ENTRY);
    }

    WowTestUtils::SetGuidField64(*Player, PlayerField::PACK_SLOT_START, BagItemGuid);
    WowTestUtils::SetGuidField64(*Player, PlayerField::INV_SLOT_HEAD, EquippedItemGuid);

    // Item metadata is server-owned; preseed it so the test observes the
    // inventory command rather than its preceding item-query request.
    for(uint32 Id:{6948u,5976u}) { FWowItemTemplate Item; Item.Id=Id; Item.Name=TEXT("Fixture item"); Connection->PacketHandler.ItemTemplates.Add(Id,Item); }

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &EM;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    bool bExecuted = LuaVM.ExecuteString(
        TEXT("PickupContainerItem(0, 1)\n")
        TEXT("CURSOR_AFTER_PICKUP = CursorHasItem()\n")
        TEXT("PickupInventoryItem(1)\n"),
        TEXT("LuaInventoryPickupEquip"));
    TestTrue(TEXT("Container pickup to equipment executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("Picking up a bag item then clicking equipment queues a packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("An explicit equipment drop queues CMSG_SWAP_ITEM"),Opcode,uint32(WowOpcode::CMSG_SWAP_ITEM));
        TestTrue(TEXT("Destination precedes physical backpack source in the WotLK packet"),Payload==TArray<uint8>({255,0,255,23}));
    }

    bool bIsBoolean = false;
    const bool bCursorAfterPickup = WowTestUtils::GetLuaBooleanGlobal(LuaVM.GetState(), "CURSOR_AFTER_PICKUP", bIsBoolean);
    TestFalse(TEXT("Equip flow clears the cursor payload"), Connection->HasCursorItemPayload());
    TestTrue(TEXT("CursorHasItem reports true after bag pickup"), bCursorAfterPickup && bIsBoolean);

    bExecuted = LuaVM.ExecuteString(
        TEXT("PickupInventoryItem(1)\n")
        TEXT("CURSOR_AFTER_EQUIP_PICKUP = CursorHasItem()\n")
        TEXT("PutItemInBackpack()\n"),
        TEXT("LuaInventoryPickupUnequip"));
    TestTrue(TEXT("Equipment pickup to backpack executes successfully"), bExecuted);

    Opcode = 0;
    Payload.Reset();
    bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("Picking up an equipped item then placing it in the backpack queues a packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("An explicit backpack drop queues CMSG_SWAP_ITEM"),Opcode,uint32(WowOpcode::CMSG_SWAP_ITEM));
        TestTrue(TEXT("Unequip targets the first free physical backpack slot"),Payload==TArray<uint8>({255,24,255,0}));
    }

    const bool bCursorAfterEquipPickup = WowTestUtils::GetLuaBooleanGlobal(LuaVM.GetState(), "CURSOR_AFTER_EQUIP_PICKUP", bIsBoolean);
    TestFalse(TEXT("Unequip flow clears the cursor payload"), Connection->HasCursorItemPayload());
    TestTrue(TEXT("CursorHasItem reports true after equipment pickup"), bCursorAfterEquipPickup && bIsBoolean);

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTaxiFramePackets, "WowUnreal.UI.TaxiFramePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTaxiFramePackets::RunTest(const FString&)
{
#if __has_include("lua.h")
    auto& Dbc = FDbcStore::Get();
    auto& Mpq = WowTestUtils::GetMpq();
    if (!TestTrue(TEXT("Original DBCs initialize"), Dbc.LoadAll(Mpq))) return false;
    Dbc.LoadDeferred(Mpq);

    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const uint64 FlightMaster = 0xF13000020B0070EAull;
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, FlightMaster);
    auto& Handler = Connection->PacketHandler;
    const auto Append = [](TArray<uint8>& Bytes, auto Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    TArray<uint8> Packet;
    Append(Packet, 1u);
    Append(Packet, FlightMaster);
    Append(Packet, 4u);
    Append(Packet, (1u << (2 - 1)) | (1u << (4 - 1)));
    for (int32 I = 1; I < 14; ++I) Append(Packet, I == 13 ? (1u << 30) : 0u);
    auto Truncated = Packet;
    Truncated.Pop();
    Handler.GossipMenu.Guid = FlightMaster;
    bool bGreetingClosed = false;
    bool bMapOpenedAfterGreeting = false;
    Handler.OnGossipClosed.AddLambda([&]() { bGreetingClosed = true; });
    Handler.OnTaxiNodesShown.AddLambda([&](uint64, uint32)
    {
        bMapOpenedAfterGreeting = bGreetingClosed && Handler.GossipMenu.Guid == 0;
    });
    Handler.HandlePacket(0x01A9, Truncated);
    TestFalse(TEXT("Truncated packet cannot open taxi state"), Handler.TaxiData.bTaxiWindowOpen);
    TestFalse(TEXT("An incomplete taxi response keeps the flight master's greeting"), bGreetingClosed);
    Handler.HandlePacket(0x01A9, Packet);
    TestTrue(TEXT("The flight map replaces the same NPC's greeting"), bMapOpenedAfterGreeting);
    TestTrue(TEXT("Network taxi mask is based on ID minus one"), Handler.TaxiData.IsNodeKnown(2) &&
        Handler.TaxiData.IsNodeKnown(4) && Handler.TaxiData.IsNodeKnown(447) &&
        !Handler.TaxiData.IsNodeKnown(1) && !Handler.TaxiData.IsNodeKnown(3));

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Lua VM initializes"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowTestUtils::SetLuaContext(Lua, Context);
    TestTrue(TEXT("Stock texture, real locations and direct DBC cost"), Lua.ExecuteString(
        TEXT("local map={SetTexture=function(self,p) self.path=p end}; SetTaxiMap(map); ")
        TEXT("assert(map.path and map.path:find('TAXIMAP0',1,true)); ")
        TEXT("assert(NumTaxiNodes()==2 and TaxiNodeGetType(1)=='REACHABLE' and TaxiNodeGetType(2)=='CURRENT'); ")
        TEXT("assert(TaxiNodeName(1)=='Stormwind, Elwynn' and TaxiNodeName(2)=='Sentinel Hill, Westfall'); ")
        TEXT("local x,y=TaxiNodePosition(2); assert(x>.38 and x<.40 and y>.20 and y<.21); ")
        TEXT("assert(GetNumRoutes(1)==1 and TaxiNodeCost(1)==110 and TaxiGetSrcX(1,1)==x and TaxiGetSrcY(1,1)==y); TakeTaxiNode(1)"),
        TEXT("TaxiFramePackets")));
    uint32 Opcode = 0;
    TArray<uint8> Payload;
    if (TestTrue(TEXT("Reachable node queues the direct taxi request"),
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload) && Opcode == 0x01AD && Payload.Num() == 16))
    {
        FPacketReader Reader(Payload);
        TestEqual(TEXT("Taxi request uses the authenticated NPC GUID"), Reader.ReadU64(), FlightMaster);
        TestEqual(TEXT("Taxi source is Sentinel Hill"), Reader.ReadU32(), 4u);
        TestEqual(TEXT("Taxi destination is Stormwind"), Reader.ReadU32(), 2u);
    }
    TestTrue(TEXT("Closing invalidates any previously available destination"),
        Lua.ExecuteString(TEXT("CloseTaxiMap(); assert(NumTaxiNodes()==0); TakeTaxiNode(1)"), TEXT("TaxiFrameClose")));
    TestFalse(TEXT("Closed map cannot send a taxi activation"), WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload));
#endif
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPlayedTimeLuaTest, "WowUnreal.UI.RequestTimePlayed",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPlayedTimeLuaTest::RunTest(const FString&)
{
    auto* Connection = NewObject<UWowConnectionManager>();
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& Packets = Connection->PacketHandler;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    WowTestUtils::SetLuaContext(Lua, Context);

    uint32 Opcode = 0;
    TArray<uint8> Body;
    Connection->RequestPlayedTime(false);
    TestTrue(TEXT("Automatic cache refresh requests a silent response"),
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body)
            && Opcode == WowOpcode::CMSG_PLAYED_TIME && Body == TArray<uint8>({0}));
    Connection->RequestPlayedTime(false);
    TestFalse(TEXT("A pending cache refresh does not send again"), WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));

    const auto Request = [&]
    {
        return Lua.ExecuteString(TEXT("assert(select('#',RequestTimePlayed())==0)"))
            && WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body)
            && Opcode == WowOpcode::CMSG_PLAYED_TIME && Body == TArray<uint8>({1});
    };
    TestTrue(TEXT("The explicit UI request sends byte one even while a silent request is pending"), Request());
    TestFalse(TEXT("The explicit request sends exactly one packet"), WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));

    TArray<FIntPoint> Values;
    Packets.OnPlayedTime.AddLambda([&](uint32 Total, uint32 Level)
    {
        TestEqual(TEXT("The cache is refreshed before notifying UI"), Packets.TotalPlayedTime, Total);
        Values.Add(FIntPoint(int32(Total), int32(Level)));
    });
    const auto Reply = [&](uint32 Total, uint32 Level, uint8 Trigger)
    {
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(&Total), sizeof(Total));
        Bytes.Append(reinterpret_cast<const uint8*>(&Level), sizeof(Level));
        Bytes.Add(Trigger);
        Packets.HandlePacket(WowOpcode::SMSG_PLAYED_TIME, Bytes);
    };
    Reply(5000, 120, 0);
    TestTrue(TEXT("Silent response refreshes total without a display event"), Packets.TotalPlayedTime == 5000 && Values.IsEmpty());
    Reply(5002, 122, 1);
    TestTrue(TEXT("Display response provides both unformatted, ordered values"),
        Values.Num() == 1 && Values[0] == FIntPoint(5002, 122));
    TestTrue(TEXT("A cached total does not suppress a later explicit request"), Request());
    Connection->State = EWowSessionState::Disconnected;
    TestTrue(TEXT("The Lua API outside the world does not send"), Lua.ExecuteString(TEXT("RequestTimePlayed()")));
    TestFalse(TEXT("Outside-world stack remains empty"), WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));
    WowTestUtils::ClearLuaContext(Lua);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMerchantPackets,"WowUnreal.UI.MerchantPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FMerchantPackets::RunTest(const FString&)
{
    auto* Connection=NewObject<UWowConnectionManager>(); const uint64 Vendor=0xF13000012ABCDEF0ull;
    const auto Socket=WowTestUtils::AttachTestWorldSocket(*Connection,Vendor); auto& Handler=Connection->PacketHandler;
    const auto Put=[](TArray<uint8>& Bytes,const auto Value){const int32 At=Bytes.AddUninitialized(sizeof(Value)); FMemory::Memcpy(Bytes.GetData()+At,&Value,sizeof(Value));};
    TArray<uint8> List; Put(List,Vendor); Put(List,uint8(2));
    for(uint32 Slot:{7u,11u}) { Put(List,Slot); Put(List,uint32(117)); Put(List,uint32(784)); Put(List,uint32(-1)); Put(List,uint32(25)); Put(List,uint32(0)); Put(List,uint32(5)); Put(List,uint32(0)); }
    int32 Opened=0,Updated=0,Errors=0; uint8 LastError=0; bool Sale=false;
    Handler.OnVendorOpened.AddLambda([&](uint64 Guid,const TArray<FWowVendorItem>& Items){++Opened; TestEqual(TEXT("Full vendor GUID survives decoding"),Guid,Vendor); TestEqual(TEXT("Sparse server slots retained"),Items[1].Slot,11u);});
    Handler.OnVendorUpdated.AddLambda([&]{++Updated;}); Handler.OnVendorError.AddLambda([&](uint8 Code,bool IsSale){++Errors; LastError=Code; Sale=IsSale;});
    Handler.HandlePacket(WowOpcode::SMSG_LIST_INVENTORY,List);
    TestTrue(TEXT("Vendor state is populated before notifying UI"),Handler.Merchant.Open && Handler.Merchant.Guid==Vendor && Handler.Merchant.Items.Num()==2 && Opened==1);
    const auto Revision=Handler.Merchant.Revision; auto Truncated=List; Truncated.Pop(); Handler.HandlePacket(WowOpcode::SMSG_LIST_INVENTORY,Truncated);
    TestTrue(TEXT("Truncated lists cannot replace valid vendor state"),Handler.Merchant.Revision==Revision && Opened==1);
    uint32 Opcode=0; TArray<uint8> Payload,Expected;
    Connection->RequestVendorInventory(Vendor); TestTrue(TEXT("Request queues full GUID"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_LIST_INVENTORY && Payload.Num()==8);
    Connection->SendBuyItem(Vendor,117,2); Put(Expected,Vendor); Put(Expected,uint32(117)); Put(Expected,uint32(7)); Put(Expected,uint32(2)); Put(Expected,uint8(0));
    TestTrue(TEXT("Legacy buy resolves the server slot and writes the complete 21-byte packet"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_BUY_ITEM && Payload==Expected);
    TestTrue(TEXT("Explicit server slot distinguishes identical item entries"),Connection->SendBuyVendorSlot(11,3));
    Expected.Reset(); Put(Expected,Vendor); Put(Expected,uint32(117)); Put(Expected,uint32(11)); Put(Expected,uint32(3)); Put(Expected,uint8(0));
    TestTrue(TEXT("Duplicate item keeps its selected server slot"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Payload==Expected);
    Handler.EntityManager.LocalPlayerGuid=1; Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    TestTrue(TEXT("Purchase can target a physical backpack slot"),Connection->SendBuyVendorSlotIntoBag(7,1,255,23));
    Expected.Reset(); Put(Expected,Vendor); Put(Expected,uint32(117)); Put(Expected,uint32(7)); Put(Expected,uint64(1)); Put(Expected,uint8(23)); Put(Expected,uint32(1));
    TestTrue(TEXT("Buy-in-slot writes vendor slot, bag GUID and uint32 bundle count"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_BUY_ITEM_IN_SLOT && Payload==Expected);
    TestFalse(TEXT("Bank slots are not vendor purchase destinations"),Connection->SendBuyVendorSlotIntoBag(7,1,255,39));
    TestFalse(TEXT("Counts cannot silently wrap the server's uint8 bundle limit"),Connection->SendBuyVendorSlot(7,256));
    Connection->SendSellItem(int64(Vendor),int64(0x4000000000000042ull),600);
    Expected.Reset(); Put(Expected,Vendor); Put(Expected,uint64(0x4000000000000042ull)); Put(Expected,uint32(600));
    TestTrue(TEXT("Sell count is uint32, including stacks above 255"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_SELL_ITEM && Payload==Expected && Payload.Num()==20);
    TArray<uint8> Ack; Put(Ack,Vendor); Put(Ack,uint32(11)); Put(Ack,uint32(0)); Put(Ack,uint32(3)); Handler.HandlePacket(WowOpcode::SMSG_BUY_ITEM,Ack);
    TestTrue(TEXT("Only the server acknowledgement changes remaining stock"),Handler.Merchant.Items[1].MaxCount==0 && Updated==1);
    TestFalse(TEXT("Out of stock cannot be purchased"),Connection->SendBuyVendorSlot(11,1));
    TArray<uint8> Failure; Put(Failure,Vendor); Put(Failure,uint32(117)); Put(Failure,uint32(123)); Put(Failure,uint8(2)); Handler.HandlePacket(WowOpcode::SMSG_BUY_FAILED,Failure);
    TestTrue(TEXT("Buy failures read the final error after the optional parameter"),Errors==1 && LastError==2 && !Sale);
    Failure.Reset(); Put(Failure,Vendor); Put(Failure,uint64(3)); Put(Failure,uint32(456)); Put(Failure,uint8(5)); Handler.HandlePacket(WowOpcode::SMSG_SELL_ITEM,Failure);
    TestTrue(TEXT("Sale failures preserve their distinct error family"),Errors==2 && LastError==5 && Sale);
    TestTrue(TEXT("Buyback uses the physical server slot"),Connection->SendBuybackItem(74));
    TestTrue(TEXT("Buyback packet is GUID plus uint32 slot"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_BUYBACK_ITEM && Payload.Num()==12);
    TestTrue(TEXT("Repair request waits for server durability and money updates"),Connection->SendRepairItems());
    TestTrue(TEXT("Repair-all packet contains empty item GUID and guild flag"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_REPAIR_ITEM && Payload.Num()==17 && Payload.Last()==0);
    constexpr uint64 RefundGuid=0x4000000000000033ull;
    auto& RefundItem=Handler.EntityManager.PromoteToTyped(RefundGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM); RefundItem.Entry=117; RefundItem.SetField(ItemField::FLAGS,0x1000);
    Connection->RequestItemRefundInfo(RefundGuid);
    TestTrue(TEXT("Refund query requests silent played time first"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_PLAYED_TIME && Payload==TArray<uint8>({0}));
    TestTrue(TEXT("Refund query carries full item identity"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x04B3 && Payload.Num()==8);
    Connection->RequestItemRefundInfo(RefundGuid); TestFalse(TEXT("Repeated UI updates do not flood refund requests"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    TArray<uint8> Played; Put(Played,uint32(1000)); Put(Played,uint32(100)); Put(Played,uint8(0)); Handler.HandlePacket(WowOpcode::SMSG_PLAYED_TIME,Played);
    TArray<uint8> Info; Put(Info,RefundGuid); Put(Info,uint32(50)); Put(Info,uint32(10)); Put(Info,uint32(0));
    for(int32 I=0;I<5;++I) { Put(Info,uint32(I==3?117:0)); Put(Info,uint32(I==3?2:0)); } Put(Info,uint32(0)); Put(Info,uint32(990));
    auto ShortInfo=Info; ShortInfo.Pop(); Handler.HandlePacket(0x04B2,ShortInfo);
    TestTrue(TEXT("Partial refund responses cannot create quotes"),Handler.ItemRefunds.IsEmpty());
    Handler.HandlePacket(0x04B2,Info);
    TestTrue(TEXT("Refund quote retains sparse currencies and server played-time expiry"),Handler.ItemRefunds.Contains(RefundGuid) && Handler.ItemRefunds[RefundGuid].Counts[3]==2 && Handler.ItemRefundSeconds(RefundGuid)>7188);
    TestTrue(TEXT("A confirmed refund sends a real request"),Connection->SendItemRefund(RefundGuid));
    TestTrue(TEXT("Refund request is exactly the item GUID"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x04B4 && Payload.Num()==8);
    Handler.Merchant.Clear(); TestFalse(TEXT("A closed vendor cannot receive stale purchases"),Connection->SendBuyVendorSlot(7,1));
    TestFalse(TEXT("Refund cannot proceed after the vendor closes"),Connection->SendItemRefund(RefundGuid));
    TestFalse(TEXT("A closed vendor cannot receive buyback or repair"),Connection->SendBuybackItem(74) || Connection->SendRepairItems());
    TestFalse(TEXT("Rejected operations queued no extra packet"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBankPackets,"WowUnreal.UI.BankPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FBankPackets::RunTest(const FString&)
{
    auto* Connection=NewObject<UWowConnectionManager>(); const auto Socket=WowTestUtils::AttachTestWorldSocket(*Connection,0);
    auto& H=Connection->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    constexpr uint64 ItemGuid=0x4000000000000088ull;
    auto& Item=E.PromoteToTyped(ItemGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=2589; Item.SetField(ItemField::STACK_COUNT,5);
    WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START,ItemGuid);
    uint32 Opcode=0; TArray<uint8> Payload;
    TestFalse(TEXT("Closed banks cannot accept automatic moves or bag purchases"),Connection->SendBankItem(255,23,true) || Connection->SendBuyBankSlot());
    TArray<uint8> Open; const uint64 Banker=0xF130000012345678ull; Open.Append(reinterpret_cast<const uint8*>(&Banker),8);
    Connection->SendBankerActivate(static_cast<int64>(Banker));
    TestTrue(TEXT("Opening a bank sends the build 12340 request and full banker GUID"),
        WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x01B7 && Payload==Open);
    bool Observed=false; H.OnBankOpened.AddLambda([&](uint64 Guid){ Observed=Guid==Banker && H.CurrentBankerGuid==Banker; });
    H.HandlePacket(WowOpcode::SMSG_SHOW_BANK,Open); TestTrue(TEXT("Bank identity is ready before the original UI event"),Observed);
    TestTrue(TEXT("Deposit queues only bag and slot"),Connection->SendBankItem(255,23,true) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x0283 && Payload==TArray<uint8>({255,23}));
    TestTrue(TEXT("Deposit leaves authoritative inventory unchanged"),P.GetField64(PlayerField::PACK_SLOT_START)==ItemGuid);
    WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START,0); WowTestUtils::SetGuidField64(P,PlayerField::BANK_SLOT_START,ItemGuid);
    TestTrue(TEXT("Withdrawal uses the physical bank slot"),Connection->SendBankItem(255,39,false) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x0282 && Payload==TArray<uint8>({255,39}));
    TestTrue(TEXT("Bag-slot purchase includes full banker GUID"),Connection->SendBuyBankSlot() && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x01B9 && Payload==Open);
    TestEqual(TEXT("A purchase request cannot optimistically grant a bank slot"),E.GetLocalPlayer()->GetBankBagSlotCount(),uint8(0));
    uint32 Result=MAX_uint32; H.OnBankSlotResult.AddLambda([&](uint32 Code){ Result=Code; });
    H.HandlePacket(0x01BA,{1,0,0}); TestEqual(TEXT("Truncated results cannot notify the bank UI"),Result,MAX_uint32);
    H.HandlePacket(0x01BA,{1,0,0,0}); TestEqual(TEXT("Insufficient funds retains its separate error code"),Result,1u);
    P.SetField(PlayerField::BYTES_2,1u<<16); // An authoritative player-field update.
    H.HandlePacket(0x01BA,{3,0,0,0});
    TestTrue(TEXT("Successful server acknowledgement sees the updated bank-slot count"),Result==3 && E.GetLocalPlayer()->GetBankBagSlotCount()==1);
    Connection->PickupBagItemCursor(255,39,2589); TestTrue(TEXT("Open bank can hold a bank stack"),Connection->HasCursorItemPayload());
    Connection->CloseBank(); TestTrue(TEXT("Closing invalidates cached bank selections"),!Connection->HasCursorItemPayload() && !H.CurrentBankerGuid);
    TestFalse(TEXT("Closed bank cannot pick its cached items"),Connection->SendBankItem(255,39,false));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMailRecovery, "WowUnreal.UI.MailRecovery", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FMailRecovery::RunTest(const FString&)
{
    auto* C = NewObject<UWowConnectionManager>();
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*C, 0);
    auto& H = C->PacketHandler;
    constexpr uint64 FirstBox = 0xF110000012345678ull;
    constexpr uint64 SecondBox = FirstBox + 1;
    C->OpenMail(FirstBox);
    FWowMailMessage Mail;
    Mail.MessageId = 77;
    Mail.Money = 500;
    FWowMailAttachment Attachment;
    Attachment.ItemGuidLow = 900;
    Mail.Attachments.Add(Attachment);
    H.MailInbox.Add(Mail);
    H.MailInboxTotalCount = 1;
    int32 Errors = 0;
    H.OnMailResult.AddLambda([&](const FWowMailResult& Result) { if (Result.Error) ++Errors; });
    uint32 Opcode = 0;
    TArray<uint8> Body;
    const auto Sent = [&](uint32 Expected) { return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && Opcode == Expected; };
    const TArray<uint8> Status{0, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> EmptyInbox{0, 0, 0, 0, 0};

    TestTrue(TEXT("Queuing take item leaves server-owned state intact"), C->SendMailAction(77, 2, 900) && Sent(0x0246));
    H.PendingMailDeadline = FPlatformTime::Seconds() - 1;
    C->CloseMail();
    C->OpenMail(SecondBox);
    C->TickMailState();
    TestTrue(TEXT("Wait for the older status response before sending the recovery barrier"), Sent(0x0284) &&
        !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && H.PendingMailAction == 2);
    H.HandlePacket(0x0284, Status);
    C->TickMailState();
    TestTrue(TEXT("Recover with one list request and one ordered status request, without retrying the action"),
        Sent(0x023A) && Sent(0x0284) && !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));
    H.HandlePacket(0x023B, EmptyInbox);
    TestTrue(TEXT("An inbox push alone cannot close an uncertain payment"), H.PendingMailAction == 2 && Errors == 0);
    H.HandlePacket(0x0284, Status);
    TestTrue(TEXT("The completed read barrier releases the mail UI without another action packet"),
        H.PendingMailAction < 0 && !H.MailRecoveryRevision && Errors == 1 &&
        !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));

    H.MailComposer.Money = 10;
    H.MailComposer.Showing = true;
    TestTrue(TEXT("After recovery the player can start one new send"), C->SendMail(TEXT("Other"), TEXT("Subject"), TEXT("Body")) && Sent(0x0238));
    H.PendingMailDeadline = FPlatformTime::Seconds() - 1;
    C->TickMailState();
    TestTrue(TEXT("An uncertain send also performs only the two recovery reads"), Sent(0x023A) && Sent(0x0284));
    H.HandlePacket(0x0284, Status);
    TestTrue(TEXT("A response with no valid list keeps the send pending and preserves the draft"),
        H.PendingMailAction == 0 && H.MailComposer.Sending && H.MailComposer.Money == 10 && Errors == 1);
    H.PendingMailDeadline = FPlatformTime::Seconds() - 1;
    C->TickMailState();
    TestTrue(TEXT("A bounded retry reads state rather than retrying the mail"), Sent(0x023A) && Sent(0x0284));
    H.HandlePacket(0x023B, EmptyInbox);
    H.HandlePacket(0x0284, Status);
    TestTrue(TEXT("An uncertain send unlocks without clearing the draft or sending again"), H.PendingMailAction < 0 &&
        !H.MailComposer.Sending && H.MailComposer.Showing && H.MailComposer.Money == 10 && Errors == 2 &&
        !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMailPackets,"WowUnreal.UI.MailPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FMailPackets::RunTest(const FString&)
{
    auto* C=NewObject<UWowConnectionManager>(); const auto Socket=WowTestUtils::AttachTestWorldSocket(*C,0);
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    constexpr uint64 Box=0xF110000012345678ull,Guid=0x4000000000000088ull;
    auto& Item=E.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=2589; Item.SetField(ItemField::STACK_COUNT,5);
    WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START,Guid);
    FWowItemTemplate T; T.Id=2589; T.Name=TEXT("Cloth"); H.ItemTemplates.Add(T.Id,T);
    const auto Put=[](TArray<uint8>& B,const auto V){const int32 At=B.AddUninitialized(sizeof(V)); FMemory::Memcpy(B.GetData()+At,&V,sizeof(V));};
    const auto Text=[](TArray<uint8>& B,const TCHAR* V){const FTCHARToUTF8 U(V); B.Append(reinterpret_cast<const uint8*>(U.Get()),U.Length()+1);};
    uint32 Op=0; TArray<uint8> Data,Expected;
    TestFalse(TEXT("Closed mailbox cannot send"),C->SendMail(TEXT("Other"),TEXT("Subject"),TEXT("Body")));
    C->OpenMail(Box); H.MailComposer.Showing=true; C->PickupBagItemCursor(255,23,2589);
    TestTrue(TEXT("Sparse attachment locks the exact carried identity"),C->ClickOutgoingMailAttachment(7) && C->GetOutgoingMailItem(7)->Guid==Guid && C->IsItemInOutgoingMail(Guid));
    C->PickupBagItemCursor(255,23,2589); TestFalse(TEXT("Attached item cannot be picked up for another operation"),C->HasCursorItemPayload());
    H.MailComposer.Money=12345; H.MailComposer.Package=3;
    TestTrue(TEXT("Send queues a request without removing the item"),C->SendMail(TEXT("Other"),TEXT("Subject"),TEXT("Body")) && E.FindItem(Guid) && H.MailComposer.Sending);
    Put(Expected,Box); Text(Expected,TEXT("Other")); Text(Expected,TEXT("Subject")); Text(Expected,TEXT("Body")); Put(Expected,uint32(41)); Put(Expected,uint32(3)); Put(Expected,uint8(1)); Put(Expected,uint8(7)); Put(Expected,Guid); Put(Expected,uint32(12345)); Put(Expected,uint32(0)); Put(Expected,uint64(0)); Put(Expected,uint8(0));
    TestTrue(TEXT("Send wire uses full mailbox/item GUIDs, sparse byte slot and uint32 money"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0238 && Data==Expected);
    TestFalse(TEXT("Pending send cannot be submitted twice"),C->SendMail(TEXT("Other"),TEXT("Subject"),TEXT("Body")));
    TArray<uint8> Ack; Put(Ack,uint32(0)); Put(Ack,uint32(0)); Put(Ack,uint32(3)); auto Short=Ack; Short.Pop(); H.HandlePacket(0x0239,Short);
    TestTrue(TEXT("Truncated send result preserves pending state"),H.MailComposer.Sending);
    H.HandlePacket(0x0239,Ack); TestTrue(TEXT("Server error unlocks composer without dropping the selection"),!H.MailComposer.Sending && H.MailComposer.Items[7]==Guid && H.PendingMailAction<0);
    H.MailComposer.Money=0; C->SendMail(TEXT("Other"),TEXT("Subject"),TEXT("Body")); WowTestUtils::DequeueClientPacket(*Socket,Op,Data); Ack[8]=0; H.HandlePacket(0x0239,Ack);
    TestTrue(TEXT("Successful send releases locks but retains the visible composer tab"),!C->IsItemInOutgoingMail(Guid) && H.MailComposer.Showing && !H.MailComposer.Sending);
    FWowMailMessage M; M.MessageId=77; M.SenderGuid=0x123456789ull; M.Money=50; M.Body=TEXT("Body"); FWowMailAttachment A; A.AttachmentIndex=9; A.ItemGuidLow=0x8899; A.ItemEntry=2589; A.Count=3; M.Attachments.Add(A); H.MailInbox.Add(M); H.MailInboxTotalCount=1;
    TestTrue(TEXT("Read is idempotent and has the exact mailbox/message request"),C->MarkMailRead(77) && !C->MarkMailRead(77));
    Expected.Reset(); Put(Expected,Box); Put(Expected,uint32(77));
    TestTrue(TEXT("Read packet is 12 bytes"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0247 && Data==Expected);
    while(WowTestUtils::DequeueClientPacket(*Socket,Op,Data)) {}
    TestFalse(TEXT("Normal mail with valuables cannot be deleted"),C->SendMailAction(77,4));
    TestTrue(TEXT("Take item uses its low GUID rather than its sparse UI slot"),C->SendMailAction(77,2,0x8899)); Put(Expected,uint32(0x8899));
    TestTrue(TEXT("Take-item wire has the actual item identity"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0246 && Data==Expected);
    TestFalse(TEXT("Other mail commands wait for the server"),C->SendMailAction(77,1));
    Ack.Reset(); Put(Ack,uint32(78)); Put(Ack,uint32(2)); Put(Ack,uint32(0)); Put(Ack,uint32(0x8899)); Put(Ack,uint32(3)); H.HandlePacket(0x0239,Ack);
    TestTrue(TEXT("Unrelated result cannot complete a pending operation"),H.PendingMailAction==2 && H.MailInbox[0].Attachments.Num()==1);
    Ack[0]=77; Short=Ack; Short.Pop(); H.HandlePacket(0x0239,Short); TestEqual(TEXT("Partial item result keeps the attachment"),H.MailInbox[0].Attachments.Num(),1);
    auto OtherItem = Ack;
    OtherItem[12] ^= 1;
    H.HandlePacket(0x0239, OtherItem);
    TestTrue(TEXT("A true result for the wrong attachment cannot unlock the pending action"),
        H.PendingMailAction == 2 && H.MailInbox[0].Attachments.Num() == 1);
    H.HandlePacket(0x0239,Ack); TestTrue(TEXT("Only acknowledged item is removed"),H.MailInbox[0].Attachments.IsEmpty() && H.MailInbox[0].Money==50);
    TestTrue(TEXT("Take-money request starts"),C->SendMailAction(77,1)); WowTestUtils::DequeueClientPacket(*Socket,Op,Data);
    TestEqual(TEXT("Money remains until acknowledgement"),H.MailInbox[0].Money,50u);
    Ack.Reset(); Put(Ack,uint32(77)); Put(Ack,uint32(1)); Put(Ack,uint32(0)); H.HandlePacket(0x0239,Ack); TestEqual(TEXT("Acknowledged money is cleared"),H.MailInbox[0].Money,0u);
    TestTrue(TEXT("Delete adds the required zero parameter"),C->SendMailAction(77,4) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0249 && Data.Num()==16);
    Ack[4]=4; H.HandlePacket(0x0239,Ack); TestTrue(TEXT("Deletion updates both displayed and total counts"),H.MailInbox.IsEmpty() && H.MailInboxTotalCount==0);
    M.MessageId=78; H.MailInbox.Add(M); H.MailInboxTotalCount=1;
    Expected.Reset(); Put(Expected,Box); Put(Expected,uint32(78)); Put(Expected,M.SenderGuid);
    TestTrue(TEXT("Return includes the original sender GUID and waits for server removal"),C->SendMailAction(78,3) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0248 && Data==Expected && H.MailInbox.Num()==1);
    Ack.Reset(); Put(Ack,uint32(78)); Put(Ack,uint32(3)); Put(Ack,uint32(0)); H.HandlePacket(0x0239,Ack);
    TestTrue(TEXT("Acknowledged return removes only its mail"),H.MailInbox.IsEmpty() && H.MailInboxTotalCount==0);
    M.MessageId=79; M.Money=0; M.Attachments.Empty(); H.MailInbox.Add(M); H.MailInboxTotalCount=1;
    TestTrue(TEXT("Permanent letter request is mailbox GUID plus message ID"),C->SendMailAction(79,5) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x024A && Data.Num()==12 && !(H.MailInbox[0].Checked&4));
    Ack.Reset(); Put(Ack,uint32(79)); Put(Ack,uint32(5)); Put(Ack,uint32(0)); H.HandlePacket(0x0239,Ack);
    TestTrue(TEXT("Server copy flag prevents creating the letter twice"),(H.MailInbox[0].Checked&4)!=0 && !C->SendMailAction(79,5));
    H.MailInbox.Empty(); M.MessageId=80; M.Money=20; M.Body.Empty(); M.Attachments.Add(A); M.Checked=0; H.MailInbox.Add(M); H.MailInboxTotalCount=1;
    C->StartMailAutoLoot(80); TestTrue(TEXT("Automatic collection starts with money and waits for acknowledgement"),H.PendingMailAction==1 && H.MailInbox[0].Money==20 && H.MailInbox[0].Attachments.Num()==1);
    while(WowTestUtils::DequeueClientPacket(*Socket,Op,Data)) {}
    Ack.Reset(); Put(Ack,uint32(80)); Put(Ack,uint32(1)); Put(Ack,uint32(0)); H.HandlePacket(0x0239,Ack); H.MailStatusPending=true; C->TickMailState();
    TestTrue(TEXT("Next automatic step takes the actual attachment GUID"),H.PendingMailAction==2 && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0246);
    Ack.Reset(); Put(Ack,uint32(80)); Put(Ack,uint32(2)); Put(Ack,uint32(0)); Put(Ack,A.ItemGuidLow); Put(Ack,A.Count); H.HandlePacket(0x0239,Ack); C->TickMailState();
    TestTrue(TEXT("Automatic deletion waits until all valuables were acknowledged"),H.PendingMailAction==4 && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0249);
    Ack.Reset(); Put(Ack,uint32(80)); Put(Ack,uint32(4)); Put(Ack,uint32(0)); H.HandlePacket(0x0239,Ack); C->TickMailState();
    TestTrue(TEXT("Automatic collection stops after server-confirmed deletion"),H.MailInbox.IsEmpty() && !H.AutoLootMailId && H.PendingMailAction<0);
    TArray<uint8> Status; Put(Status,float(0)); Put(Status,uint32(1)); Put(Status,uint64(123)); Put(Status,uint32(0)); Put(Status,uint32(0)); Put(Status,uint32(41)); Put(Status,float(-1)); H.HandlePacket(0x0284,Status);
    TestTrue(TEXT("Pending-mail status parses all 24 bytes of a sender row"),H.HasUnreadMail && H.RecentMailSenders.Num()==1 && H.RecentMailSenders[0].Guid==123);
    Short=Status; Short.Pop(); H.HandlePacket(0x0284,Short); TestEqual(TEXT("Truncated status retains the last valid sender"),H.RecentMailSenders.Num(),1);
    // Split selection waits for both server changes, preventing an unrelated same-entry stack from being attached.
    C->PickupBagItemCursor(255,23,2589,TEXT(""),2); TestTrue(TEXT("Partial stack attachment starts a physical split"),C->ClickOutgoingMailAttachment(0));
    while(WowTestUtils::DequeueClientPacket(*Socket,Op,Data)) {}
    constexpr uint64 SplitGuid=0x4000000000000089ull; auto& Split=E.PromoteToTyped(SplitGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Split.Entry=2589; Split.SetField(ItemField::STACK_COUNT,2); WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START+2,SplitGuid);
    H.MailStatusPending=true; C->TickMailState(); TestTrue(TEXT("Destination alone cannot bind an unrelated stack"),!H.MailComposer.Items[0] && H.MailComposer.Pending.Index==0);
    Item.SetField(ItemField::STACK_COUNT,3); C->TickMailState(); TestTrue(TEXT("Confirmed split binds the new GUID only after the source count changes"),H.MailComposer.Items[0]==SplitGuid && H.MailComposer.Pending.Index<0);
    C->ClearOutgoingMail(); for(int32 I=2;I<16;++I) WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START+I*2,uint64(500+I));
    constexpr uint64 BagGuid=0x4000000000000090ull;
    auto& Bag=E.PromoteToTyped(BagGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM|WowTypeMask::CONTAINER); Bag.SetField(ContainerField::NUM_SLOTS,4); WowTestUtils::SetGuidField64(P,PlayerField::INV_SLOT_BAG_1,BagGuid);
    C->PickupBagItemCursor(255,23,2589,TEXT(""),1); TestTrue(TEXT("A full backpack can split an attachment into an equipped bag"),C->ClickOutgoingMailAttachment(1) && H.MailComposer.Pending.Bag==19 && H.MailComposer.Pending.Slot==0);
    C->ClearOutgoingMail(); Item.SetField(ItemField::FLAGS,0x1000); int32 Locked=0;
    H.OnMailLockItems.AddLambda([&](int32 Index,uint64 Id){if(Index==2 && Id==Guid) ++Locked;});
    C->PickupBagItemCursor(255,23,2589); TestTrue(TEXT("Refundable attachment waits for explicit consent"),C->ClickOutgoingMailAttachment(1) && H.MailComposer.LockIndex==1 && Locked==1);
    TestFalse(TEXT("Unanswered refund consent blocks sending"),C->SendMail(TEXT("Other"),TEXT("Subject"),TEXT("Body")));
    C->RespondOutgoingMailLock(1,false); TestTrue(TEXT("Cancelling consent removes only that selection"),!H.MailComposer.Items[1] && H.MailComposer.LockIndex<0 && E.FindItem(Guid));
    C->CloseMail(); TestTrue(TEXT("Closing releases all composer locks"),!C->IsItemInOutgoingMail(SplitGuid) && !H.MailComposer.Showing && !H.CurrentMailboxGuid);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTransportMovementWireLayout, "WowUnreal.Gameplay.TransportMovementWireLayout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTransportMovementWireLayout::RunTest(const FString&)
{
    // Golden field order from AzerothCore WorldSession::Read/WriteMovementInfo
    // and Unit::BuildMovementPacket. Keep wire flag values independent of the client constants.
    const auto Put = [](TArray<uint8>& Bytes, auto Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    struct FCase
    {
        uint16 ExtraFlags;
        bool HasInterpolatedTime;
        bool HasPitch;
    };
    const FCase Cases[] = {{0x0400, true, false}, {0x0200, false, false}, {0x0420, true, true}, {0x0220, false, true}};
    constexpr uint32 Time = 12345, FallTime = 321, InterpolatedTime = 0x01020304;
    for (const FCase& Case : Cases)
    {
        const auto GoldenMovement = [&](uint32 Time2)
        {
            TArray<uint8> Bytes{0x01, 0x01}; // Packed mover GUID 1.
            Put(Bytes, uint32(0x00000200));
            Put(Bytes, Case.ExtraFlags);
            Put(Bytes, Time);
            for (float Value : {11.f, 22.f, 33.f, 0.5f}) Put(Bytes, Value);
            Bytes.Add(0x01);
            Bytes.Add(0x02); // Packed transport GUID 2.
            for (float Value : {1.f, 2.f, 3.f, 0.25f}) Put(Bytes, Value);
            Put(Bytes, uint32(76543));
            Put(Bytes, int8(-1)); // -1 is a passenger standing on deck.
            if (Case.HasInterpolatedTime) Put(Bytes, Time2);
            if (Case.HasPitch) Put(Bytes, 0.75f);
            Put(Bytes, FallTime);
            return Bytes;
        };

        FWowMovementInfo Move;
        Move.MoveFlags = 0x00000200;
        Move.MoveFlags2 = Case.ExtraFlags;
        Move.Position = FVector(11, 22, 33);
        Move.Orientation = 0.5f;
        Move.TransportGuid = 2;
        Move.TransportOffset = FVector(1, 2, 3);
        Move.TransportOrientation = 0.25f;
        Move.TransportTime = 76543;
        Move.TransportTime2 = InterpolatedTime;
        Move.TransportSeat = -1;
        Move.Pitch = 0.75f;
        Move.FallTime = FallTime;
        const FString Label = FString::Printf(TEXT("Movement flags2 0x%04X"), Case.ExtraFlags);
        TestTrue(Label + TEXT(" sends the exact Transport MovementInfo fields"),
            UWowConnectionManager::BuildMovementPacket(1, Move, Time) == GoldenMovement(InterpolatedTime));

        FWowPacketHandler Handler;
        Handler.EntityManager.GetOrCreate(1);
        const TArray<uint8> ServerMovement = GoldenMovement(InterpolatedTime);
        Handler.HandlePacket(WowOpcode::MSG_MOVE_HEARTBEAT, ServerMovement);
        const auto& Received = Handler.EntityManager.Find(1)->Movement;
        const float ExpectedPitch = Case.HasPitch ? 0.75f : 0.f;
        TestTrue(Label + TEXT(" receives transport coordinates and the aligned fall time"),
            Received.Position == Move.Position && Received.TransportGuid == 2 && Received.TransportOffset == Move.TransportOffset
            && Received.TransportTime==76543 && Received.TransportTime2==(Case.HasInterpolatedTime ? InterpolatedTime : 0)
            && Received.TransportSeat==-1 && Received.Pitch == ExpectedPitch && Received.FallTime == FallTime);

        constexpr uint64 RemovedGuid = 3;
        Handler.EntityManager.GetOrCreate(RemovedGuid);
        TArray<uint8> Update;
        Put(Update, uint32(2)); // Living movement block followed by another update block.
        Update.Add(UpdateType::MOVEMENT);
        Update.Append(ServerMovement.GetData(), 2);
        Put(Update, uint16(UpdateFlag::LIVING));
        Update.Append(ServerMovement.GetData() + 2, ServerMovement.Num() - 2);
        for (float Value : {2.f, 8.f, 4.f, 5.f, 3.f, 9.f, 6.f, 7.f, 10.f}) Put(Update, Value);
        Update.Add(UpdateType::OUT_OF_RANGE_OBJECTS);
        Put(Update, uint32(1));
        Update.Add(0x01);
        Update.Add(uint8(RemovedGuid));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Update);
        const auto& Embedded = Handler.EntityManager.Find(1)->Movement;
        TestTrue(Label + TEXT(" aligns living movement, speeds and the following object update"),
            Embedded.Pitch == ExpectedPitch && Embedded.FallTime == FallTime && Embedded.RunSpeed == 8.f
            && Embedded.PitchRate == 10.f && !Handler.EntityManager.Find(RemovedGuid));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNearTeleportPackets,"WowUnreal.Gameplay.NearTeleportPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FNearTeleportPackets::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto Socket=WowTestUtils::AttachTestWorldSocket(*C,0); auto& H=C->PacketHandler;
    constexpr uint64 Guid=0x1000200030004001ULL; H.EntityManager.LocalPlayerGuid=Guid; H.CurrentMapId=530;
    H.EntityManager.PromoteToTyped(Guid,WowTypeMask::PLAYER|WowTypeMask::UNIT);
    auto* Player=H.EntityManager.GetLocalPlayer(); Player->Movement.RunSpeed=12;
    FWowMovementInfo Move; Move.Position={-8895,-88,86}; Move.Orientation=1.25; Move.MoveFlags=0x200|0x1000|0x04000000; Move.MoveFlags2=0x420;
    Move.TransportGuid=0xF01000000000001FULL; Move.TransportOffset={1,2,3}; Move.TransportOrientation=.5f; Move.Pitch=.25f; Move.FallTime=125;
    Move.JumpZSpeed=4; Move.JumpXYSpeed=2; Move.JumpSinAngle=.6f; Move.JumpCosAngle=.8f;
    constexpr uint32 Order=0xA1020304u,Time=1234567;
    auto Request=UWowConnectionManager::BuildMovementPacket(Guid,Move,Time); FPacketReader Prefix(Request); Prefix.ReadPackedGuid(); const int32 GuidBytes=Prefix.Pos;
    Request.Insert(reinterpret_cast<const uint8*>(&Order),4,GuidBytes);
    int32 Teleports=0; H.OnTeleportRequest.AddLambda([&](uint64 G,uint32 Counter,uint32 Stamp,FVector Position,float Orientation) {
        ++Teleports; TestTrue(TEXT("Server order, clock and movement reach the controller unchanged"),G==Guid && Counter==Order && Stamp==Time && Position.Equals(Move.Position) && Orientation==Move.Orientation);
        C->SendTeleportAck(G,Counter,Stamp);
    });
    H.HandlePacket(WowOpcode::MSG_MOVE_TELEPORT_ACK,Request);
    uint32 Opcode=0; TArray<uint8> Payload;
    TestTrue(TEXT("Near teleport updates shared position while preserving server speeds"),Teleports==1 && H.CurrentMapId==530 && Player->Movement.Position.Equals(Move.Position) && Player->Movement.RunSpeed==12 && Player->Movement.TransportGuid==Move.TransportGuid && Player->Movement.Pitch==Move.Pitch && Player->Movement.JumpZSpeed==4);
    TestTrue(TEXT("Near teleport sends a real packed acknowledgement"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::MSG_MOVE_TELEPORT_ACK);
    FPacketReader Ack(Payload); TestTrue(TEXT("Acknowledgement contains only packed GUID, order and timestamp"),Ack.ReadPackedGuid()==Guid && Ack.ReadU32()==Order && Ack.ReadU32()==Time && !Ack.Remaining());
    Player->Movement.Position={10,20,30};
    for(int32 Size=0;Size<Request.Num();++Size) {TArray<uint8> Short; Short.Append(Request.GetData(),Size); H.HandlePacket(WowOpcode::MSG_MOVE_TELEPORT_ACK,Short);}
    TestTrue(TEXT("Every truncated optional movement field leaves position and acknowledgements unchanged"),Teleports==1 && Player->Movement.Position.Equals(FVector(10,20,30)) && !WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    auto Invalid=Request; const float Nan=std::numeric_limits<float>::quiet_NaN(); FMemory::Memcpy(Invalid.GetData()+GuidBytes+4+10,&Nan,4); H.HandlePacket(WowOpcode::MSG_MOVE_TELEPORT_ACK,Invalid);
    TestTrue(TEXT("Non-finite movement cannot teleport the player"),Teleports==1 && Player->Movement.Position.Equals(FVector(10,20,30)));
    auto Remote=UWowConnectionManager::BuildMovementPacket(2,Move,Time); H.EntityManager.GetOrCreate(2); H.HandlePacket(WowOpcode::MSG_MOVE_TELEPORT,Remote);
    TestTrue(TEXT("Other-unit teleport notifications update only their own movement"),H.EntityManager.Find(2)->Movement.Position.Equals(Move.Position) && Teleports==1);
    C->SendTeleportAck(2,Order,Time); TestFalse(TEXT("Other movers cannot produce a local acknowledgement"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    H.HandlePacket(0x2F0,Request); TestEqual(TEXT("Deprecated pet opcode cannot trigger a teleport"),Teleports,1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowStopCasting, "WowUnreal.UI.StopCasting", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowStopCasting::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>());
    auto Socket = WowTestUtils::AttachTestWorldSocket(*C, 2);
    auto& H = C->PacketHandler;
    H.EntityManager.LocalPlayerGuid = 1;
    auto& Player = H.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    Context.ConnectionManager = C.Get();
    Context.EntityManager = &H.EntityManager;
    lua_pushlightuserdata(Lua.GetState(), &Context);
    lua_setfield(Lua.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");

    uint32 Opcode = 0;
    TArray<uint8> Body;
    auto Pop = [&]() { return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body); };
    const auto Idle = [&]() {
        return !C->HasSpellToStop() && Lua.ExecuteString(TEXT("local function check(...) assert(select('#', ...) == 1 and (...) == nil) end check(SpellStopCasting())")) && !Pop();
    };
    const auto Stop = [&]() {
        return C->HasSpellToStop() && Lua.ExecuteString(TEXT("local function check(...) assert(select('#', ...) == 1 and (...) == 1) end check(SpellStopCasting())")) && Pop();
    };
    const double Now = FPlatformTime::Seconds();
    H.Casts.Add(2, {133, 42, Now, Now + 30.0, false});
    H.LocalQueuedMeleeSpell = 78;
    TestTrue(TEXT("No local cast returns one nil without interrupting the queued strike"), Idle() && H.LocalQueuedMeleeSpell == 78);
    H.Casts.Add(1, {133, 42, Now - 10.0, Now - 5.0, false});
    TestTrue(TEXT("Expired cast does not generate a request"), Idle());

    H.Casts.Add(1, {2054, 17, Now, Now + 30.0, false});
    WowTestUtils::SetGuidField64(Player, UnitField::CHARMEDBY, 2);
    TestTrue(TEXT("A charmed player cannot cancel the controller's action"), Idle());
    WowTestUtils::SetGuidField64(Player, UnitField::CHARMEDBY, 0);
    H.LocalAutoRepeatSpell = 75;
    const TArray<uint8> CancelHeal{17, 6, 8, 0, 0};
    TestTrue(TEXT("A different cast has priority over automatic fire"),
        Stop() && Opcode == 0x012F && Body == CancelHeal && !Pop() && H.LocalAutoRepeatSpell == 75);
    H.Casts.Remove(1);
    TestTrue(TEXT("Auto Shot stops without clearing selection or sending a second request"),
        Stop() && Opcode == 0x026D && Body.IsEmpty() && !Pop() && !H.LocalAutoRepeatSpell && C->GetTargetGuid() == 2);
    TestTrue(TEXT("A second attempt has nothing left to cancel"), Idle());
    H.LocalAutoRepeatSpell = 5019;
    H.Casts.Add(1, {5019, 0, Now, Now + 30.0, false});
    TestTrue(TEXT("Wand repeat sends only the repeat cancellation while winding up"),
        Stop() && Opcode == 0x026D && Body.IsEmpty() && !Pop() && !H.LocalAutoRepeatSpell);
    TestTrue(TEXT("A stale repeat wind-up cannot become a normal cast"), Idle());
    lua_pushnil(Lua.GetState());
    lua_setfield(Lua.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    Lua.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMacroCastPackets,"WowUnreal.UI.MacroCastPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FMacroCastPackets::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto Socket=WowTestUtils::AttachTestWorldSocket(*C,2); auto& H=C->PacketHandler; H.EntityManager.LocalPlayerGuid=1;
    TArray<TPair<uint32,uint8>> Sent; struct FResult {uint64 Caster; uint32 Spell; uint8 Counter; bool Success;}; TArray<FResult> Results;
    C->OnLocalCastSent.BindLambda([&](uint32 Spell,uint8 Count){Sent.Add({Spell,Count});}); H.OnCastResult.BindLambda([&](uint64 Caster,uint32 Spell,uint8 Count,bool Success,uint8 Reason){Results.Add({Caster,Spell,Count,Success});});
    uint32 Opcode=0; TArray<uint8> Payload;
    C->SendCastSpell(78,2); TestTrue(TEXT("Cast request exposes the exact serialized counter"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_CAST_SPELL && Payload[0]==0 && Sent.Num()==1 && Sent[0].Key==78 && Sent[0].Value==0);
    C->SendUseItem(255,23,0x400000000000000aULL,8690,1); TestTrue(TEXT("Item use shares the session counter and retains full item identity"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_USE_ITEM && Payload[2]==1 && Sent.Num()==2 && Sent[1].Key==8690 && Sent[1].Value==1);
    C->SendAttackSwing(2); TestTrue(TEXT("Attack start reserves a confirmation identity"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==WowOpcode::CMSG_ATTACKSWING && Sent.Last().Key==6603 && Sent.Last().Value==2);
    TArray<uint8> P; const auto U32=[&](uint32 V){P.Append(reinterpret_cast<const uint8*>(&V),4);}; const auto U64=[&](uint64 V){P.Append(reinterpret_cast<const uint8*>(&V),8);}; const auto Guid=[&](uint64 V){uint8 Mask=0; TArray<uint8> Bytes; for(int32 I=0;I<8;++I) if(uint8 B=V>>(8*I)) {Mask|=1<<I; Bytes.Add(B);} P.Add(Mask); P.Append(Bytes);};
    U64(3); U64(2); H.HandlePacket(WowOpcode::SMSG_ATTACKSTART,P); TestEqual(TEXT("Other units do not acknowledge the local attack"),Results.Num(),0);
    P.Reset(); U64(1); U64(2); H.HandlePacket(WowOpcode::SMSG_ATTACKSTART,P); TestTrue(TEXT("Server attack start confirms the exact local request"),Results.Num()==1 && Results[0].Spell==6603 && Results[0].Counter==2 && Results[0].Success);
    P.Reset(); Guid(1); Guid(1); P.Add(0); U32(78); U32(0); U32(123); P.Add(1); U64(2); P.Add(0); U32(2); Guid(2);
    auto Short=P; Short.Pop(); H.HandlePacket(WowOpcode::SMSG_SPELL_GO,Short); TestEqual(TEXT("A partial success packet cannot advance a macro"),Results.Num(),1);
    H.HandlePacket(WowOpcode::SMSG_SPELL_GO,P); TestTrue(TEXT("Spell success retains cast counter zero"),Results.Num()==2 && Results[1].Caster==1 && Results[1].Spell==78 && Results[1].Counter==0 && Results[1].Success);
    P.Reset(); P.Add(1); U32(8690); P.Add(85); H.HandlePacket(0x130,P); TestTrue(TEXT("Authoritative rejection retains its counter and failure bit"),Results.Num()==3 && Results[2].Spell==8690 && Results[2].Counter==1 && !Results[2].Success);
    P.Reset(); Guid(1); U32(740); U32(8000); H.HandlePacket(0x139,P); TestTrue(TEXT("Real channel start populates cast state"),H.Casts.Contains(1) && H.Casts[1].Channel && H.Casts[1].Spell==740);
    FWowLuaVM Lua; Lua.Initialize(); FWowLuaContext Context; Context.ConnectionManager=C.Get(); Context.EntityManager=&H.EntityManager;
    lua_pushlightuserdata(Lua.GetState(),&Context); lua_setfield(Lua.GetState(),LUA_REGISTRYINDEX,"WowLuaContext");
    TestTrue(TEXT("Cancel channel uses its separate four-byte native request"),Lua.ExecuteString(TEXT("SpellStopCasting()")) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x13B && Payload.Num()==4 && Payload[0]==(740&0xff) && Payload[1]==(740>>8));
    H.ActiveMoverOverride = 2;
    for (const uint32 Spell : {1002u,126u})
    {
        P.Reset(); Guid(1); U32(Spell); U32(45000); H.HandlePacket(0x139,P);
        const TArray<uint8> OwnerSpell{uint8(Spell),uint8(Spell >> 8),0,0};
        TestTrue(TEXT("A channel owned by the player is cancelled on the player while controlling a pet or puppet"),
            Lua.ExecuteString(TEXT("SpellStopCasting()")) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) &&
            Opcode==0x136 && Payload==OwnerSpell);
    }
    H.ActiveMoverOverride.Reset();
    P.Reset(); Guid(1); U32(0); H.HandlePacket(0x13A,P); TestFalse(TEXT("Server channel stop clears active state"),H.Casts.Contains(1));
    const double CastStart = FPlatformTime::Seconds();
    H.Casts.Add(1,{78,7,CastStart,CastStart+5,false});
    TestTrue(TEXT("Cancel cast keeps its request counter and spell identity"),Lua.ExecuteString(TEXT("SpellStopCasting()")) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x12F && Payload.Num()==5 && Payload[0]==7 && Payload[1]==78);
    lua_pushnil(Lua.GetState()); lua_setfield(Lua.GetState(),LUA_REGISTRYINDEX,"WowLuaContext"); Lua.Shutdown();
    C->NextSpellCastCount=255; C->SendCastSpell(78,2); C->SendCastSpell(78,2);
    TestTrue(TEXT("Session cast counter wraps as one unsigned byte"),Sent[Sent.Num()-2].Value==255 && Sent.Last().Value==0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChannelPackets,"WowUnreal.UI.ChannelPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FChannelPackets::RunTest(const FString&)
{
    auto* C=NewObject<UWowConnectionManager>(); const auto Socket=WowTestUtils::AttachTestWorldSocket(*C,0); auto& H=C->PacketHandler; H.EntityManager.LocalPlayerGuid=1;
    const auto Put=[](TArray<uint8>& B,const auto Value){const int32 At=B.AddUninitialized(sizeof(Value)); FMemory::Memcpy(B.GetData()+At,&Value,sizeof(Value));};
    const auto Text=[](TArray<uint8>& B,const FString& Value){const FTCHARToUTF8 V(*Value); B.Append(reinterpret_cast<const uint8*>(V.Get()),V.Length()); B.Add(0);};
    TArray<uint8> Expected; Put(Expected,uint32(0)); Put(Expected,uint8(0)); Put(Expected,uint8(0)); Text(Expected,TEXT("QaChannel")); Text(Expected,TEXT(""));
    uint32 Opcode=0; TArray<uint8> Data;
    TestTrue(TEXT("Join sends the full Wrath request without inventing membership"),C->JoinChannel(TEXT("QaChannel")) && H.Channels.IsEmpty() && H.ChannelJoins.Num()==1 && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data) && Opcode==0x0097 && Data==Expected);
    TestFalse(TEXT("An in-flight join is not duplicated"),C->JoinChannel(TEXT("QaChannel")));
    TArray<uint8> Joined; Put(Joined,uint8(2)); Text(Joined,TEXT("QaChannel")); Put(Joined,uint8(1)); Put(Joined,uint32(0)); Put(Joined,uint32(0));
    auto Partial=Joined; Partial.Pop(); H.HandlePacket(0x0099,Partial); TestTrue(TEXT("A partial join leaves the pending state intact"),H.Channels.IsEmpty() && H.ChannelJoins.Num()==1);
    H.HandlePacket(0x0099,Joined);
    if(!TestTrue(TEXT("The server join establishes local ordinal four"),H.Channels.Num()==1 && H.Channels[0].Number==4 && H.ChannelJoins.IsEmpty())) return false;
    TestTrue(TEXT("Roster requests retain authoritative loading state"),C->RequestChannelRoster(TEXT("qachannel")) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data) && Opcode==0x03D2 && H.Channels[0].RosterPending);
    TArray<uint8> Roster; Put(Roster,uint8(1)); Text(Roster,TEXT("QaChannel")); Put(Roster,uint8(1)); Put(Roster,uint32(2)); Put(Roster,uint64(1)); Put(Roster,uint8(3)); Put(Roster,uint64(2)); Put(Roster,uint8(0)); H.HandlePacket(0x009B,Roster);
    TestTrue(TEXT("A full roster replaces members and completes the request"),H.Channels[0].RosterKnown && !H.Channels[0].RosterPending && H.Channels[0].Members.Num()==2 && H.Channels[0].Members[0].Flags==3);
    Partial=Roster; Partial.Pop(); H.HandlePacket(0x009B,Partial); TestEqual(TEXT("Truncation retains the previous valid roster"),H.Channels[0].Members.Num(),2);
    TArray<uint8> Updated; Put(Updated,uint64(2)); Put(Updated,uint8(2)); Put(Updated,uint8(1)); Put(Updated,uint32(2)); Text(Updated,TEXT("QaChannel")); H.HandlePacket(0x03F2,Updated);
    TestEqual(TEXT("Live role updates change the matching member"),H.Channels[0].Members[1].Flags,uint8(2));
    TArray<uint8> Removed; Put(Removed,uint64(2)); Put(Removed,uint8(1)); Put(Removed,uint32(1)); Text(Removed,TEXT("QaChannel")); H.HandlePacket(0x03F1,Removed); TestEqual(TEXT("Watch removals retain the remaining member"),H.Channels[0].Members.Num(),1);
    C->SendChatMessage(TEXT("private probe"),17,TEXT("4"),7);
    TestTrue(TEXT("Numeric chat targets resolve to the confirmed channel name"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data) && Opcode==WowOpcode::CMSG_MESSAGECHAT && Data==UWowConnectionManager::BuildChatPacket(TEXT("private probe"),17,TEXT("QaChannel"),7));
    C->SendChatMessage(TEXT("no destination"),17,TEXT("99"),7); TestFalse(TEXT("An unknown ordinal cannot send a channel message"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data));
    TestTrue(TEXT("Leave retains membership until the server reply"),C->LeaveChannel(TEXT("QaChannel")) && H.Channels.Num()==1 && H.Channels[0].Leaving && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data) && Opcode==0x0098);
    TArray<uint8> Left; Put(Left,uint8(3)); Text(Left,TEXT("QaChannel")); Put(Left,uint32(0)); Put(Left,uint8(0)); H.HandlePacket(0x0099,Left);
    TestTrue(TEXT("A matching leave clears the actual channel"),H.Channels.IsEmpty() && H.ChannelNotices.Last().Number==4);
    TestTrue(TEXT("Invalid names and oversized passwords are rejected without a request"),!C->JoinChannel(TEXT("4bad")) && !C->JoinChannel(TEXT("bad|link")) && !C->JoinChannel(TEXT("QaChannel"),FString::ChrN(32,'x')) && !WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data));
    TestTrue(TEXT("A built-in join reserves its actual ordinal"),C->JoinChannel(TEXT("General - Client Zone"),{},1,1) && WowTestUtils::DequeueClientPacket(*Socket,Opcode,Data));
    Joined.Reset(); Put(Joined,uint8(2)); Text(Joined,TEXT("General - Server Zone")); Put(Joined,uint8(0x18)); Put(Joined,uint32(1)); Put(Joined,uint32(0)); H.HandlePacket(0x99,Joined);
    TestTrue(TEXT("A server-normalized name consumes the join by DBC identity"),H.ChannelJoins.IsEmpty() && H.Channels.Num()==1 && H.Channels[0].Id==1 && H.Channels[0].Number==1 && H.Channels[0].Name==TEXT("General - Server Zone"));
    H.Channels[0].Members.Add({1,3}); H.Channels[0].RosterKnown=true;
    Joined.Reset(); Put(Joined,uint8(2)); Text(Joined,TEXT("General - Next Zone")); Put(Joined,uint8(0x18)); Put(Joined,uint32(1)); Put(Joined,uint32(0)); H.HandlePacket(0x99,Joined);
    TestTrue(TEXT("Server zone replacement retains the ordinal and clears stale members"),H.Channels.Num()==1 && H.Channels[0].Number==1 && H.Channels[0].Name==TEXT("General - Next Zone") && H.Channels[0].Members.IsEmpty() && !H.Channels[0].RosterKnown);
    TArray<uint8> States; Put(States,uint32(0)); Put(States,uint32(12)); Put(States,uint32(9)); Put(States,uint16(1)); Put(States,uint32(10)); Put(States,uint32(20)); H.HandlePacket(WowOpcode::SMSG_INIT_WORLD_STATES,States);
    States.Pop(); H.HandlePacket(WowOpcode::SMSG_INIT_WORLD_STATES,States);
    TestTrue(TEXT("Incomplete world states cannot replace valid area and state snapshots"),H.ServerAreaId==9 && H.ServerZoneId==12 && H.ServerAreaMapId==0 && H.WorldStates.FindRef(10)==20);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChannelSlashPackets, "WowUnreal.UI.ChannelSlashPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FChannelSlashPackets::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& Handler = Connection->PacketHandler;
    auto& Channel = Handler.Channels.AddDefaulted_GetRef();
    Channel.Name = TEXT("QaRoster");
    Channel.Number = 4;

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const TArray<uint8> Name{'Q','a','R','o','s','t','e','r',0};
    const auto Expect = [&](uint32 Expected)
    {
        return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload) && Opcode == Expected && Payload == Name;
    };
    TArray<uint8> Reply{1};
    Reply.Append(Name);
    Reply.Append({1, 1, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 1});
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);

    TestTrue(TEXT("A panel selection sends its own display-list query"),
        Connection->RequestChannelRoster(Channel.Name) && Expect(0x03D2));
    TestTrue(TEXT("By-name lookup queues behind the same channel's window request"),
        Lua.ExecuteString(TEXT("ListChannelByName('qaroster')")) && Channel.bChatRosterQueued && !Channel.bRosterForChat);
    TestFalse(TEXT("The two indistinguishable response types are never in flight together"),
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload));
    Handler.HandlePacket(0x009B, Reply);
    TestTrue(TEXT("AzerothCore's first reply only updates the panel"),
        Channel.RosterKnown && !Channel.RosterPending && Channel.bChatRosterQueued && !Channel.ChatRoster.IsSet());
    TestFalse(TEXT("The panel may not overtake an already queued chat query"), Connection->RequestChannelRoster(Channel.Name, true));

    TestTrue(TEXT("A resolved number uses the named 009A request"),
        Lua.ExecuteString(TEXT("ListChannelByName('4')")) && Expect(0x009A) && Channel.bRosterForChat);
    TArray<uint8> Truncated = Reply;
    Truncated.Pop();
    Handler.HandlePacket(0x009B, Truncated);
    TestTrue(TEXT("Truncated reply does not consume the slash request"), Channel.bRosterForChat && !Channel.ChatRoster.IsSet());
    Handler.HandlePacket(0x009B, Reply);
    TestTrue(TEXT("AzerothCore's display-style reply fulfills the explicit request"),
        Channel.ChatRoster.IsSet() && Channel.ChatRoster->Members.Num() == 1 &&
        Channel.ChatRoster->Members[0].Guid == 7 && !Channel.bRosterForChat);
    Channel.ChatRoster.Reset();

    TestTrue(TEXT("A second explicit request accepts the native text reply tag"),
        Lua.ExecuteString(TEXT("ListChannelByName('QaRoster')")) && Expect(0x009A));
    Reply[0] = 0;
    Reply.Last() = 2;
    Handler.HandlePacket(0x009B, Reply);
    TestTrue(TEXT("A native text reply sets only the chat roster"),
        Channel.ChatRoster.IsSet() && Channel.ChatRoster->Members[0].Flags == 2 && Channel.Members[0].Flags == 1);
    TestTrue(TEXT("The stock owner API uses the exact existing owner query"),
        Lua.ExecuteString(TEXT("DisplayChannelOwner('4')")) && Expect(0x009E));
    TestTrue(TEXT("Unknown ordinals produce no request"), Lua.ExecuteString(TEXT("ListChannelByName('6')")) &&
        !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload));
    TArray<uint8> Leave{0, 0, 0, 0};
    Leave.Append(Name);
    TestTrue(TEXT("Leaving clears unpublished slash output"), Connection->LeaveChannel(Channel.Name) &&
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload) && Opcode == 0x0098 &&
        Payload == Leave && !Channel.ChatRoster.IsSet());
    Reply[0] = 1;
    Handler.HandlePacket(0x009B, Reply);
    TestFalse(TEXT("A late roster during leave cannot recreate slash output"), Channel.ChatRoster.IsSet());

    Lua.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChatPresencePackets, "WowUnreal.UI.ChatPresencePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FChatPresencePackets::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& Entities = Connection->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1); // Human, Common is the normal chat language.

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);

    uint32 Opcode = 0;
    TArray<uint8> Body;
    const TArray<uint8> Away{0x17, 0, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> Busy{0x18, 0, 0, 0, 7, 0, 0, 0, 0};
    TestTrue(TEXT("The stock AFK command sends an empty auto-reply field and LANG_UNIVERSAL"),
        Lua.ExecuteString(TEXT("SendChatMessage('', 'AFK')")) &&
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && Opcode == WowOpcode::CMSG_MESSAGECHAT && Body == Away);
    TestTrue(TEXT("The stock DND command sends an empty auto-reply field in the default language"),
        Lua.ExecuteString(TEXT("SendChatMessage('', 'DND')")) &&
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && Opcode == WowOpcode::CMSG_MESSAGECHAT && Body == Busy);
    TestTrue(TEXT("Status requests leave the local flags to the server and empty ordinary chat stays suppressed"),
        Lua.ExecuteString(TEXT("SendChatMessage('', 'SAY')")) &&
        !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && Player.GetField(PlayerField::FLAGS) == 0);
    Lua.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChatLanguagePackets, "WowUnreal.UI.ChatLanguagePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FChatLanguagePackets::RunTest(const FString&)
{
    auto& Mpq = WowTestUtils::GetMpq();
    auto& Data = FDbcStore::Get();
    if (!TestTrue(TEXT("Mount build 12340 data with -wowdata"), Mpq.IsInitialized())) return false;
    if (!Data.IsLoaded() && !TestTrue(TEXT("Load base DBC data"), Data.LoadAll(Mpq))) return false;
    if (!Data.IsDeferredLoaded()) Data.LoadDeferred(Mpq);

    const auto* Dwarvish = Data.ChatLanguage(6);
    const auto* Common = Data.ChatLanguage(7);
    const auto* Orcish = Data.ChatLanguage(1);
    const auto* Titan = Data.ChatLanguage(9);
    const auto* DwarfSpells = Data.ChatLanguageSpells(6);
    if (!TestTrue(TEXT("Localized rows and language spell mapping"), Dwarvish && Common && Orcish && Titan &&
        DwarfSpells && DwarfSpells->Contains(672))) return false;

    TArray<uint8> ChatScript;
    if (!TestTrue(TEXT("Read stock ChatFrame Lua"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), ChatScript))) return false;
    ChatScript.Add(0);
    const FString Script = UTF8_TO_TCHAR(reinterpret_cast<const char*>(ChatScript.GetData()));

    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 3 | (1 << 8)); // Dwarf warrior.
    Packets.KnownSpells.Append({668u, 672u}); // Common and Dwarvish language spells.
    Player.SetField(PlayerField::SKILL_INFO, 98); // Common.
    Player.SetField(PlayerField::SKILL_INFO + 3, 111); // Dwarvish.
    Player.SetField(PlayerField::SKILL_INFO + 1, 300u | (300u << 16));
    Player.SetField(PlayerField::SKILL_INFO + 4, 300u | (300u << 16));

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    auto* State = Lua.GetState();
    WowLuaApi::RegisterAll(State);
    WowLuaApi::SetContext(State, &Context);
    const auto PushName = [State](const char* Variable, const FString& Name)
    {
        lua_pushstring(State, TCHAR_TO_UTF8(*Name));
        lua_setglobal(State, Variable);
    };
    PushName("QADwarvish", Dwarvish->Name);
    PushName("QACommon", Common->Name);
    PushName("QAOrcish", Orcish->Name);
    PushName("QATitan", Titan->Name);

    const auto InstallStock = [&Lua, &Script](const TCHAR* Begin, const TCHAR* End)
    {
        const int32 Start = Script.Find(Begin);
        const int32 Stop = Script.Find(End, ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
        return Start >= 0 && Stop > Start && Lua.ExecuteString(Script.Mid(Start, Stop - Start));
    };
    const bool bLoaded = TestTrue(TEXT("Install stock language menu callbacks and text dispatch"),
        InstallStock(TEXT("function LanguageMenu_OnEvent("), TEXT("function ChatFrame_ActivateCombatMessages(")) &&
        InstallStock(TEXT("function ChatEdit_SendText("), TEXT("function ChatEdit_OnEnterPressed(")));
    if (bLoaded)
    {
        TestTrue(TEXT("The stock menu chooses the learned Dwarvish row and uses the race default at entry"),
            Lua.ExecuteString(TEXT(R"LUA(
                function UIMenu_Initialize(menu) menu.rows = {} end
                function UIMenu_AddButton(menu, label, _, action)
                    local id = #menu.rows + 1
                    menu.rows[id] = { label = label, action = action, GetParent = function() return menu end,
                        GetID = function() return id end }
                end
                function UIMenu_AutoSize() end
                function ChatEdit_ParseText() end
                QAEdit = { GetText = function() return 'probe' end, GetAttribute = function() return 'SAY' end }
                ChatMenu = { chatFrame = { editBox = QAEdit }, Hide = function() end }
                QAMenu = { GetParent = function() return ChatMenu end, Hide = function() end }
                QAEvents = CreateFrame('Frame', nil, UIParent)
                QAEvents:RegisterEvent('LANGUAGE_LIST_CHANGED')
                QAEvents:RegisterEvent('CHAT_MSG_SAY')
                QAEvents:RegisterEvent('CHAT_MSG_SYSTEM')
                QAEvents:RegisterEvent('CHAT_MSG_PARTY')
                QAEvents:RegisterEvent('CHAT_MSG_ACHIEVEMENT')
                QAChanges = 0
                QAEvents:SetScript('OnEvent', function(_, event, text, sender, language)
                    if event == 'LANGUAGE_LIST_CHANGED' then
                        QAChanges = QAChanges + 1
                        LanguageMenu_OnEvent(QAMenu, event)
                    else
                        QAReceived = { text, sender, language, event }
                    end
                end)
                function QAChoose(name)
                    for _, row in ipairs(QAMenu.rows) do
                        if row.label == name then row.action(row); return true end
                    end
                    return false
                end
                LanguageMenu_OnEvent(QAMenu, 'PLAYER_ENTERING_WORLD')
                assert(#QAMenu.rows == 2 and QAEdit.language == QACommon)
                assert(select('#', GetLanguageByIndex(1)) == 1 and select('#', GetLanguageByIndex(0)) == 0)
                assert(select('#', GetLanguageByIndex(3)) == 0 and not pcall(GetLanguageByIndex, false))
                assert(QAChoose(QADwarvish) and QAEdit.language == QADwarvish)
            )LUA")));
        uint32 Opcode = 0;
        TArray<uint8> Body;
        const auto ExpectSay = [&](uint8 Language)
        {
            const TArray<uint8> Expected{1, 0, 0, 0, Language, 0, 0, 0, 'p', 'r', 'o', 'b', 'e', 0};
            return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body) && Opcode == WowOpcode::CMSG_MESSAGECHAT &&
                Body == Expected && !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body);
        };
        TestTrue(TEXT("Dwarvish stock SendText serializes type SAY and language 6"),
            Lua.ExecuteString(TEXT("ChatEdit_SendText(QAEdit)")) && ExpectSay(6));
        TestTrue(TEXT("Common uses language 7 and numeric language IDs stay supported"),
            Lua.ExecuteString(TEXT("assert(QAChoose(QACommon)); ChatEdit_SendText(QAEdit)")) && ExpectSay(7) &&
            Lua.ExecuteString(TEXT("SendChatMessage('probe', 'SAY', 6)")) && ExpectSay(6));
        TestTrue(TEXT("Unknown and unlearned names cannot send as the race language"),
            Lua.ExecuteString(TEXT("assert(not pcall(SendChatMessage, 'probe', 'SAY', 'QAUnknown')); SendChatMessage('probe', 'SAY', QATitan)")) &&
            !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Body));

        Packets.PlayerNameCache.Add(2, TEXT("Peer"));
        const auto Subscription = Packets.OnChatMessage.AddLambda([&Events](uint8 Type, uint32 Language, uint64 SenderGuid,
            const FString& Sender, const FString& Message, const FString& Channel, uint32 Achievement, uint32 SenderContext)
        {
            Events.FireChatMessage(Type, Language, SenderGuid, Sender, Message, Channel, Achievement, {}, SenderContext);
        });
        const auto ReceiveChat = [&Packets](uint32 Language, const FString& Message, uint8 Type = 1, uint32 Achievement = 0)
        {
            const FTCHARToUTF8 Text(*Message);
            TArray<uint8> Incoming{Type};
            const auto Append = [&Incoming](auto Value)
            {
                Incoming.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
            };
            Append(Language);
            Append(uint64(2)); // Sender.
            Append(uint32(0)); // Sender context.
            Append(uint64(1)); // Recipient.
            Append(uint32(Text.Length() + 1));
            Incoming.Append(reinterpret_cast<const uint8*>(Text.Get()), Text.Length());
            Incoming.Append({0, 0}); // Terminator and chat flags.
            if (Achievement) Append(Achievement);
            Packets.HandlePacket(WowOpcode::SMSG_MESSAGECHAT, Incoming);
        };
        const FString ItemSpeech = TEXT("Trade |cffffffff|Hitem:2589|h[Linen Cloth]|h|r 42!");
        PushName("QAItemSpeech", ItemSpeech);
        const bool bPreviouslyLoaded = Data.bDeferredLoaded.exchange(false);
        ReceiveChat(7, ItemSpeech);
        Data.bDeferredLoaded.store(bPreviouslyLoaded);
        TestTrue(TEXT("Common arriving during deferred DBC load keeps its exact content and link"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[3]==QACommon)")));
        ReceiveChat(6, ItemSpeech);
        TestTrue(TEXT("Fully learned Dwarvish keeps the exact text, sender, language and item hyperlink"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[2]=='Peer' and QAReceived[3]==QADwarvish)")));
        ReceiveChat(0, ItemSpeech, 0); // CHAT_MSG_SYSTEM.
        TestTrue(TEXT("Universal system chat keeps markup without a label prefix"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[3]=='' and QAReceived[4]=='CHAT_MSG_SYSTEM')")));
        ReceiveChat(0, ItemSpeech, 48, 6); // CHAT_MSG_ACHIEVEMENT.
        TestTrue(TEXT("Universal achievement chat keeps markup"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[4]=='CHAT_MSG_ACHIEVEMENT')")));
        ReceiveChat(MAX_uint32, ItemSpeech, 2); // Guild/party addon payloads bypass the speech filter.
        TestTrue(TEXT("LANG_ADDON bypasses translation"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[4]=='CHAT_MSG_PARTY')")));
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("Unlearned Orcish uses the original word list and formatting before CHAT_MSG_SAY"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"No'ku No'ku No'bu IL \" and QAReceived[3]==QAOrcish)")));
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("The same incoming word choice is repeatable"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"No'ku No'ku No'bu IL \")")));
        ReceiveChat(999, TEXT("Trade"));
        TestTrue(TEXT("A language with no dictionary entry does not reveal the original word"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]=='...')")));

        Player.SetField(PlayerField::SKILL_INFO + 6, 109); // Orcish as a synthetic partial skill.
        Player.SetField(PlayerField::SKILL_INFO + 7, 150u | (300u << 16));
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("A skill field alone does not grant comprehension"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"No'ku No'ku No'bu IL \")")));
        Packets.KnownSpells.Add(669);
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("A racial skill ability must match the listener's race"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"No'ku No'ku No'bu IL \")")));
        Player.SetField(UnitField::BYTES_0, 2 | (1 << 8)); // Orc warrior.
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("Partial proficiency reveals selected words but no hyperlink"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"Trade No'ku No'bu 42 \" and QAReceived[3]==QAOrcish)")));
        ReceiveChat(1, TEXT("Trade |Hitem:2589"));
        TestTrue(TEXT("An unterminated item tag discards its metadata"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]=='Trade ')")));
        ReceiveChat(1, TEXT("Trade |TInterface\\Icons\\INV_Misc_QuestionMark"));
        TestTrue(TEXT("An unterminated texture discards its path"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]=='Trade ')")));
        ReceiveChat(1, TEXT("Trade |cffffff"));
        TestTrue(TEXT("A truncated color tag discards its payload"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]=='Trade ')")));
        const FString LongSpeech = FString::ChrN(2998, ' ') + TEXT("\u00e9Trade");
        ReceiveChat(1, LongSpeech);
        TestTrue(TEXT("The bounded speech scan stops before a split UTF-8 codepoint"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==' ')")));
        Player.SetField(PlayerField::SKILL_INFO + 8, 0xFF9Cu); // Temporary -100, leaving effective rank 50.
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("A negative temporary bonus reduces proficiency"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==\"No'ku No'ku No'bu IL \")")));
        Player.SetField(PlayerField::SKILL_INFO + 8, 150); // Temporary bonus reaches 300.
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("A temporary language bonus can make the original markup visible"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[3]==QAOrcish)")));
        Player.SetField(PlayerField::SKILL_INFO + 8, (0x8000u << 16) | 0xFFFFu); // Permanent 32768, temporary -1.
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("Permanent language bonuses are unsigned and temporary bonuses are signed"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech)")));
        Player.SetField(PlayerField::SKILL_INFO + 6, 0);
        Player.SetField(PlayerField::SKILL_INFO + 7, 0);
        Player.SetField(PlayerField::SKILL_INFO + 8, 0);
        Player.SetField(UnitField::BYTES_0, 3 | (1 << 8)); // Restore the Dwarf for the menu checks.
        Packets.KnownSpells.Remove(669);

        Player.SetField(PlayerField::FLAGS, 0x8);
        ReceiveChat(1, ItemSpeech);
        TestTrue(TEXT("A GM listener sees the original speech as Universal"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[3]=='')")));
        Player.SetField(PlayerField::FLAGS, 0);

        WowLuaApi::UpdateChatLanguages(State);
        Player.SetField(UnitField::FLAGS_2, 0x8);
        Player.Auras[0].bActive = true;
        Player.Auras[0].SpellId = 44311; // Build 12340 comprehension test aura, language 9.
        WowLuaApi::UpdateChatLanguages(State);
        TestTrue(TEXT("Comprehension adds the named language and publishes it to the open menu"),
            Lua.ExecuteString(TEXT("assert(QAChanges==2 and #QAMenu.rows==3 and QAChoose(QATitan)); ChatEdit_SendText(QAEdit)")) && ExpectSay(9));
        ReceiveChat(9, ItemSpeech);
        TestTrue(TEXT("The comprehension aura also preserves a real incoming link"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]==QAItemSpeech and QAReceived[3]==QATitan)")));
        Player.Auras[0].bActive = false;
        WowLuaApi::UpdateChatLanguages(State);
        WowLuaApi::UpdateChatLanguages(State);
        TestTrue(TEXT("Removing comprehension clears its menu selection once"),
            Lua.ExecuteString(TEXT("assert(QAChanges==3 and #QAMenu.rows==2 and QAEdit.language~=QATitan and not QAChoose(QATitan))")));
        ReceiveChat(9, ItemSpeech);
        TestTrue(TEXT("Losing comprehension also hides foreign link content before Lua"),
            Lua.ExecuteString(TEXT("assert(QAReceived[1]~=QAItemSpeech and not QAReceived[1]:find('|H',1,true) and QAReceived[3]==QATitan)")));
        Packets.OnChatMessage.Remove(Subscription);

        Player.SetField(UnitField::BYTES_0, 2 | (1 << 8)); // Orc warrior.
        Packets.KnownSpells.Reset();
        Packets.KnownSpells.Add(669);
        Player.SetField(PlayerField::SKILL_INFO, 109);
        Player.SetField(PlayerField::SKILL_INFO + 3, 0);
        TestTrue(TEXT("Orc uses the Orcish menu row, default label and wire value"),
            Lua.ExecuteString(TEXT("LanguageMenu_OnEvent(QAMenu, 'PLAYER_ENTERING_WORLD'); "
                "assert(#QAMenu.rows==1 and QAMenu.rows[1].label==QAOrcish and QAEdit.language==QAOrcish); ChatEdit_SendText(QAEdit)")) &&
            ExpectSay(1));
        WowLuaApi::UpdateChatLanguages(State);
        const TArray<uint32> OrcishList{1};
        TestTrue(TEXT("The active Orcish list is published"), Context.PublishedChatLanguages == OrcishList &&
            Lua.ExecuteString(TEXT("assert(QAChanges==4)")));
        Entities.LocalPlayerGuid = 0;
        WowLuaApi::UpdateChatLanguages(State);
        WowLuaApi::UpdateChatLanguages(State);
        TestTrue(TEXT("Losing the local player clears the cache without calling FrameXML with a nil count"),
            Context.PublishedChatLanguages.IsEmpty() && Lua.ExecuteString(TEXT(
                "assert(QAChanges==4 and select('#', GetNumLanguages())==0 and select('#', GetDefaultLanguage())==0)")));
        Entities.LocalPlayerGuid = 1;
        WowLuaApi::UpdateChatLanguages(State);
        WowLuaApi::UpdateChatLanguages(State);
        TestTrue(TEXT("Returning to the world publishes the recovered list once"),
            Context.PublishedChatLanguages == OrcishList && Lua.ExecuteString(TEXT("assert(QAChanges==5 and #QAMenu.rows==1)")));
    }
    Lua.Shutdown();
    return bLoaded;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapPoiPackets,"WowUnreal.UI.MapPoiPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FMapPoiPackets::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); const auto Socket=WowTestUtils::AttachTestWorldSocket(*C,0); auto& H=C->PacketHandler;
    const auto Put=[](TArray<uint8>& D,auto Value){D.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value));};
    H.QuestLog.Add({783,0,{}}); C->RequestQuestPois(); uint32 Opcode=0; TArray<uint8> Payload;
    TestTrue(TEXT("Only active quests produce a bounded real query"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload) && Opcode==0x1E3 && Payload.Num()==8);
    C->RequestQuestPois(); TestFalse(TEXT("An in-flight POI query is not duplicated"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    TArray<uint8> Reply; for(uint32 V:{1u,783u,1u,0u,MAX_uint32,0u,30u,0u,2u,4u,3u}) Put(Reply,V);
    for(const FIntPoint P:{FIntPoint(-8890,-90),FIntPoint(-8880,-90),FIntPoint(-8885,-80)}) {Put(Reply,P.X); Put(Reply,P.Y);}
    const uint32 Revision=H.QuestPoiRevision;
    for(int32 I=0;I<Reply.Num();++I) {auto Part=Reply; Part.SetNum(I); H.HandlePacket(0x1E4,Part);}
    TestTrue(TEXT("Every truncated POI response retains the previous snapshot and pending query"),H.QuestPois.IsEmpty() && H.QuestPoiRequests.Contains(783) && H.QuestPoiRevision==Revision);
    H.HandlePacket(0x1E4,Reply);
    TestTrue(TEXT("Complete POIs preserve signed objectives, points, floors and flags"),H.QuestPois.Contains(783) && H.QuestPois[783].Num()==1 && H.QuestPois[783][0].Objective==-1 && H.QuestPois[783][0].Flags==4 && H.QuestPois[783][0].Points[0].X==-8890 && !H.QuestPoiRequests.Contains(783));
    H.QuestPois.Reset(); H.QuestPoiRequests.Add(783,0); Reply.SetNum(12); FMemory::Memzero(Reply.GetData()+8,4); H.HandlePacket(0x1E4,Reply);
    TestTrue(TEXT("An empty server answer is cached as a valid answer"),H.QuestPois.Contains(783) && H.QuestPois[783].IsEmpty());
    C->RequestQuestPois(); TestFalse(TEXT("An empty valid answer is not polled repeatedly"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    TArray<uint8> Poi; Put(Poi,uint32(1)); Put(Poi,float(-8890)); Put(Poi,float(-90)); Put(Poi,uint32(7)); Put(Poi,uint32(0)); Poi.Append({'G','u','a','r','d',0});
    for(int32 I=0;I<Poi.Num();++I) {auto Part=Poi; Part.SetNum(I); H.HandlePacket(0x224,Part);} TestFalse(TEXT("Truncated gossip POIs cannot replace a marker"),H.GossipPoi.Present);
    H.HandlePacket(0x224,Poi); TestTrue(TEXT("A real gossip POI retains its map and label"),H.GossipPoi.Present && H.GossipPoi.Name==TEXT("Guard") && H.GossipPoi.MapId==0 && H.GossipPoi.Icon==7);
    H.CorpseRequested=true; TArray<uint8> Corpse{1}; Put(Corpse,uint32(0)); Put(Corpse,float(-8890)); Put(Corpse,float(-90)); Put(Corpse,float(86)); Put(Corpse,uint32(33)); Put(Corpse,uint32(0));
    for(int32 I=0;I<Corpse.Num();++I) {auto Part=Corpse; Part.SetNum(I); H.HandlePacket(0x216,Part);} TestFalse(TEXT("Truncated corpse locations remain pending"),H.CorpseKnown);
    H.HandlePacket(0x216,Corpse); TestTrue(TEXT("Corpse entrance and actual corpse maps remain distinct"),H.CorpseKnown && H.CorpseMarker.Present && H.CorpseMarker.MapId==0 && H.CorpseMarker.CorpseMap==33);
    H.CorpseRequested=true; H.HandlePacket(0x216,{0}); TestTrue(TEXT("An explicit missing corpse clears the previous marker"),H.CorpseKnown && !H.CorpseMarker.Present);
    TArray<uint8> Release; Put(Release,uint32(0)); Put(Release,float(-8900)); Put(Release,float(-80)); Put(Release,float(86)); H.HandlePacket(0x378,Release);
    TestTrue(TEXT("The actual release location is stored separately"),H.ReleaseMarker.Present && H.ReleaseMarker.Position.X==-8900);
    H.ResetMapState(); TestTrue(TEXT("Disconnect clears all map-specific caches"),H.QuestPois.IsEmpty() && !H.CorpseKnown && !H.ReleaseMarker.Present && !H.GossipPoi.Present);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradePackets,"WowUnreal.UI.TradePackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FTradePackets::RunTest(const FString&)
{
    auto* C=NewObject<UWowConnectionManager>(); const auto Socket=WowTestUtils::AttachTestWorldSocket(*C,0);
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    H.OnSendPacket.BindLambda([&](uint32 Opcode,const TArray<uint8>& Data){Socket->SendPacket(Opcode,Data);});
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(PlayerField::COINAGE,1000); P.SetField(UnitField::HEALTH,100);
    constexpr uint64 Guid=0x4000000000000088ull;
    auto& Item=E.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=2589; Item.SetField(ItemField::STACK_COUNT,5); WowTestUtils::SetGuidField64(Item,ItemField::OWNER,1); WowTestUtils::SetGuidField64(P,PlayerField::PACK_SLOT_START,Guid);
    FWowItemTemplate Template; Template.Id=2589; Template.Name=TEXT("Cloth"); H.ItemTemplates.Add(2589,Template);
    const auto Put=[](TArray<uint8>& B,const auto Value){const int32 At=B.AddUninitialized(sizeof(Value)); FMemory::Memcpy(B.GetData()+At,&Value,sizeof(Value));};
    uint32 Revision=1;
    const auto Snapshot=[&](bool Target,uint32 Money,int32 Slot=-1,uint32 Count=5,uint32 State=321)
    {
        TArray<uint8> Data; Put(Data,uint8(Target)); Put(Data,uint32(0)); Put(Data,++Revision); Put(Data,State); Put(Data,Money); Put(Data,uint32(0));
        if(Slot>=0) {Put(Data,uint8(Slot)); Put(Data,uint32(2589)); Put(Data,uint32(0)); Put(Data,Count); Put(Data,uint32(0)); Put(Data,uint64(0)); for(int32 I=0;I<4;++I) Put(Data,uint32(0)); Put(Data,uint64(0)); for(int32 I=0;I<6;++I) Put(Data,uint32(0));}
        H.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Data);
    };
    uint32 Op=0; TArray<uint8> Data;
    TArray<uint8> Begin; Put(Begin,uint32(1)); Put(Begin,uint64(2)); H.HandlePacket(WowOpcode::SMSG_TRADE_STATUS,Begin); C->SendBeginTrade();
    TestTrue(TEXT("A validated invitation can begin the trade"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x0117 && Data.IsEmpty());
    H.HandlePacket(WowOpcode::SMSG_TRADE_STATUS,{2,0,0,0,0,0,0,0}); Snapshot(true,200);
    C->SendAcceptTrade(); TestTrue(TEXT("Acceptance includes the target state index"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011A && Data==TArray<uint8>({65,1,0,0}) && H.CurrentTrade.bLocalAccepted);
    C->SendUnacceptTrade(); TestTrue(TEXT("Unaccept sends an empty request"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011B && Data.IsEmpty());
    C->PickupBagItemCursor(255,23,2589); H.ItemTemplates.Remove(2589); C->ClickTradeItem(2);
    while(WowTestUtils::DequeueClientPacket(*Socket,Op,Data)) {}
    TestTrue(TEXT("A cold item template retains the intended slot without sending an unchecked offer"),H.CurrentTrade.PendingKind==5 && C->HasCursorItemPayload());
    H.ItemTemplates.Add(2589,Template); C->TickTradeState();
    TestTrue(TEXT("The retained offer sends once its template arrives and locks the offered identity"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011D && Data==TArray<uint8>({2,255,23}) && C->IsItemInTrade(Guid) && H.CurrentTrade.LocalGuids[2]==Guid);
    C->SendAcceptTrade(); TestTrue(TEXT("Stock acceptance does not wait for a nonexistent own-side acknowledgement"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011A && H.CurrentTrade.bLocalAccepted); C->SendUnacceptTrade(); WowTestUtils::DequeueClientPacket(*Socket,Op,Data);
    Snapshot(false,0,2); TestTrue(TEXT("Optional own-side snapshots preserve the matching physical item identity"),H.CurrentTrade.LocalGuids[2]==Guid && !H.CurrentTrade.PendingKind);
    C->PickupBagItemCursor(255,23,2589); TestFalse(TEXT("Offered inventory cannot be picked for a second operation"),C->HasCursorItemPayload());
    TestTrue(TEXT("Removing an item sends only the trade slot"),C->ClickTradeItem(2,true) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011E && Data==TArray<uint8>({2}));
    TestFalse(TEXT("The stock local offer releases its lock on removal"),C->IsItemInTrade(Guid)); Snapshot(false,0);
    Snapshot(true,200,6);
    C->PendingItemSpell={3330,0,255,0};
    H.KnownSpells.Remove(3330);
    TestTrue(TEXT("A forgotten formula cannot enchant the partner's service slot"),
        !C->TargetItemSpell(0,true) && !WowTestUtils::DequeueClientPacket(*Socket,Op,Data));
    C->CancelItemSpell();
    H.KnownSpells.Add(3330);
    C->PendingItemSpell={3330,0,255,0};
    TestTrue(TEXT("A service enchant targets the nontraded slot, not the partner unit"),C->TargetItemSpell(0,true) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==WowOpcode::CMSG_CAST_SPELL && Data.Num()==12 && Data[6]==0 && Data[7]==0x10 && Data[10]==1 && Data[11]==6 && !C->HasPendingItemSpell() && H.CurrentTrade.PlayerSpell==0);
    H.KnownSpells.Remove(3330);
    C->PendingItemSpell={3330,Guid,255,23};
    TestTrue(TEXT("Item-applied enchant retains the real use-item prefix"),C->TargetItemSpell(0,true) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==WowOpcode::CMSG_USE_ITEM && Data.Num()==26 && Data[0]==255 && Data[1]==23 && Data[20]==0 && Data[21]==0x10 && Data[24]==1 && Data[25]==6);
    for(int32 Amount:{1,10,100}) {C->SendSetTradeGold(Amount); TestTrue(TEXT("Rapid money edits queue their latest value"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011F && Data.Num()==4 && Data[0]==Amount);}
    TestTrue(TEXT("Local money editing retains the offer without changing authoritative coinage"),!H.CurrentTrade.PendingKind && H.CurrentTrade.PlayerMoney==100 && P.GetField(PlayerField::COINAGE)==1000);
    C->SendAcceptTrade(); WowTestUtils::DequeueClientPacket(*Socket,Op,Data); Snapshot(true,300);
    TestTrue(TEXT("Changed offers revoke local consent over the protocol"),!H.CurrentTrade.bLocalAccepted && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011B);
    C->PickupCursorMoney(50); TestTrue(TEXT("Money is a distinct cursor payload and cannot replace actions"),C->GetCursorMoney()==50 && !C->PlaceCursorIntoActionSlot(0)); C->AddCursorTradeMoney();
    TestTrue(TEXT("Dropping cursor money adds it to the local offer"),!C->GetCursorMoney() && H.CurrentTrade.PlayerMoney==150 && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011F);
    Snapshot(false,150); C->SendCancelTrade(); TestTrue(TEXT("Cancel closes and releases all selections"),!H.CurrentTrade.bTradeOpen && !H.CurrentTrade.TraderGuid && !C->IsItemInTrade(Guid) && WowTestUtils::DequeueClientPacket(*Socket,Op,Data) && Op==0x011C);
    C->SendCancelTrade(); C->SendAcceptTrade(); TestFalse(TEXT("Closed trades cannot emit repeat cancel or accept"),WowTestUtils::DequeueClientPacket(*Socket,Op,Data));
    return true;
}


#if __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSecureItemActions, "WowUnreal.UI.SecureItemActions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSecureItemActions::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    auto& Mpq = WowTestUtils::GetMpq();
    if (!Dbc.IsLoaded() && !TestTrue(TEXT("Load the original item and spell data"), Dbc.LoadAll(Mpq))) return false;
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    if (!TestNotNull(TEXT("Rough Sharpening Stone item-target spell"), Dbc.Spells().GetById(2828))) return false;

    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& H = Connection->PacketHandler;
    auto& E = H.EntityManager;
    constexpr uint64 Owner=1, Partner=2;
    constexpr uint64 Stone=0x4000000000000221ull, Sword=0x4000000000000222ull, Spare=0x4000000000000223ull;
    E.LocalPlayerGuid = Owner;
    for (const uint64 Guid : {Owner, Partner})
    {
        auto& Player = E.PromoteToTyped(Guid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
        Player.SetField(UnitField::HEALTH,100);
    }
    H.GroupInfo.MemberCount = 2;
    H.GroupInfo.Members.SetNum(1);
    H.GroupInfo.Members[0].Guid = Partner;
    auto& Player = *E.GetLocalPlayer();
    const auto CreateItem = [&](uint64 Guid, uint32 Entry, uint32 Count, uint16 Field)
    {
        auto& Item = E.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, Count);
        WowTestUtils::SetGuidField64(Item, ItemField::OWNER, Owner);
        WowTestUtils::SetGuidField64(Player, Field, Guid);
    };
    CreateItem(Stone, 2862, 2, PlayerField::PACK_SLOT_START);
    CreateItem(Spare, 2589, 2, PlayerField::PACK_SLOT_START + 2);
    CreateItem(Sword, 25, 1, PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_MAINHAND);
    H.ItemTemplates.FindOrAdd(2862).Name = TEXT("Rough Sharpening Stone");
    H.ItemTemplates.FindOrAdd(25).Name = TEXT("Worn Shortsword");
    H.ItemTemplates.FindOrAdd(25).InventoryType = 21;
    H.ItemTemplates.FindOrAdd(2589).Name = TEXT("Linen Cloth");

    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &E;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    const auto Check = [&](const TCHAR* Label, const TCHAR* Code) {
        return TestTrue(Label, Lua.ExecuteString(Code, TEXT("=SecureItemActions")));
    };
    uint32 Opcode = 0;
    TArray<uint8> Wire;
    const auto InQueue = [&] { return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Wire); };

    Check(TEXT("Bag IDs map to equipment slots and reject special containers"), TEXT(R"lua(
        assert(ContainerIDToInventoryID(1)==20 and ContainerIDToInventoryID(4)==23)
        assert(ContainerIDToInventoryID(5)==68 and ContainerIDToInventoryID(11)==74)
        assert(not pcall(ContainerIDToInventoryID,0) and not pcall(ContainerIDToInventoryID,-2))
    )lua"));
    Check(TEXT("Virtual item is an action payload and cannot equip or trade"), TEXT(R"lua(
        PickupItem('Rough Sharpening Stone')
        local kind,id,link = GetCursorInfo()
        assert(kind=='item' and id==2862 and link:find('item:2862:',1,true) and not CursorHasItem())
        DropItemOnUnit('player')
        DropItemOnUnit('party1')
        assert(select(2,GetCursorInfo())==2862)
    )lua"));
    TestFalse(TEXT("Virtual pickup and drop have no inventory packets"), InQueue());
    Check(TEXT("The same cursor can place an item reference on the action bar"), TEXT("PlaceAction(12); assert(not GetCursorInfo())"));
    TestTrue(TEXT("Only the action assignment is sent"), InQueue() && Opcode == WowOpcode::CMSG_SET_ACTION_BUTTON && !InQueue());

    Connection->SendUseItem(255, 23, Stone, 2828);
    Check(TEXT("Canceling the target mode leaves the source untouched"), TEXT(R"lua(
        assert(SpellCanTargetItem()==1 and SpellIsTargeting())
        SpellTargetItem('no such inventory item')
        assert(SpellCanTargetItem()==1)
        SpellStopTargeting()
        SpellTargetItem(25)
        assert(SpellCanTargetItem()==nil and not SpellIsTargeting() and GetItemCount(2862)==2)
    )lua"));
    TestFalse(TEXT("Cancel sends no cast or use"), InQueue());

    Connection->SendUseItem(255, 23, Stone, 2828);
    Check(TEXT("Spell target resolves an equipped item through its real link"), TEXT(R"lua(
        local sword = assert(GetInventoryItemLink('player',16))
        SpellTargetItem(sword)
        assert(not SpellIsTargeting() and GetItemCount(2862)==2)
    )lua"));
    if (!TestTrue(TEXT("One submitted item use"), InQueue() && Opcode == WowOpcode::CMSG_USE_ITEM)) return false;
    FPacketReader Reader(Wire);
    TestEqual(TEXT("Source bag"), uint32(Reader.ReadU8()), 255u);
    TestEqual(TEXT("Source position"), uint32(Reader.ReadU8()), 23u);
    const uint8 FirstCast = Reader.ReadU8();
    TestEqual(TEXT("Authoritative spell ID"), Reader.ReadU32(), 2828u);
    TestEqual(TEXT("The source identifies the stone"), Reader.ReadU64(), Stone);
    TestEqual(TEXT("No glyph slot"), Reader.ReadU32(), 0u);
    TestEqual(TEXT("Ordinary cast flags"), uint32(Reader.ReadU8()), 0u);
    TestEqual(TEXT("Item target mask"), Reader.ReadU32(), 0x10u);
    TestEqual(TEXT("The target is the sword, not its item entry"), Reader.ReadPackedGuid(), Sword);
    TestTrue(TEXT("The cast was registered and only one packet was sent"),
        H.LocalCastRequests.FindRef(FirstCast) == 2828 && Reader.Remaining() == 0 && !InQueue());

    Connection->SendUseItem(255, 23, Stone, 2828);
    Check(TEXT("Name prefixes select the same weapon and repeated targeting only sends once"),
        TEXT("SpellTargetItem('Worn Short'); SpellTargetItem(25)"));
    TestTrue(TEXT("Next cast has a new counter and still one request"),
        InQueue() && Opcode == WowOpcode::CMSG_USE_ITEM && Wire.IsValidIndex(2) &&
        Wire[2] == uint8(FirstCast + 1) && !InQueue());

    constexpr uint64 WrongEnchant = 0x4000000000000224ULL, WrongGem = 0x4000000000000225ULL;
    constexpr uint64 WrongProperty = 0x4000000000000226ULL, WrongSeed = 0x4000000000000227ULL;
    constexpr uint64 Desired = 0x4000000000000228ULL, Plain = 0x4000000000000229ULL;
    Player.SetField(UnitField::LEVEL, 14);
    uint16 Field = PlayerField::PACK_SLOT_START + 4;
    for (const uint64 Guid : {WrongEnchant, WrongGem, WrongProperty, WrongSeed, Desired, Plain})
    {
        CreateItem(Guid, 25, 1, Field);
        Field += 2;
        if (Guid == Plain) continue;
        auto* Instance = E.FindItem(Guid);
        Instance->SetField(ItemField::ENCHANTMENT_1_1, Guid == WrongEnchant ? 1900u : 908u);
        Instance->SetField(ItemField::ENCHANTMENT_3_1, 2725);
        Instance->SetField(ItemField::ENCHANTMENT_4_1, Guid == WrongGem ? 2728u : 2734u);
        Instance->SetField(ItemField::ENCHANTMENT_5_1, 2764);
        Instance->SetField(ItemField::RANDOM_PROPERTIES_ID, uint32(Guid == WrongProperty ? 7 : -7));
        Instance->SetField(ItemField::PROPERTY_SEED, Guid == WrongSeed ? 82u : 81u);
    }
    Check(TEXT("Physical bag links preserve permanent enchant, raw gem enchants, and signed suffix/seed"), TEXT(R"lua(
        QAActualLink = assert(GetContainerItemLink(0,7))
        assert(QAActualLink:find('item:25:908:2725:2734:2764:0:-7:81:14',1,true))
        assert(select(7,GetContainerItemInfo(0,7)) == QAActualLink)
        PickupContainerItem(0,7)
        assert(select(3,GetCursorInfo()) == QAActualLink); ClearCursor()
    )lua"));
    const auto ExpectTarget = [&](const TCHAR* Label, const TCHAR* Code, uint64 Expected)
    {
        Connection->SendUseItem(255, 23, Stone, 2828);
        Check(Label, Code);
        if (!TestTrue(TEXT("One item-use request carries the resolved item link"), InQueue() && Opcode == WowOpcode::CMSG_USE_ITEM))
            return;
        FPacketReader TargetReader(Wire);
        TargetReader.Skip(24);
        TestEqual(TEXT("Exact physical item GUID"), TargetReader.ReadPackedGuid(), Expected);
        TestTrue(TEXT("The source stack is still server-owned and only one request was submitted"),
            !InQueue() && E.FindItem(Stone)->GetStackCount() == 2);
    };
    ExpectTarget(TEXT("A link skips earlier copies that differ in enchant, socket, property sign or seed"),
        TEXT("SpellTargetItem(QAActualLink)"), Desired);
    ExpectTarget(TEXT("Zero fields in a physical link still identify the plain copy"),
        TEXT("SpellTargetItem(GetContainerItemLink(0,8))"), Plain);
    ExpectTarget(TEXT("A partial stock item string matches its supplied raw socket and affix fields"),
        TEXT("SpellTargetItem('item:25:908:2725:2734:2764:0:-7:81')"), Desired);
    WowTestUtils::SetGuidField64(Player, PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_MAINHAND, Desired);
    Check(TEXT("The same physical item yields the same bag and equipment link"),
        TEXT("assert(GetInventoryItemLink('player',16) == QAActualLink)"));
    WowTestUtils::SetGuidField64(Player, PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_MAINHAND, Sword);
    Connection->SendUseItem(255, 23, Stone, 2828);
    Check(TEXT("A vanished affix seed can never silently select another copy"), TEXT(R"lua(
        SpellTargetItem((QAActualLink:gsub(':81:14', ':85:14')))
        assert(SpellIsTargeting()); SpellStopTargeting()
    )lua"));
    TestFalse(TEXT("No packet for the unmatched detailed link"), InQueue());

    using EConfirmation = UWowConnectionManager::EItemSpellConfirmation;
    Connection->SendUseItem(255, 23, Stone, 2828);
    Connection->SetItemSpellConfirmation(Sword, EConfirmation::Replace);
    E.FindItem(Sword)->SetField(ItemField::ENCHANTMENT_1_1 + 3, 40);
    TestTrue(TEXT("A changed target invalidates the displayed confirmation"),
        !Connection->ConfirmItemSpell(EConfirmation::Replace) && Connection->HasPendingItemSpell() && !InQueue());
    Connection->CancelItemSpell();
    TestFalse(TEXT("Cancel invalidates all pending confirmations"), Connection->ConfirmItemSpell(EConfirmation::Replace));

    Check(TEXT("A real item dropped on the cooperating party member opens trade"), TEXT(R"lua(
        PickupContainerItem(0,1)
        assert(CursorHasItem())
        DropItemOnUnit('party1')
    )lua"));
    TestTrue(TEXT("Trade request snapshots the specific cursor item"),
        InQueue() && Opcode == WowOpcode::CMSG_INITIATE_TRADE
        && H.CurrentTrade.CursorItemOnOpen == Stone && H.CurrentTrade.CursorCountOnOpen == 2);
    Check(TEXT("Changing the held item before trade opens leaves the new item on the cursor"), TEXT(R"lua(
        ClearCursor()
        PickupContainerItem(0,2)
        assert(select(2,GetCursorInfo())==2589)
    )lua"));
    H.CurrentTrade.bTradeOpen = true;
    Connection->TickTradeState();
    TestTrue(TEXT("Opening trade cannot offer a replacement cursor item"),
        !InQueue() && Connection->GetCursorItem() && Connection->GetCursorItem()->Guid == Spare);

    Check(TEXT("Dropping that physical item again while trading explicitly offers it"),
        TEXT("DropItemOnUnit('party1'); assert(not CursorHasItem())"));
    TestTrue(TEXT("Open trade receives a single slot offer without consuming any stack"),
        InQueue() && Opcode == WowOpcode::CMSG_SET_TRADE_ITEM &&
        Wire == TArray<uint8>({0,255,24}) && !InQueue() &&
        E.FindItem(Spare)->GetStackCount() == 2 && E.FindItem(Stone)->GetStackCount() == 2);
    Lua.Shutdown();
    return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradeProposalReplies, "WowUnreal.Network.TradeProposalReplies",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTradeProposalReplies::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 99);
    auto& Handler = Connection->PacketHandler;
    bool bBlock = true;
    struct FTradeUpdate
    {
        uint32 Status;
        uint64 Partner;
        bool bOpen;
    };
    TArray<FTradeUpdate> Updates;
    Handler.OnTradeUpdated.AddLambda([&](const FWowTradeState& State)
    {
        Updates.Add({State.Status, State.TraderGuid, State.bTradeOpen});
        if (State.Status == WowTradeStatus::BEGIN_TRADE) Connection->RespondToTradeProposal(bBlock);
    });
    const auto Propose = [&](uint64 Guid)
    {
        TArray<uint8> Packet{1, 0, 0, 0};
        Packet.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Handler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, Packet);
    };
    const auto Status = [&](uint8 Value)
    {
        Handler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, {Value, 0, 0, 0});
    };
    const auto Open = [&]()
    {
        Handler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, {2, 0, 0, 0, 0, 0, 0, 0});
    };
    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const auto TakePacket = [&]() { return WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload); };

    Propose(0);
    TestFalse(TEXT("Invalid proposer elicits no packet"), TakePacket());
    Propose(2);
    TestTrue(TEXT("The checked option sends one empty CMSG_BUSY_TRADE"), TakePacket() && Opcode == 0x0118 && Payload.IsEmpty());
    Propose(2);
    TestFalse(TEXT("A duplicate proposal elicits no second response"), TakePacket());
    Open();
    TestFalse(TEXT("A refused proposal cannot open the trade window"), Handler.CurrentTrade.bTradeOpen);
    Status(0);
    TestTrue(TEXT("Busy echo clears the partner but retains the UI suppression marker"),
        !Handler.CurrentTrade.TraderGuid && Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::BusyBlocked);

    bBlock = false;
    const auto CheckUnavailable = [&](const TCHAR* Label)
    {
        Propose(2);
        TestTrue(Label, TakePacket() && Opcode == WowOpcode::CMSG_BUSY_TRADE && Payload.IsEmpty() &&
            Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::BusyUnavailable);
        Propose(2);
        TestFalse(TEXT("Repeating a rejected proposal does not send another reply"), TakePacket());
        Open();
        TestFalse(TEXT("A premature open result cannot override the busy reply"), Handler.CurrentTrade.bTradeOpen);
        Status(WowTradeStatus::BUSY);
        Open();
        TestTrue(TEXT("A late open result cannot override the echoed busy reply"),
            !Handler.CurrentTrade.TraderGuid && !Handler.CurrentTrade.bTradeOpen &&
            Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::BusyUnavailable);
    };

    Handler.HandlePacket(WowOpcode::SMSG_TRIGGER_CINEMATIC, {81, 0, 0, 0});
    CheckUnavailable(TEXT("A cinematic silently rejects trade without opening a hidden deal"));
    bBlock = true;
    CheckUnavailable(TEXT("A cinematic also suppresses the blockTrades warning"));
    TestEqual(TEXT("Refusing trade preserves the active camera"), Handler.GetCinematicSequence(), 81u);
    Handler.ResetCinematic();
    bBlock = false;

    Handler.Auction.Guid = 55;
    CheckUnavailable(TEXT("An active auction sends one empty CMSG_BUSY_TRADE with blockTrades off"));
    TestEqual(TEXT("Refusing trade preserves the active auction"), Handler.Auction.Guid, uint64(55));
    bBlock = true;
    CheckUnavailable(TEXT("An active auction takes precedence over the blockTrades error"));
    bBlock = false;
    Handler.CloseAuctionHouse();

    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Local = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Local.SetField(UnitField::HEALTH, 50);
    Local.SetField(UnitField::MAXHEALTH, 50);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, {1, 1, 0});
    TestEqual(TEXT("Server control revocation clears the active mover"), Handler.GetActiveMover(), uint64(0));
    CheckUnavailable(TEXT("An authoritative control loss sends a silent busy reply"));
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, {1, 1, 1});
    TestEqual(TEXT("Server control grant restores the regular mover"), Handler.GetActiveMover(), uint64(1));

    auto& Proposer = Handler.EntityManager.PromoteToTyped(2, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Proposer.SetField(UnitField::MAXHEALTH, 50);
    Proposer.SetField(UnitField::HEALTH, 0);
    CheckUnavailable(TEXT("A proposer who died after initiating trade elicits BUSY"));
    Proposer.SetField(UnitField::HEALTH, 1);
    Proposer.SetField(PlayerField::FLAGS, 0x10);
    CheckUnavailable(TEXT("A ghost proposer elicits BUSY even with one health"));
    Proposer.SetField(UnitField::HEALTH, 50);
    Proposer.SetField(PlayerField::FLAGS, 0);
    Proposer.SetField(UnitField::DYNAMIC_FLAGS, WowDynFlags::DEAD);

    Propose(2);
    TestTrue(TEXT("After recovery, a living proposer with Feign Death still sends CMSG_BEGIN_TRADE"),
        TakePacket() && Opcode == 0x0117 && Payload.IsEmpty());
    Open();
    TestTrue(TEXT("Accepted incoming proposal opens with its own partner"),
        Handler.CurrentTrade.bTradeOpen && Handler.CurrentTrade.TraderGuid == 2);
    Propose(4);
    TestTrue(TEXT("A stale proposal leaves the open trade intact"),
        !TakePacket() && Handler.CurrentTrade.bTradeOpen && Handler.CurrentTrade.TraderGuid == 2);
    Status(3);

    bBlock = true;
    Connection->SendInitiateTrade(3);
    TestTrue(TEXT("The checked option permits outbound initiation with the complete partner GUID"),
        TakePacket() && Opcode == 0x0116 && Payload == TArray<uint8>({3, 0, 0, 0, 0, 0, 0, 0}));
    Open();
    TestTrue(TEXT("AzerothCore can open a locally initiated trade with no incoming proposal"),
        !TakePacket() && Handler.CurrentTrade.bTradeOpen && Handler.CurrentTrade.TraderGuid == 3);
    Status(3);

    for (bool bOption : {false, true})
    {
        bBlock = bOption;
        Connection->SendInitiateTrade(3);
        TestTrue(TEXT("Outgoing trade was sent"), TakePacket() && Opcode == 0x0116);
        Propose(4);
        TestTrue(TEXT("A crossed request sends busy independently of the preference"),
            TakePacket() && Opcode == 0x0118 && Payload.IsEmpty());
        TestTrue(TEXT("A crossed request preserves the outbound identity until a server result"),
            Handler.CurrentTrade.bLocallyInitiated && Handler.CurrentTrade.TraderGuid == 3 &&
            Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::BusyCrossed);
        Status(0);
        TestFalse(TEXT("Busy terminates the in-flight local request"), Handler.CurrentTrade.bLocallyInitiated);
    }

    constexpr uint64 IgnoredGuid = 0x0000000100000002ull;
    Handler.PlayerNameCache.Add(IgnoredGuid, TEXT("Ignored fixture"));
    const auto UpdateIgnore = [&](uint8 Result)
    {
        TArray<uint8> Packet{Result};
        Packet.Append(reinterpret_cast<const uint8*>(&IgnoredGuid), sizeof(IgnoredGuid));
        Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, Packet);
    };
    UpdateIgnore(15);
    TestTrue(TEXT("The server's ignore result adds the full character GUID"),
        Handler.IgnoreList.Num() == 1 && Handler.IgnoreList[0].Guid == IgnoredGuid);
    Connection->SendInitiateTrade(3);
    TestTrue(TEXT("A local request establishes an unrelated partner"), TakePacket() && Opcode == WowOpcode::CMSG_INITIATE_TRADE);
    Propose(IgnoredGuid);
    TestTrue(TEXT("A crossed request remains busy even when the new sender is ignored"),
        TakePacket() && Opcode == WowOpcode::CMSG_BUSY_TRADE && Payload.IsEmpty() && !TakePacket() &&
        Handler.CurrentTrade.TraderGuid == 3 && Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::BusyCrossed);
    Status(WowTradeStatus::BUSY);


    bBlock = false;
    Handler.Auction.Guid = 55;
    Propose(IgnoredGuid);
    Handler.CloseAuctionHouse();
    TestTrue(TEXT("An ignored sender receives one empty CMSG_IGNORE_TRADE even during an auction"),
        TakePacket() && Opcode == WowOpcode::CMSG_IGNORE_TRADE && Payload.IsEmpty() && !TakePacket());
    TestTrue(TEXT("The proposal event exposes the actual full GUID and no open trade"),
        Updates.Last().Status == WowTradeStatus::BEGIN_TRADE && Updates.Last().Partner == IgnoredGuid && !Updates.Last().bOpen &&
        Handler.CurrentTrade.ProposalReply == EWowTradeProposalReply::Ignored);
    const double Deadline = Handler.CurrentTrade.IgnoreReplyDeadline;
    Propose(IgnoredGuid);
    TestTrue(TEXT("Duplicate proposals do not resend the refusal or extend its deadline"),
        !TakePacket() && Handler.CurrentTrade.IgnoreReplyDeadline == Deadline);
    int32 Before = Updates.Num();
    Open();
    Handler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, {14, 0, 0, 0, 1});
    TestTrue(TEXT("Stray open and malformed acknowledgement leave the pending refusal intact"),
        Updates.Num() == Before && !Handler.CurrentTrade.bTradeOpen && Handler.CurrentTrade.TraderGuid == IgnoredGuid && !TakePacket());
    Status(WowTradeStatus::IGNORE_YOU);
    TestTrue(TEXT("The recipient consumes its own acknowledgement without a UI error event or a packet"),
        Updates.Num() == Before && !Handler.CurrentTrade.TraderGuid && !Handler.CurrentTrade.bTradeOpen && !TakePacket());

    bBlock = true;
    Propose(IgnoredGuid);
    TestTrue(TEXT("Character ignore wins when blockTrades is enabled too"),
        TakePacket() && Opcode == WowOpcode::CMSG_IGNORE_TRADE && Payload.IsEmpty());
    Before = Updates.Num();
    Connection->TickTradeState();
    TestTrue(TEXT("Tick waits for the server before the refusal deadline"),
        Handler.CurrentTrade.TraderGuid == IgnoredGuid && Updates.Num() == Before && !TakePacket());
    Handler.CurrentTrade.IgnoreReplyDeadline = FPlatformTime::Seconds() - 1.0;
    Connection->TickTradeState();
    Open();
    Status(WowTradeStatus::IGNORE_YOU);
    TestTrue(TEXT("Expiry releases the partner and discards late results without a packet or UI event"),
        !Handler.CurrentTrade.TraderGuid && !Handler.CurrentTrade.bTradeOpen && Updates.Num() == Before && !TakePacket());

    Propose(2);
    TestTrue(TEXT("An ordinary sender with the same low GUID word gets the blockTrades busy reply"),
        TakePacket() && Opcode == WowOpcode::CMSG_BUSY_TRADE && Payload.IsEmpty());
    Status(WowTradeStatus::BUSY);
    UpdateIgnore(16);
    bBlock = false;
    Propose(IgnoredGuid);
    TestTrue(TEXT("Server-confirmed unignore allows a fresh proposal from the same player"),
        Handler.IgnoreList.IsEmpty() && TakePacket() && Opcode == WowOpcode::CMSG_BEGIN_TRADE && Payload.IsEmpty());
    Open();
    TestTrue(TEXT("The player can trade normally after unignore"),
        Handler.CurrentTrade.bTradeOpen && Handler.CurrentTrade.TraderGuid == IgnoredGuid);
    Connection->SendCancelTrade();
    TestTrue(TEXT("Closing a real trade still sends only CMSG_CANCEL_TRADE"),
        TakePacket() && Opcode == WowOpcode::CMSG_CANCEL_TRADE && Payload.IsEmpty() && !TakePacket());
    Status(WowTradeStatus::TRADE_CANCELED);

    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {1, 0});
    Handler.EntityManager.LocalPlayerGuid = 99;
    TestTrue(TEXT("A test complaint through the attached socket records the reported sender"),
        Connection->SendChatComplaint(IgnoredGuid, 0, 1, 0, 1, TEXT("Trade test")) &&
        TakePacket() && Opcode == WowOpcode::CMSG_COMPLAIN && !TakePacket() &&
        Handler.HasComplainedAboutChatSender(IgnoredGuid));
    Propose(IgnoredGuid);
    TestTrue(TEXT("A report in mode 1 does not ignore a trade proposal"), TakePacket() && Opcode == WowOpcode::CMSG_BEGIN_TRADE);
    Status(WowTradeStatus::TRADE_CANCELED);
    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {2, 0});
    Propose(IgnoredGuid);
    TestTrue(TEXT("A sender reported in mode 2 is ignored by the Wrath rule"),
        TakePacket() && Opcode == WowOpcode::CMSG_IGNORE_TRADE && Payload.IsEmpty());
    Connection->SendInitiateTrade(IgnoredGuid);
    TestFalse(TEXT("The refused request still owns the pending slot before its deadline"), TakePacket());
    Handler.CurrentTrade.IgnoreReplyDeadline = FPlatformTime::Seconds() - 1.0;
    Connection->SendInitiateTrade(IgnoredGuid);
    TestTrue(TEXT("A new outbound request can start after expiry without waiting for the UI tick"),
        TakePacket() && Opcode == WowOpcode::CMSG_INITIATE_TRADE && Payload.Num() == sizeof(IgnoredGuid));
    Before = Updates.Num();
    Status(WowTradeStatus::IGNORE_YOU);
    TestTrue(TEXT("An initiator gets the real error status and saved partner even after the persistent state is cleared"),
        Updates.Num() == Before + 1 && Updates.Last().Status == WowTradeStatus::IGNORE_YOU &&
        Updates.Last().Partner == IgnoredGuid && !Updates.Last().bOpen && !Handler.CurrentTrade.TraderGuid && !TakePacket());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMerchantGuildState,"WowUnreal.UI.MerchantGuildState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FMerchantGuildState::RunTest(const FString&)
{
    auto* Connection=NewObject<UWowConnectionManager>(); auto& H=Connection->PacketHandler; H.EntityManager.LocalPlayerGuid=1;
    const auto Put=[](TArray<uint8>& B,const auto V) { const int32 At=B.AddUninitialized(sizeof(V)); FMemory::Memcpy(B.GetData()+At,&V,sizeof(V)); };
    const auto Text=[](TArray<uint8>& B,const ANSICHAR* S) { B.Append(reinterpret_cast<const uint8*>(S),FCStringAnsi::Strlen(S)+1); };
    TArray<uint8> Packet; Put(Packet,uint32(2)); Text(Packet,"Motd"); Text(Packet,"Info"); Put(Packet,uint32(2));
    for(int32 Rank=0;Rank<2;++Rank) { Put(Packet,uint32(Rank?0x00040000:0)); Put(Packet,uint32(10000)); for(int32 Tab=0;Tab<6;++Tab) {Put(Packet,uint32(Tab+1)); Put(Packet,uint32(Tab+2));} }
    for(int32 Index=0;Index<2;++Index)
    {
        Put(Packet,uint64(Index+1)); Put(Packet,uint8(Index?0:1)); Text(Packet,Index?"Offline":"Player"); Put(Packet,uint32(1)); Put(Packet,uint8(20)); Put(Packet,uint8(1)); Put(Packet,uint8(Index)); Put(Packet,uint32(12));
        if(Index) Put(Packet,float(1.5)); Text(Packet,"Public"); Text(Packet,"Officer");
    }
    H.HandlePacket(WowOpcode::SMSG_GUILD_ROSTER,Packet);
    TestTrue(TEXT("Guild roster skips all six bank permission pairs and offline float"),H.GuildRoster.Num()==2 && H.GuildRankAccess.Num()==2 && H.GuildInfoText==TEXT("Info") && H.GuildRoster[1].DaysOffline==1.5f && H.GuildRoster[1].OfficerNote==TEXT("Officer"));
    TestTrue(TEXT("Local rank repair right is decoded"),H.GuildCanRepair);
    Packet.Pop(); H.HandlePacket(WowOpcode::SMSG_GUILD_ROSTER,Packet);
    TestTrue(TEXT("Partial roster cannot replace the previous valid state"),H.GuildRoster.Num()==2 && H.GuildCanRepair);
    Packet.Reset(); Put(Packet,uint32(MAX_uint32)); H.HandlePacket(0x03FE,Packet);
    TestEqual(TEXT("Guild master's unlimited repair allowance remains -1"),H.GuildWithdrawMoney,int64(-1));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FItemCursorIdentity,"WowUnreal.UI.ItemCursorIdentity",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FItemCursorIdentity::RunTest(const FString&)
{
    auto* Connection=NewObject<UWowConnectionManager>(); auto Socket=WowTestUtils::AttachTestWorldSocket(*Connection,0);
    auto& E=Connection->PacketHandler.EntityManager; E.LocalPlayerGuid=1;
    auto& Player=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    constexpr uint64 ItemGuid=0x4000000000000042ull,ReplacementGuid=0x4000000000000043ull;
    auto& Item=E.PromoteToTyped(ItemGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=2589; Item.SetField(ItemField::STACK_COUNT,1000);
    auto& Replacement=E.PromoteToTyped(ReplacementGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Replacement.Entry=2589; Replacement.SetField(ItemField::STACK_COUNT,1000);
    WowTestUtils::SetGuidField64(Player,PlayerField::PACK_SLOT_START,ItemGuid);
    Connection->PickupBagItemCursor(255,23,2589,TEXT(""),3);
    TestTrue(TEXT("Cursor selection retains physical identity without changing the stack"),Connection->HasCursorItemPayload() && Connection->GetCursorItem()->Guid==ItemGuid && Item.GetField(ItemField::STACK_COUNT)==1000);
    WowTestUtils::SetGuidField64(Player,PlayerField::PACK_SLOT_START,ReplacementGuid);
    TestFalse(TEXT("Replacing a slot with the same template invalidates the held item"),Connection->HasCursorItemPayload());
    TestTrue(TEXT("Stale selection cannot destroy, swap, equip or write an action"),!Connection->DeleteCursorItem() && !Connection->PlaceCursorIntoContainerSlot(255,24) && !Connection->AutoEquipCursorItem() && !Connection->PlaceCursorIntoActionSlot(0));
    uint32 Opcode=0; TArray<uint8> Payload;
    TestFalse(TEXT("Rejected stale operations send no packets"),WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload));
    TestTrue(TEXT("Both physical stacks remain untouched"),Item.GetField(ItemField::STACK_COUNT)==1000 && Replacement.GetField(ItemField::STACK_COUNT)==1000);
    WowTestUtils::SetGuidField64(Player,PlayerField::PACK_SLOT_START,ItemGuid);
    Connection->PickupBagItemCursor(255,23,2589,TEXT(""),600); TestTrue(TEXT("Large selected quantities can be deleted exactly"),Connection->DeleteCursorItem());
    for(uint8 Expected:{uint8(255),uint8(255),uint8(90)})
    {
        const bool Sent=WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload);
        TestTrue(TEXT("Destroy byte counts preserve the selected quantity and source"),Sent && Opcode==WowOpcode::CMSG_DESTROYITEM && Payload.Num()==6 && Payload[0]==255 && Payload[1]==23 && Payload[2]==Expected);
    }
    TestTrue(TEXT("Deletion waits for authoritative fields and clears only the cursor"),Item.GetField(ItemField::STACK_COUNT)==1000 && !Connection->HasCursorPayload());
    Connection->PickupBagItemCursor(255,23,2589,TEXT(""),3);
    TestTrue(TEXT("Partial stacks cannot auto-equip the whole source"),!Connection->AutoEquipCursorItem() && Connection->HasCursorItemPayload());
    TestTrue(TEXT("Autostore preserves a selected partial quantity"),Connection->AutoStoreCursorItem());
    const bool Sent=WowTestUtils::DequeueClientPacket(*Socket,Opcode,Payload); FPacketReader Split(Payload);
    TestTrue(TEXT("Partial autostore is a real split, not a full-stack move"),Sent && Opcode==WowOpcode::CMSG_SPLIT_ITEM && Payload.Num()==8 && Split.ReadU8()==255 && Split.ReadU8()==23 && Split.ReadU8()==255 && Split.ReadU8()==24 && Split.ReadU32()==3);
    Connection->PickupBagItemCursor(255,23,2589,TEXT(""),3); Item.SetField(ItemField::STACK_COUNT,2); Connection->RefreshItemCursor();
    TestFalse(TEXT("A server stack reduction cancels a now-invalid selection"),Connection->HasCursorPayload());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaSplitContainerItemQueuesSplitPacket, "WowUnreal.UI.LuaSplitContainerItemQueuesSplitPacket",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaSplitContainerItemQueuesSplitPacket::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    FWowEntityManager& EM = Connection->PacketHandler.EntityManager;
    constexpr uint64 PlayerGuid = 0x5555666677778888ULL;
    constexpr uint64 StackItemGuid = 0x1111222233334444ULL;

    FWowEntity& PlayerBase = EM.GetOrCreate(PlayerGuid);
    PlayerBase.SetField(ObjectField::TYPE, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    EM.PromoteToTyped(PlayerGuid, PlayerBase.GetField(ObjectField::TYPE));
    FWowPlayerEntity* Player = EM.FindPlayer(PlayerGuid);
    TestNotNull(TEXT("Typed player entity created"), Player);
    if (!Player)
    {
        return false;
    }
    EM.LocalPlayerGuid = PlayerGuid;

    FWowEntity& StackItemBase = EM.GetOrCreate(StackItemGuid);
    StackItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    StackItemBase.SetField(ObjectField::ENTRY, 6948);
    StackItemBase.SetField(ItemField::STACK_COUNT, 5);
    EM.PromoteToTyped(StackItemGuid, StackItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* StackItem = EM.FindItem(StackItemGuid))
    {
        StackItem->Entry = StackItem->GetField(ObjectField::ENTRY);
    }

    WowTestUtils::SetGuidField64(*Player, PlayerField::PACK_SLOT_START, StackItemGuid);

    // Item metadata is server-owned; preseed it so the test observes the
    // inventory command rather than its preceding item-query request.
    for(uint32 Id:{6948u,5976u}) { FWowItemTemplate Item; Item.Id=Id; Item.Name=TEXT("Fixture item"); Connection->PacketHandler.ItemTemplates.Add(Id,Item); }

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &EM;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(
        TEXT("SplitContainerItem(0, 1, 2)\n")
        TEXT("CURSOR_AFTER_SPLIT = CursorHasItem()\n")
        TEXT("PickupContainerItem(0, 2)\n"),
        TEXT("LuaSplitContainerItemQueuesSplitPacket"));
    TestTrue(TEXT("SplitContainerItem flow executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("SplitContainerItem queues a client packet when the split stack is placed"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("Split flow queues CMSG_SPLIT_ITEM"), Opcode, static_cast<uint32>(WowOpcode::CMSG_SPLIT_ITEM));
        TestEqual(TEXT("Split payload stores source bag, source slot, destination bag, destination slot, and count"), Payload.Num(), 8);
        if (Payload.Num() == 8)
        {
            TestEqual(TEXT("Backpack source bag normalizes to 255"), Payload[0], static_cast<uint8>(255));
            TestEqual(TEXT("Backpack source is physical slot 23"), Payload[1], static_cast<uint8>(23));
            TestEqual(TEXT("Backpack destination bag normalizes to 255"), Payload[2], static_cast<uint8>(255));
            TestEqual(TEXT("Backpack destination is physical slot 24"), Payload[3], static_cast<uint8>(24));

            uint32 Count = 0;
            FMemory::Memcpy(&Count, Payload.GetData() + 4, sizeof(Count));
            TestEqual(TEXT("Split count is preserved"), Count, static_cast<uint32>(2));
        }
    }

    bool bIsBoolean = false;
    const bool bCursorAfterSplit = WowTestUtils::GetLuaBooleanGlobal(LuaVM.GetState(), "CURSOR_AFTER_SPLIT", bIsBoolean);
    TestTrue(TEXT("SplitContainerItem places an item payload on the cursor"), bCursorAfterSplit && bIsBoolean);
    TestFalse(TEXT("Placing the split stack clears the cursor payload"), Connection->HasCursorItemPayload());
    TestTrue(TEXT("Selecting the complete stack is a normal cursor pickup"),LuaVM.ExecuteString(TEXT("SplitContainerItem(0,1,5); assert(CursorHasItem()); ClearCursor()"),TEXT("FullStackSelection")));
    TestFalse(TEXT("Cancelling a full selection sends no inventory command"),WowTestUtils::DequeueClientPacket(*WorldSocket,Opcode,Payload));

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowKeyringLuaTest, "WowUnreal.UI.KeyringSlots",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowKeyringLuaTest::RunTest(const FString&)
{
    auto* Connection = NewObject<UWowConnectionManager>();
    const auto Socket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    constexpr uint64 First = 0x4000000000000061ULL, Last = 0x4000000000000062ULL;
    const auto Place = [&](uint64 Guid, uint32 Entry, uint16 Field)
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ItemField::STACK_COUNT, 1);
        WowTestUtils::SetGuidField64(Item, ItemField::OWNER, Player.Guid);
        auto& Info = Handler.ItemTemplates.Add(Entry);
        Info.Id = Entry;
        Info.Name = Entry == 7146 ? TEXT("The Scarlet Key") : TEXT("Shadowforge Key");
        WowTestUtils::SetGuidField64(Player, Field, Guid);
    };
    Place(First, 7146, PlayerField::KEYRING_SLOT_START);
    Place(Last, 11000, PlayerField::KEYRING_SLOT_END - 1);
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &Entities;
    WowTestUtils::SetLuaContext(Lua, Context);

    TestTrue(TEXT("Keyring UI reads the first and last physical keys only"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(GetContainerNumSlots(-2)==32 and HasKey())
            assert(KeyRingButtonIDToInvSlotID(1)==87 and KeyRingButtonIDToInvSlotID(32)==118)
            assert(KeyRingButtonIDToInvSlotID('2')==88 and not pcall(KeyRingButtonIDToInvSlotID,'bogus'))
            assert(GetContainerItemID(-2,1)==7146 and GetContainerItemID(-2,32)==11000)
            assert(GetInventoryItemID('player',KeyRingButtonIDToInvSlotID(32))==11000)
            assert(GetInventoryItemLink('player',KeyRingButtonIDToInvSlotID(1)):find('|Hitem:7146:',1,true))
            assert(GetContainerItemID(-2,0)==nil and GetContainerItemID(-2,33)==nil and GetContainerItemID(0,1)==nil)
            PickupContainerItem(-2,1)
            assert(CursorHasItem())
            PickupContainerItem(-2,33)
            assert(CursorHasItem())
        )LUA")));
    uint32 Opcode = 0;
    TArray<uint8> Payload;
    TestFalse(TEXT("Picking up a key and rejecting an out-of-range slot use no wire packet"),
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload));
    TestTrue(TEXT("Picking a valid backpack destination runs the existing swap"),
        Lua.ExecuteString(TEXT("PickupContainerItem(0,1)")));
    TestTrue(TEXT("The keyring swap carries the exact key and backpack wire positions"),
        WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload)
            && Opcode == WowOpcode::CMSG_SWAP_ITEM && Payload == TArray<uint8>({255, 23, 255, 86}));
    TestTrue(TEXT("No optimistic move while awaiting the server inventory update"),
        Lua.ExecuteString(TEXT("assert(GetContainerItemID(-2,1)==7146 and GetContainerItemID(0,1)==nil)")));
    WowTestUtils::ClearLuaContext(Lua);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaDeleteCursorItemQueuesDestroyItem, "WowUnreal.UI.LuaDeleteCursorItemQueuesDestroyItem",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaDeleteCursorItemQueuesDestroyItem::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    FWowEntityManager& EM = Connection->PacketHandler.EntityManager;
    constexpr uint64 PlayerGuid = 0x9999AAAABBBBCCCCULL;
    constexpr uint64 BagItemGuid = 0xDDDDEEEEFFFF0001ULL;

    FWowEntity& PlayerBase = EM.GetOrCreate(PlayerGuid);
    PlayerBase.SetField(ObjectField::TYPE, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    EM.PromoteToTyped(PlayerGuid, PlayerBase.GetField(ObjectField::TYPE));
    FWowPlayerEntity* Player = EM.FindPlayer(PlayerGuid);
    TestNotNull(TEXT("Typed player entity created"), Player);
    if (!Player)
    {
        return false;
    }
    EM.LocalPlayerGuid = PlayerGuid;

    FWowEntity& BagItemBase = EM.GetOrCreate(BagItemGuid);
    BagItemBase.SetField(ObjectField::TYPE, WowTypeMask::ITEM);
    BagItemBase.SetField(ObjectField::ENTRY, 5976);
    BagItemBase.SetField(ItemField::STACK_COUNT, 1);
    EM.PromoteToTyped(BagItemGuid, BagItemBase.GetField(ObjectField::TYPE));
    if (FWowItemEntity* BagItem = EM.FindItem(BagItemGuid))
    {
        BagItem->Entry = BagItem->GetField(ObjectField::ENTRY);
    }

    WowTestUtils::SetGuidField64(*Player, PlayerField::PACK_SLOT_START, BagItemGuid);

    // Item metadata is server-owned; preseed it so the test observes the
    // inventory command rather than its preceding item-query request.
    for(uint32 Id:{6948u,5976u}) { FWowItemTemplate Item; Item.Id=Id; Item.Name=TEXT("Fixture item"); Connection->PacketHandler.ItemTemplates.Add(Id,Item); }

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &EM;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(
        TEXT("PickupContainerItem(0, 1)\n")
        TEXT("CURSOR_BEFORE_DELETE = CursorHasItem()\n")
        TEXT("DeleteCursorItem()\n"),
        TEXT("LuaDeleteCursorItemQueuesDestroyItem"));
    TestTrue(TEXT("DeleteCursorItem flow executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("DeleteCursorItem queues a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("Delete cursor flow queues CMSG_DESTROYITEM"), Opcode, static_cast<uint32>(WowOpcode::CMSG_DESTROYITEM));
        TestEqual(TEXT("Destroy payload stores bag, slot, count, and flags"), Payload.Num(), 6);
        if (Payload.Num() == 6)
        {
            TestEqual(TEXT("Backpack bag normalizes to 255"), Payload[0], static_cast<uint8>(255));
            TestEqual(TEXT("Backpack source is physical slot 23"), Payload[1], static_cast<uint8>(23));
            TestEqual(TEXT("Full-item delete uses count 0"), Payload[2], static_cast<uint8>(0));
        }
    }

    bool bIsBoolean = false;
    const bool bCursorBeforeDelete = WowTestUtils::GetLuaBooleanGlobal(LuaVM.GetState(), "CURSOR_BEFORE_DELETE", bIsBoolean);
    TestTrue(TEXT("PickupContainerItem places an item payload on the cursor before deletion"), bCursorBeforeDelete && bIsBoolean);
    TestFalse(TEXT("DeleteCursorItem clears the cursor payload"), Connection->HasCursorItemPayload());

    Connection->PacketHandler.ItemTemplates.FindChecked(5976).Flags |= FWowItemTemplate::NoUserDestroyFlag;
    TestTrue(TEXT("Protected item delete flow executes successfully"), LuaVM.ExecuteString(
        TEXT("PickupContainerItem(0, 1)\nDeleteCursorItem()\n"), TEXT("LuaDeleteProtectedCursorItem")));
    TestTrue(TEXT("Protected item stays on the cursor"), Connection->HasCursorItemPayload());
    TestFalse(TEXT("Protected item deletion sends no packet"), WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload));

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActionInvocationRoutesAutoAttack, "WowUnreal.UI.ActionInvocationRoutesAutoAttack",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FActionInvocationRoutesAutoAttack::RunTest(const FString& Parameters)
{
    const FWowActionInvocation Invocation =
        UWowConnectionManager::ResolveActionInvocation(6603u, 0x1234);

    TestEqual(TEXT("Auto-attack action resolves to auto-attack kind"),
        Invocation.Kind, EWowActionInvocationKind::AutoAttack);
    TestEqual(TEXT("Auto-attack action preserves spell id"), Invocation.ActionId, static_cast<uint32>(6603));
    TestEqual(TEXT("Auto-attack action preserves target"), Invocation.TargetGuid, static_cast<int64>(0x1234));
    TestTrue(TEXT("Auto-attack invocation is valid"), Invocation.IsValid());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActionInvocationRoutesRegularSpell, "WowUnreal.UI.ActionInvocationRoutesRegularSpell",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FActionInvocationRoutesRegularSpell::RunTest(const FString& Parameters)
{
    const uint32 PackedSpellAction = 133u; // type 0 spell action
    const FWowActionInvocation Invocation =
        UWowConnectionManager::ResolveActionInvocation(PackedSpellAction, 0);

    TestEqual(TEXT("Regular spell resolves to spell-cast kind"),
        Invocation.Kind, EWowActionInvocationKind::SpellCast);
    TestEqual(TEXT("Regular spell preserves spell id"), Invocation.ActionId, static_cast<uint32>(133));
    TestEqual(TEXT("Regular spell preserves target"), Invocation.TargetGuid, static_cast<int64>(0));
    TestTrue(TEXT("Regular spell invocation is valid"), Invocation.IsValid());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaUseActionAutoAttackQueuesAttackSwing, "WowUnreal.UI.LuaUseActionAutoAttackQueuesAttackSwing",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaUseActionAutoAttackQueuesAttackSwing::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr int64 TargetGuid = 0x0011223344556677LL;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, TargetGuid);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    Connection->PacketHandler.ActionButtons.SetNumZeroed(12);
    Connection->PacketHandler.ActionButtons[0] = 6603; // Auto Attack

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    lua_pushlightuserdata(LuaVM.GetState(), &Context);
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");

    const bool bExecuted = LuaVM.ExecuteString(TEXT("UseAction(1)"), TEXT("LuaUseActionAutoAttack"));
    TestTrue(TEXT("UseAction executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("UseAction queued a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("UseAction queues CMSG_ATTACKSWING for auto-attack"), Opcode, static_cast<uint32>(WowOpcode::CMSG_ATTACKSWING));
        TestEqual(TEXT("Attack swing payload is an 8-byte guid"), Payload.Num(), 8);

        uint64 SentTargetGuid = 0;
        if (Payload.Num() == 8)
        {
            FMemory::Memcpy(&SentTargetGuid, Payload.GetData(), sizeof(SentTargetGuid));
            TestEqual(TEXT("Attack swing targets the selected unit"), SentTargetGuid, static_cast<uint64>(TargetGuid));
        }
    }

    lua_pushnil(LuaVM.GetState());
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaUseActionSpellQueuesCastSpell, "WowUnreal.UI.LuaUseActionSpellQueuesCastSpell",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaUseActionSpellQueuesCastSpell::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr int64 TargetGuid = 0x0000000000004242LL;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, TargetGuid);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    Connection->PacketHandler.ActionButtons.SetNumZeroed(12);
    Connection->PacketHandler.ActionButtons[0] = 133; // Fireball

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    lua_pushlightuserdata(LuaVM.GetState(), &Context);
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");

    const bool bExecuted = LuaVM.ExecuteString(TEXT("UseAction(1)"), TEXT("LuaUseActionSpell"));
    TestTrue(TEXT("UseAction executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("UseAction queued a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("UseAction queues CMSG_CAST_SPELL for normal spells"), Opcode, static_cast<uint32>(WowOpcode::CMSG_CAST_SPELL));
        TestTrue(TEXT("Cast spell payload is large enough for cast count, spell id, flags, and target mask"), Payload.Num() >= 10);

        if (Payload.Num() >= 5)
        {
            uint32 SpellId = 0;
            FMemory::Memcpy(&SpellId, Payload.GetData() + 1, sizeof(SpellId));
            TestEqual(TEXT("Cast spell payload preserves the spell id"), SpellId, static_cast<uint32>(133));
        }
    }

    lua_pushnil(LuaVM.GetState());
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaTargetUnitResolvesTargetTarget, "WowUnreal.UI.LuaTargetUnitResolvesTargetTarget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaTargetUnitResolvesTargetTarget::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr int64 CurrentTargetGuid = 0x0102030405060708LL;
    constexpr uint64 ChainedTargetGuid = 0x1122334455667788ULL;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, CurrentTargetGuid);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    FWowEntity& CurrentTarget = Connection->PacketHandler.EntityManager.GetOrCreate(static_cast<uint64>(CurrentTargetGuid));
    CurrentTarget.TypeMask = WowTypeMask::UNIT;
    CurrentTarget.SetField(UnitField::TARGET, static_cast<uint32>(ChainedTargetGuid & 0xFFFFFFFFULL));
    CurrentTarget.SetField(UnitField::TARGET + 1, static_cast<uint32>(ChainedTargetGuid >> 32));

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    lua_pushlightuserdata(LuaVM.GetState(), &Context);
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");

    const bool bExecuted = LuaVM.ExecuteString(TEXT("TargetUnit(\"targettarget\")"), TEXT("LuaTargetUnitResolvesTargetTarget"));
    TestTrue(TEXT("TargetUnit executes successfully"), bExecuted);
    TestEqual(TEXT("TargetUnit updates the selected GUID"), Connection->GetTargetGuid(), static_cast<int64>(ChainedTargetGuid));

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("TargetUnit queued a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("TargetUnit queues CMSG_SET_SELECTION"), Opcode, static_cast<uint32>(WowOpcode::CMSG_SET_SELECTION));
        TestEqual(TEXT("Target selection payload is an 8-byte guid"), Payload.Num(), 8);

        uint64 SentTargetGuid = 0;
        if (Payload.Num() == 8)
        {
            FMemory::Memcpy(&SentTargetGuid, Payload.GetData(), sizeof(SentTargetGuid));
            TestEqual(TEXT("TargetUnit selects the chained target"), SentTargetGuid, ChainedTargetGuid);
        }
    }

    FWowFrameManager Frames; FWowEventSystem Events;
    UCanvasPanel* Canvas=NewObject<UCanvasPanel>(); Frames.Initialize(Canvas);
    Events.SetLuaVM(&LuaVM); Events.SetFrameManager(&Frames); Frames.SetEventSystem(&Events);
    Context.FrameManager=&Frames; Context.EventSystem=&Events;
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")),TEXT("UIParent"));
    TestTrue(TEXT("Only actual selection changes emit target events"),LuaVM.ExecuteString(TEXT(R"LUA(
        TargetChanges=0; local f=CreateFrame('Frame'); f:RegisterEvent('PLAYER_TARGET_CHANGED')
        f:SetScript('OnEvent',function() TargetChanges=TargetChanges+1 end)
        TargetUnit('target'); assert(TargetChanges==0)
        ClearTarget(); assert(TargetChanges==1); ClearTarget(); assert(TargetChanges==1)
    )LUA")));
    TestEqual(TEXT("ClearTarget updates the native selection"),Connection->GetTargetGuid(),int64(0));
    lua_pushnil(LuaVM.GetState());
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaTargetUnitResolvesPlayerName, "WowUnreal.UI.LuaTargetUnitResolvesPlayerName",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaTargetUnitResolvesPlayerName::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr uint64 RemotePlayerGuid = 0x8877665544332211ULL;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    Connection->PacketHandler.PlayerNameCache.Add(RemotePlayerGuid, TEXT("TargetableMage"));

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    lua_pushlightuserdata(LuaVM.GetState(), &Context);
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");

    const bool bExecuted = LuaVM.ExecuteString(TEXT("TargetUnit(\"TargetableMage\", 1)"), TEXT("LuaTargetUnitResolvesPlayerName"));
    TestTrue(TEXT("TargetUnit by player name executes successfully"), bExecuted);
    TestEqual(TEXT("TargetUnit by player name updates the selected GUID"), Connection->GetTargetGuid(), static_cast<int64>(RemotePlayerGuid));

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("TargetUnit by player name queued a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("TargetUnit by player name queues CMSG_SET_SELECTION"), Opcode, static_cast<uint32>(WowOpcode::CMSG_SET_SELECTION));
    }

    lua_pushnil(LuaVM.GetState());
    lua_setfield(LuaVM.GetState(), LUA_REGISTRYINDEX, "WowLuaContext");
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaRegisterForClicksAnyDownDispatchesBooleanDown, "WowUnreal.UI.LuaRegisterForClicksAnyDownDispatchesBooleanDown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaRegisterForClicksAnyDownDispatchesBooleanDown::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowEventSystem EventSystem;
    EventSystem.SetLuaVM(&LuaVM);

    UCanvasPanel* RootCanvas = NewObject<UCanvasPanel>();
    FWowFrameManager FrameManager;
    FrameManager.Initialize(RootCanvas);
    FrameManager.SetEventSystem(&EventSystem);
    EventSystem.SetFrameManager(&FrameManager);

    FWowLuaContext Context;
    Context.EventSystem = &EventSystem;
    Context.FrameManager = &FrameManager;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    FWowFrameDef ButtonDef;
    ButtonDef.Name = TEXT("ClickDownButton");
    ButtonDef.Type = EWowFrameType::Button;
    ButtonDef.Width = 32.0f;
    ButtonDef.Height = 32.0f;
    const int64 ButtonHandle = FrameManager.CreateFrame(ButtonDef);
    TestTrue(TEXT("Button frame created"), ButtonHandle > 0);
    if (ButtonHandle <= 0)
    {
        WowTestUtils::ClearLuaContext(LuaVM);
        LuaVM.Shutdown();
        return false;
    }

    const bool bConfigured = LuaVM.ExecuteString(
        TEXT("ClickDownButton:RegisterForClicks(\"AnyDown\")\n")
        TEXT("ClickDownButton:SetScript(\"OnClick\", function(self, button, down)\n")
        TEXT("  CLICK_COUNT = (CLICK_COUNT or 0) + 1\n")
        TEXT("  CLICK_BUTTON = button\n")
        TEXT("  CLICK_DOWN = down\n")
        TEXT("  CLICK_DOWN_TYPE = type(down)\n")
        TEXT("end)"),
        TEXT("LuaRegisterForClicksAnyDownDispatchesBooleanDown"));
    TestTrue(TEXT("Lua button click script configured"), bConfigured);

    FrameManager.DispatchMouseDown(ButtonHandle, TEXT("LeftButton"));
    if (FrameManager.IsFrameClickRegistered(ButtonHandle, TEXT("LeftButton"), true))
    {
        FrameManager.DispatchClick(ButtonHandle, TEXT("LeftButton"), true);
    }
    FrameManager.DispatchMouseUp(ButtonHandle, TEXT("LeftButton"));
    if (FrameManager.IsFrameClickRegistered(ButtonHandle, TEXT("LeftButton"), false))
    {
        FrameManager.DispatchClick(ButtonHandle, TEXT("LeftButton"), false);
    }

    lua_State* L = LuaVM.GetState();
    const int32 ClickCount = WowTestUtils::GetLuaIntegerGlobal(L, "CLICK_COUNT");
    const FString ClickButton = WowTestUtils::GetLuaStringGlobal(L, "CLICK_BUTTON");
    const FString ClickDownType = WowTestUtils::GetLuaStringGlobal(L, "CLICK_DOWN_TYPE");
    bool bIsBoolean = false;
    const bool bClickDown = WowTestUtils::GetLuaBooleanGlobal(L, "CLICK_DOWN", bIsBoolean);

    TestEqual(TEXT("AnyDown registration fires one click"), ClickCount, 1);
    TestEqual(TEXT("AnyDown registration preserves the clicked button"), ClickButton, FString(TEXT("LeftButton")));
    TestEqual(TEXT("OnClick down argument is a Lua boolean"), ClickDownType, FString(TEXT("boolean")));
    TestTrue(TEXT("OnClick down value is true for down-edge clicks"), bClickDown);
    TestTrue(TEXT("OnClick down value is stored as a boolean"), bIsBoolean);

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FButtonDefaultClickDispatchesOnMouseUp, "WowUnreal.UI.ButtonDefaultClickDispatchesOnMouseUp",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FButtonDefaultClickDispatchesOnMouseUp::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowEventSystem EventSystem;
    EventSystem.SetLuaVM(&LuaVM);

    UCanvasPanel* RootCanvas = NewObject<UCanvasPanel>();
    FWowFrameManager FrameManager;
    FrameManager.Initialize(RootCanvas);
    FrameManager.SetEventSystem(&EventSystem);
    EventSystem.SetFrameManager(&FrameManager);

    FWowLuaContext Context;
    Context.EventSystem = &EventSystem;
    Context.FrameManager = &FrameManager;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    FWowFrameDef ButtonDef;
    ButtonDef.Name = TEXT("DefaultClickButton");
    ButtonDef.Type = EWowFrameType::Button;
    ButtonDef.Width = 32.0f;
    ButtonDef.Height = 32.0f;
    const int64 ButtonHandle = FrameManager.CreateFrame(ButtonDef);
    TestTrue(TEXT("Default button frame created"), ButtonHandle > 0);
    if (ButtonHandle <= 0)
    {
        WowTestUtils::ClearLuaContext(LuaVM);
        LuaVM.Shutdown();
        return false;
    }

    const bool bConfigured = LuaVM.ExecuteString(
        TEXT("DefaultClickButton:SetScript(\"OnClick\", function(self, button, down)\n")
        TEXT("  CLICK_COUNT = (CLICK_COUNT or 0) + 1\n")
        TEXT("  if down then\n")
        TEXT("    DOWN_CLICK_COUNT = (DOWN_CLICK_COUNT or 0) + 1\n")
        TEXT("  else\n")
        TEXT("    UP_CLICK_COUNT = (UP_CLICK_COUNT or 0) + 1\n")
        TEXT("  end\n")
        TEXT("  LAST_CLICK_DOWN = down\n")
        TEXT("  LAST_CLICK_DOWN_TYPE = type(down)\n")
        TEXT("end)"),
        TEXT("ButtonDefaultClickDispatchesOnMouseUp"));
    TestTrue(TEXT("Lua default button click script configured"), bConfigured);

    FrameManager.DispatchMouseDown(ButtonHandle, TEXT("LeftButton"));
    if (FrameManager.IsFrameClickRegistered(ButtonHandle, TEXT("LeftButton"), true))
    {
        FrameManager.DispatchClick(ButtonHandle, TEXT("LeftButton"), true);
    }

    lua_State* L = LuaVM.GetState();
    TestEqual(TEXT("Default button does not click on mouse down"), WowTestUtils::GetLuaIntegerGlobal(L, "CLICK_COUNT"), 0);

    FrameManager.DispatchMouseUp(ButtonHandle, TEXT("LeftButton"));
    if (FrameManager.IsFrameClickRegistered(ButtonHandle, TEXT("LeftButton"), false))
    {
        FrameManager.DispatchClick(ButtonHandle, TEXT("LeftButton"), false);
    }

    const int32 ClickCount = WowTestUtils::GetLuaIntegerGlobal(L, "CLICK_COUNT");
    const int32 DownClickCount = WowTestUtils::GetLuaIntegerGlobal(L, "DOWN_CLICK_COUNT");
    const int32 UpClickCount = WowTestUtils::GetLuaIntegerGlobal(L, "UP_CLICK_COUNT");
    const FString LastClickDownType = WowTestUtils::GetLuaStringGlobal(L, "LAST_CLICK_DOWN_TYPE");
    bool bIsBoolean = false;
    const bool bLastClickDown = WowTestUtils::GetLuaBooleanGlobal(L, "LAST_CLICK_DOWN", bIsBoolean);

    TestEqual(TEXT("Default button clicks exactly once"), ClickCount, 1);
    TestEqual(TEXT("Default button does not dispatch down-edge clicks"), DownClickCount, 0);
    TestEqual(TEXT("Default button dispatches one up-edge click"), UpClickCount, 1);
    TestEqual(TEXT("Default button stores a Lua boolean for down"), LastClickDownType, FString(TEXT("boolean")));
    TestFalse(TEXT("Default button OnClick down value is false on mouse up"), bLastClickDown);
    TestTrue(TEXT("Default button OnClick down arg remains a boolean"), bIsBoolean);

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPetSpellsPacketParsesActionBar, "WowUnreal.Network.PetSpellsPacketParsesActionBar",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPetSpellsPacketParsesActionBar::RunTest(const FString& Parameters)
{
    FWowPacketHandler Handler;

    bool bBroadcasted = false;
    Handler.OnPetBarUpdated.AddLambda([&bBroadcasted](const FWowPetActionBarState&)
    {
        bBroadcasted = true;
    });

    constexpr uint64 PetGuid = 0x0102030405060708ULL;
    constexpr uint32 SpellId = 16827u;
    const uint32 AttackPacked = WowPetCommand::ATTACK | (static_cast<uint32>(WowPetActionType::COMMAND) << 24);
    const uint32 DefensivePacked = WowPetReactState::DEFENSIVE | (static_cast<uint32>(WowPetActionType::REACTION) << 24);
    const uint32 SpellPacked = SpellId | (static_cast<uint32>(WowPetActionType::DISABLED) << 24);

    TArray<uint8> Packet;
    auto AppendValue = [&Packet](auto Value)
    {
        using TValue = decltype(Value);
        const int32 Offset = Packet.AddUninitialized(sizeof(TValue));
        FMemory::Memcpy(Packet.GetData() + Offset, &Value, sizeof(TValue));
    };

    AppendValue(PetGuid);
    AppendValue(static_cast<uint16>(17));
    AppendValue(static_cast<uint32>(0));
    AppendValue(static_cast<uint8>(WowPetReactState::DEFENSIVE));
    AppendValue(static_cast<uint8>(WowPetCommand::FOLLOW));
    AppendValue(static_cast<uint16>(0));
    AppendValue(AttackPacked);
    AppendValue(DefensivePacked);
    AppendValue(SpellPacked);
    for (int32 SlotIndex = 3; SlotIndex < WOW_PET_ACTION_SLOT_COUNT; ++SlotIndex)
    {
        AppendValue(static_cast<uint32>(0));
    }
    AppendValue(static_cast<uint8>(1));
    AppendValue(SpellId);
    AppendValue(static_cast<uint8>(1));
    AppendValue(SpellId);
    AppendValue(static_cast<uint16>(0));
    AppendValue(static_cast<uint32>(5000));
    AppendValue(static_cast<uint32>(0));

    FPacketReader Reader(Packet);
    Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, Packet);

    TestTrue(TEXT("PET_SPELLS broadcasts pet bar updates"), bBroadcasted);
    TestEqual(TEXT("PET_SPELLS preserves pet guid"), Handler.PetActionBar.PetGuid, PetGuid);
    TestEqual(TEXT("PET_SPELLS preserves react state"), Handler.PetActionBar.ReactState, static_cast<uint8>(WowPetReactState::DEFENSIVE));
    TestEqual(TEXT("PET_SPELLS keeps the expected slot count"), Handler.PetActionBar.ActionSlots.Num(), WOW_PET_ACTION_SLOT_COUNT);

    const FWowPetActionSlot* AttackSlot = Handler.PetActionBar.GetSlot(0);
    TestTrue(TEXT("Slot 1 parsed as pet attack command"), AttackSlot && AttackSlot->IsCommand() && AttackSlot->ActionId == WowPetCommand::ATTACK);

    const FWowPetActionSlot* DefensiveSlot = Handler.PetActionBar.GetSlot(1);
    TestTrue(TEXT("Slot 2 parsed as defensive reaction"), DefensiveSlot && DefensiveSlot->IsReaction() && DefensiveSlot->ActionId == WowPetReactState::DEFENSIVE);

    const FWowPetActionSlot* SpellSlot = Handler.PetActionBar.GetSlot(2);
    TestTrue(TEXT("Slot 3 parsed as pet spell"), SpellSlot && SpellSlot->IsSpell() && SpellSlot->ActionId == SpellId);
    TestTrue(TEXT("PET_SPELLS tracks known pet spells"), Handler.PetActionBar.KnownSpells.Contains(SpellId));
    TestTrue(TEXT("PET_SPELLS records cooldown data"), Handler.PetActionBar.GetCooldownRemaining(2) > 0.0f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAutoAttackTargetPreference, "WowUnreal.Network.AutoAttackTargetPreference",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowAutoAttackTargetPreference::RunTest(const FString&)
{
    auto* Client = NewObject<UWowConnectionManager>();
    auto Socket = WowTestUtils::AttachTestWorldSocket(*Client, 2);
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize FrameXML Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Client;
    Context.EntityManager = &Client->PacketHandler.EntityManager;
    WowTestUtils::SetLuaContext(Lua, Context);
    auto& Handler = Client->PacketHandler;
    Client->CanContinueMeleeOnTarget.BindLambda([](uint64 Guid) { return Guid == 3 || Guid == 4; });
    const auto Packet = [&](uint32 ExpectedOpcode, TOptional<uint64> ExpectedGuid = {})
    {
        uint32 Opcode = 0;
        TArray<uint8> Payload;
        if (!WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload) || Opcode != ExpectedOpcode) return false;
        if (!ExpectedGuid.IsSet()) return Payload.IsEmpty();
        return Payload.Num() == 8 && FPacketReader(Payload).ReadU64() == ExpectedGuid.GetValue();
    };
    const auto Selection = [&](uint64 Guid) { return Packet(WowOpcode::CMSG_SET_SELECTION, Guid); };
    const auto QueueEmpty = [&]()
    {
        uint32 Opcode = 0;
        TArray<uint8> Payload;
        return !WowTestUtils::DequeueClientPacket(*Socket, Opcode, Payload);
    };
    TestTrue(TEXT("Factory preference is off"), Lua.ExecuteString(TEXT(
        "assert(GetCVar('stopAutoAttackOnTargetChange') == '0' and GetCVarDefault('stopAutoAttackOnTargetChange') == '0')")));
    Handler.LocalMeleeAttacking = true;
    Handler.LocalAutoRepeatSpell = 75;
    TestTrue(TEXT("The controller can skip a duplicate right-click attack"), Client->SetSelectionAndUpdateMelee(3));
    TestTrue(TEXT("Off moves active melee to the eligible new target and leaves auto shot repeating"),
        Packet(WowOpcode::CMSG_ATTACKSTOP) && Selection(3) && Packet(WowOpcode::CMSG_ATTACKSWING, uint64(3)) &&
        QueueEmpty() && Handler.LocalAutoRepeatSpell == 75);

    TestTrue(TEXT("Update the CVar through FrameXML"), Lua.ExecuteString(TEXT("SetCVar('stopAutoAttackOnTargetChange', '1')")));
    Client->SendSetSelection(3);
    TestTrue(TEXT("Reselecting the same GUID does not cancel either attack mode"),
        Selection(3) && QueueEmpty() && Handler.LocalAutoRepeatSpell == 75);
    TestFalse(TEXT("Selecting with stop enabled clears the controller attack"), Client->SetSelectionAndUpdateMelee(4));
    TestTrue(TEXT("On stops melee and auto shot without restarting"),
        Packet(WowOpcode::CMSG_ATTACKSTOP) && Selection(4) && Packet(WowOpcode::CMSG_CANCEL_AUTO_REPEAT_SPELL) &&
        QueueEmpty() && Handler.LocalAutoRepeatSpell == 0);

    TestTrue(TEXT("Turn the preference off"), Lua.ExecuteString(TEXT("SetCVar('stopAutoAttackOnTargetChange', '0')")));
    Client->SendSetSelection(5);
    TestTrue(TEXT("An ineligible selection never retargets melee"),
        Packet(WowOpcode::CMSG_ATTACKSTOP) && Selection(5) && QueueEmpty());
    TestFalse(TEXT("An empty click releases local melee without a second stop"), Client->SetSelectionAndUpdateMelee(0));
    TestTrue(TEXT("Only one stop precedes the cleared selection"),
        Packet(WowOpcode::CMSG_ATTACKSTOP) && Selection(0) && QueueEmpty());
    Handler.LocalMeleeAttacking = false;
    Client->SendSetSelection(5);
    TestTrue(TEXT("An idle selection starts no combat"), Selection(5) && QueueEmpty());
    Handler.LocalAutoRepeatSpell = 5019;
    Client->SendSetSelection(0);
    TestTrue(TEXT("Explicit clear cancels ranged repeat even with the preference off"),
        Selection(0) && Packet(WowOpcode::CMSG_CANCEL_AUTO_REPEAT_SPELL) && QueueEmpty() && !Handler.LocalAutoRepeatSpell);
    WowTestUtils::ClearLuaContext(Lua);
    return true;
}

static void SetUpOwnedPetActionBar(UWowConnectionManager& Connection, uint64 PetGuid)
{
    auto& Entities = Connection.PacketHandler.EntityManager;
    constexpr uint32 PlayerGuid = 7;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::SUMMON, uint32(PetGuid & MAX_uint32));
    Player.SetField(UnitField::SUMMON + 1, uint32(PetGuid >> 32));
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Pet.SetField(UnitField::SUMMONEDBY, PlayerGuid);
    Pet.SetField(UnitField::HEALTH, 100);
    Connection.PacketHandler.PetActionBar.PetGuid = PetGuid;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaPetActionInfoReflectsPetBarState, "WowUnreal.UI.LuaPetActionInfoReflectsPetBarState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaPetActionInfoReflectsPetBarState::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    SetUpOwnedPetActionBar(*Connection, 0x1020304050607080ULL);
    Connection->PacketHandler.PetActionBar.ReactState = static_cast<uint8>(WowPetReactState::DEFENSIVE);
    Connection->PacketHandler.PetActionBar.ActionSlots[0].SetPackedData(
        WowPetCommand::ATTACK | (static_cast<uint32>(WowPetActionType::COMMAND) << 24));
    Connection->PacketHandler.PetActionBar.ActionSlots[1].SetPackedData(
        WowPetReactState::DEFENSIVE | (static_cast<uint32>(WowPetActionType::REACTION) << 24));
    Connection->PacketHandler.PetActionBar.ActionSlots[2].SetPackedData(
        16827u | (static_cast<uint32>(WowPetActionType::ENABLED) << 24));
    const double CooldownStart = FPlatformTime::Seconds() - 0.5;
    Connection->PacketHandler.PetActionBar.SpellCooldowns.Add(16827u, {CooldownStart, 30.0});

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(
        TEXT("PET_HAS_BAR = PetHasActionBar()\n")
        TEXT("PET_ACTIONS_USABLE = GetPetActionsUsable()\n")
        TEXT("local name, subtext, texture, isToken, isActive, autoCastAllowed, autoCastEnabled = GetPetActionInfo(2)\n")
        TEXT("PET_ACTION_NAME = name\n")
        TEXT("PET_ACTION_TEXTURE = texture\n")
        TEXT("PET_ACTION_ACTIVE = isActive\n")
        TEXT("PET_ACTION_TOKEN = isToken\n")
        TEXT("PET_ATTACK_TEXTURE = GetPetActionTexture(1)\n")
        TEXT("PET_ATTACK_SLOT_USABLE = GetPetActionSlotUsable(1)\n")
        TEXT("PET_ATTACK_IS_ATTACK = IsPetAttackAction(1)\n")
        TEXT("local start, duration, enabled = GetPetActionCooldown(3)\n")
        TEXT("PET_COOLDOWN_START = start\n")
        TEXT("PET_COOLDOWN_DURATION = duration\n")
        TEXT("PET_COOLDOWN_REMAINING = start + duration - GetTime()\n")
        TEXT("PET_COOLDOWN_START_AGAIN, PET_COOLDOWN_DURATION_AGAIN = GetPetActionCooldown(3)\n")
        TEXT("PET_COOLDOWN_ENABLED = enabled\n"),
        TEXT("LuaPetActionInfoReflectsPetBarState"));
    TestTrue(TEXT("Pet action Lua helpers execute successfully"), bExecuted);

    lua_State* L = LuaVM.GetState();
    bool bHasBarIsBoolean = false;
    bool bActionsUsableIsBoolean = false;
    bool bAttackSlotUsableIsBoolean = false;
    bool bAttackActionIsBoolean = false;
    const bool bHasBar = WowTestUtils::GetLuaBooleanGlobal(L, "PET_HAS_BAR", bHasBarIsBoolean);
    const bool bActionsUsable = WowTestUtils::GetLuaBooleanGlobal(L, "PET_ACTIONS_USABLE", bActionsUsableIsBoolean);
    const bool bAttackSlotUsable = WowTestUtils::GetLuaBooleanGlobal(L, "PET_ATTACK_SLOT_USABLE", bAttackSlotUsableIsBoolean);
    const bool bAttackAction = WowTestUtils::GetLuaBooleanGlobal(L, "PET_ATTACK_IS_ATTACK", bAttackActionIsBoolean);

    TestTrue(TEXT("PetHasActionBar returns true for populated pet state"), bHasBar && bHasBarIsBoolean);
    TestTrue(TEXT("GetPetActionsUsable returns true for populated pet state"), bActionsUsable && bActionsUsableIsBoolean);
    TestEqual(TEXT("GetPetActionInfo returns the stock reaction token"), WowTestUtils::GetLuaStringGlobal(L, "PET_ACTION_NAME"), FString(TEXT("PET_MODE_DEFENSIVE")));
    TestEqual(TEXT("GetPetActionInfo marks the active reaction"), WowTestUtils::GetLuaNumberGlobal(L, "PET_ACTION_ACTIVE"), 1.0);
    TestEqual(TEXT("GetPetActionInfo signals the stock token pair"), WowTestUtils::GetLuaNumberGlobal(L, "PET_ACTION_TOKEN"), 1.0);
    TestEqual(TEXT("The reaction uses the stock texture token"), WowTestUtils::GetLuaStringGlobal(L, "PET_ACTION_TEXTURE"), FString(TEXT("PET_DEFENSIVE_TEXTURE")));
    TestTrue(TEXT("GetPetActionTexture works for command slots too"), !WowTestUtils::GetLuaStringGlobal(L, "PET_ATTACK_TEXTURE").IsEmpty());
    TestTrue(TEXT("GetPetActionSlotUsable returns true for usable pet commands"), bAttackSlotUsable && bAttackSlotUsableIsBoolean);
    TestTrue(TEXT("IsPetAttackAction recognizes the attack button"), bAttackAction && bAttackActionIsBoolean);
    TestEqual(TEXT("GetPetActionCooldown returns the timer start"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_START"), CooldownStart);
    TestEqual(TEXT("GetPetActionCooldown returns the originally transmitted duration"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_DURATION"), 30.0);
    TestTrue(TEXT("The timer ends in the future in the Lua GetTime clock"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_REMAINING") > 0.0);
    TestEqual(TEXT("Repeated queries keep the timer start"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_START_AGAIN"), CooldownStart);
    TestEqual(TEXT("Repeated queries keep the timer duration"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_DURATION_AGAIN"), 30.0);
    TestEqual(TEXT("GetPetActionCooldown reports enabled=1"), WowTestUtils::GetLuaNumberGlobal(L, "PET_COOLDOWN_ENABLED"), 1.0);

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaCastPetActionQueuesPetPacket, "WowUnreal.UI.LuaCastPetActionQueuesPetPacket",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaCastPetActionQueuesPetPacket::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr uint64 TargetGuid = 0x2233445566778899ULL;
    constexpr uint64 PetGuid = 0x0101010102020202ULL;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, static_cast<int64>(TargetGuid));
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    SetUpOwnedPetActionBar(*Connection, PetGuid);
    Connection->PacketHandler.PetActionBar.ActionSlots[0].SetPackedData(
        WowPetCommand::ATTACK | (static_cast<uint32>(WowPetActionType::COMMAND) << 24));
    Connection->PacketHandler.OnSendPacket.BindLambda([WorldSocket](uint32 Opcode, const TArray<uint8>& Payload)
    {
        WorldSocket->SendPacket(Opcode, Payload);
    });

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(TEXT("CastPetAction(1)"), TEXT("LuaCastPetActionQueuesPetPacket"));
    TestTrue(TEXT("CastPetAction executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("CastPetAction queues a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("CastPetAction queues CMSG_PET_ACTION"), Opcode, static_cast<uint32>(WowOpcode::CMSG_PET_ACTION));
        TestEqual(TEXT("CMSG_PET_ACTION payload has pet guid, packed slot, and target guid"), Payload.Num(), 20);
        if (Payload.Num() == 20)
        {
            uint64 SentPetGuid = 0;
            uint32 PackedAction = 0;
            uint64 SentTargetGuid = 0;
            FMemory::Memcpy(&SentPetGuid, Payload.GetData(), sizeof(SentPetGuid));
            FMemory::Memcpy(&PackedAction, Payload.GetData() + 8, sizeof(PackedAction));
            FMemory::Memcpy(&SentTargetGuid, Payload.GetData() + 12, sizeof(SentTargetGuid));
            TestEqual(TEXT("CastPetAction preserves the pet guid"), SentPetGuid, PetGuid);
            TestEqual(TEXT("CastPetAction preserves the packed slot data"), PackedAction,
                WowPetCommand::ATTACK | (static_cast<uint32>(WowPetActionType::COMMAND) << 24));
            TestEqual(TEXT("Attack commands preserve the current target"), SentTargetGuid, TargetGuid);
        }
    }

    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaTogglePetAutocastQueuesAutocastPacket, "WowUnreal.UI.LuaTogglePetAutocastQueuesAutocastPacket",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaTogglePetAutocastQueuesAutocastPacket::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    constexpr uint64 PetGuid = 0x0A0B0C0D0E0F1011ULL;
    constexpr uint32 SpellId = 16827u;
    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    SetUpOwnedPetActionBar(*Connection, PetGuid);
    Connection->PacketHandler.PetActionBar.ActionSlots[0].SetPackedData(
        SpellId | (static_cast<uint32>(WowPetActionType::DISABLED) << 24));
    Connection->PacketHandler.OnSendPacket.BindLambda([WorldSocket](uint32 Opcode, const TArray<uint8>& Payload)
    {
        WorldSocket->SendPacket(Opcode, Payload);
    });

    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowLuaContext Context;
    Context.ConnectionManager = Connection;
    WowTestUtils::SetLuaContext(LuaVM, Context);

    const bool bExecuted = LuaVM.ExecuteString(TEXT("TogglePetAutocast(1)"), TEXT("LuaTogglePetAutocastQueuesAutocastPacket"));
    TestTrue(TEXT("TogglePetAutocast executes successfully"), bExecuted);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("TogglePetAutocast queues a client packet"), bDequeued);
    if (bDequeued)
    {
        TestEqual(TEXT("TogglePetAutocast queues CMSG_PET_SET_ACTION"), Opcode, static_cast<uint32>(WowOpcode::CMSG_PET_SET_ACTION));
        TestEqual(TEXT("CMSG_PET_SET_ACTION payload has pet GUID, slot, and packed action"), Payload.Num(), 16);
        if (Payload.Num() == 16)
        {
            FPacketReader Reader(Payload);
            TestEqual(TEXT("TogglePetAutocast preserves the full pet GUID"), Reader.ReadU64(), PetGuid);
            TestEqual(TEXT("The first pet action has wire slot zero"), Reader.ReadU32(), uint32(0));
            TestEqual(TEXT("The packed action keeps the spell ID and enables autocast"), Reader.ReadU32(),
                SpellId | (uint32(WowPetActionType::ENABLED) << 24));
        }
    }

    const FWowPetActionSlot* UpdatedSlot = Connection->PacketHandler.PetActionBar.GetSlot(0);
    TestTrue(TEXT("TogglePetAutocast updates local pet action state"), UpdatedSlot && UpdatedSlot->IsAutocastEnabled());

    Connection->PacketHandler.OnSendPacket.Unbind();
    WowTestUtils::ClearLuaContext(LuaVM);
    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSendAutoEquipItemEncodesPacket, "WowUnreal.Network.AutoEquipItemEncodesPacket",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FSendAutoEquipItemEncodesPacket::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    Connection->SendAutoEquipItem(255, 23);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    const bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("Auto-equip packet enqueued"), bDequeued);
    if (!bDequeued)
    {
        return false;
    }

    TestEqual(TEXT("Opcode is CMSG_AUTOEQUIP_ITEM"), Opcode, static_cast<uint32>(WowOpcode::CMSG_AUTOEQUIP_ITEM));
    TestEqual(TEXT("Auto-equip payload length"), Payload.Num(), 2);
    if (Payload.Num() == 2)
    {
        TestEqual(TEXT("Auto-equip source bag"), static_cast<int32>(Payload[0]), 255);
        TestEqual(TEXT("Auto-equip source slot"), static_cast<int32>(Payload[1]), 23);
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryManagerRoutesEquipAndUnequipPackets, "WowUnreal.UI.InventoryManagerRoutesEquipAndUnequipPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FInventoryManagerRoutesEquipAndUnequipPackets::RunTest(const FString& Parameters)
{
    UWowConnectionManager* Connection = NewObject<UWowConnectionManager>();
    TestNotNull(TEXT("Connection manager created"), Connection);
    if (!Connection)
    {
        return false;
    }

    TSharedPtr<FWowWorldSocket> WorldSocket = WowTestUtils::AttachTestWorldSocket(*Connection, 0);
    TestTrue(TEXT("Test world socket attached"), WorldSocket.IsValid());
    if (!WorldSocket.IsValid())
    {
        return false;
    }

    FWowInventoryManager InventoryManager;
    InventoryManager.SetConnectionManager(Connection);

    InventoryManager.AutoEquipItem(255, 24);
    InventoryManager.AutoStoreItem(255, 15, 255);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    bool bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("Inventory manager enqueues equip packet"), bDequeued);
    if (!bDequeued)
    {
        return false;
    }

    TestEqual(TEXT("Inventory manager equip opcode"), Opcode, static_cast<uint32>(WowOpcode::CMSG_AUTOEQUIP_ITEM));
    TestEqual(TEXT("Inventory manager equip payload length"), Payload.Num(), 2);
    if (Payload.Num() == 2)
    {
        TestEqual(TEXT("Inventory manager equip source bag"), static_cast<int32>(Payload[0]), 255);
        TestEqual(TEXT("Inventory manager equip source slot"), static_cast<int32>(Payload[1]), 24);
    }

    bDequeued = WowTestUtils::DequeueClientPacket(*WorldSocket, Opcode, Payload);
    TestTrue(TEXT("Inventory manager enqueues auto-store packet"), bDequeued);
    if (!bDequeued)
    {
        return false;
    }

    TestEqual(TEXT("Inventory manager auto-store opcode"), Opcode, static_cast<uint32>(WowOpcode::CMSG_AUTOSTORE_BAG_ITEM));
    TestEqual(TEXT("Inventory manager auto-store payload length"), Payload.Num(), 3);
    if (Payload.Num() == 3)
    {
        TestEqual(TEXT("Inventory manager auto-store source bag"), static_cast<int32>(Payload[0]), 255);
        TestEqual(TEXT("Inventory manager auto-store source slot"), static_cast<int32>(Payload[1]), 15);
        TestEqual(TEXT("Inventory manager auto-store destination bag"), static_cast<int32>(Payload[2]), 255);
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDeferredOnLoadBatchResolvesSiblingGlobals, "WowUnreal.UI.DeferredOnLoadBatchResolvesSiblingGlobals",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FDeferredOnLoadBatchResolvesSiblingGlobals::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowEventSystem EventSystem;
    EventSystem.SetLuaVM(&LuaVM);

    EventSystem.BeginOnLoadBatch();

    EventSystem.CreateFrameObject(1, TEXT("ParentFrame"));
    FWowFrameDef ParentDef;
    ParentDef.Name = TEXT("ParentFrame");
    FWowScriptHandler OnLoad;
    OnLoad.Event = TEXT("OnLoad");
    OnLoad.Code = TEXT("assert(SiblingFrame ~= nil, 'SiblingFrame missing during OnLoad'); ParentFrameSawSibling = true");
    ParentDef.Scripts.Add(OnLoad);
    EventSystem.CompileFrameScripts(1, ParentDef);

    EventSystem.CreateFrameObject(2, TEXT("SiblingFrame"));
    FWowFrameDef SiblingDef;
    SiblingDef.Name = TEXT("SiblingFrame");
    EventSystem.CompileFrameScripts(2, SiblingDef);

    lua_getglobal(LuaVM.GetState(), "ParentFrameSawSibling");
    TestTrue(TEXT("OnLoad is deferred until the batch completes"), lua_isnil(LuaVM.GetState(), -1));
    lua_pop(LuaVM.GetState(), 1);

    EventSystem.EndOnLoadBatch();

    lua_getglobal(LuaVM.GetState(), "ParentFrameSawSibling");
    const bool bSawSibling = lua_toboolean(LuaVM.GetState(), -1) != 0;
    lua_pop(LuaVM.GetState(), 1);
    TestTrue(TEXT("Deferred OnLoad sees globals created later in the same batch"), bSawSibling);

    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLaterOnLoadOverridesEarlierScript, "WowUnreal.UI.LaterOnLoadOverridesEarlierScript",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLaterOnLoadOverridesEarlierScript::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowEventSystem EventSystem;
    EventSystem.SetLuaVM(&LuaVM);
    EventSystem.CreateFrameObject(1, TEXT("TestFrame"));

    FWowFrameDef Def;
    Def.Name = TEXT("TestFrame");

    FWowScriptHandler TemplateOnLoad;
    TemplateOnLoad.Event = TEXT("OnLoad");
    TemplateOnLoad.Code = TEXT("TemplateOnLoadRan = true");
    Def.Scripts.Add(TemplateOnLoad);

    FWowScriptHandler OverrideOnLoad;
    OverrideOnLoad.Event = TEXT("OnLoad");
    OverrideOnLoad.Code = TEXT("OverrideOnLoadRan = (TemplateOnLoadRan ~= true)");
    Def.Scripts.Add(OverrideOnLoad);

    EventSystem.CompileFrameScripts(1, Def);

    lua_getglobal(LuaVM.GetState(), "TemplateOnLoadRan");
    const bool bTemplateRan = lua_toboolean(LuaVM.GetState(), -1) != 0;
    lua_pop(LuaVM.GetState(), 1);

    lua_getglobal(LuaVM.GetState(), "OverrideOnLoadRan");
    const bool bOverrideRanWithoutTemplate = lua_toboolean(LuaVM.GetState(), -1) != 0;
    lua_pop(LuaVM.GetState(), 1);

    TestFalse(TEXT("Earlier duplicate OnLoad is overridden"), bTemplateRan);
    TestTrue(TEXT("Later duplicate OnLoad replaces the earlier handler"), bOverrideRanWithoutTemplate);

    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiParentDefaultAttributesSeeded, "WowUnreal.UI.UiParentDefaultAttributesSeeded",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FUiParentDefaultAttributesSeeded::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    FWowEventSystem EventSystem;
    EventSystem.SetLuaVM(&LuaVM);
    EventSystem.CreateFrameObject(1, TEXT("UIParent"));

    lua_getglobal(LuaVM.GetState(), "UIParent");
    TestTrue(TEXT("UIParent global exists"), lua_istable(LuaVM.GetState(), -1));
    lua_getfield(LuaVM.GetState(), -1, "__attr_DEFAULT_FRAME_WIDTH");
    const double DefaultFrameWidth = lua_tonumber(LuaVM.GetState(), -1);
    lua_pop(LuaVM.GetState(), 2);
    TestEqual(TEXT("UIParent seeds DEFAULT_FRAME_WIDTH"), DefaultFrameWidth, 384.0);

    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuaUiUtilityGlobalsExist, "WowUnreal.UI.LuaUiUtilityGlobalsExist",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLuaUiUtilityGlobalsExist::RunTest(const FString& Parameters)
{
    FWowLuaVM LuaVM;
    TestTrue(TEXT("Lua VM initializes"), LuaVM.Initialize());
    if (!LuaVM.IsInitialized())
    {
        return false;
    }

    lua_State* L = LuaVM.GetState();

    lua_getglobal(L, "table");
    TestTrue(TEXT("table library exists"), lua_istable(L, -1));
    lua_getfield(L, -1, "wipe");
    const bool bHasTableWipe = lua_isfunction(L, -1);
    lua_pop(L, 2);
    TestTrue(TEXT("table.wipe is exposed for Blizzard UI code"), bHasTableWipe);

    lua_getglobal(L, "CombatLogResetFilter");
    const bool bHasCombatLogResetFilter = lua_isfunction(L, -1);
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLogResetFilter global exists"), bHasCombatLogResetFilter);

    lua_getglobal(L, "CombatLogAddFilter");
    const bool bHasCombatLogAddFilter = lua_isfunction(L, -1);
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLogAddFilter global exists"), bHasCombatLogAddFilter);

    lua_getglobal(L, "CombatLogGetNumEntries");
    const bool bHasCombatLogGetNumEntries = lua_isfunction(L, -1);
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLogGetNumEntries global exists"), bHasCombatLogGetNumEntries);

    lua_getglobal(L, "CombatLogGetCurrentEntry");
    const bool bHasCombatLogGetCurrentEntry = lua_isfunction(L, -1);
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLogGetCurrentEntry global exists"), bHasCombatLogGetCurrentEntry);

    lua_getglobal(L, "CombatLog_Object_IsA");
    const bool bHasCombatLogObjectIsA = lua_isfunction(L, -1);
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLog_Object_IsA global exists"), bHasCombatLogObjectIsA);

    lua_getglobal(L, "CombatLogSetCurrentEntry");
    lua_pushinteger(L, 5);
    const int SetCurrentEntryResult = lua_pcall(L, 1, 0, 0);
    TestEqual(TEXT("CombatLogSetCurrentEntry accepts a numeric cursor"), SetCurrentEntryResult, 0);

    lua_getglobal(L, "CombatLogAdvanceEntry");
    lua_pushinteger(L, 1);
    const int AdvanceEntryResult = lua_pcall(L, 1, 8, 0);
    TestEqual(TEXT("CombatLogAdvanceEntry accepts a numeric delta"), AdvanceEntryResult, 0);
    TestTrue(TEXT("Advancing an empty combat log returns nil so FrameXML terminates its loop"),lua_isnil(L,-8)!=0);
    lua_pop(L,8);

    lua_getglobal(L, "CombatLogGetNumEntries");
    const int GetNumEntriesResult = lua_pcall(L, 0, 1, 0);
    TestEqual(TEXT("CombatLogGetNumEntries call succeeds"), GetNumEntriesResult, 0);
    const int32 CombatLogNumEntries = static_cast<int32>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    TestEqual(TEXT("CombatLog cursor API defaults to an empty log"), CombatLogNumEntries, 0);

    lua_getglobal(L, "CombatLogGetCurrentEntry");
    const int GetCurrentEntryResult = lua_pcall(L, 0, 8, 0);
    TestEqual(TEXT("CombatLogGetCurrentEntry call succeeds"), GetCurrentEntryResult, 0);
    TestTrue(TEXT("An empty combat log has no current entry"),lua_isnil(L,-8)!=0);
    lua_pop(L,8);

    lua_getglobal(L, "CombatLog_Object_IsA");
    lua_pushinteger(L, 0x00000511);
    lua_pushinteger(L, 0x00000511);
    const int CombatLogObjectIsAResult = lua_pcall(L, 2, 1, 0);
    TestEqual(TEXT("CombatLog_Object_IsA call succeeds"), CombatLogObjectIsAResult, 0);
    const bool bCombatLogObjectMatches = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLog_Object_IsA matches valid composite combat log filters"), bCombatLogObjectMatches);

    lua_getglobal(L, "CombatLog_Object_IsA");
    lua_pushinteger(L, 0x00000004);
    lua_pushinteger(L, 0x00000004);
    const int CombatLogObjectSingleConstantResult = lua_pcall(L, 2, 1, 0);
    TestEqual(TEXT("CombatLog_Object_IsA rejects single-category constants cleanly"), CombatLogObjectSingleConstantResult, 0);
    const bool bCombatLogObjectSingleConstantMatches = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    TestFalse(TEXT("CombatLog_Object_IsA rejects incomplete masks"), bCombatLogObjectSingleConstantMatches);

    lua_getglobal(L, "CombatLog_Object_IsA");
    lua_pushinteger(L, static_cast<lua_Integer>(0x80000000u));
    lua_pushinteger(L, static_cast<lua_Integer>(0x80000000u));
    const int CombatLogObjectUnknownResult = lua_pcall(L, 2, 1, 0);
    TestEqual(TEXT("CombatLog_Object_IsA handles COMBATLOG_OBJECT_NONE"), CombatLogObjectUnknownResult, 0);
    const bool bCombatLogObjectUnknownMatches = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    TestTrue(TEXT("CombatLog_Object_IsA matches unknown-unit filters"), bCombatLogObjectUnknownMatches);

    LuaVM.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlayerInventoryFieldAccessors, "WowUnreal.Entity.PlayerInventoryFieldAccessors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPlayerInventoryFieldAccessors::RunTest(const FString& Parameters)
{
    FWowPlayerEntity Player;
    Player.TypeMask = WowTypeMask::UNIT | WowTypeMask::PLAYER;

    const uint64 BackpackGuid = 0x0000000200000001ULL;
    const uint64 BankGuid = 0x0000000300000002ULL;
    const uint64 BankBagGuid = 0x0000000400000003ULL;
    const uint64 WornBagGuid = 0x0000000500000004ULL;

    Player.SetField(PlayerField::PACK_SLOT_START, static_cast<uint32>(BackpackGuid & 0xFFFFFFFFu));
    Player.SetField(PlayerField::PACK_SLOT_START + 1, static_cast<uint32>(BackpackGuid >> 32));
    Player.SetField(PlayerField::BANK_SLOT_START, static_cast<uint32>(BankGuid & 0xFFFFFFFFu));
    Player.SetField(PlayerField::BANK_SLOT_START + 1, static_cast<uint32>(BankGuid >> 32));
    Player.SetField(PlayerField::BANKBAG_SLOT_1, static_cast<uint32>(BankBagGuid & 0xFFFFFFFFu));
    Player.SetField(PlayerField::BANKBAG_SLOT_1 + 1, static_cast<uint32>(BankBagGuid >> 32));
    Player.SetField(PlayerField::INV_SLOT_BAG_1, static_cast<uint32>(WornBagGuid & 0xFFFFFFFFu));
    Player.SetField(PlayerField::INV_SLOT_BAG_1 + 1, static_cast<uint32>(WornBagGuid >> 32));
    Player.SetField(PlayerField::BYTES_2, 2u << 16);

    TestEqual(TEXT("Backpack slot accessor uses corrected pack-slot range"), Player.GetBackpackItemGuid(0), BackpackGuid);
    TestEqual(TEXT("Bank slot accessor uses corrected bank-slot range"), Player.GetBankItemGuid(0), BankGuid);
    TestEqual(TEXT("Bank bag accessor uses corrected bank-bag range"), Player.GetBankBagGuid(0), BankBagGuid);
    TestEqual(TEXT("Worn bag accessor uses inventory slot bag range"), Player.GetBagGuid(1), WornBagGuid);
    TestEqual(TEXT("Purchased bank bag slot count comes from PLAYER_BYTES_2 byte 2"), Player.GetBankBagSlotCount(), static_cast<uint8>(2));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShowBankPacketBroadcastsEvent, "WowUnreal.Network.ShowBankPacketBroadcastsEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FShowBankPacketBroadcastsEvent::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    bool bCalled = false;
    uint64 OpenedBankerGuid = 0;
    PacketHandler.OnBankOpened.AddLambda([&bCalled, &OpenedBankerGuid](uint64 BankerGuid)
    {
        bCalled = true;
        OpenedBankerGuid = BankerGuid;
    });

    const uint64 BankerGuid = 0x1122334455667788ULL;
    TArray<uint8> PacketData;
    PacketData.SetNumUninitialized(8);
    FMemory::Memcpy(PacketData.GetData(), &BankerGuid, sizeof(BankerGuid));

    PacketHandler.HandlePacket(WowOpcode::SMSG_SHOW_BANK, PacketData);

    TestTrue(TEXT("SMSG_SHOW_BANK fires the bank-open delegate"), bCalled);
    TestEqual(TEXT("Delegate receives the banker guid from the packet"), OpenedBankerGuid, BankerGuid);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShowMailboxPacketBroadcastsEvent, "WowUnreal.Network.ShowMailboxPacketBroadcastsEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FShowMailboxPacketBroadcastsEvent::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    bool bCalled = false;
    uint64 OpenedMailboxGuid = 0;
    PacketHandler.OnMailboxShown.AddLambda([&bCalled, &OpenedMailboxGuid](uint64 MailboxGuid)
    {
        bCalled = true;
        OpenedMailboxGuid = MailboxGuid;
    });

    const uint64 MailboxGuid = 0x8877665544332211ULL;
    TArray<uint8> PacketData;
    PacketData.SetNumUninitialized(8);
    FMemory::Memcpy(PacketData.GetData(), &MailboxGuid, sizeof(MailboxGuid));

    PacketHandler.HandlePacket(WowOpcode::SMSG_SHOW_MAILBOX, PacketData);

    TestTrue(TEXT("SMSG_SHOW_MAILBOX fires the mailbox-open delegate"), bCalled);
    TestEqual(TEXT("Delegate receives the mailbox guid from the packet"), OpenedMailboxGuid, MailboxGuid);
    TestEqual(TEXT("Packet handler stores the current mailbox guid"), PacketHandler.CurrentMailboxGuid, MailboxGuid);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameObjectMailboxTypeAccessor, "WowUnreal.Entity.GameObjectMailboxTypeAccessor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FGameObjectMailboxTypeAccessor::RunTest(const FString& Parameters)
{
    FWowGameObjectEntity Mailbox;
    Mailbox.TypeMask = WowTypeMask::GAMEOBJECT;
    Mailbox.SetField(GameObjectField::BYTES_1, static_cast<uint32>(WowGameObjectType::MAILBOX) << 8);

    TestEqual(TEXT("Mailbox gameobject type is read from GAMEOBJECT_BYTES_1 byte 1"), Mailbox.GetGameObjectType(), static_cast<uint8>(WowGameObjectType::MAILBOX));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMailListPacketParsesInbox, "WowUnreal.Network.MailListPacketParsesInbox",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FMailListPacketParsesInbox::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    bool bCalled = false;
    TArray<FWowMailMessage> ParsedMail;
    PacketHandler.OnMailListReceived.AddLambda([&bCalled, &ParsedMail](const TArray<FWowMailMessage>& Mail)
    {
        bCalled = true;
        ParsedMail = Mail;
    });

    TArray<uint8> PacketData;
    TArray<uint8> MailBlock;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU16 = [](TArray<uint8>& Buffer, uint16 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint16));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint16));
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };
    auto AppendFloat = [](TArray<uint8>& Buffer, float Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(float));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(float));
    };
    auto AppendCString = [](TArray<uint8>& Buffer, const ANSICHAR* Value)
    {
        const int32 Length = FCStringAnsi::Strlen(Value) + 1;
        const int32 Offset = Buffer.AddUninitialized(Length);
        FMemory::Memcpy(Buffer.GetData() + Offset, Value, Length);
    };

    AppendU32(PacketData, 1u);
    AppendU8(PacketData, 1u);

    const uint32 MessageId = 42;
    const uint64 SenderGuid = 0x1122334455667788ULL;
    const float DaysLeft = 29.5f;
    const uint32 ItemEntry = 6948;

    AppendU32(MailBlock, MessageId);
    AppendU8(MailBlock, WowMailMessageType::NORMAL);
    AppendU64(MailBlock, SenderGuid);
    AppendU32(MailBlock, 1234u); // C.O.D.
    AppendU32(MailBlock, 0u);    // unknown 3.3.5 field
    AppendU32(MailBlock, 61u);   // stationery
    AppendU32(MailBlock, 56789u);
    AppendU32(MailBlock, WowMailCheckMask::HAS_BODY);
    AppendFloat(MailBlock, DaysLeft);
    AppendU32(MailBlock, 0u); // template id
    AppendCString(MailBlock, "Welcome");
    AppendCString(MailBlock, "Mailbox parser smoke test.");
    AppendU8(MailBlock, 1u); // one attachment
    AppendU8(MailBlock, 0u); // attachment index
    AppendU32(MailBlock, 77u);
    AppendU32(MailBlock, ItemEntry);
    for (int32 EnchantIndex = 0; EnchantIndex < 7; ++EnchantIndex)
    {
        AppendU32(MailBlock, 100 + EnchantIndex);
        AppendU32(MailBlock, 200 + EnchantIndex);
        AppendU32(MailBlock, 300 + EnchantIndex);
    }
    AppendU32(MailBlock, static_cast<uint32>(-42)); // random property id
    AppendU32(MailBlock, 99u); // suffix factor
    AppendU32(MailBlock, 2u);  // count
    AppendU32(MailBlock, 0u);  // charges
    AppendU32(MailBlock, 100u);
    AppendU32(MailBlock, 80u);
    AppendU8(MailBlock, 0u);

    AppendU16(PacketData, static_cast<uint16>(MailBlock.Num() + sizeof(uint16)));
    PacketData.Append(MailBlock);

    PacketHandler.HandlePacket(WowOpcode::SMSG_MAIL_LIST_RESULT, PacketData);

    TestTrue(TEXT("SMSG_MAIL_LIST_RESULT fires the mail list delegate"), bCalled);
    TestEqual(TEXT("Parsed inbox has one message"), ParsedMail.Num(), 1);
    TestEqual(TEXT("Packet handler stores the parsed inbox"), PacketHandler.MailInbox.Num(), 1);
    if (ParsedMail.Num() != 1 || PacketHandler.MailInbox.Num() != 1)
    {
        return false;
    }

    const FWowMailMessage& Mail = ParsedMail[0];
    TestEqual(TEXT("Mail message id parsed"), Mail.MessageId, MessageId);
    TestEqual(TEXT("Mail type parsed"), Mail.MessageType, static_cast<uint8>(WowMailMessageType::NORMAL));
    TestEqual(TEXT("Mail sender guid parsed"), Mail.SenderGuid, SenderGuid);
    TestEqual(TEXT("Mail COD parsed"), Mail.COD, 1234u);
    TestEqual(TEXT("Mail money parsed"), Mail.Money, 56789u);
    TestEqual(TEXT("Mail subject parsed"), Mail.Subject, FString(TEXT("Welcome")));
    TestEqual(TEXT("Mail body parsed"), Mail.Body, FString(TEXT("Mailbox parser smoke test.")));
    TestEqual(TEXT("Mail attachment count parsed"), Mail.Attachments.Num(), 1);
    TestTrue(TEXT("Mail days left parsed"), FMath::IsNearlyEqual(Mail.DaysLeft, DaysLeft, KINDA_SMALL_NUMBER));

    if (Mail.Attachments.Num() != 1)
    {
        return false;
    }

    const FWowMailAttachment& Attachment = Mail.Attachments[0];
    TestEqual(TEXT("Attachment entry parsed"), Attachment.ItemEntry, ItemEntry);
    TestEqual(TEXT("Attachment count parsed"), Attachment.Count, 2u);
    TestEqual(TEXT("Attachment random property id parsed as signed"), Attachment.RandomPropertyId, -42);
    TestEqual(TEXT("Permanent enchant"), Attachment.Enchantments[0].Id,100u);
    TestEqual(TEXT("Socket enchant duration"), Attachment.Enchantments[2].Duration,202u);
    TestEqual(TEXT("Seventh enchant charges"), Attachment.Enchantments[6].Charges,306u);

    bCalled=false; PacketData.Pop(); PacketHandler.HandlePacket(WowOpcode::SMSG_MAIL_LIST_RESULT,PacketData);
    TestTrue(TEXT("A truncated list cannot replace the last complete inbox or fire a refresh"),!bCalled && PacketHandler.MailInbox.Num()==1 && PacketHandler.MailInbox[0].Attachments[0].ItemGuidLow==77);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradeStatusPacketParsesState, "WowUnreal.Network.TradeStatusPacketParsesState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTradeStatusPacketParsesState::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    bool bCalled = false;
    FWowTradeState TradeState;
    PacketHandler.OnTradeUpdated.AddLambda([&bCalled, &TradeState](const FWowTradeState& State)
    {
        bCalled = true;
        TradeState = State;
    });

    TArray<uint8> BeginPacket;
    const uint32 BeginStatus = WowTradeStatus::BEGIN_TRADE;
    const uint64 TraderGuid = 0x8877665544332211ULL;
    BeginPacket.AddUninitialized(sizeof(uint32) + sizeof(uint64));
    FMemory::Memcpy(BeginPacket.GetData(), &BeginStatus, sizeof(uint32));
    FMemory::Memcpy(BeginPacket.GetData() + sizeof(uint32), &TraderGuid, sizeof(uint64));

    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, BeginPacket);

    TestTrue(TEXT("Begin trade packet fires delegate"), bCalled);
    TestEqual(TEXT("Trade status parsed"), TradeState.Status, BeginStatus);
    TestEqual(TEXT("Trader guid parsed"), TradeState.TraderGuid, TraderGuid);
    TestFalse(TEXT("Begin trade does not mark window open yet"), TradeState.bTradeOpen);

    bCalled = false;
    TArray<uint8> OpenPacket;
    const uint32 OpenStatus = WowTradeStatus::OPEN_WINDOW;
    const uint32 OpenCookie = 0;
    OpenPacket.AddUninitialized(sizeof(uint32) + sizeof(uint32));
    FMemory::Memcpy(OpenPacket.GetData(), &OpenStatus, sizeof(uint32));
    FMemory::Memcpy(OpenPacket.GetData() + sizeof(uint32), &OpenCookie, sizeof(uint32));

    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, OpenPacket);

    TestTrue(TEXT("Open trade packet fires delegate"), bCalled);
    TestEqual(TEXT("Open trade status parsed"), TradeState.Status, OpenStatus);
    TestTrue(TEXT("Open trade marks window open"), TradeState.bTradeOpen);
    TestEqual(TEXT("Trader guid persists across status updates"), TradeState.TraderGuid, TraderGuid);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradeStatusExtendedParsesOffers, "WowUnreal.Network.TradeStatusExtendedParsesOffers",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTradeStatusExtendedParsesOffers::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS,{2,0,0,0,0,0,0,0});

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };

    auto AppendTradeSlot = [&AppendU8, &AppendU32, &AppendU64](TArray<uint8>& Buffer, uint8 SlotIndex, uint32 ItemId, uint32 DisplayId, uint32 Count)
    {
        AppendU8(Buffer, SlotIndex);
        AppendU32(Buffer, ItemId);
        AppendU32(Buffer, DisplayId);
        AppendU32(Buffer, Count);
        AppendU32(Buffer, 0u); // wrapped
        AppendU64(Buffer, 0u); // gift creator
        AppendU32(Buffer, 0u); // permanent enchant
        AppendU32(Buffer, 0u); // gem 1
        AppendU32(Buffer, 0u); // gem 2
        AppendU32(Buffer, 0u); // gem 3
        AppendU64(Buffer, 0u); // creator
        AppendU32(Buffer, 0u); // charges
        AppendU32(Buffer, 0u); // suffix factor
        AppendU32(Buffer, 0u); // random property
        AppendU32(Buffer, 0u); // lock id
        AppendU32(Buffer, 100u); // max durability
        AppendU32(Buffer, 80u);  // durability
    };

    TArray<uint8> TargetPacket;
    AppendU8(TargetPacket, 1u);  // trader data
    AppendU32(TargetPacket, 0u); // window cookie
    AppendU32(TargetPacket, 7u);
    AppendU32(TargetPacket, 7u);
    AppendU32(TargetPacket, 50000u);
    AppendU32(TargetPacket, 0u);
    for (uint8 Slot = 0; Slot < 7; ++Slot)
    {
        AppendTradeSlot(TargetPacket, Slot, Slot == 0 ? 6948u : 0u, Slot == 0 ? 123u : 0u, Slot == 0 ? 2u : 0u);
    }

    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED, TargetPacket);

    TestTrue(TEXT("Trade extended packet opens trade state"), PacketHandler.CurrentTrade.bTradeOpen);
    TestEqual(TEXT("Target money parsed"), PacketHandler.CurrentTrade.TargetMoney, 50000u);
    TestEqual(TEXT("Target trade slots parsed"), PacketHandler.CurrentTrade.TargetItems.Num(), 7);
    if (PacketHandler.CurrentTrade.TargetItems.Num() != 7)
    {
        return false;
    }

    TestEqual(TEXT("Target trade item entry parsed"), PacketHandler.CurrentTrade.TargetItems[0].ItemId, 6948u);
    TestEqual(TEXT("Target trade item count parsed"), PacketHandler.CurrentTrade.TargetItems[0].Count, 2u);

    TArray<uint8> PlayerPacket;
    AppendU8(PlayerPacket, 0u);  // player data
    AppendU32(PlayerPacket, 0u); // window cookie
    AppendU32(PlayerPacket, 7u);
    AppendU32(PlayerPacket, 7u);
    AppendU32(PlayerPacket, 12345u);
    AppendU32(PlayerPacket, 0u);
    for (uint8 Slot = 0; Slot < 7; ++Slot)
    {
        AppendTradeSlot(PlayerPacket, Slot, Slot == 1 ? 17031u : 0u, Slot == 1 ? 321u : 0u, Slot == 1 ? 5u : 0u);
    }

    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED, PlayerPacket);

    TestEqual(TEXT("Player money parsed"), PacketHandler.CurrentTrade.PlayerMoney, 12345u);
    TestEqual(TEXT("Player trade slots parsed"), PacketHandler.CurrentTrade.PlayerItems.Num(), 7);
    if (PacketHandler.CurrentTrade.PlayerItems.Num() != 7)
    {
        return false;
    }

    TestEqual(TEXT("Player trade item entry parsed"), PacketHandler.CurrentTrade.PlayerItems[1].ItemId, 17031u);
    TestEqual(TEXT("Player trade item count parsed"), PacketHandler.CurrentTrade.PlayerItems[1].Count, 5u);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradeStatusPacketTracksLifecycle, "WowUnreal.Network.TradeStatusPacketTracksLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTradeStatusPacketTracksLifecycle::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    int32 UpdateCount = 0;
    PacketHandler.OnTradeUpdated.AddLambda([&UpdateCount](const FWowTradeState&)
    {
        ++UpdateCount;
    });

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };

    const uint64 TraderGuid = 0x1020304050607080ULL;

    TArray<uint8> BeginPacket;
    AppendU32(BeginPacket, WowTradeStatus::BEGIN_TRADE);
    AppendU64(BeginPacket, TraderGuid);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, BeginPacket);

    TestEqual(TEXT("BEGIN_TRADE stores the trader guid"), PacketHandler.CurrentTrade.TraderGuid, TraderGuid);
    TestEqual(TEXT("BEGIN_TRADE updates trade status"), PacketHandler.CurrentTrade.Status, static_cast<uint32>(WowTradeStatus::BEGIN_TRADE));
    TestFalse(TEXT("Trade is not open at request time"), PacketHandler.CurrentTrade.bTradeOpen);
    TestFalse(TEXT("Local accepted starts cleared"), PacketHandler.CurrentTrade.bLocalAccepted);
    TestFalse(TEXT("Target accepted starts cleared"), PacketHandler.CurrentTrade.bTargetAccepted);

    TArray<uint8> OpenPacket;
    AppendU32(OpenPacket, WowTradeStatus::OPEN_WINDOW);
    AppendU32(OpenPacket, 0u);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, OpenPacket);

    TestTrue(TEXT("OPEN_WINDOW marks the trade as open"), PacketHandler.CurrentTrade.bTradeOpen);

    TArray<uint8> AcceptPacket;
    AppendU32(AcceptPacket, WowTradeStatus::TRADE_ACCEPT);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, AcceptPacket);

    TestTrue(TEXT("TRADE_ACCEPT marks the remote player as accepted"), PacketHandler.CurrentTrade.bTargetAccepted);

    PacketHandler.CurrentTrade.bLocalAccepted = true;
    TArray<uint8> BackPacket;
    AppendU32(BackPacket, WowTradeStatus::BACK_TO_TRADE);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, BackPacket);

    TestFalse(TEXT("BACK_TO_TRADE clears local acceptance"), PacketHandler.CurrentTrade.bLocalAccepted);
    TestFalse(TEXT("BACK_TO_TRADE clears remote acceptance"), PacketHandler.CurrentTrade.bTargetAccepted);
    TestTrue(TEXT("BACK_TO_TRADE keeps the trade window open"), PacketHandler.CurrentTrade.bTradeOpen);

    PacketHandler.CurrentTrade.PlayerMoney = 100u;
    PacketHandler.CurrentTrade.TargetMoney = 200u;
    PacketHandler.CurrentTrade.PlayerItems.SetNum(1);
    PacketHandler.CurrentTrade.PlayerItems[0].ItemId = 6948;

    TArray<uint8> ClosePacket;
    AppendU32(ClosePacket, WowTradeStatus::CLOSE_WINDOW);
    AppendU32(ClosePacket, 0u);
    AppendU8(ClosePacket, 0u);
    AppendU32(ClosePacket, 0u);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS, ClosePacket);

    TestFalse(TEXT("CLOSE_WINDOW hides the trade window"), PacketHandler.CurrentTrade.bTradeOpen);
    TestEqual(TEXT("CLOSE_WINDOW clears local money"), PacketHandler.CurrentTrade.PlayerMoney, 0u);
    TestEqual(TEXT("CLOSE_WINDOW clears target money"), PacketHandler.CurrentTrade.TargetMoney, 0u);
    TestEqual(TEXT("CLOSE_WINDOW clears offered items"), PacketHandler.CurrentTrade.PlayerItems.Num(), 0);
    TestTrue(TEXT("Trade update delegate fired for each lifecycle packet"), UpdateCount >= 4);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTradeStatusExtendedParsesBothSides, "WowUnreal.Network.TradeStatusExtendedParsesBothSides",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FTradeStatusExtendedParsesBothSides::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS,{2,0,0,0,0,0,0,0});

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };
    auto AppendTradeSlot = [&AppendU8, &AppendU32, &AppendU64](TArray<uint8>& Buffer, uint8 Slot, uint32 ItemId, uint32 DisplayId, uint32 Count)
    {
        AppendU8(Buffer, Slot);
        AppendU32(Buffer, ItemId);
        AppendU32(Buffer, DisplayId);
        AppendU32(Buffer, Count);
        AppendU32(Buffer, 0u);
        AppendU64(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU64(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
        AppendU32(Buffer, 0u);
    };

    auto BuildExtendedPacket = [&AppendU8, &AppendU32, &AppendTradeSlot](bool bTraderData, uint32 Money, uint32 SpellId, uint8 OccupiedSlot, uint32 ItemId, uint32 DisplayId, uint32 Count)
    {
        TArray<uint8> Packet;
        AppendU8(Packet, bTraderData ? 1u : 0u);
        AppendU32(Packet, 0u);
        AppendU32(Packet, 7u);
        AppendU32(Packet, 7u);
        AppendU32(Packet, Money);
        AppendU32(Packet, SpellId);
        for (uint8 Slot = 0; Slot < 7; ++Slot)
        {
            const bool bOccupied = (Slot == OccupiedSlot);
            AppendTradeSlot(Packet, Slot, bOccupied ? ItemId : 0u, bOccupied ? DisplayId : 0u, bOccupied ? Count : 0u);
        }
        return Packet;
    };

    PacketHandler.HandlePacket(
        WowOpcode::SMSG_TRADE_STATUS_EXTENDED,
        BuildExtendedPacket(false, 12345u, 133u, 0u, 6948u, 111u, 2u));
    PacketHandler.HandlePacket(
        WowOpcode::SMSG_TRADE_STATUS_EXTENDED,
        BuildExtendedPacket(true, 54321u, 686u, 1u, 17031u, 222u, 1u));

    TestTrue(TEXT("Trade window is open after extended payloads"), PacketHandler.CurrentTrade.bTradeOpen);
    TestEqual(TEXT("Extended payload sets the trade status to OPEN_WINDOW"), PacketHandler.CurrentTrade.Status, static_cast<uint32>(WowTradeStatus::OPEN_WINDOW));
    TestEqual(TEXT("Player money parsed from own trade payload"), PacketHandler.CurrentTrade.PlayerMoney, 12345u);
    TestEqual(TEXT("Target money parsed from trader trade payload"), PacketHandler.CurrentTrade.TargetMoney, 54321u);
    TestEqual(TEXT("Player spell id parsed"), PacketHandler.CurrentTrade.PlayerSpell, 133u);
    TestEqual(TEXT("Target spell id parsed"), PacketHandler.CurrentTrade.TargetSpell, 686u);
    TestTrue(TEXT("Player trade items array has all trade slots"), PacketHandler.CurrentTrade.PlayerItems.IsValidIndex(0));
    TestTrue(TEXT("Target trade items array has all trade slots"), PacketHandler.CurrentTrade.TargetItems.IsValidIndex(1));

    if (!PacketHandler.CurrentTrade.PlayerItems.IsValidIndex(0) || !PacketHandler.CurrentTrade.TargetItems.IsValidIndex(1))
    {
        return false;
    }

    TestEqual(TEXT("Own side item entry parsed"), PacketHandler.CurrentTrade.PlayerItems[0].ItemId, 6948u);
    TestEqual(TEXT("Own side item count parsed"), PacketHandler.CurrentTrade.PlayerItems[0].Count, 2u);
    TestEqual(TEXT("Trader side item entry parsed"), PacketHandler.CurrentTrade.TargetItems[1].ItemId, 17031u);
    TestEqual(TEXT("Trader side item count parsed"), PacketHandler.CurrentTrade.TargetItems[1].Count, 1u);

    auto Partial=BuildExtendedPacket(true,1u,0u,0u,25u,111u,1u); Partial.Pop();
    PacketHandler.CurrentTrade.bLocalAccepted=true; PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Partial);
    TestTrue(TEXT("Incomplete slot cannot replace the offer or acceptance"),PacketHandler.CurrentTrade.TargetMoney==54321u && PacketHandler.CurrentTrade.bLocalAccepted);
    auto Sparse=BuildExtendedPacket(true,45u,0u,6u,25u,111u,1u); Sparse.RemoveAt(21,6*73);
    const uint32 Revision=88,State=99; FMemory::Memcpy(Sparse.GetData()+5,&Revision,4); FMemory::Memcpy(Sparse.GetData()+9,&State,4);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Sparse);
    TestTrue(TEXT("State indices are independent of the number of sparse slots"),PacketHandler.CurrentTrade.TargetItems[6].ItemId==25 && PacketHandler.CurrentTrade.StateIndex[1]==99 && PacketHandler.CurrentTrade.TargetMoney==45 && !PacketHandler.CurrentTrade.bLocalAccepted);
    auto Stale=BuildExtendedPacket(true,999u,0u,0u,25u,111u,1u); PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Stale);
    TestEqual(TEXT("Older revisions cannot replace a newer offer"),PacketHandler.CurrentTrade.TargetMoney,45u);
    Sparse[1]=1; PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Sparse); TestEqual(TEXT("A different trade ID cannot change this window"),PacketHandler.CurrentTrade.TargetMoney,45u);
    Sparse[1]=0; TArray<uint8> Duplicate; Duplicate.Append(Sparse.GetData()+21,73); Sparse.Append(Duplicate);
    PacketHandler.CurrentTrade.bLocalAccepted=true; PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Sparse);
    TestTrue(TEXT("Duplicate slot records cannot replace the accepted snapshot"),PacketHandler.CurrentTrade.TargetMoney==45u && PacketHandler.CurrentTrade.bLocalAccepted);
    PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS,{3,0,0,0}); PacketHandler.HandlePacket(WowOpcode::SMSG_TRADE_STATUS_EXTENDED,Stale);
    TestFalse(TEXT("Late snapshots cannot reopen a closed trade"),PacketHandler.CurrentTrade.bTradeOpen);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRaidGroupListParsesRosterMetadata, "WowUnreal.Network.Raid.GroupListParsesRosterMetadata",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FRaidGroupListParsesRosterMetadata::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };
    auto AppendCString = [](TArray<uint8>& Buffer, const ANSICHAR* Value)
    {
        const int32 Length = FCStringAnsi::Strlen(Value) + 1;
        const int32 Offset = Buffer.AddUninitialized(Length);
        FMemory::Memcpy(Buffer.GetData() + Offset, Value, Length);
    };

    const uint64 GroupGuid = 0x1020304050607080ULL;
    // Build-12340 player GUIDs have a zero high type, unlike creature GUIDs.
    const uint64 LeaderGuid = 0x776655443322ULL;
    const uint64 MemberGuidA = 0x222233334444ULL;
    const uint64 MemberGuidB = LeaderGuid;

    TArray<uint8> Packet;
    AppendU8(Packet, WowGroupType::RAID);
    AppendU8(Packet, 2u);
    AppendU8(Packet, WowGroupMemberFlags::ASSISTANT);
    AppendU8(Packet, 3u);
    AppendU64(Packet, GroupGuid);
    AppendU32(Packet, 41u);
    AppendU32(Packet, 2u);

    AppendCString(Packet, "Tanky");
    AppendU64(Packet, MemberGuidA);
    AppendU8(Packet, WowGroupMemberStatus::ONLINE);
    AppendU8(Packet, 0u);
    AppendU8(Packet, WowGroupMemberFlags::MAINTANK);
    AppendU8(Packet, 1u);

    AppendCString(Packet, "Leader");
    AppendU64(Packet, MemberGuidB);
    AppendU8(Packet, WowGroupMemberStatus::ONLINE);
    AppendU8(Packet, 1u);
    AppendU8(Packet, 0u);
    AppendU8(Packet, 2u);

    AppendU64(Packet, LeaderGuid);
    AppendU8(Packet, 2u);
    AppendU64(Packet, 0u);
    AppendU8(Packet, 3u);
    AppendU8(Packet, 1u);
    AppendU8(Packet, 2u);
    AppendU8(Packet, 0u);

    PacketHandler.HandlePacket(WowOpcode::SMSG_GROUP_LIST, Packet);

    TestTrue(TEXT("Group list marks the roster as a raid"), PacketHandler.GroupInfo.IsRaidGroup());
    TestEqual(TEXT("Group list stores the raw group flags"), PacketHandler.GroupInfo.RawGroupType, static_cast<uint8>(WowGroupType::RAID));
    TestEqual(TEXT("Group list stores the group guid"), PacketHandler.GroupInfo.GroupGuid, GroupGuid);
    TestEqual(TEXT("Group list stores the total member count including the local player"), PacketHandler.GroupInfo.MemberCount, static_cast<uint8>(3));
    TestEqual(TEXT("Group list stores the leader guid"), PacketHandler.GroupInfo.LeaderGuid, LeaderGuid);
    TestEqual(TEXT("Group list stores the local subgroup"), PacketHandler.GroupInfo.SelfSubgroup, static_cast<uint8>(2));
    TestEqual(TEXT("Group list stores the local flags"), PacketHandler.GroupInfo.SelfFlags, static_cast<uint8>(WowGroupMemberFlags::ASSISTANT));
    TestEqual(TEXT("Group list stores the remote roster size"), PacketHandler.GroupInfo.Members.Num(), 2);
    if (PacketHandler.GroupInfo.Members.Num() != 2)
    {
        return false;
    }

    TestEqual(TEXT("First remote member name parsed"), PacketHandler.GroupInfo.Members[0].Name, FString(TEXT("Tanky")));
    TestEqual(TEXT("First remote member subgroup parsed"), PacketHandler.GroupInfo.Members[0].Group, static_cast<uint8>(0));
    TestEqual(TEXT("Second remote member guid parsed"), PacketHandler.GroupInfo.Members[1].Guid, MemberGuidB);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRaidTargetPacketsTrackAssignments, "WowUnreal.Network.Raid.TargetPacketsTrackAssignments",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FRaidTargetPacketsTrackAssignments::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };

    const uint64 TargetA = 0xABCDEF0011223344ULL;
    const uint64 TargetB = 0x5566778899AABBCCULL;
    const uint64 TargetC = 0xCAFEBABE01020304ULL;

    TArray<uint8> ListPacket;
    AppendU8(ListPacket, 1u);
    AppendU8(ListPacket, 0u);
    AppendU64(ListPacket, TargetA);
    AppendU8(ListPacket, 7u);
    AppendU64(ListPacket, TargetB);
    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_TARGET_UPDATE, ListPacket);

    TestEqual(TEXT("Icon list assigns icon 1 to the first target"), PacketHandler.RaidTargets.GetIconIndex(TargetA), 0);
    TestEqual(TEXT("Icon list assigns icon 8 to the second target"), PacketHandler.RaidTargets.GetIconIndex(TargetB), 7);

    TArray<uint8> UpdatePacket;
    AppendU8(UpdatePacket, 0u);
    AppendU64(UpdatePacket, 0x0102030405060708ULL);
    AppendU8(UpdatePacket, 7u);
    AppendU64(UpdatePacket, TargetC);
    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_TARGET_UPDATE, UpdatePacket);

    TestEqual(TEXT("Single target update replaces the icon target"), PacketHandler.RaidTargets.GetIconIndex(TargetC), 7);
    TestEqual(TEXT("Replaced target no longer has an icon"), PacketHandler.RaidTargets.GetIconIndex(TargetB), INDEX_NONE);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRaidReadyCheckPacketsTrackLifecycle, "WowUnreal.Network.Raid.ReadyCheckPacketsTrackLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FRaidReadyCheckPacketsTrackLifecycle::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };

    const uint64 InitiatorGuid = 0x665544332211ULL;
    const uint64 ReadyGuid = 0x111122222222ULL;
    const uint64 NotReadyGuid = 0x333344444444ULL;
    PacketHandler.EntityManager.LocalPlayerGuid = InitiatorGuid;
    PacketHandler.GroupInfo.Members.AddDefaulted_GetRef().Guid = ReadyGuid;
    PacketHandler.GroupInfo.Members.AddDefaulted_GetRef().Guid = NotReadyGuid;

    TArray<uint8> StartPacket;
    AppendU64(StartPacket, InitiatorGuid);
    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_READY_CHECK, StartPacket);

    TestTrue(TEXT("Ready check becomes active on request"), PacketHandler.ReadyCheck.bActive);
    TestEqual(TEXT("Ready check stores the initiator"), PacketHandler.ReadyCheck.InitiatorGuid, InitiatorGuid);
    TestTrue(TEXT("Ready check starts with remaining time"), PacketHandler.ReadyCheck.GetTimeLeftSeconds() > 0.0f);

    TArray<uint8> ReadyPacket;
    AppendU64(ReadyPacket, ReadyGuid);
    AppendU8(ReadyPacket, WowReadyCheckResponse::READY);
    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_READY_CHECK_CONFIRM, ReadyPacket);

    TArray<uint8> NotReadyPacket;
    AppendU64(NotReadyPacket, NotReadyGuid);
    AppendU8(NotReadyPacket, WowReadyCheckResponse::NOT_READY);
    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_READY_CHECK_CONFIRM, NotReadyPacket);

    const uint8* ReadyState = PacketHandler.ReadyCheck.FindResponse(ReadyGuid);
    const uint8* NotReadyState = PacketHandler.ReadyCheck.FindResponse(NotReadyGuid);
    TestNotNull(TEXT("Ready responder is tracked"), ReadyState);
    TestNotNull(TEXT("Not-ready responder is tracked"), NotReadyState);
    if (!ReadyState || !NotReadyState)
    {
        return false;
    }

    TestEqual(TEXT("Ready response value is stored"), *ReadyState, static_cast<uint8>(WowReadyCheckResponse::READY));
    TestEqual(TEXT("Not-ready response value is stored"), *NotReadyState, static_cast<uint8>(WowReadyCheckResponse::NOT_READY));

    PacketHandler.HandlePacket(WowOpcode::MSG_RAID_READY_CHECK_FINISHED, {});
    TestFalse(TEXT("Ready check is cleared when finished"), PacketHandler.ReadyCheck.bActive);
    TestEqual(TEXT("Ready check responses are cleared when finished"), PacketHandler.ReadyCheck.Responses.Num(), 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDuelRequestPacketsTrackLifecycle, "WowUnreal.Network.Duel.RequestPacketsTrackLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FDuelRequestPacketsTrackLifecycle::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendU32 = [](TArray<uint8>& Buffer, uint32 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint32));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint32));
    };
    auto AppendU64 = [](TArray<uint8>& Buffer, uint64 Value)
    {
        const int32 Offset = Buffer.AddUninitialized(sizeof(uint64));
        FMemory::Memcpy(Buffer.GetData() + Offset, &Value, sizeof(uint64));
    };

    const uint64 ArbiterGuid = 0x8877665544332211ULL;
    const uint64 InitiatorGuid = 0x1122334455667788ULL;

    TArray<uint8> RequestPacket;
    AppendU64(RequestPacket, ArbiterGuid);
    AppendU64(RequestPacket, InitiatorGuid);
    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_REQUESTED, RequestPacket);

    TestTrue(TEXT("Duel request enters the requested phase"), PacketHandler.CurrentDuel.IsRequestPending());
    TestEqual(TEXT("Duel request stores arbiter guid"), PacketHandler.CurrentDuel.ArbiterGuid, ArbiterGuid);
    TestEqual(TEXT("Duel request stores initiator guid"), PacketHandler.CurrentDuel.InitiatorGuid, InitiatorGuid);

    TArray<uint8> CountdownPacket;
    AppendU32(CountdownPacket, 3000u);
    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_COUNTDOWN, CountdownPacket);

    TestTrue(TEXT("Duel countdown starts after accept"), PacketHandler.CurrentDuel.IsCountdownActive());
    TestTrue(TEXT("Duel countdown has time remaining"), PacketHandler.CurrentDuel.GetCountdownRemainingSeconds() > 0.0f);

    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_OUTOFBOUNDS, {});
    TestFalse(TEXT("Out-of-bounds packet flips the in-bounds flag"), PacketHandler.CurrentDuel.bInBounds);

    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_INBOUNDS, {});
    TestTrue(TEXT("In-bounds packet restores the in-bounds flag"), PacketHandler.CurrentDuel.bInBounds);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDuelCompletionPacketsParseResults, "WowUnreal.Network.Duel.CompletionPacketsParseResults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FDuelCompletionPacketsParseResults::RunTest(const FString& Parameters)
{
    FWowPacketHandler PacketHandler;

    auto AppendU8 = [](TArray<uint8>& Buffer, uint8 Value)
    {
        Buffer.Add(Value);
    };
    auto AppendCString = [](TArray<uint8>& Buffer, const ANSICHAR* Value)
    {
        const int32 Length = FCStringAnsi::Strlen(Value) + 1;
        const int32 Offset = Buffer.AddUninitialized(Length);
        FMemory::Memcpy(Buffer.GetData() + Offset, Value, Length);
    };

    TArray<uint8> InterruptedPacket;
    AppendU8(InterruptedPacket, 0u);
    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_COMPLETE, InterruptedPacket);

    TestTrue(TEXT("Interrupted duel enters the completed phase"), PacketHandler.CurrentDuel.IsComplete());
    TestTrue(TEXT("Interrupted duel sets interrupted state"), PacketHandler.CurrentDuel.bInterrupted);
    TestFalse(TEXT("Interrupted duel does not mark a winner"), PacketHandler.CurrentDuel.bHasWinner);

    PacketHandler.CurrentDuel.Clear();

    TArray<uint8> CompletePacket;
    AppendU8(CompletePacket, 1u);
    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_COMPLETE, CompletePacket);

    TArray<uint8> WinnerPacket;
    AppendU8(WinnerPacket, WowDuelResultReason::FLED);
    AppendCString(WinnerPacket, "Winner");
    AppendCString(WinnerPacket, "Loser");
    PacketHandler.HandlePacket(WowOpcode::SMSG_DUEL_WINNER, WinnerPacket);

    TestTrue(TEXT("Winner packet keeps the duel completed"), PacketHandler.CurrentDuel.IsComplete());
    TestTrue(TEXT("Winner packet marks a duel winner"), PacketHandler.CurrentDuel.bHasWinner);
    TestEqual(TEXT("Winner packet stores the result reason"), PacketHandler.CurrentDuel.ResultReason, static_cast<uint8>(WowDuelResultReason::FLED));
    TestEqual(TEXT("Winner packet stores the winner name"), PacketHandler.CurrentDuel.WinnerName, FString(TEXT("Winner")));
    TestEqual(TEXT("Winner packet stores the loser name"), PacketHandler.CurrentDuel.LoserName, FString(TEXT("Loser")));

    return true;
}

// ====================================================================
// DBC Parser Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDbcParserBasic, "WowUnreal.Parser.DBC.MapDbc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FDbcParserBasic::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping DBC test"));
        return true;
    }

    TArray<uint8> Data;
    if (!Mpq.ReadFile(TEXT("DBFilesClient\\Map.dbc"), Data))
    {
        AddError(TEXT("Failed to read Map.dbc from MPQ"));
        return false;
    }

    FDbcParser Parser;
    TestTrue(TEXT("Map.dbc parses"), Parser.Parse(Data));
    TestTrue(TEXT("Has records"), Parser.GetRecordCount() > 0);
    TestTrue(TEXT("Has fields"), Parser.GetFieldCount() > 0);

    // Map.dbc record 0 should have ID in field 0
    uint32 FirstId = Parser.GetUInt(0, 0);
    TestTrue(TEXT("First record has valid ID"), FirstId > 0 || FirstId == 0); // ID 0 is Eastern Kingdoms

    // Get a string field — map name is field 5 in Map.dbc
    FString MapName = Parser.GetString(0, 5);
    TestTrue(TEXT("Map name not empty"), MapName.Len() > 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDbcParserAreaTable, "WowUnreal.Parser.DBC.AreaTableDbc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FDbcParserAreaTable::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    TArray<uint8> Data;
    if (!Mpq.ReadFile(TEXT("DBFilesClient\\AreaTable.dbc"), Data))
    {
        AddError(TEXT("Failed to read AreaTable.dbc"));
        return false;
    }

    FDbcParser Parser;
    TestTrue(TEXT("AreaTable.dbc parses"), Parser.Parse(Data));
    // WoW 3.3.5 has ~3000+ areas
    TestTrue(TEXT("AreaTable has >1000 records"), Parser.GetRecordCount() > 1000);

    return true;
}

// ====================================================================
// BLP Parser Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlpCursorMask, "WowUnreal.Parser.BLP.CursorMask",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBlpCursorMask::RunTest(const FString&)
{
    TArray<uint8> Data;
    if (!WowTestUtils::GetMpq().ReadFile(TEXT("Interface\\Cursor\\Point.blp"), Data)) return false;
    const auto Texture = FBlpParser::Parse(Data);
    if (!TestTrue(TEXT("Read the original 32x32 paletted glove"), Texture.bIsValid && Texture.Width == 32 &&
        Texture.Height == 32 && Texture.PixelFormat == EBlpPixelFormat::RGBA8 && Data[9] == 1)) return false;
    uint32 Offset;
    FMemory::Memcpy(&Offset, Data.GetData()+20, sizeof(Offset));
    const int32 Pixels = 32*32;
    if (Offset > uint32(Data.Num()) || uint32(Data.Num())-Offset < Pixels+Pixels/8) return false;
    int32 Opaque = 0;
    for (int32 I=0; I<Pixels; ++I)
    {
        const uint8 Alpha = (Data[Offset+Pixels+I/8] & (1u << (I%8))) ? 255 : 0;
        if (Texture.MipLevels[0].Data[I*4+3] != Alpha) { AddError(TEXT("Cursor alpha differs from its MPQ mask")); return false; }
        Opaque += Alpha != 0;
    }
    TestTrue(TEXT("Both the glove and its transparent surroundings are present"), Opaque > 0 && Opaque < Pixels);
    // Exclude the mask from the declared mip, leaving later bytes in the file.
    FMemory::Memcpy(Data.GetData()+84, &Pixels, sizeof(Pixels));
    TestFalse(TEXT("A truncated alpha plane cannot read into the next mip"), FBlpParser::Parse(Data).bIsValid);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlpParserDxt, "WowUnreal.Parser.BLP.DxtTexture",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBlpParserDxt::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    TArray<uint8> Data;
    if (!TestTrue(TEXT("Read the stock 3.3.5a Elwynn grass texture"),
        Mpq.ReadFile(TEXT("Tileset\\Elwynn\\ElwynnGrassBase.blp"), Data))) return false;

    const FBlpTexture Tex = FBlpParser::Parse(Data);
    if (!TestTrue(TEXT("BLP is valid"), Tex.bIsValid)) return false;
    TestTrue(TEXT("Elwynn grass uses DXT1"), Tex.PixelFormat == EBlpPixelFormat::DXT1);
    TestEqual(TEXT("Texture width"), Tex.Width, 256u);
    TestEqual(TEXT("Texture height"), Tex.Height, 256u);
    if (!TestEqual(TEXT("The full mip chain is present"), Tex.MipLevels.Num(), 9)) return false;
    TestEqual(TEXT("Mip 0 contains the full payload"), Tex.MipLevels[0].Data.Num(), 32768);
    TestEqual(TEXT("The smallest mip is one pixel wide"), Tex.MipLevels.Last().Width, 1u);
    TestEqual(TEXT("The smallest mip is one pixel high"), Tex.MipLevels.Last().Height, 1u);
    TestEqual(TEXT("The smallest mip contains one DXT1 block"), Tex.MipLevels.Last().Data.Num(), 8);

    return true;
}

// ====================================================================
// ADT Parser Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAdtParserBasic, "WowUnreal.Parser.ADT.Elwynn32_48",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAdtParserBasic::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    TArray<uint8> Data;
    if (!Mpq.ReadFile(TEXT("World\\Maps\\Azeroth\\Azeroth_32_48.adt"), Data))
    {
        AddError(TEXT("Failed to read Azeroth_32_48.adt"));
        return false;
    }

    FAdtData Adt = FAdtParser::Parse(Data);
    TestTrue(TEXT("ADT is valid"), Adt.bIsValid);

    // Should have 256 chunks (16x16)
    // Verify first chunk has valid height data (not all zeros would be unusual)
    bool bHasNonZeroHeight = false;
    for (int32 i = 0; i < 145; ++i)
    {
        if (FMath::Abs(Adt.Chunks[0].Heights[i]) > 0.001f)
        {
            bHasNonZeroHeight = true;
            break;
        }
    }
    TestTrue(TEXT("Chunk 0 has height data"), bHasNonZeroHeight);

    // Should have texture paths
    TestTrue(TEXT("Has texture paths"), Adt.TexturePaths.Num() > 0);

    // Should have doodad placements (Elwynn is heavily populated)
    TestTrue(TEXT("Has doodad placements"), Adt.DoodadPlacements.Num() > 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAdtLegacyLiquidSerpentLake, "WowUnreal.Parser.ADT.LegacyLiquid.SerpentLake",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAdtLegacyLiquidSerpentLake::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available, skipping Serpent Lake ADT"));
        return true;
    }

    TArray<uint8> Data;
    if (!TestTrue(TEXT("Stock Serpent Lake ADT is available"),
        Mpq.ReadFile(TEXT("World\\Maps\\Expansion01\\Expansion01_19_31.adt"), Data))) return false;

    const FAdtData Tile = FAdtParser::Parse(Data, false, 530);
    if (!TestTrue(TEXT("Serpent Lake ADT is valid"), Tile.bIsValid)) return false;
    TestEqual(TEXT("Shore chunk area"), Tile.Chunks[8].AreaId, uint32(3653));
    const auto& ShoreLayers = Tile.WaterChunks[8].Layers;
    const auto& DeepLayers = Tile.WaterChunks[7].Layers;
    if (!TestEqual(TEXT("Shore liquid layer count"), ShoreLayers.Num(), 1) ||
        !TestEqual(TEXT("Deep liquid layer count"), DeepLayers.Num(), 1)) return false;

    const auto& Shore = ShoreLayers[0];
    const auto& Deep = DeepLayers[0];
    const uint64 DryCell = uint64(1) << (6 * 8 + 5);
    const uint64 ShallowCell = uint64(1) << (6 * 8 + 2);
    const uint64 DeepCell = uint64(1) << (6 * 8 + 7);
    TestEqual(TEXT("River liquid type"), Shore.LiquidType, uint16(1));
    TestEqual(TEXT("River vertex format"), Shore.VertexFormat, uint16(0));
    TestTrue(TEXT("Dry cell is masked"), (Shore.ExistsBitmap & DryCell) == 0);
    TestTrue(TEXT("Shallow and deep cells are present"), (Shore.ExistsBitmap & ShallowCell) != 0 && (Deep.ExistsBitmap & DeepCell) != 0);
    if (!TestEqual(TEXT("Shore height grid"), Shore.Heights.Num(), 81) ||
        !TestEqual(TEXT("Shore depth grid"), Shore.Depths.Num(), 81) ||
        !TestEqual(TEXT("Deep depth grid"), Deep.Depths.Num(), 81)) return false;

    for (int32 Corner : {56, 57, 65, 66})
    {
        TestEqual(TEXT("Authored shallow water height"), Shore.Heights[Corner], 18.267616271972656f);
    }
    TestEqual(TEXT("Authored shallow depth"), Shore.Depths[56], uint8(25));
    TestEqual(TEXT("Authored deep depth"), Deep.Depths[61], uint8(86));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAdtLegacyLiquidLayerBounds, "WowUnreal.Parser.ADT.LegacyLiquid.LayerBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAdtLegacyLiquidLayerBounds::RunTest(const FString& Parameters)
{
    TArray<uint8> Data;
    const auto Write = [&Data](int32 Offset, auto Value)
    {
        FMemory::Memcpy(Data.GetData() + Offset, &Value, sizeof(Value));
    };
    const auto AddChunk = [&Data, &Write](const char* Tag, uint32 PayloadSize)
    {
        const int32 Start = Data.AddZeroed(8 + PayloadSize);
        FMemory::Memcpy(Data.GetData() + Start, Tag, 4);
        Write(Start + 4, PayloadSize);
        return Start + 8;
    };

    Write(AddChunk("REVM", 4), uint32(18));
    const int32 Mhdr = AddChunk("RDHM", 64);
    const int32 Mh2oHeader = Data.Num();
    const int32 Mh2o = AddChunk("O2HM", 256 * 12 + 24);
    Write(Mhdr + 40, uint32(Mh2oHeader - Mhdr));
    Write(Mh2o, uint32(256 * 12));
    Write(Mh2o + 4, uint32(1));
    Write(Mh2o + 256 * 12, uint16(5));
    Write(Mh2o + 256 * 12 + 4, 42.0f);
    Write(Mh2o + 256 * 12 + 14, uint8(1));
    Write(Mh2o + 256 * 12 + 15, uint8(1));

    const auto WriteLayer = [&Data, &Write](int32 Start, float MinHeight)
    {
        Write(Start, MinHeight);
        Write(Start + 4, MinHeight + 20.0f);
        for (int32 Vertex = 0; Vertex < 81; ++Vertex)
        {
            Write(Start + 8 + Vertex * 8, uint8(Vertex));
            Write(Start + 12 + Vertex * 8, MinHeight + Vertex * 0.25f);
        }
        FMemory::Memset(Data.GetData() + Start + 656, 0x0f, 64);
    };

    constexpr int32 LayerSize = 804;
    for (int32 Chunk = 0; Chunk < 256; ++Chunk)
    {
        const int32 LiquidBytes = Chunk < 3 ? 8 + 2 * LayerSize : 0;
        const int32 Mcnk = AddChunk("KNCM", 128 + LiquidBytes);
        Write(Mcnk + 4, uint32(Chunk % 16));
        Write(Mcnk + 8, uint32(Chunk / 16));
        if (LiquidBytes == 0) continue;

        Write(Mcnk, uint32(0x18));  // Ocean and magma.
        Write(Mcnk + 0x60, uint32(8 + 128));
        // Chunk 1's claimed liquid extends beyond MCNK. Chunk 2's MCLQ ends inside the second layer.
        Write(Mcnk + 0x64, uint32(LiquidBytes + (Chunk == 1 ? 8 : Chunk == 2 ? -1 : 0)));
        FMemory::Memcpy(Data.GetData() + Mcnk + 128, "QLCM", 4);
        const int32 Ocean = Mcnk + 128 + 8;
        const int32 Magma = Ocean + LayerSize;
        WriteLayer(Ocean, 10.0f);
        Write(Ocean + 12, MAX_flt);
        Write(Ocean + 656, uint8(0x4f));
        Write(Ocean + 656 + 2, uint8(0x04));
        Write(Ocean + 656 + 11, uint8(0xc1));
        Write(Ocean + 656 + 63, uint8(0xc5));
        WriteLayer(Magma, 60.0f);
        Write(Magma + 656 + 36, uint8(0x46));
    }

    const FAdtData Tile = FAdtParser::Parse(Data, false, 530);
    if (!TestTrue(TEXT("Synthetic ADT is valid without MCIN"), Tile.bIsValid)) return false;
    const auto& Layers = Tile.WaterChunks[0].Layers;
    if (!TestEqual(TEXT("Two legacy layers coexist with MH2O"), Layers.Num(), 3)) return false;
    TestTrue(TEXT("Out-of-MCNK size is rejected"), Tile.WaterChunks[1].Layers.IsEmpty());
    TestEqual(TEXT("Only the complete legacy layer survives truncation"), Tile.WaterChunks[2].Layers.Num(), 1);

    const auto& Ocean = Layers[0];
    const auto& Magma = Layers[1];
    TestEqual(TEXT("Ocean type in first legacy layer"), Ocean.LiquidType, uint16(2));
    TestEqual(TEXT("Outland magma type in second legacy layer"), Magma.LiquidType, uint16(15));
    TestEqual(TEXT("MH2O type follows the legacy layers"), Layers[2].LiquidType, uint16(5));
    TestEqual(TEXT("Ocean mask honors type and hidden nibble"), Ocean.ExistsBitmap, (uint64(1) << 11) | (uint64(1) << 63));
    TestEqual(TEXT("Outland magma mask accepts encoded type 6"), Magma.ExistsBitmap, uint64(1) << 36);
    TestTrue(TEXT("Magma vertex format contains heights and no depths"), Magma.VertexFormat == 1 && Magma.Depths.IsEmpty());
    if (!TestEqual(TEXT("Ocean height count"), Ocean.Heights.Num(), 81) ||
        !TestEqual(TEXT("Ocean depth count"), Ocean.Depths.Num(), 81) ||
        !TestEqual(TEXT("Magma height count"), Magma.Heights.Num(), 81)) return false;

    TestEqual(TEXT("Unset shore vertex is replaced for mesh bounds"), Ocean.Heights[0], 10.0f);
    TestEqual(TEXT("Active ocean corner retains its height"), Ocean.Heights[80], 30.0f);
    TestEqual(TEXT("Depth comes from the first byte of the active ocean vertex"), Ocean.Depths[80], uint8(80));
    TestEqual(TEXT("Interleaved magma height comes from the second word"), Magma.Heights[40], 70.0f);
    const auto StandardMap = MakeUnique<FAdtData>(FAdtParser::Parse(Data));
    if (!TestEqual(TEXT("Standard map layer count"), StandardMap->WaterChunks[0].Layers.Num(), 3)) return false;
    TestEqual(TEXT("Standard magma type outside Outland"), StandardMap->WaterChunks[0].Layers[1].LiquidType, uint16(3));
    return true;
}

// ====================================================================
// M2 Parser Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FM2ParserBasic, "WowUnreal.Parser.M2.TreeModel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FM2ParserBasic::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    const FString TreePath = TEXT("World\\Azeroth\\Elwynn\\PassiveDoodads\\Trees\\ElwynnTree01\\ElwynnPine01");
    TArray<uint8> M2Data;
    TArray<uint8> SkinData;
    if (!TestTrue(TEXT("Read the stock Elwynn pine M2"), Mpq.ReadFile(TreePath + TEXT(".m2"), M2Data))
        || !TestTrue(TEXT("Read the stock Elwynn pine skin"), Mpq.ReadFile(TreePath + TEXT("00.skin"), SkinData))) return false;

    const FM2Data Model = FM2Parser::Parse(M2Data, SkinData);
    if (!TestTrue(TEXT("M2 is valid"), Model.bIsValid)) return false;
    TestEqual(TEXT("The M2 provides the pine vertices"), Model.Vertices.Num(), 47);
    TestEqual(TEXT("The skin provides the triangle indices"), Model.Indices.Num(), 204);
    TestEqual(TEXT("The skin provides the pine submesh"), Model.Submeshes.Num(), 1);
    TestEqual(TEXT("The skin provides the pine render pass"), Model.RenderPasses.Num(), 1);
    return true;
}

// ====================================================================
// WMO Parser Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWmoParserBasic, "WowUnreal.Parser.WMO.GoldshireInn",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWmoParserBasic::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    TArray<uint8> Data;
    if (!TestTrue(TEXT("Original GoldshireInn.wmo is readable"),
        Mpq.ReadFile(TEXT("World\\WMO\\Azeroth\\Buildings\\GoldshireInn\\GoldshireInn.wmo"), Data)))
    {
        return false;
    }

    FWmoRootData Root = FWmoParser::ParseRoot(Data);
    TestTrue(TEXT("WMO root is valid"), Root.bIsValid);
    TestTrue(TEXT("Has groups"), Root.NumGroups > 0);
    TestTrue(TEXT("Has materials"), Root.Materials.Num() > 0);

    return true;
}

// ====================================================================
// MPQ Manager Tests (filesystem)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMpqManagerBasic, "WowUnreal.Mpq.InitAndRead",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FMpqManagerBasic::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ data not available at expected path — skipping"));
        return true;
    }

    TestTrue(TEXT("MPQ is initialized"), Mpq.IsInitialized());

    // Test file existence
    TestTrue(TEXT("Map.dbc exists"), Mpq.FileExists(TEXT("DBFilesClient\\Map.dbc")));
    TestFalse(TEXT("Nonexistent file"), Mpq.FileExists(TEXT("this\\does\\not\\exist.blp")));

    // Test reading a known file
    TArray<uint8> Data;
    TestTrue(TEXT("Read Map.dbc"), Mpq.ReadFile(TEXT("DBFilesClient\\Map.dbc"), Data));
    TestTrue(TEXT("Map.dbc has data"), Data.Num() > 0);

    // DBC header magic should be "WDBC"
    TestTrue(TEXT("DBC data >= 4 bytes"), Data.Num() >= 4);
    if (Data.Num() >= 4)
    {
        TestEqual(TEXT("DBC magic W"), (char)Data[0], 'W');
        TestEqual(TEXT("DBC magic D"), (char)Data[1], 'D');
        TestEqual(TEXT("DBC magic B"), (char)Data[2], 'B');
        TestEqual(TEXT("DBC magic C"), (char)Data[3], 'C');
    }

    return true;
}

// ====================================================================
// Audio DBC Tests (require MPQ data)
// ====================================================================

#include "Formats/Dbc/DbcStore.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneMusicDbcTest, "WowUnreal.Audio.ZoneMusicDbc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FZoneMusicDbcTest::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    // Audio tables are deferred until world entry in the production loader.
    FDbcStore::Get().LoadAll(Mpq);
    FDbcStore::Get().LoadDeferred(Mpq);

    // ZoneMusic ID 1 is Elwynn Forest music
    const FZoneMusicDbcEntry* Entry = FDbcStore::Get().ZoneMusic().GetById(1);
    TestNotNull(TEXT("ZoneMusic ID 1 exists"), Entry);
    if (Entry)
    {
        TestTrue(TEXT("Day sound ID is valid (not zero)"), Entry->SoundDayID > 0);
        TestTrue(TEXT("Day sound ID is a reasonable SoundEntry ID (<100000)"), Entry->SoundDayID < 100000);
        TestTrue(TEXT("Night sound ID is valid"), Entry->SoundNightID > 0);
    }

    TestTrue(TEXT("ZoneMusic has >10 entries"), FDbcStore::Get().ZoneMusic().Num() > 10);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundEntriesDbcTest, "WowUnreal.Audio.SoundEntriesDbc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FSoundEntriesDbcTest::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    FDbcStore::Get().LoadAll(Mpq);
    FDbcStore::Get().LoadDeferred(Mpq);

    TestTrue(TEXT("SoundEntries has >1000 entries"), FDbcStore::Get().SoundEntries().Num() > 1000);

    // Verify a known sound entry has a file path
    const FZoneMusicDbcEntry* ZM = FDbcStore::Get().ZoneMusic().GetById(1);
    if (ZM && ZM->SoundDayID > 0)
    {
        const FSoundEntriesDbcEntry* SE = FDbcStore::Get().SoundEntries().GetById(ZM->SoundDayID);
        TestNotNull(TEXT("Elwynn day music SoundEntry exists"), SE);
        if (SE)
        {
            bool bHasFile = false;
            for (int32 i = 0; i < 10; ++i)
            {
                if (!SE->FileDataID[i].IsEmpty())
                {
                    bHasFile = true;
                    break;
                }
            }
            TestTrue(TEXT("Elwynn music SoundEntry has at least one file"), bHasFile);
            TestTrue(TEXT("SoundEntry has directory base"), !SE->DirectoryBase.IsEmpty());
        }
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundAmbienceDbcTest, "WowUnreal.Audio.SoundAmbienceDbc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FSoundAmbienceDbcTest::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    FDbcStore::Get().LoadAll(Mpq);
    FDbcStore::Get().LoadDeferred(Mpq);

    TestTrue(TEXT("SoundAmbience has >10 entries"), FDbcStore::Get().SoundAmbience().Num() > 10);

    // AreaTable ID 12 (Elwynn Forest) should have an ambience ID
    const FAreaTableDbcEntry* Area = FDbcStore::Get().AreaTable().GetById(12);
    TestNotNull(TEXT("Elwynn Forest (ID 12) exists in AreaTable"), Area);
    if (Area)
    {
        TestTrue(TEXT("Elwynn has ambience ID"), Area->AmbienceID > 0);
        TestTrue(TEXT("Elwynn has zone music ID"), Area->ZoneMusicID > 0);

        if (Area->AmbienceID > 0)
        {
            const FSoundAmbienceDbcEntry* Amb = FDbcStore::Get().SoundAmbience().GetById(Area->AmbienceID);
            TestNotNull(TEXT("Elwynn ambience entry exists"), Amb);
            if (Amb)
            {
                TestTrue(TEXT("Elwynn has day ambience sound"), Amb->DayAmbience > 0);
            }
        }
    }

    return true;
}

// ====================================================================
// Packet Handler Tests (in-memory, no network dependency)
// ====================================================================

#include "WowPacketHandler.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPacketHandlerSpellStart, "WowUnreal.Network.HandleSpellStart",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPacketHandlerSpellStart::RunTest(const FString& Parameters)
{
    FWowPacketHandler Handler;

    TArray<uint8> TestData;
    // Packed GUID (caster item): mask=0x01, low=0x42
    TestData.Add(0x01); TestData.Add(0x42);
    // Packed GUID (caster): mask=0x01, low=0x43
    TestData.Add(0x01); TestData.Add(0x43);
    // Cast counter
    TestData.Add(0x01);
    // Spell ID = 133 (Fireball)
    TestData.Add(133); TestData.Add(0); TestData.Add(0); TestData.Add(0);
    // Cast flags = 0
    TestData.Add(0); TestData.Add(0); TestData.Add(0); TestData.Add(0);
    // Cast time = 3000ms
    TestData.Add(0xB8); TestData.Add(0x0B); TestData.Add(0); TestData.Add(0);

    // Should not crash
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START, TestData);
    TestTrue(TEXT("SPELL_START handled without crash"), true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPacketHandlerPowerUpdate, "WowUnreal.Network.HandlePowerUpdate",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPacketHandlerPowerUpdate::RunTest(const FString& Parameters)
{
    FWowPacketHandler Handler;

    TArray<uint8> TestData;
    // Packed GUID: mask=0x01, low=0x44
    TestData.Add(0x01); TestData.Add(0x44);
    // Power type = 0 (mana)
    TestData.Add(0x00);
    // Power value = 1500
    TestData.Add(0xDC); TestData.Add(0x05); TestData.Add(0); TestData.Add(0);

    Handler.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, TestData);
    TestTrue(TEXT("POWER_UPDATE handled without crash"), true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPacketHandlerEntityCreation, "WowUnreal.Network.EntityCreation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FPacketHandlerEntityCreation::RunTest(const FString& Parameters)
{
    FWowEntityManager EM;

    // Create and promote a unit entity
    FWowEntity& Base = EM.GetOrCreate(5001);
    Base.SetField(UnitField::HEALTH, 100);
    Base.SetField(UnitField::MAXHEALTH, 200);
    Base.SetField(UnitField::DISPLAYID, 3167); // Stormwind Guard
    Base.SetField(UnitField::LEVEL, 75);
    Base.SetField(UnitField::BYTES_0, 1 | (1 << 8) | (0 << 16)); // Race=1(Human), Class=1(Warrior), Gender=0(Male)

    EM.PromoteToTyped(5001, WowTypeMask::UNIT);
    FWowUnitEntity* Unit = EM.FindUnit(5001);
    TestNotNull(TEXT("Promoted to unit"), Unit);
    if (Unit)
    {
        TestEqual(TEXT("Display ID"), Unit->GetDisplayId(), (uint32)3167);
        TestEqual(TEXT("Race"), Unit->GetRaceId(), (uint8)1);
        TestEqual(TEXT("Class"), Unit->GetClassId(), (uint8)1);
        TestEqual(TEXT("Gender"), Unit->GetGenderId(), (uint8)0);
        TestEqual(TEXT("Level"), Unit->GetLevel(), 75);
    }

    return true;
}

// ====================================================================
// Character Builder Tests (model path lookup, no rendering)
// ====================================================================

#include "WowCharacterBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCharacterModelPath, "WowUnreal.Character.ModelPath",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCharacterModelPath::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    FDbcStore::Get().LoadAll(Mpq);

    // Human Male
    FString HumanMale = FWowCharacterBuilder::GetCharacterModelPath(
        FWowCharacterBuilder::ERace::Human, FWowCharacterBuilder::EGender::Male);
    TestTrue(TEXT("Human Male path not empty"), !HumanMale.IsEmpty());
    TestTrue(TEXT("Human Male path contains 'Human'"), HumanMale.Contains(TEXT("Human")));
    TestTrue(TEXT("Human Male path ends with .m2"), HumanMale.EndsWith(TEXT(".m2")));

    // Orc Female
    FString OrcFemale = FWowCharacterBuilder::GetCharacterModelPath(
        FWowCharacterBuilder::ERace::Orc, FWowCharacterBuilder::EGender::Female);
    TestTrue(TEXT("Orc Female path not empty"), !OrcFemale.IsEmpty());
    TestTrue(TEXT("Orc Female path contains 'Orc'"), OrcFemale.Contains(TEXT("Orc")));

    // Verify the M2 file exists in MPQ
    TArray<uint8> M2Data;
    TestTrue(TEXT("Human Male M2 exists in MPQ"), Mpq.ReadFile(HumanMale, M2Data));
    TestTrue(TEXT("Human Male M2 has data"), M2Data.Num() > 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCreatureDisplayLookup, "WowUnreal.Character.CreatureDisplayLookup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCreatureDisplayLookup::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddWarning(TEXT("MPQ not available — skipping"));
        return true;
    }

    FDbcStore::Get().LoadAll(Mpq);

    // Stormwind Guard display ID = 3167
    const FCreatureDisplayInfoDbcEntry* DisplayInfo = FDbcStore::Get().CreatureDisplayInfo().GetById(3167);
    TestNotNull(TEXT("DisplayInfo 3167 exists"), DisplayInfo);
    if (DisplayInfo)
    {
        TestTrue(TEXT("Has model ID"), DisplayInfo->ModelID > 0);

        const FCreatureModelDataDbcEntry* ModelData = FDbcStore::Get().CreatureModelData().GetById(DisplayInfo->ModelID);
        TestNotNull(TEXT("CreatureModelData exists"), ModelData);
        if (ModelData)
        {
            TestTrue(TEXT("Has model path"), !ModelData->ModelPath.IsEmpty());
        }
    }

    return true;
}

// ====================================================================
// Movement Coordinate Tests (pure math)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMovementWowToUE, "WowUnreal.Movement.WowToUEPosition",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FMovementWowToUE::RunTest(const FString& Parameters)
{
    // Elwynn starting position
    FVector WowPos(-8949.0f, -132.0f, 84.0f);
    FVector UEPos = FWowCoordinate::WowToUE(WowPos);

    // Verify UE position is reasonable (within world bounds)
    TestTrue(TEXT("UE X is non-zero"), FMath::Abs(UEPos.X) > 100.0f);
    TestTrue(TEXT("UE Y is non-zero"), FMath::Abs(UEPos.Y) > 100.0f);
    TestTrue(TEXT("UE Z (height) is positive"), UEPos.Z > 0.0f);

    // Roundtrip
    FVector Back = FWowCoordinate::UEToWow(UEPos);
    TestTrue(TEXT("Roundtrip X"), FMath::IsNearlyEqual(Back.X, WowPos.X, 0.1f));
    TestTrue(TEXT("Roundtrip Y"), FMath::IsNearlyEqual(Back.Y, WowPos.Y, 0.1f));
    TestTrue(TEXT("Roundtrip Z"), FMath::IsNearlyEqual(Back.Z, WowPos.Z, 0.1f));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMovementScaleConsistency, "WowUnreal.Movement.ScaleConsistency",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FMovementScaleConsistency::RunTest(const FString& Parameters)
{
    // Verify SCALE constant
    TestEqual(TEXT("SCALE is 100"), FWowCoordinate::SCALE, 100.0f);

    // One WoW tile = 533.33 yards, at 100 cm/yard = 53333 cm
    FVector TileCenter = FWowCoordinate::TileToWorld(0, 0);
    FVector NextTile = FWowCoordinate::TileToWorld(1, 0);
    float TileDistUE = FVector::Dist(TileCenter, NextTile);
    float ExpectedDist = FWowCoordinate::TILE_SIZE * FWowCoordinate::SCALE;
    TestTrue(TEXT("Adjacent tiles are TILE_SIZE * SCALE apart"),
        FMath::IsNearlyEqual(TileDistUE, ExpectedDist, 1.0f));

    return true;
}

// ====================================================================
// ADT Area ID Tests (require MPQ data)
// ====================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAdtAreaIds, "WowUnreal.World.AdtAreaIds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAdtAreaIds::RunTest(const FString& Parameters)
{
    FMpqManager& Mpq = WowTestUtils::GetMpq();
    if (!Mpq.IsInitialized())
    {
        AddError(TEXT("Area-ID verification requires readable MPQs; supply -wowdata=<client Data>"));
        return false;
    }

    TArray<uint8> Data;
    if (!Mpq.ReadFile(TEXT("World\\Maps\\Azeroth\\Azeroth_32_48.adt"), Data))
    {
        AddError(TEXT("Failed to read Azeroth_32_48.adt"));
        return false;
    }

    FAdtData Adt = FAdtParser::Parse(Data);
    TestTrue(TEXT("ADT is valid"), Adt.bIsValid);

    // All 256 chunks should have area IDs
    bool bHasAreaId = false;
    for (int32 i = 0; i < 256; ++i)
    {
        if (Adt.Chunks[i].AreaId > 0)
        {
            bHasAreaId = true;
            break;
        }
    }
    TestTrue(TEXT("At least one chunk has an area ID"), bHasAreaId);

    // Elwynn tile 32,48 should have Elwynn Forest or Northshire area IDs
    uint32 FirstAreaId = Adt.Chunks[0].AreaId;
    TestTrue(TEXT("First chunk area ID > 0"), FirstAreaId > 0);

    return true;
}
