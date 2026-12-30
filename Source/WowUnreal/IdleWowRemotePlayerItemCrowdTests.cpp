#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRemotePlayerItemCrowdTest, "WowUnreal.PlayerDisplay.RemoteItemCrowd",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowRemotePlayerItemCrowdTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Packets = Controller->ConnectionManager->PacketHandler;
    Packets.OnItemTemplateReceived.AddUObject(Controller, &AWowGameplayController::OnRemotePlayerItemTemplate);
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = 1;
    Entities.OnEntityDestroyed.AddUObject(Controller, &AWowGameplayController::OnEntityDestroyed);

    constexpr int32 PlayerCount = 32;
    constexpr int32 BodySlotCount = UE_ARRAY_COUNT(WowBodyItemVisual::Slots);
    constexpr int32 OldModelsPerFrame = 4;
    const auto Entry = [](int32 Outfit, int32 SlotIndex)
    {
        return uint32(200000 + Outfit * BodySlotCount + SlotIndex);
    };
    const auto AddPeer = [&](uint64 Guid, int32 Outfit) -> FWowEntity&
    {
        auto& Peer = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
        Peer.SetField(UnitField::BYTES_0, 0x0101);
        for (int32 Index = 0; Index < BodySlotCount; ++Index)
            Peer.SetField(PlayerField::VISIBLE_ITEM_BASE + 2 * WowBodyItemVisual::Slots[Index], Entry(Outfit, Index));
        Controller->ObserveRemotePlayerAppearance(Peer);
        return Peer;
    };

    for (int32 PeerIndex = 0; PeerIndex < PlayerCount; ++PeerIndex)
        AddPeer(2 + PeerIndex, PeerIndex == PlayerCount - 1 ? 0 : PeerIndex);

    TestEqual(TEXT("Two peers sharing every visible item add just one set of requests"),
        Controller->RemotePlayerItemQueries.Num(), (PlayerCount - 1) * BodySlotCount);

    TSet<uint32> AppearanceSent;
    const auto Poll = [&](double At)
    {
        auto Ready = Controller->TakeRemotePlayerItemQueries(At);
        for (const uint32 Item : Ready)
        {
            TestFalse(TEXT("Background sends each item entry only once"), AppearanceSent.Contains(Item));
            AppearanceSent.Add(Item);
            Packets.RequestedItems.Add(Item);
        }
        return Ready;
    };

    constexpr double Start = 100.0;
    const auto FirstBatch = Poll(Start);
    TSet<uint32> LegacyFirstFrame;
    for (int32 PeerIndex = 0; PeerIndex < OldModelsPerFrame; ++PeerIndex)
        for (const uint32 Item : FWowRemotePlayerAppearance::Read(*Entities.Find(2 + PeerIndex)).BodyEntries)
            LegacyFirstFrame.Add(Item);
    TestEqual(TEXT("The old per-model path would submit 44 distinct entries for these first four outfits"),
        LegacyFirstFrame.Num(), 44);
    TestEqual(TEXT("The new initial burst is four entries"), FirstBatch.Num(), 4);
    if (FirstBatch.Num() != 4) return false;
    TestTrue(TEXT("The cold outfit starts in queue order"),
        FirstBatch[0] == Entry(0, 0) && FirstBatch.Last() == Entry(0, 3));
    TestTrue(TEXT("A subsequent frame cannot spend an empty time budget"), Poll(Start + 0.0625).IsEmpty());
    TestTrue(TEXT("One query becomes eligible after 125 milliseconds"),
        Poll(Start + 0.125) == TArray<uint32>{Entry(0, 4)});

    // A real query (for example inspect) goes directly through RequestItemTemplate.
    // Reproduce the resulting in-flight cache entry before the background pump reaches it.
    const uint32 Foreground = Entry(0, 5);
    Packets.RequestedItems.Add(Foreground);
    TestTrue(TEXT("Foreground skips the same queued entry without consuming the next background credit"),
        Poll(Start + 0.25) == TArray<uint32>{Entry(0, 6)});

    const auto Answer = [&](uint32 Item, bool bFound)
    {
        const uint32 WireEntry = bFound ? Item : Item | 0x80000000u;
        TArray<uint8> Reply;
        Reply.Append(reinterpret_cast<const uint8*>(&WireEntry), sizeof(WireEntry));
        if (bFound)
        {
            Reply.AddZeroed(12);
            Reply.Append({'T', 0, 0, 0, 0});
            Reply.AddZeroed(88 + 196 + 1 + 116);
        }
        Packets.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Reply);
    };

    Controller->DirtyRemotePlayerModels.Reset();
    Answer(Entry(0, 0), true);
    Answer(Entry(0, 1), false);
    TestTrue(TEXT("Positive and negative replies wake the two matching models only"),
        Controller->DirtyRemotePlayerModels.Num() == 2 && Controller->DirtyRemotePlayerModels.Contains(2) &&
        Controller->DirtyRemotePlayerModels.Contains(PlayerCount + 1) &&
        Packets.ItemTemplates.Contains(Entry(0, 0)) && Packets.MissingItemTemplates.Contains(Entry(0, 1)));
    TestTrue(TEXT("Finished replies consume both reverse wait lists"),
        !Controller->RemotePlayerItemWaiters.Contains(Entry(0, 0)) &&
        !Controller->RemotePlayerItemWaiters.Contains(Entry(0, 1)));

    Entities.Remove(2);
    TestTrue(TEXT("An unsent item stays queued when a second peer still needs it"),
        Controller->RemotePlayerItemQueries.Contains(Entry(0, 10)));
    constexpr int32 DepartingOutfit = PlayerCount - 2;
    Entities.Remove(2 + DepartingOutfit);
    TestTrue(TEXT("An unsent item leaves the queue when its last peer leaves"),
        !Controller->RemotePlayerItemQueries.Contains(Entry(DepartingOutfit, 0)) &&
        !Controller->RemotePlayerItemWaiters.Contains(Entry(DepartingOutfit, 0)));

    constexpr uint32 NewItem = 300000;
    auto* Changed = Entities.FindPlayer(3);
    if (!TestNotNull(TEXT("Peer still visible"), Changed)) return false;
    Changed->SetField(PlayerField::VISIBLE_ITEM_BASE + 2 * WowBodyItemVisual::Slots[0], NewItem);
    Controller->ObserveRemotePlayerAppearance(*Changed);
    TestTrue(TEXT("A clothing update cancels its old queued item and queues its replacement"),
        !Controller->RemotePlayerItemQueries.Contains(Entry(1, 0)) &&
        Controller->RemotePlayerItemQueries.Contains(NewItem));

    constexpr double AfterPause = Start + 10;
    TestEqual(TEXT("A long pause can refill just one four-item burst"), Poll(AfterPause).Num(), 4);
    TestTrue(TEXT("The pump discards accumulated excess instead of catching up"), Poll(AfterPause).IsEmpty());

    double Now = AfterPause;
    for (int32 Tick = 0; Tick < 400 && !Controller->RemotePlayerItemQueries.IsEmpty(); ++Tick)
    {
        Now += 0.125;
        TestTrue(TEXT("The sustained queue sends at most one entry per 125 milliseconds"), Poll(Now).Num() <= 1);
    }
    TestTrue(TEXT("Every live unique cold entry drains in FIFO order without reissuing foreground or vanished items"),
        Controller->RemotePlayerItemQueries.IsEmpty() &&
        AppearanceSent.Num() == (PlayerCount - 2) * BodySlotCount - 1 &&
        AppearanceSent.Contains(NewItem) && !AppearanceSent.Contains(Foreground) &&
        !AppearanceSent.Contains(Entry(DepartingOutfit, 0)));

    AddPeer(100, 50);
    TestTrue(TEXT("An old zone has requests queued before world replacement"),
        Controller->RemotePlayerItemQueries.Contains(Entry(50, 0)));
    Controller->PrepareCharacterSelect();
    Answer(Entry(0, 2), true);
    TestTrue(TEXT("World replacement clears unsent entries and later replies cache without waking old models"),
        Controller->RemotePlayerItemQueries.IsEmpty() && Controller->RemotePlayerModels.IsEmpty() &&
        Controller->RemotePlayerItemWaiters.IsEmpty() && Controller->DirtyRemotePlayerModels.IsEmpty() &&
        Packets.RequestedItems.Contains(Entry(0, 2)) && Packets.ItemTemplates.Contains(Entry(0, 2)));

    AddPeer(101, 51);
    TestTrue(TEXT("A map transfer does not create another immediate burst"), Poll(Now).IsEmpty());
    TestTrue(TEXT("The next budget sends only the destination outfit"),
        Poll(Now + 0.125) == TArray<uint32>{Entry(51, 0)});
    return true;
}

#endif
