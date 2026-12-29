#include "WowPacketHandler.h"
#include "Formats/Dbc/SpellDbc.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowEventSpellStateTest, "WowUnreal.Network.EventSpellState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowEventSpellStateTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Mage = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Mage.SetField(UnitField::BYTES_0, 8u << 8);
    FSpellDbcEntry Spell{};
    Spell.SpellFamilyName = 3;
    Spell.SpellFamilyFlags[0] = 1u << 7;
    Spell.SpellFamilyFlags[2] = 1u << 31;
    using EOp = FWowPacketHandler::ESpellModifierOp;
    Handler.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {7, 10, 0x38, 0xFF, 0xFF, 0xFF});
    Handler.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {95, 10, 0xEC, 0xFF, 0xFF, 0xFF});
    TestEqual(TEXT("Signed family operations span all 96 bits and apply flat before percent"),
        Handler.ApplySpellModifier(Spell, EOp::CastTime, 2000), 1440.0);
    TestEqual(TEXT("A cast-time modifier does not change cooldowns"),
        Handler.ApplySpellModifier(Spell, EOp::Cooldown, 2000), 2000.0);
    Handler.HandlePacket(WowOpcode::SMSG_SET_FLAT_SPELL_MODIFIER, {7, 6, 2, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {95, 6, 25, 0, 0, 0});
    TestEqual(TEXT("Ground area modifiers change the projected radius"),
        Handler.ApplySpellModifier(Spell, EOp::Radius, 8), 12.5);
    TestEqual(TEXT("A larger area does not extend casting range"),
        Handler.ApplySpellModifier(Spell, EOp::Range, 45), 45.0);
    Spell.AttributesEx3 = 0x20000000;
    TestEqual(TEXT("An unaffected spell ignores active modifiers"), Handler.ApplySpellModifier(Spell, EOp::CastTime, 2000), 2000.0);
    Spell.AttributesEx3 = 0;
    Spell.SpellFamilyName = 5;
    TestEqual(TEXT("Another class family ignores active modifiers"), Handler.ApplySpellModifier(Spell, EOp::CastTime, 2000), 2000.0);
    Spell.SpellFamilyName = 3;
    Handler.HandlePacket(WowOpcode::SMSG_SET_PCT_SPELL_MODIFIER, {95, 10, 0, 0, 0, 0});
    TestEqual(TEXT("Removing one server modifier leaves the remaining operation"), Handler.ApplySpellModifier(Spell, EOp::CastTime, 2000), 1800.0);
    Handler.ResetSpellModifiers();
    TestEqual(TEXT("Changing character clears inherited modifier data"), Handler.ApplySpellModifier(Spell, EOp::CastTime, 2000), 2000.0);

    Handler.PetActionBar.PetGuid = 0x110022;
    int32 PetUpdates = 0;
    Handler.OnPetComboPointsUpdated.AddLambda([&PetUpdates]() { ++PetUpdates; });
    Handler.HandlePacket(WowOpcode::SMSG_PET_UPDATE_COMBO_POINTS, {5, 0x22, 0x11, 1, 7, 4});
    TestTrue(TEXT("The pet has a separate combo target and byte count"), Handler.PetActionBar.ComboTarget == 7
        && Handler.PetActionBar.ComboPoints == 4 && Handler.GetComboPoints(7) == 0 && PetUpdates == 1);
    Handler.HandlePacket(WowOpcode::SMSG_PET_UPDATE_COMBO_POINTS, {1, 2, 1, 7, 5});
    Handler.HandlePacket(WowOpcode::SMSG_PET_UPDATE_COMBO_POINTS, {5, 0x22, 0x11, 1, 7});
    TestEqual(TEXT("A foreign pet or incomplete update preserves the current pet's combo points"),
        Handler.PetActionBar.ComboPoints, uint8(4));
    Handler.HandlePacket(WowOpcode::SMSG_PET_UPDATE_COMBO_POINTS, {5, 0x22, 0x11, 0, 0});
    TestTrue(TEXT("The zero packed target and zero points clear the pet's previous target"),
        Handler.PetActionBar.ComboTarget == 0 && Handler.PetActionBar.ComboPoints == 0 && PetUpdates == 2);

    constexpr uint32 SpellId = 0x1234;
    FWowItemTemplate Item;
    Item.Id = 500;
    Item.UseSpellId = SpellId;
    Item.Spells[0].Id = SpellId;
    Item.Spells[0].Cooldown = 3000;
    Item.Spells[0].Category = 4;
    Item.Spells[0].CategoryCooldown = 5000;
    Handler.ItemTemplates.Add(Item.Id, Item);
    Handler.HandlePacket(WowOpcode::SMSG_INITIAL_SPELLS, {
        0, 0, 0, 1, 0, // Zero learned spells and one cooldown.
        0x34, 0x12, 0, 0, 0xF4, 1, 4, 0, 1, 0, 0, 0, 0, 0, 0, 0x80,
    });
    const auto* Held = Handler.GetActiveItemCooldown(Item.Id);
    if (!TestTrue(TEXT("The login event flag retains the item's actual category duration without starting the clock"),
        Held && Held->bOnHold && Held->Duration == 5.0)) return false;
    Handler.HandlePacket(WowOpcode::SMSG_COOLDOWN_EVENT, {0x34, 0x12, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("An unrelated caster cannot release the held item timer"), Handler.GetActiveItemCooldown(Item.Id)->bOnHold);
    const TArray<uint8> LocalEvent = {0x34, 0x12, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_COOLDOWN_EVENT, LocalEvent);
    const auto* Active = Handler.GetActiveItemCooldown(Item.Id);
    if (!TestTrue(TEXT("The authoritative event releases the held timer at the real duration"),
        Active && !Active->bOnHold && Active->Duration == 5.0 && Active->End() > FPlatformTime::Seconds())) return false;
    const double Start = Active->Start;
    Handler.HandlePacket(WowOpcode::SMSG_COOLDOWN_EVENT, LocalEvent);
    TestEqual(TEXT("A repeat event does not restart an already-running cooldown"), Handler.GetActiveItemCooldown(Item.Id)->Start, Start);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowItemEquipCooldownTest, "WowUnreal.Network.ItemEquipCooldown",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowItemEquipCooldownTest::RunTest(const FString&)
{
    constexpr uint64 ItemGuid = 0x4000000000002211ull;
    constexpr uint32 SpellId = 37360;
    const TArray<uint8> EquipPacket{0x11, 0x22, 0, 0, 0, 0, 0, 0x40, 0xf0, 0x91, 0, 0};
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    FWowItemTemplate Item;
    Item.Id = 30696;
    Item.UseSpellId = SpellId;
    Item.Spells[0].Id = SpellId;
    Item.Spells[0].Cooldown = 1800000;
    Handler.ItemTemplates.Add(Item.Id, Item);
    auto Neighbor = Item;
    Neighbor.Id += 1;
    Handler.ItemTemplates.Add(Neighbor.Id, Neighbor);
    int32 Updates = 0;
    Handler.OnItemCooldownChanged.AddLambda([&Updates]() { ++Updates; });

    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, EquipPacket);
    auto& Entity = Handler.EntityManager.PromoteToTyped(ItemGuid, WowTypeMask::ITEM);
    Entity.Entry = Item.Id;
    Entity.SetField(ItemField::OWNER, 2);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, EquipPacket);
    Entity.SetField(ItemField::OWNER, 1);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, TArray<uint8>(EquipPacket.GetData(), 11));
    auto Extended = EquipPacket;
    Extended.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, Extended);
    TestTrue(TEXT("Malformed packets and unknown or foreign items leave cooldowns unset"),
        Updates == 0 && !Handler.GetActiveItemCooldown(Item.Id));

    const double Before = FPlatformTime::Seconds();
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, EquipPacket);
    const auto* Equip = Handler.GetActiveItemCooldown(Item.Id);
    TestTrue(TEXT("The item timer starts at receipt and publishes one refresh"),
        Equip && Equip->Start >= Before && Equip->Duration == 30.0 && Equip->bServerAuthoritative && Updates == 1);
    TestTrue(TEXT("An equip timer is private to the item entry even when an adjacent item uses the same spell"),
        !Handler.GetActiveItemCooldown(Neighbor.Id) && !Handler.GetActiveSpellCooldown(SpellId));

    const TArray<uint8> LongCooldown{1, 0, 0, 0, 0, 0, 0, 0, 0, 0xf0, 0x91, 0, 0, 0x60, 0xea, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_COOLDOWN, LongCooldown);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, EquipPacket);
    const auto* Long = Handler.GetActiveItemCooldown(Item.Id);
    TestTrue(TEXT("Re-equipping preserves a longer timer"), Long && Long->Duration == 60.0);
    Handler.HandlePacket(WowOpcode::SMSG_CLEAR_COOLDOWN, {0xf0, 0x91, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    TestNull(TEXT("The server can clear the equip timer with the spell"), Handler.GetActiveItemCooldown(Item.Id));

    Handler.HandlePacket(WowOpcode::SMSG_ITEM_COOLDOWN, EquipPacket);
    Handler.ResetSpellCooldowns();
    TestNull(TEXT("A new character session clears the equip timer"), Handler.GetActiveItemCooldown(Item.Id));
    return true;
}

#endif
