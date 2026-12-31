#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEntityManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "InputCoreTypes.h"
namespace
{
struct FMacroConditionFixture
{
    FWowLuaVM Lua;
    FWowLuaContext Context;
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    FMacroConditionFixture()
    {
        Lua.Initialize();
        Context.ConnectionManager=Connection.Get();
        Context.EntityManager=&Connection->PacketHandler.EntityManager;
        WowLuaApi::SetContext(Lua.GetState(),&Context);
    }
    ~FMacroConditionFixture() { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); }
};
bool OpenClientData(FMpqManager& Mpq)
{
    FString Path;
    return FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path) && Mpq.Initialize(Path);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroConditions,"WowUnreal.Hud.MacroConditions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroConditions::RunTest(const FString&)
{
    FMpqManager Mpq;
    if(!TestTrue(TEXT("Open local build-12340 client archives"),OpenClientData(Mpq))) return false;
    TArray<uint8> Bytes;
    if(!TestTrue(TEXT("Read original ChatFrame handlers"),Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"),Bytes))) return false;
    Bytes.Add(0);
    const FString Source=UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    const int32 Begin=Source.Find(TEXT("function SecureCmdItemParse(item)"));
    const int32 End=Source.Find(TEXT("-- Pre-populate the secure command hash table"));
    if(!TestTrue(TEXT("Find stock item parser and secure command section"),Begin>=0 && End>Begin)) return false;
    FMacroConditionFixture F;
    if(!TestTrue(TEXT("Load unmodified original secure command handlers"),F.Lua.ExecuteString(TEXT("local SecureCmdList={}\n")+Source.Mid(Begin,End-Begin)+TEXT("\nQAMacroCommands=SecureCmdList")))) return false;
    FString Checks;
    if(!TestTrue(TEXT("Read dedicated macro condition scenarios"),FFileHelper::LoadFileToString(Checks,*FPaths::Combine(FPaths::ProjectDir(),TEXT("Scripts/Verification/MacroConditions.lua"))))) return false;
    return TestTrue(TEXT("Condition matrix and actual stock command success/refusal boundaries"),F.Lua.ExecuteString(Checks,TEXT("=MacroConditions")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroActionRange,"WowUnreal.Hud.MacroActionRange",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroActionRange::RunTest(const FString&)
{
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local client DBCs"),OpenClientData(Mpq))) return false;
    auto& Dbc=FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    constexpr uint32 HealSpell=2050;
    if (!TestNotNull(TEXT("Lesser Heal is in the local spell data"),Dbc.Spells().GetById(HealSpell))) return false;

    FMacroConditionFixture F;
    bool Shift=false;
    F.Context.KeyDown=[&Shift](const FKey& Key) { return Shift && Key==EKeys::LeftShift; };
    auto& Handler=F.Connection->PacketHandler;
    Handler.KnownSpells.Add(HealSpell);
    Handler.ActionButtons.SetNumZeroed(144);
    Handler.ActionButtons[0]=HealSpell;
    Handler.ActionButtons[1]=(128u<<24)|1251;
    auto& Entities=Handler.EntityManager;
    Entities.LocalPlayerGuid=1;
    for (uint64 Guid : {1u,2u,3u})
    {
        auto& Unit=Entities.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
        Unit.SetField(UnitField::HEALTH,100);
        Unit.SetField(UnitField::MAXHEALTH,100);
        Unit.SetField(UnitField::BYTES_0,(1u<<24)|(5u<<8)|1u);
        if (Guid==1) continue;
        FWowGroupMember Member;
        Member.Guid=Guid;
        Handler.GroupInfo.Members.Add(Member);
    }
    auto* Focus=Entities.Find(2);
    Focus->Movement.Position=FVector(55,0,0);
    Entities.Find(3)->Movement.Position=FVector(4,0,0);
    F.Context.FocusGuid=2;
    F.Connection->SendSetSelection(3);

    // A cached test item references a real targeted spell so the item path can
    // exercise the same range data and can also be tested without its template.
    FWowItemTemplate Template;
    Template.Id=1251;
    Template.UseSpellId=HealSpell;
    Handler.ItemTemplates.Add(1251,Template);

    const auto Check=[&F,this](const TCHAR* Name,const TCHAR* Lua)
    { return TestTrue(Name,F.Lua.ExecuteString(Lua)); };
    if (!Check(TEXT("Create focus, implicit and conditional item macros"),TEXT(R"LUA(
        local heal=assert(GetSpellInfo(2050))
        local function place(slot,name,body)
            local macro=CreateMacro(name,1,body,true)
            PickupMacro(macro)
            PlaceAction(slot)
            assert(GetActionInfo(slot)=='macro')
            return macro
        end
        QARangeFocus=place(84,'RangeFocus','#showtooltip\n/cast [@focus,help,nodead] '..heal)
        place(85,'RangeSelected','/cast '..heal)
        QARangeChoice=place(86,'RangeChoice','#showtooltip [mod:shift,@focus] item:1251; [@player] '..heal..'\n/cast [@player] '..heal)
        place(87,'RangeItem','/use [@focus] item:1251')
        place(88,'RangeNone','#showtooltip none\n/cast [@focus] '..heal)
    )LUA"))) return false;

    Check(TEXT("Range follows focus while an explicit API unit takes precedence"),TEXT(R"LUA(
        assert(IsActionInRange(84)==0 and IsActionInRange(84,'player')==1)
        assert(IsActionInRange(84,'nosuchunit')==0 and IsActionInRange(85)==1)
        assert(IsActionInRange(1)==1 and IsActionInRange(2)==1 and IsActionInRange(88)==nil)
    )LUA"));
    Check(TEXT("Conditional display selects a spell without Shift"),TEXT(
        "assert(select(3,GetMacroSpell(QARangeChoice))==2050 and IsActionInRange(86)==1)"));
    Shift=true;
    Check(TEXT("Conditional display and use macros resolve the item spell"),TEXT(
        "assert(GetMacroSpell(QARangeChoice)==nil and IsActionInRange(86)==0 and IsActionInRange(87)==0)"));
    Focus->Movement.Position=FVector(5,0,0);
    Check(TEXT("A moving focus changes all three range results"),TEXT(
        "assert(IsActionInRange(84)==1 and IsActionInRange(86)==1 and IsActionInRange(87)==1)"));
    Handler.ItemTemplates.Remove(1251);
    Check(TEXT("Without an item use spell both item ranges are unknown"),TEXT(
        "assert(IsActionInRange(86)==nil and IsActionInRange(87)==nil and IsActionInRange(2)==nil and IsActionInRange(84)==1)"));
    Handler.ItemTemplates.Add(1251,Template);

    F.Context.FocusGuid=0;
    Check(TEXT("Missing condition target and missing resolved GUID are different cases"),TEXT(
        "assert(IsActionInRange(84)==nil and IsActionInRange(85)==1 and IsActionInRange(86)==1 and IsActionInRange(87)==1)"));
    F.Connection->SendSetSelection(0);
    Check(TEXT("No target returns nil and an explicit player still works"),TEXT(
        "assert(IsActionInRange(1)==nil and IsActionInRange(85)==nil and IsActionInRange(86)==nil and IsActionInRange(87)==nil and IsActionInRange(85,'player')==1)"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroConditionState,"WowUnreal.Hud.MacroConditionState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroConditionState::RunTest(const FString&)
{
    FMpqManager Mpq;
    if(!TestTrue(TEXT("Open local client DBCs"),OpenClientData(Mpq))) return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FMacroConditionFixture F;
    auto& Entities=F.Connection->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT);
    Player.SetField(UnitField::HEALTH,100); Player.SetField(UnitField::MAXHEALTH,100);
    const auto Check=[&](const TCHAR* Name,const TCHAR* Code) { return TestTrue(Name,F.Lua.ExecuteString(Code)); };
    Player.Movement.MoveFlags=0x02000000;
    Check(TEXT("Actual FLYING bit selects flying macro branch"),TEXT("assert(IsFlying() and SecureCmdOptionParse('[flying] Fly; Ground')=='Fly')"));
    Player.Movement.MoveFlags=0x00800000;
    Check(TEXT("DESCENDING alone does not imply flight"),TEXT("assert(not IsFlying() and SecureCmdOptionParse('[noflying] Ground')=='Ground')"));
    Player.Movement.MoveFlags=0x01000000;
    Check(TEXT("CAN_FLY without flight remains grounded"),TEXT("assert(not IsFlying())"));
    Player.Movement.MoveFlags=0x00000002;
    Check(TEXT("Walking backward is not falling"),TEXT("assert(not IsFalling())"));
    Player.Movement.MoveFlags=0x00001000;
    Check(TEXT("Actual FALLING bit reaches Lua"),TEXT("assert(IsFalling())"));
    Player.Movement.MoveFlags=0x00200000;
    Check(TEXT("Swimming does not imply flight or falling"),TEXT("assert(IsSwimming() and not IsFlying() and not IsFalling() and SecureCmdOptionParse('[swimming,noflying] Swim')=='Swim')"));
    auto& Aura=Player.Auras[0]; Aura.bActive=true;
    for(uint32 Spell : {1784u,1785u,1786u,1787u,5215u,6783u,9913u,58984u})
    {
        if(!TestNotNull(TEXT("Client contains the stealth rank"),Dbc.Spells().GetById(Spell))) return false;
        Aura.SpellId=Spell; Aura.DurationMs=0;
        Check(TEXT("All stealth ranks and Shadowmeld satisfy stealth"),TEXT("assert(IsStealthed() and SecureCmdOptionParse('[stealth] Hidden; Visible')=='Hidden')"));
    }
    Aura.bActive=false;
    Check(TEXT("Removed stealth aura cannot satisfy the macro condition"),TEXT("assert(not IsStealthed() and SecureCmdOptionParse('[nostealth] Visible')=='Visible')"));
    Aura.bActive=true; Aura.SpellId=1785; Aura.DurationMs=1000; Aura.RemainingMs=500; Aura.UpdatedAt=FPlatformTime::Seconds()-2;
    Check(TEXT("Expired aura is ignored before the next removal update"),TEXT("assert(not IsStealthed())"));
    Aura.UpdatedAt=FPlatformTime::Seconds(); Aura.RemainingMs=10000;
    Check(TEXT("Unexpired timed stealth still satisfies the condition"),TEXT("assert(IsStealthed())"));
    Aura.SpellId=66; Aura.DurationMs=0;
    Check(TEXT("Invisibility is not stealth"),TEXT("assert(not IsStealthed())"));
    Aura.bActive=false;
    Check(TEXT("Implicit and explicit target semantics use actual unit APIs"),TEXT(R"LUA(
        local action,unit=SecureCmdOptionParse('[@player,party] Other; [@player,help,nodead] Self')
        assert(action=='Self' and unit=='player')
        action,unit=SecureCmdOptionParse('[nomod] Default; [] Default')
        assert(action=='Default' and unit==nil)
        action,unit=SecureCmdOptionParse('[help,@focus] Missing; [help,@player] Self')
        assert(action=='Self' and unit=='player')
    )LUA"));
    bool Control=false;
    F.Context.KeyDown=[&](const FKey& Key) { return Control && Key==EKeys::LeftControl; };
    Check(TEXT("SELFCAST condition follows the actual saved assignment"),TEXT("SetModifiedClick('SELFCAST','CTRL'); assert(SecureCmdOptionParse('[mod:SELFCAST] Self; Plain')=='Plain')"));
    Control=true;
    Check(TEXT("SELFCAST condition accepts the configured key and uppercase argument"),TEXT("assert(SecureCmdOptionParse('[modifier:SELFCAST] Self; Plain')=='Self' and SecureCmdOptionParse('[nomod:SELFCAST] Hidden')==nil)"));
    return true;
}
#endif
