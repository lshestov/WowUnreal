#include "WowPacketHandler.h"

void FWowPacketHandler::HandleTrainerList(FPacketReader& R)
{
    if (!R.CanRead(17)) return;
    FTrainer Next;
    Next.Guid = R.ReadU64();
    Next.Type = R.ReadU32();
    const uint32 Count = R.ReadU32();
    constexpr int32 OfferSize = 38;
    if (!Next.Guid || Count > uint32((R.Remaining()-1) / OfferSize)) return;
    Next.Offers.Reserve(Count);
    for (uint32 Index=0; Index<Count; ++Index)
    {
        auto& Offer = Next.Offers.AddDefaulted_GetRef();
        Offer.Spell = R.ReadU32();
        Offer.State = R.ReadU8();
        Offer.Cost = R.ReadU32();
        Offer.TalentCost = R.ReadU32();
        Offer.ProfessionCost = R.ReadU32();
        Offer.Level = R.ReadU8();
        Offer.Skill = R.ReadU32();
        Offer.Rank = R.ReadU32();
        for (auto& Required : Offer.RequiredSpells) Required = R.ReadU32();
        if (!Offer.Spell || Offer.State > 2) return;
    }
    if (!R.CanRead(1) || R.Data[R.Size-1] != 0) return;
    Next.Greeting = R.ReadCString();
    if (R.Remaining()) return;
    const bool Refresh = Next.Guid == Trainer.Guid;
    if (Refresh) { Next.Selected = Trainer.Selected; Next.PendingPurchase = Trainer.PendingPurchase; }
    Trainer = MoveTemp(Next);
    ++TrainerRevision;
    if (GossipMenu.Guid==Trainer.Guid)
    {
        GossipMenu = {};
        OnGossipClosed.Broadcast();
    }
    if (Refresh) OnTrainerUpdate.Broadcast();
    else OnTrainerShow.Broadcast();
}

void FWowPacketHandler::HandleUnlearnedTrainerSpells(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    const uint32 Count = R.ReadU32();
    if (R.Remaining()%4 || Count != uint32(R.Remaining()/4)) return;
    UnlearnedTrainerSpells.Reset();
    for (uint32 Index=0; Index<Count; ++Index) UnlearnedTrainerSpells.Add(R.ReadU32());
    ++TrainerRevision;
    if (Trainer.Guid) OnTrainerUpdate.Broadcast();
}

void FWowPacketHandler::RequestTrainerList(uint64 Guid)
{
    if (!Guid || !OnSendPacket.IsBound()) return;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid),sizeof(Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_TRAINER_LIST,Data);
}

void FWowPacketHandler::BuyTrainerSpell(uint32 Spell)
{
    if (!Trainer.Guid || Trainer.PendingPurchase || !OnSendPacket.IsBound() || UnlearnedTrainerSpells.Contains(Spell)) return;
    const auto* Offer = Trainer.Offers.FindByPredicate([Spell](const FTrainerOffer& Row){ return Row.Spell==Spell; });
    if (!Offer || Offer->State!=0) return;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Trainer.Guid),sizeof(Trainer.Guid));
    Data.Append(reinterpret_cast<const uint8*>(&Spell),sizeof(Spell));
    Trainer.PendingPurchase = Spell;
    ++TrainerRevision;
    OnSendPacket.Execute(WowOpcode::CMSG_TRAINER_BUY_SPELL,Data);
}

void FWowPacketHandler::HandleTrainerBuySucceeded(FPacketReader& R)
{
    if (R.Remaining()!=12 || R.ReadU64()!=Trainer.Guid) return;
    const uint32 Spell = R.ReadU32();
    if (!Trainer.Guid || Trainer.PendingPurchase!=Spell || !Spell) return;
    Trainer.PendingPurchase = 0;
    if (auto* Offer = Trainer.Offers.FindByPredicate([Spell](const FTrainerOffer& Row){ return Row.Spell==Spell; }))
        Offer->State = 2;
    ++TrainerRevision;
    OnTrainerUpdate.Broadcast();
    RequestTrainerList(Trainer.Guid);
}

void FWowPacketHandler::HandleTrainerBuyFailed(FPacketReader& R)
{
    if (R.Remaining()!=16 || R.ReadU64()!=Trainer.Guid) return;
    const uint32 Spell = R.ReadU32();
    const uint32 Reason = R.ReadU32();
    if (!Trainer.Guid || Trainer.PendingPurchase!=Spell || !Spell) return;
    Trainer.PendingPurchase = 0;
    ++TrainerRevision;
    OnTrainerFailure.Broadcast(Reason);
    OnTrainerUpdate.Broadcast();
}

void FWowPacketHandler::CloseTrainer()
{
    if (!Trainer.Guid) return;
    Trainer = {};
    ++TrainerRevision;
    OnTrainerClosed.Broadcast();
}
