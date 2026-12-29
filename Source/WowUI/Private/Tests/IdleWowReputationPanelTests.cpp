#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudReputationGroups, "WowUnreal.Hud.ReputationGroups",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudReputationGroups::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original faction table"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto Find = [&](uint32 Id)
    {
        return Dbc.Factions().FindByPredicate([Id](const auto& Row) { return Row.Id == Id; });
    };
    const auto* Stormwind = Find(72);
    const auto* Alliance = Find(469);
    if (!TestNotNull(TEXT("Find Alliance"), Alliance) || uint32(Alliance->Index) >= 128) return false;
    const auto* Ironforge = Find(47);
    const auto* Vanguard = Find(1037);
    const auto* Valiance = Find(1050);
    if (!TestNotNull(TEXT("Find Stormwind"), Stormwind) || !TestNotNull(TEXT("Find Ironforge"), Ironforge) ||
        !TestNotNull(TEXT("Find Alliance Vanguard"), Vanguard) || !TestNotNull(TEXT("Find Valiance Expedition"), Valiance)) return false;
    if (!TestEqual(TEXT("Stormwind's original category is Alliance"), Stormwind->Parent, 469u) ||
        !TestEqual(TEXT("Valiance's original parent is the Alliance Vanguard"), Valiance->Parent, Vanguard->Id) ||
        !TestNotNull(TEXT("The original category table retains the broader parent"), Find(Vanguard->Parent))) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the isolated Lua VM"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    auto& Entities = *Context.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, (1u << 24) | (1u << 8) | 1u);
    auto& Packets = Connection->PacketHandler;
    TArray<uint8> Initial;
    Initial.SetNumZeroed(4 + 128 * 5);
    Initial[0] = 128;
    Initial[4 + Stormwind->Index * 5] = 0x11;
    Initial[4 + Ironforge->Index * 5] = 0x31;
    Initial[4 + Alliance->Index * 5] = 0x19;
    Initial[4 + Vanguard->Index * 5] = 0x89;
    Initial[4 + Valiance->Index * 5] = 0x01;
    Packets.HandlePacket(0x0122, Initial);
    TestTrue(TEXT("GetText resolves gender and count before the base standing label"), Lua.ExecuteString(TEXT(R"lua(
        QALabel='base'
        QALabel_FEMALE='female'
        QALabel_P1='plural'
        QALabel_P1_FEMALE='female plural'
        assert(GetText('QALabel',2,1)=='base' and GetText('QALabel',3,1)=='female')
        assert(GetText('QALabel',3,2)=='female plural')
        QALabel_P1_FEMALE=nil
        assert(GetText('QALabel',3,2)=='plural')
        QALabel_P1=nil
        assert(GetText('QALabel',3)=='female' and GetText('QALabel',2)=='base')
        assert(GetText('QAUnknownStanding')=='' and not pcall(GetText))
    )lua")));
    if (!Lua.ExecuteString(FString::Printf(TEXT("QARoot=%u"), Vanguard->Parent))) return false;
    if (!TestTrue(TEXT("The visible list groups factions, nests headers and starts with Inactive closed"), Lua.ExecuteString(TEXT(R"lua(
        FACTION_OTHER='Other'; FACTION_INACTIVE='Inactive'
        function QARow(id)
            local found
            for i=1,GetNumFactions() do
                if select(14,GetFactionInfo(i))==id then assert(not found,'duplicate faction'); found=i end
            end
            return found
        end
        function QAName(name)
            for i=1,GetNumFactions() do if GetFactionInfo(i)==name then return i end end
        end
        QAEvents=0
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:RegisterEvent('UPDATE_FACTION')
        listener:SetScript('OnEvent',function() QAEvents=QAEvents+1 end)
        local alliance,stormwind=assert(QARow(469)),assert(QARow(72))
        assert(alliance<stormwind and select(9,GetFactionInfo(alliance))==1 and not select(11,GetFactionInfo(alliance)))
        assert(not select(7,GetFactionInfo(stormwind)) and select(13,GetFactionInfo(stormwind))==1)
        local root,vanguard,valiance=assert(QARow(QARoot)),assert(QARow(1037)),assert(QARow(1050))
        assert(root<vanguard and vanguard<valiance and select(9,GetFactionInfo(vanguard))==1)
        assert(select(11,GetFactionInfo(vanguard))==1 and select(13,GetFactionInfo(vanguard))==1 and select(13,GetFactionInfo(valiance))==1)
        assert(select(10,GetFactionInfo(assert(QAName('Inactive'))))==1 and not QARow(47))
        assert(select('#',GetWatchedFactionInfo())==5 and not GetWatchedFactionInfo())
        SetSelectedFaction(valiance)
        CollapseFactionHeader(vanguard)
        assert(not QARow(1050) and GetSelectedFaction()==0)
        CollapseFactionHeader(assert(QARow(QARoot)))
        assert(not QARow(1037))
        ExpandFactionHeader(assert(QARow(QARoot)))
        assert(QARow(1037) and not QARow(1050))
        ExpandFactionHeader(assert(QARow(1037)))
        assert(GetSelectedFaction()==QARow(1050))
        ExpandFactionHeader(assert(QAName('Inactive')))
        assert(IsFactionInactive(assert(QARow(47))))
        SetFactionActive(assert(QARow(47)))
        assert(QARow(47)>QARow(469) and not IsFactionInactive(QARow(47)) and not QAName('Inactive'))
    )lua")))) return false;

    Player.SetField(PlayerField::WATCHED_FACTION_INDEX, Stormwind->Index);
    WowLuaApi::UpdateWatchedFaction(Lua.GetState());
    TestTrue(TEXT("A field update publishes once and a watched faction may be hidden by a header"), Lua.ExecuteString(TEXT(R"lua(
        assert(QAEvents==7 and GetWatchedFactionInfo()=='Stormwind')
        assert(select(12,GetFactionInfo(QARow(72)))==1)
        SetSelectedFaction(QARow(72))
        CollapseFactionHeader(QARow(469))
        assert(not QARow(72) and GetSelectedFaction()==0 and GetWatchedFactionInfo()=='Stormwind')
        ExpandFactionHeader(QARow(469))
        assert(GetSelectedFaction()==QARow(72))
        CollapseAllFactionHeaders()
        assert(not QARow(72) and not QARow(1050))
        ExpandAllFactionHeaders()
        assert(GetSelectedFaction()==QARow(72) and QARow(1050))
    )lua")));
    WowLuaApi::UpdateWatchedFaction(Lua.GetState());
    TestTrue(TEXT("Replaying the same watched field does not publish again"), Lua.ExecuteString(TEXT("assert(QAEvents==11)")));

    TArray<uint8> AtWar = {uint8(Valiance->Index), 0, 0, 0, 0x03};
    Packets.HandlePacket(0x0313, AtWar);
    TestTrue(TEXT("Server at-war update reads bit 1"), Lua.ExecuteString(TEXT("assert(select(7,GetFactionInfo(QARow(1050)))==1)")));
    AtWar[4] = 0x01;
    Packets.HandlePacket(0x0313, AtWar);
    TestTrue(TEXT("An unrelated flag does not turn a faction at war"), Lua.ExecuteString(TEXT("assert(not select(7,GetFactionInfo(QARow(1050))))")));
    Packets.HandlePacket(0x0122, {0, 0, 0});
    TestTrue(TEXT("A truncated initialization retains the previous state"), Lua.ExecuteString(TEXT("assert(QARow(72) and QARow(1050))")));
    const auto StandingPacket = [](const TArray<TPair<int32, int32>>& Changes)
    {
        TArray<uint8> Data;
        Data.SetNumZeroed(5); // Bonus float and show-effect byte.
        const auto Append = [&Data](uint32 Value) { Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Append(Changes.Num());
        for (const auto& Change : Changes)
        {
            Append(Change.Key);
            Append(Change.Value);
        }
        return Data;
    };
    const int32 StormwindBase = Stormwind->BaseFor(1, 1);
    const int32 IronforgeBase = Ironforge->BaseFor(1, 1);
    const int32 ValianceBase = Valiance->BaseFor(1, 1);
    TestTrue(TEXT("The Human Stormwind base distinguishes the absolute rank from the wire offset"), StormwindBase > 0);
    auto& StormwindRep = Packets.Reputations[Stormwind->Index];
    auto& IronforgeRep = Packets.Reputations[Ironforge->Index];
    auto& ValianceRep = Packets.Reputations[Valiance->Index];
    StormwindRep = {-3000 - StormwindBase, 0x21}; // Visible and inactive, at the Unfriendly boundary.
    IronforgeRep = {0, 0x04}; // Hidden by the client table.
    ValianceRep = {-3000 - ValianceBase, 0x18}; // Structural header and peace forced.
    Packets.HandlePacket(0x0124, StandingPacket({
        {Stormwind->Index, -3001 - StormwindBase},
        {Ironforge->Index, -3001 - IronforgeBase},
        {128, 42000},
        {Valiance->Index, -3001 - ValianceBase},
    }));
    TestEqual(TEXT("Entering Hostile sets At War and preserves unrelated flags"), StormwindRep.Flags, uint8(0x23));
    TestEqual(TEXT("Hidden remains hidden even though the hostility flag is derived"), IronforgeRep.Flags, uint8(0x06));
    TestEqual(TEXT("12340 discovers a header and derives hostility despite the manual peace restriction"), ValianceRep.Flags, uint8(0x1B));
    TestEqual(TEXT("The record after an invalid index still receives its signed standing"), ValianceRep.Standing, -3001 - ValianceBase);
    TestTrue(TEXT("The reputation panel reads the newly hostile At War flag"), Lua.ExecuteString(TEXT("assert(select(7,GetFactionInfo(QARow(72)))==1)")));

    Packets.HandlePacket(0x0124, StandingPacket({{Stormwind->Index, -3000 - StormwindBase}}));
    TestEqual(TEXT("The exact Unfriendly boundary clears At War using DBC base reputation"), StormwindRep.Flags, uint8(0x21));
    TestTrue(TEXT("The reputation panel clears its At War flag"), Lua.ExecuteString(TEXT("assert(not select(7,GetFactionInfo(QARow(72))))")));
    StormwindRep = {50 - StormwindBase, 0x23}; // Manual At War at Neutral.
    Packets.HandlePacket(0x0124, StandingPacket({{Stormwind->Index, 500 - StormwindBase}}));
    TestEqual(TEXT("A gain within the same rank preserves manual At War"), StormwindRep.Flags, uint8(0x23));
    Packets.HandlePacket(0x0124, StandingPacket({{Stormwind->Index, 3000 - StormwindBase}}));
    TestEqual(TEXT("A promotion above Unfriendly also clears At War in 12340"), StormwindRep.Flags, uint8(0x21));

    IronforgeRep = {0, 0};
    Packets.HandlePacket(0x0124, StandingPacket({{Ironforge->Index, 100}}));
    TestEqual(TEXT("An ordinary undiscovered faction becomes visible from a standing update alone"), IronforgeRep.Flags, uint8(0x01));
    auto Truncated = StandingPacket({{Stormwind->Index, -5000 - StormwindBase}, {Ironforge->Index, 101}});
    Truncated.SetNum(Truncated.Num() - 1);
    Packets.HandlePacket(0x0124, Truncated);
    TestEqual(TEXT("A truncated batch cannot partially change the standing"), StormwindRep.Standing, 3000 - StormwindBase);
    TestEqual(TEXT("A truncated batch cannot partially change the flags"), StormwindRep.Flags, uint8(0x21));

    Packets.HandlePacket(0x0122, {0, 0, 0, 0});
    return TestTrue(TEXT("An empty reinitialization clears stale rows"), Lua.ExecuteString(TEXT("assert(GetNumFactions()==0 and GetSelectedFaction()==0)")));
}
#endif
