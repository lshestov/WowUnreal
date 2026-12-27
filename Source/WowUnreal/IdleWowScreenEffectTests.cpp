#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Formats/Dbc/DbcStore.h"
#include "IdleWowScreenEffect.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "WowPacketHandler.h"
#include "WowNetherEffectState.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowScreenEffectTest, "WowUnreal.World.ScreenEffect.OriginalDataAndPriority",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowScreenEffectTest::RunTest(const FString&)
{
    FDbcStore& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
        {
            AddError(TEXT("Build 12340 MPQs are required through -wowdata."));
            return false;
        }
        if (!Dbc.IsLoaded() && !TestTrue(TEXT("The essential DBC tables load from the MPQs"), Dbc.LoadAll(Mpq)))
            return false;
        if (!Dbc.IsDeferredLoaded())
            Dbc.LoadDeferred(Mpq);
    }

    const FScreenEffectDbc& Effects = Dbc.ScreenEffects();
    const FScreenEffectDbcEntry* Ghost = Effects.GetById(1);
    const FScreenEffectDbcEntry* Mist = Effects.GetById(41);
    const FScreenEffectDbcEntry* EbonHold = Effects.GetById(141);
    TestTrue(TEXT("Ghost loads the visual, light slot, and both sound overrides from ScreenEffect.dbc"),
        Ghost && Ghost->Name == TEXT("Ghost Screen Effect") && Ghost->Effect == 1 && Ghost->LightParamsID == 4
        && Ghost->SoundAmbienceID == 462 && Ghost->ZoneMusicID == 36);
    TestTrue(TEXT("The Kvaldir mist preserves its signed color bits, other parameters, and absent light override"),
        Mist && Mist->Effect == 3 && Mist->Params[0] == -1 && Mist->Params[1] == 6 && Mist->Params[2] == 40
        && Mist->Params[3] == 0 && Mist->LightParamsID == -1);
    TestTrue(TEXT("Glow-mode aura 52598 has its own Ebon Hold lighting and sound IDs"),
        EbonHold && EbonHold->Effect == 0 && EbonHold->LightParamsID == 5
        && EbonHold->SoundAmbienceID == 472 && EbonHold->ZoneMusicID == 449);

    FWowPacketHandler Handler;
    constexpr uint8 LocalGuid = 22;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    FWowEntity& Player = Handler.EntityManager.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    const auto SelectedID = [&](uint32 InstanceType)
    {
        const auto* Entry = IdleWowScreenEffect::Select(&Player, InstanceType, &Dbc.Spells(), Effects);
        return Entry ? Entry->ID : 0u;
    };
    const auto ApplyAura = [&](uint8 Slot, uint16 Spell, uint8 Flags = 0x09)
    {
        Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,
            {1, LocalGuid, Slot, uint8(Spell), uint8(Spell >> 8), 0, 0, Flags, 80, 1});
    };
    const auto RemoveAura = [&](uint8 Slot)
    {
        Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, {1, LocalGuid, Slot, 0, 0, 0, 0});
    };

    TestNull(TEXT("Leaving the world restores the default filter"), IdleWowScreenEffect::Select(nullptr, 0, nullptr, Effects));
    Player.SetField(PlayerField::BYTES_2, 0x40000000);
    Player.SetField(PlayerField::FIELD_BYTES2, 0x20000000);
    TestEqual(TEXT("Stealth and the unrelated PLAYER_BYTES_2 field leave the default filter"), SelectedID(0), 0u);
    Player.SetField(PlayerField::FIELD_BYTES2, 0x40000000);
    TestEqual(TEXT("Invisibility glow is read from private PLAYER_FIELD_BYTES2"), SelectedID(0), 81u);
    Player.SetField(PlayerField::FLAGS, 0x10);
    TestEqual(TEXT("A released ghost overrides invisibility outside an arena"), SelectedID(0), 1u);
    TestEqual(TEXT("Battlegrounds retain ghost vision"), SelectedID(3), 1u);
    TestEqual(TEXT("Arena suppresses the ghost fallback and keeps invisibility"), SelectedID(4), 81u);
    TestTrue(TEXT("Field-driven ghost vision is available before deferred spells finish loading"),
        Ghost && IdleWowScreenEffect::Select(&Player, 0, nullptr, Effects) == Ghost);

    ApplyAura(5, 42786);
    TestEqual(TEXT("Echo of Ymiron reads the screen effect from the second spell effect"), SelectedID(0), 221u);
    double AuraUpdatedAt = 0.;
    IdleWowScreenEffect::Select(&Player, 0, &Dbc.Spells(), Effects, &AuraUpdatedAt);
    TestTrue(TEXT("The selected screen effect carries the selected aura's update time"),
        AuraUpdatedAt > 0. && AuraUpdatedAt == Player.Auras[5].UpdatedAt);
    ApplyAura(14, 50220, 0x0A);
    ApplyAura(3, 51671);
    ApplyAura(20, 41425);
    ApplyAura(21, 65535);
    TestEqual(TEXT("The highest relevant slot wins, using the first matching spell effect"), SelectedID(0), 41u);
    TestEqual(TEXT("Arena suppression leaves spell-based screen effects active"), SelectedID(4), 41u);
    RemoveAura(14);
    TestEqual(TEXT("Removing the highest screen aura reveals the lower slot"), SelectedID(0), 221u);
    ApplyAura(14, 52598);
    TestEqual(TEXT("An authored glow-mode row overrides ghost and invisibility"), SelectedID(0), 141u);
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE_ALL, {1, LocalGuid});
    TestEqual(TEXT("A replacement aura list clears the previous screen override"), SelectedID(0), 1u);

    // Load only the ghost row so a real mist spell references a missing record.
    const uint32 GhostOnlyTable[] = {0x43424457, 1, 10, 40, 1, 1, 0, 1, 0, 0, 0, 0, 4, 462, 36};
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(GhostOnlyTable), sizeof(GhostOnlyTable));
    Bytes.Add(0);
    FDbcParser Parser;
    FScreenEffectDbc GhostOnlyEffects;
    if (!TestTrue(TEXT("The sparse ScreenEffect table retains the ghost row"),
        Parser.Parse(Bytes) && GhostOnlyEffects.Load(Parser) && GhostOnlyEffects.GetById(1)))
        return false;
    ApplyAura(5, 50203);
    TestNull(TEXT("An aura with a missing ScreenEffect record resets the filter even in ghost form"),
        IdleWowScreenEffect::Select(&Player, 0, &Dbc.Spells(), GhostOnlyEffects));
    RemoveAura(5);
    Player.SetField(PlayerField::FLAGS, 0);
    TestEqual(TEXT("Clearing the ghost bit restores invisibility"), SelectedID(0), 81u);
    Player.SetField(PlayerField::FIELD_BYTES2, 0);
    TestEqual(TEXT("Clearing the invisibility bit restores the default filter"), SelectedID(0), 0u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNetherEffectStateTest, "WowUnreal.World.ScreenEffect.NetherCvars",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowNetherEffectStateTest::RunTest(const FString&)
{
    FWowNetherEffectState Nether;
    const FColor Dark(0x4c, 0x4c, 0x63);
    Nether.SetApplication({221, 12.}, true);
    TestEqual(TEXT("A fresh Nether application with ffx enabled picks a white fog source"),
        Nether.GetFogColor().ToFColorSRGB(), FColor::White);
    Nether.Advance(.75f);
    Nether.SetApplication({221, 12.}, false);
    TestEqual(TEXT("Disabling ffx under the same application preserves the fog source"),
        Nether.GetFogColor().ToFColorSRGB(), FColor::White);
    TestEqual(TEXT("Time off the render path does not restart the Nether clock"), Nether.GetActiveSeconds(), .75f);
    Nether.Advance(.25f);
    TestEqual(TEXT("Resuming the pass advances from the retained age"), Nether.GetActiveSeconds(), 1.f);

    Nether.SetApplication({221, 13.}, false);
    TestEqual(TEXT("Reapplying the same screen effect with ffx disabled samples the authored RGB"),
        Nether.GetFogColor().ToFColorSRGB(), Dark);
    TestEqual(TEXT("A new application starts fading from zero"), Nether.GetActiveSeconds(), 0.f);
    Nether.SetApplication({221, 13.}, true);
    TestEqual(TEXT("Enabling ffx under that application keeps its dark fog source"),
        Nether.GetFogColor().ToFColorSRGB(), Dark);
    Nether.SetApplication({}, false);
    Nether.SetApplication({81, 0.}, true);
    TestEqual(TEXT("After removal the invisibility record samples its own initial color"),
        Nether.GetFogColor().ToFColorSRGB(), FColor::White);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowAnimatedFilterClockTest, "WowUnreal.World.ScreenEffect.AnimatedClock",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowAnimatedFilterClockTest::RunTest(const FString&)
{
    FWowScreenEffectClock Mist;
    FWowNetherEffectState Nether;
    Mist.SetApplication({41, 12.});
    Nether.SetApplication({221, 12.}, true);
    for (int32 Frame = 0; Frame < 40; ++Frame)
    {
        Mist.Advance(.03125f);
        Nether.Advance(.03125f);
    }

    // Polling aura state while the CVar is off does not run either pass.
    Mist.SetApplication({41, 12.});
    Nether.SetApplication({221, 12.}, false);
    TestEqual(TEXT("Mist resumes its existing ramp"), Mist.GetActiveSeconds(), 1.25f);
    TestEqual(TEXT("Nether resumes its existing ramp"), Nether.GetActiveSeconds(), 1.25f);
    TestEqual(TEXT("Nether motion is frozen off the active path"), Nether.GetMotionSeconds(), 1.25f);

    Mist.SetApplication({41, 16.});
    Nether.SetApplication({221, 16.}, true);
    TestEqual(TEXT("New Mist aura with the same DBC row restarts its ramp"), Mist.GetActiveSeconds(), 0.f);
    TestEqual(TEXT("New Nether aura with the same DBC row restarts its ramp"), Nether.GetActiveSeconds(), 0.f);
    TestEqual(TEXT("Restarting the Nether blend preserves blur motion"), Nether.GetMotionSeconds(), 1.25f);

    Nether.SetApplication({}, true);
    Nether.Advance(3.f);
    Nether.SetApplication({81, 0.}, true);
    Nether.Advance(.125f);
    TestEqual(TEXT("Invisibility continues the same motion and starts a fresh ramp"), Nether.GetMotionSeconds(), 1.375f);
    TestEqual(TEXT("Only the new application's executed time is counted in the ramp"), Nether.GetActiveSeconds(), .125f);
    return true;
}
#endif
