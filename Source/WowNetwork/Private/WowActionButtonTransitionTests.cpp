#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowActionButtonTransitionTest, "WowUnreal.Network.ActionButtonSpecTransition",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowActionButtonTransitionTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Client{NewObject<UWowConnectionManager>()};
    Client->State = EWowSessionState::WorldInGame;
    Client->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Queue = Client->WorldSocket->SendQueue;
    auto& Handler = Client->PacketHandler;
    auto& Buttons = Handler.ActionButtons;
    Buttons.SetNumZeroed(144);
    Buttons[4] = 139;
    Buttons[5] = 78;
    int32 Updates = 0;
    const FDelegateHandle UpdateHandle = Handler.OnActionButtonsUpdated.AddLambda([&] { ++Updates; });
    int32 RankWrites = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>&)
    {
        if (Op == WowOpcode::CMSG_SET_ACTION_BUTTON) ++RankWrites;
    });

    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, TArray<uint8>{2});
    TestTrue(TEXT("Mode 2 freezes slot edits and retains the old snapshot"), Handler.bActionButtonsPending &&
        Buttons.IsValidIndex(4) && Buttons[4] == 139 && Updates == 0);
    Client->PickupActionCursor(4);
    TestTrue(TEXT("Pickup during the transition does not detach the visible button"),
        !Client->HasCursorPayload() && Queue.IsEmpty());

    Client->PickupSpellCursor(133, TEXT("spell"));
    Client->PickupActionCursor(4);
    Client->SendClearActionButton(5);
    TestTrue(TEXT("Held actions and direct writes cannot change either bar while the server loads the new spec"),
        !Client->PlaceCursorIntoActionSlot(4) && Client->HasCursorSpellPayload() && Queue.IsEmpty());

    // Spells may change while the new specialization's actions are still loading.
    const TArray<uint8> RankReplacement{78, 0, 0, 0, 28, 1, 0, 0}; // 78 -> 284
    Handler.HandlePacket(WowOpcode::SMSG_SUPERCEDED_SPELL, RankReplacement);
    TestTrue(TEXT("Spell rank changes wait for the incoming bar before writing slots"),
        Handler.KnownSpells.Contains(284) && RankWrites == 0 && Buttons.IsValidIndex(5) && Buttons[5] == 78);
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, TArray<uint8>{1, 139, 0, 0, 0});
    TestTrue(TEXT("A truncated list cannot release the edit lock"), Handler.bActionButtonsPending &&
        Buttons.IsValidIndex(4) && Buttons[4] == 139 && Updates == 0);

    TArray<uint8> Snapshot{1};
    for (int32 Slot = 0; Slot < 144; ++Slot)
    {
        const uint32 Action = Slot == 4 ? 2061 : 0;
        Snapshot.Append(reinterpret_cast<const uint8*>(&Action), sizeof(Action));
    }
    Handler.HandlePacket(WowOpcode::SMSG_ACTION_BUTTONS, Snapshot);
    TestTrue(TEXT("The authoritative bar re-enables editing and raises one update"), !Handler.bActionButtonsPending &&
        Buttons.IsValidIndex(4) && Buttons[4] == 2061 && Updates == 1);
    TestTrue(TEXT("An intentional drop now displaces the new specialization's actual button"),
        Client->PlaceCursorIntoActionSlot(4) && Buttons.IsValidIndex(4) && Buttons[4] == 133 && Updates == 2);
    FString Kind, Detail;
    int32 Id = 0;
    TestTrue(TEXT("The replaced action belongs to the confirmed bar"),
        Client->GetCursorInfo(Kind, Id, Detail) && Kind == TEXT("spell") && Id == 2061);
    FWowWorldSocket::FQueuedPacket Packet;
    TestTrue(TEXT("Exactly one explicit edit was sent after the snapshot"), Queue.Dequeue(Packet) &&
        Packet.Opcode == WowOpcode::CMSG_SET_ACTION_BUTTON && Queue.IsEmpty());
    Handler.OnActionButtonsUpdated.Remove(UpdateHandle);
    Handler.OnSendPacket.Unbind();
    return true;
}
#endif
