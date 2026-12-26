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
        PetStableLevelText=frame:CreateFontString('PetStableLevelText',nil,'GameFontNormal')
        PetStableModel=CreateFrame('PlayerModel','PetStableModel',frame)
        PetStableCurrentPet=CreateFrame('CheckButton','PetStableCurrentPet',frame)
        PetStablePetInfo=CreateFrame('Frame','PetStablePetInfo',frame)
        PetStablePurchaseButton=CreateFrame('Button','PetStablePurchaseButton',frame)
        PetStableCostLabel=frame:CreateFontString('PetStableCostLabel',nil,'GameFontNormal')
        PetStableCostMoneyFrame=CreateFrame('Frame','PetStableCostMoneyFrame',frame)
        PetStableSlotText=frame:CreateFontString('PetStableSlotText',nil,'GameFontNormal')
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
        assert(GetSelectedStablePet()==-1 and not PetStableFrame:IsShown() and PetStableCurrentPet:IsEnabled()==0)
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
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudHunterPetDialogs, "WowUnreal.Hud.HunterPetDialogs",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudHunterPetDialogs::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    TArray<uint8> Globals, StaticPopup, UnitPopup;
    if (!TestTrue(TEXT("Read the stock PET menu and confirmation handlers"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), Globals) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\StaticPopup.lua"), StaticPopup) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\UnitPopup.lua"), UnitPopup))) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize() || !Lua.ExecuteBuffer(Globals, TEXT("GlobalStrings.lua")) ||
        !Lua.ExecuteBuffer(StaticPopup, TEXT("StaticPopup.lua")) || !Lua.ExecuteBuffer(UnitPopup, TEXT("UnitPopup.lua"))) return false;

    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 3u << 8);
    Player.SetField(UnitField::SUMMON, 2);
    for (const uint32 Guid : {2u, 3u})
    {
        auto& Pet = Entities.PromoteToTyped(Guid, WowTypeMask::UNIT);
        Pet.SetField(UnitField::SUMMONEDBY, 1);
        Pet.SetField(UnitField::PETNUMBER, Guid);
        Pet.SetField(UnitField::BYTES_2, 3u << 16);
    }
    TArray<uint32> Sent;
    TArray<uint8> Body;
    Packets.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Add(Op); Body = Data; });
    WowLuaApi::InstallHunterPetDialogs(Lua);

    // Supply frame objects to the stock dispatchers in the headless test.
    if (!Lua.ExecuteString(TEXT(R"LUA(
        UIDROPDOWNMENU_INIT_MENU = {unit = 'pet'}
        function ChatEdit_FocusActiveWindow() end
        function StaticPopup_Show(which, text)
            local dialog = assert(StaticPopupDialogs[which])
            local frame = {which = which, text = text, shown = true}
            local box = {text = ''}
            function box:GetParent() return frame end
            function box:SetText(value) self.text = value end
            function box:GetText() return self.text end
            function box:SetFocus() self.focused = true end
            function frame:IsShown() return self.shown end
            function frame:Hide()
                self.shown = false
                if dialog.OnHide then dialog.OnHide(self) end
            end
            frame.editBox = box
            if dialog.OnShow then dialog.OnShow(frame) end
            ActivePopup = frame
            return frame
        end
        function OpenPetMenuEntry(action)
            for _, value in ipairs(UnitPopupMenus.PET) do
                if value == action then return UnitPopup_OnClick({value = action}) end
            end
            error('Missing PET menu entry: ' .. action)
        end
        OpenPetMenuEntry('PET_RENAME')
        assert(ActivePopup.which == 'RENAME_PET' and ActivePopup.editBox.focused)
        ActivePopup.editBox:SetText('Wolf')
        StaticPopup_OnClick(ActivePopup, 1)
        assert(ActivePopup.which == 'PETRENAMECONFIRM' and ActivePopup.data == 'Wolf')
        StaticPopup_OnClick(ActivePopup, 2)
        OpenPetMenuEntry('PET_ABANDON')
        assert(ActivePopup.which == 'ABANDON_PET')
        StaticPopup_OnClick(ActivePopup, 2)
    )LUA"))) return false;
    TestTrue(TEXT("Cancel on the stock rename and abandon confirmations sends neither opcode"), Sent.IsEmpty());

    TestTrue(TEXT("The stock Enter handler reaches its rename confirmation"), Lua.ExecuteString(TEXT(R"LUA(
        OpenPetMenuEntry('PET_RENAME')
        ActivePopup.editBox:SetText('Wolf')
        StaticPopup_EditBoxOnEnterPressed(ActivePopup.editBox)
        assert(ActivePopup.which == 'PETRENAMECONFIRM' and ActivePopup.data == 'Wolf')
    )LUA")));
    Player.SetField(UnitField::SUMMON, 3);
    TestTrue(TEXT("Accepting a confirmation for the previous pet sends nothing for the replacement"),
        Lua.ExecuteString(TEXT("StaticPopup_OnClick(ActivePopup, 1); assert(not ActivePopup:IsShown())")) && Sent.IsEmpty());

    TestTrue(TEXT("The stock rename confirmation names the current pet through the Lua API"), Lua.ExecuteString(TEXT(R"LUA(
        OpenPetMenuEntry('PET_RENAME')
        ActivePopup.editBox:SetText('Ashrunner')
        StaticPopup_OnClick(ActivePopup, 1)
        StaticPopup_OnClick(ActivePopup, 1)
    )LUA")) && Sent == TArray<uint32>{0x0177} && Body.Num() == 19 && Body[0] == 3);

    TestTrue(TEXT("Stock abandon confirmation opens for the replacement"),
        Lua.ExecuteString(TEXT("OpenPetMenuEntry('PET_ABANDON'); assert(ActivePopup:IsShown())")));
    Player.SetField(UnitField::SUMMON, 2);
    TestTrue(TEXT("An open abandon confirmation closes on the next update when its pet changes"),
        Lua.ExecuteString(TEXT("StaticPopupDialogs.ABANDON_PET.OnUpdate(ActivePopup, 0); assert(not ActivePopup:IsShown())")) &&
        Sent == TArray<uint32>{0x0177});
    TestTrue(TEXT("The stock abandon confirmation sends the selected pet's full GUID"),
        Lua.ExecuteString(TEXT("OpenPetMenuEntry('PET_ABANDON'); StaticPopup_OnClick(ActivePopup, 1)")) &&
        Sent == TArray<uint32>({0x0177, 0x0176}) && Body == TArray<uint8>({2, 0, 0, 0, 0, 0, 0, 0}));
    return true;
}
#endif
