#pragma once

#include "WowPacketHandler.h"

// Item objectives are derived from owned stacks. A partial pickup can leave
// every player quest field unchanged. Match LuaPanelApi's CountItem semantics.
namespace WowQuestItemProgress
{
    inline TPair<uint32, int32> Contribution(const FWowPacketHandler& Handler, uint64 Guid)
    {
        const auto* Entity = Handler.EntityManager.Find(Guid);
        if (Entity && Entity->IsItem() && Handler.EntityManager.LocalPlayerGuid &&
            Entity->GetField64(ItemField::OWNER) == Handler.EntityManager.LocalPlayerGuid)
        {
            for (const auto& Quest : Handler.QuestLog)
            {
                const auto* Template = Handler.QuestTemplates.Find(Quest.QuestId);
                if (!Template) continue;
                for (uint32 Id : Template->ItemId)
                    if (Id && Id == Entity->Entry)
                        return {Id, FMath::Max(1, int32(Entity->GetField(ItemField::STACK_COUNT)))};
            }
        }
        return {0, 0};
    }
}
