#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudHiddenPetStable, "WowUnreal.Hud.HiddenPetStable",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudHiddenPetStable::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    TArray<uint8> Globals, StableLua;
    if (!TestTrue(TEXT("Read stock PetStable.lua without replacing its event handler"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), Globals) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\PetStable.lua"), StableLua))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize() || !Lua.ExecuteBuffer(Globals, TEXT("GlobalStrings.lua")) || !Lua.ExecuteBuffer(StableLua, TEXT("PetStable.lua"))) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    uint64 ModelGuid = 0;
    Frames.OnUnitModel = [&](int64, uint64 Guid) { ModelGuid = Guid; };

    if (!TestTrue(TEXT("Create the stock handler's widgets, with the window hidden"), Lua.ExecuteString(TEXT(R"LUA(
        local frame=CreateFrame('Frame','PetStableFrame',UIParent)
        PetStableFramePortrait=frame:CreateTexture('PetStableFramePortrait')
        PetStableLevelText=frame:CreateFontString('PetStableLevelText')
        PetStableModel=CreateFrame('PlayerModel','PetStableModel',frame)
        PetStableCurrentPet=CreateFrame('CheckButton','PetStableCurrentPet',frame)
        PetStablePetInfo=CreateFrame('Frame','PetStablePetInfo',frame)
        PetStablePurchaseButton=CreateFrame('Button','PetStablePurchaseButton',frame)
        PetStableCostLabel=frame:CreateFontString('PetStableCostLabel')
        PetStableCostMoneyFrame=CreateFrame('Frame','PetStableCostMoneyFrame',frame)
        PetStableSlotText=frame:CreateFontString('PetStableSlotText')
        GameTooltip=CreateFrame('GameTooltip','GameTooltip',UIParent)
        for slot=1,NUM_PET_STABLE_SLOTS do
            local name='PetStableStabledPet'..slot
            CreateFrame('CheckButton',name,frame):CreateTexture(name..'Background')
        end
        function SetItemButtonTexture(button,texture) button.testTexture=texture end
        function MoneyFrame_Update(_,cost) PetStableTestCost=cost end
        function BuildListString(...) return table.concat({...}, ', ') end
        PetStable_OnLoad(frame)
        frame:SetScript('OnEvent',PetStable_OnEvent)
        frame:Hide()
    )LUA")))) return false;
    Events.FireEvent(TEXT("UNIT_PET"), {TEXT("player")});
    TestTrue(TEXT("The real closed handler finishes instead of trying to open the panel"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not PetStableFrame:IsShown() and not PetStablePurchaseButton:IsShown())
        assert(GetSelectedStablePet()==-1 and GetNumStablePets()==0 and GetNumStableSlots()==0 and not IsAtStableMaster())
        assert(PetStableTestCost==500 and GetNextStableSlotCost()==500)
        local icon,name,level=GetStablePetInfo(0); assert(not icon and not name and level==0)
    )LUA")));

    constexpr uint64 PlayerGuid = 1, PetGuid = 2;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 3u << 8); // Hunter.
    Player.SetField(UnitField::SUMMON, uint32(PetGuid));
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Pet.Entry = 299;
    Pet.SetField(UnitField::CREATEDBY, uint32(PlayerGuid));
    Pet.SetField(UnitField::SUMMONEDBY, uint32(PlayerGuid));
    Pet.SetField(UnitField::PETNUMBER, 123);
    Pet.SetField(UnitField::LEVEL, 12);
    Pet.SetField(UnitField::BYTES_2, 3u << 16);
    Pet.SetField(UnitField::PET_EXPERIENCE, 76);
    Pet.SetField(UnitField::PET_NEXT_LEVEL_XP, 180);
    Pet.SetField(UnitField::POWER5, 332999);
    Packets.CreatureFamilies.Add(Pet.Entry, 1); // Wolf.
    Packets.CreatureNameCache.Add(Pet.Entry, TEXT("Companion"));
    Events.FireEvent(TEXT("UNIT_PET"), {TEXT("player")});
    TestTrue(TEXT("An actual hunter pet can refresh the slot zero paperdoll while the stable stays closed"), ModelGuid == PetGuid && Lua.ExecuteString(TEXT(R"LUA(
        assert(not PetStableFrame:IsShown() and not IsAtStableMaster() and GetNumStableSlots()==0)
        assert(GetSelectedStablePet()==0 and GetPetIcon() and GetPetTalentTree() and GetPetFoodTypes())
        assert(PetStableCurrentPet.testTexture==GetPetIcon())
        local xp,nextXP=GetPetExperience(); assert(xp==76 and nextXP==180)
        local happiness,damage=GetPetHappiness(); assert(happiness==1 and damage==75)
        assert(PetCanBeAbandoned()==1 and PetCanBeRenamed()==1)
    )LUA")));
    Pet.SetField(UnitField::POWER5, 333000);
    TestTrue(TEXT("The first inclusive DBC threshold makes the hunter pet content"), Lua.ExecuteString(TEXT(
        "local happiness,damage=GetPetHappiness(); assert(happiness==2 and damage==100)")));
    Pet.SetField(UnitField::POWER5, 666000);
    TestTrue(TEXT("The second inclusive DBC threshold uses the happy damage multiplier"), Lua.ExecuteString(TEXT(
        "local happiness,damage=GetPetHappiness(); assert(happiness==3 and damage==125)")));

    Player.SetField(UnitField::BYTES_0, 9u << 8); // Warlock, with its actual summon kept in the owner slot.
    Player.SetField(PlayerField::PET_SPELL_POWER, 47);
    Pet.Entry = 416; // Imp; old values deliberately remain to prove the Hunter-only data does not leak.
    Pet.SetField(UnitField::BYTES_2, 0);
    Events.FireEvent(TEXT("UNIT_PET"), {TEXT("player")});
    TestTrue(TEXT("Warlock summons expose spell power but cannot show hunter happiness or XP"), Lua.ExecuteString(TEXT(R"LUA(
        local xp,nextXP=GetPetExperience(); assert(xp==0 and nextXP==0)
        local happiness,damage=GetPetHappiness(); assert(happiness==nil and damage==100)
        assert(GetPetSpellBonusDamage()==47 and not PetCanBeAbandoned() and not PetCanBeRenamed())
        assert(GetSelectedStablePet()==-1 and not PetStableFrame:IsShown() and not PetStableCurrentPet:IsEnabled())
    )LUA")));
    Entities.Clear();
    Events.FireEvent(TEXT("UNIT_PET"), {TEXT("player")});
    TestTrue(TEXT("Logout leaves no remembered pet selection and no stable purchase controls"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not PetStableFrame:IsShown() and not PetStablePurchaseButton:IsShown() and not PetStableModel:IsShown())
        assert(GetSelectedStablePet()==-1 and not GetPetIcon() and not GetPetTalentTree() and select('#',GetPetFoodTypes())==0)
    )LUA")));

    TestTrue(TEXT("Listen to pet learning spell and ability notices in normal system chat"), Lua.ExecuteString(TEXT(R"LUA(
        PetNoticeMessages={}
        local watch=CreateFrame('Frame')
        watch:RegisterEvent('CHAT_MSG_SYSTEM')
        watch:SetScript('OnEvent',function(_,_,text) PetNoticeMessages[#PetNoticeMessages+1]=text end)
    )LUA")));
    Packets.PetActionBar.KnownSpells = {3110};
    int32 ValidNotices = 0;
    Packets.OnPetSpellNotice.AddLambda([&](uint32 Id, bool bLearned)
    {
        ++ValidNotices;
        Events.FirePetSpellNotice(Id, bLearned);
    });
    Packets.HandlePacket(WowOpcode::SMSG_PET_LEARNED_SPELL, {0x26, 0x0c, 0});
    Packets.HandlePacket(WowOpcode::SMSG_PET_LEARNED_SPELL, {0x26, 0x0c, 0, 0, 0});
    Packets.HandlePacket(WowOpcode::SMSG_PET_UNLEARNED_SPELL, {0, 0, 0, 0});
    TestEqual(TEXT("Truncated, trailing and zero-ID spell notices do not publish"), ValidNotices, 0);
    Packets.HandlePacket(WowOpcode::SMSG_PET_LEARNED_SPELL, {0x26, 0x0c, 0, 0}); // Firebolt (Rank 1).
    Packets.HandlePacket(WowOpcode::SMSG_PET_LEARNED_SPELL, {0x8c, 0x4c, 0, 0}); // Boar's Speed, an ability.
    Packets.HandlePacket(WowOpcode::SMSG_PET_UNLEARNED_SPELL, {0x26, 0x0c, 0, 0});
    TestTrue(TEXT("Exact notices display the original rank and passive label while the authoritative pet list stays intact"),
        ValidNotices == 3 && Packets.PetActionBar.KnownSpells.Num() == 1 && Packets.PetActionBar.KnownSpells[0] == 3110 &&
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#PetNoticeMessages==3)
            assert(PetNoticeMessages[1]=='Your pet has learned a new spell: Firebolt (Rank 1).')
            assert(PetNoticeMessages[2]=="Your pet has learned a new ability: Boar's Speed.")
            assert(PetNoticeMessages[3]=='Your pet has unlearned Firebolt (Rank 1).')
        )LUA")));
    return true;
}
#endif
