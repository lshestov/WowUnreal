#include "WowConnectionManager.h"
#include "WowOpcodes.h"

namespace
{
constexpr uint32 ItemTextTranslated = 2;
constexpr int32 MaxTextBytes = 8000;
constexpr int32 MaxPageCount = 256;
constexpr double RequestTimeout = 8.;
}

void FWowPacketHandler::RegisterItemTextHandlers()
{
    Handlers.Add(WowOpcode::SMSG_READ_ITEM_OK, &FWowPacketHandler::HandleReadItemOK);
    Handlers.Add(WowOpcode::SMSG_READ_ITEM_FAILED, &FWowPacketHandler::HandleReadItemFailed);
    Handlers.Add(WowOpcode::SMSG_PAGE_TEXT_QUERY_RESPONSE, &FWowPacketHandler::HandlePageText);
    Handlers.Add(WowOpcode::SMSG_GAMEOBJECT_PAGETEXT, &FWowPacketHandler::HandleGameObjectPageText);
    OnGameObjectTemplate.AddRaw(this, &FWowPacketHandler::OnReadingGameObjectTemplate);
    OnPlayerNameReceived.AddRaw(this, &FWowPacketHandler::OnItemTextCreatorName);
}

void UWowConnectionManager::SendReadItem(uint8 Bag, uint8 Slot, uint64 ItemGuid)
{
    if (GetState() != EWowSessionState::WorldInGame || !ItemGuid || IsItemInTrade(ItemGuid) || IsItemInOutgoingMail(ItemGuid)
        || PacketHandler.GetActiveMover() != PacketHandler.EntityManager.LocalPlayerGuid) return;
    const auto* Item = ResolveCursorSource(Bag, Slot);
    if (Item && Item->Guid == ItemGuid && !Item->IsWrapped()) PacketHandler.ReadInventoryItem(Bag, Slot, ItemGuid);
}

void FWowPacketHandler::ReadInventoryItem(uint8 Bag, uint8 Slot, uint64 ItemGuid)
{
    const auto* Item = EntityManager.FindItem(ItemGuid);
    const auto* Template = Item ? ItemTemplates.Find(Item->Entry) : nullptr;
    if (!Item || !Template) return;
    const uint32 Flags = Item->GetField(ItemField::FLAGS);
    const bool bLetter = Item->HasLetterText();
    if (!bLetter && !Template->PageText) return;
    if (ItemText.Guid == ItemGuid)
    {
        CloseItemText();
        return;
    }
    if (bLetter || (Flags & ItemTextTranslated) || ApprovedItemTextGuids.Contains(ItemGuid))
    {
        OpenInventoryItemText(*Item, *Template, bLetter);
        return;
    }
    if (!OnSendPacket.IsBound()) return;
    const double Now = FPlatformTime::Seconds();
    if (PendingItemReadGuid == ItemGuid && PendingItemReadUntil > Now) return;
    CloseItemText();
    PendingItemReadGuid = ItemGuid;
    PendingItemReadUntil = Now + RequestTimeout;
    OnSendPacket.Execute(WowOpcode::CMSG_READ_ITEM, {Bag, Slot});
}

void FWowPacketHandler::OpenInventoryItemText(const FWowItemEntity& Item, const FWowItemTemplate& Template, bool bLetter)
{
    FItemTextDocument Document;
    Document.Guid = Item.Guid;
    Document.Creator = Item.GetCreatorGuid();
    Document.Material = Template.PageMaterial;
    Document.Name = Template.Name;
    Document.bLetter = bLetter;
    if (!bLetter) Document.Pages.Add(Template.PageText);
    OpenItemText(MoveTemp(Document));
}

void FWowPacketHandler::HandleReadItemOK(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint64 Guid = R.ReadU64();
    if (!Guid || Guid != PendingItemReadGuid) return;
    PendingItemReadGuid = 0;
    const auto* Item = EntityManager.FindItem(Guid);
    const auto* Template = Item ? ItemTemplates.Find(Item->Entry) : nullptr;
    if (!Item || !Template || !Template->PageText) return;
    ApprovedItemTextGuids.Add(Guid);
    OpenInventoryItemText(*Item, *Template, false);
}

void FWowPacketHandler::HandleReadItemFailed(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint64 Guid = R.ReadU64();
    if (Guid && Guid == PendingItemReadGuid) CloseItemText();
}

void FWowPacketHandler::HandleGameObjectPageText(FPacketReader& R)
{
    if (R.Remaining() == 8) ReadWorldItemText(R.ReadU64());
}

void FWowPacketHandler::ReadWorldItemText(uint64 Guid)
{
    const auto* Object = EntityManager.FindGameObject(Guid);
    if (!Object || (Object->GetGameObjectType() != WowGameObjectType::TEXT_OBJECT && Object->GetGameObjectType() != WowGameObjectType::GOOBER)) return;
    if (ItemText.Guid == Guid)
    {
        CloseItemText();
        return;
    }
    const auto* Template = GameObjectTemplates.Find(Object->Entry);
    if (!Template)
    {
        if (MissingGameObjects.Contains(Object->Entry)) return;
        CloseItemText();
        PendingWorldItemText = Guid;
        RequestGameObjectTemplate(Object->Entry, Guid);
        return;
    }
    if (!Template->PageText()) return;
    FItemTextDocument Document;
    Document.Guid = Guid;
    Document.Material = Template->PageMaterial();
    Document.Name = Template->Name;
    Document.Pages.Add(Template->PageText());
    OpenItemText(MoveTemp(Document));
}

void FWowPacketHandler::OnReadingGameObjectTemplate(uint32 Entry)
{
    if (!PendingWorldItemText) return;
    const auto* Object = EntityManager.FindGameObject(PendingWorldItemText);
    if (!Object) PendingWorldItemText = 0;
    else if (Object->Entry == Entry)
    {
        const uint64 Guid = PendingWorldItemText;
        PendingWorldItemText = 0;
        ReadWorldItemText(Guid);
    }
}

void FWowPacketHandler::OpenItemText(FItemTextDocument Document)
{
    CloseItemText();
    const uint64 Guid = Document.Guid;
    ItemText = MoveTemp(Document);
    OnItemTextBegin.Broadcast();
    if (ItemText.Guid != Guid) return;
    if (ItemText.Creator && ItemText.Creator != EntityManager.LocalPlayerGuid) RequestPlayerName(ItemText.Creator);
    if (ItemText.bLetter)
    {
        if (!FindLetterText(Guid)) RequestLetterText(Guid);
        RefreshLetterRead(Guid);
    }
    else DeliverItemTextPage();
}

void FWowPacketHandler::RefreshLetterRead(uint64 Guid)
{
    if (!Guid || ItemText.Guid != Guid || !ItemText.bLetter) return;
    if (FindLetterText(Guid)) OnItemTextReady.Broadcast();
    else if (HasLetterTextFailed(Guid)) CloseItemText();
}

void FWowPacketHandler::OnItemTextCreatorName(uint64 Guid, const FString&)
{
    if (ItemText.Creator == Guid && GetItemTextBody()) OnItemTextReady.Broadcast();
}

const FString* FWowPacketHandler::GetItemTextBody() const
{
    if (ItemText.bLetter) return FindLetterText(ItemText.Guid);
    if (!ItemText.Pages.IsValidIndex(ItemText.Page)) return nullptr;
    const auto* Page = ItemTextPages.Find(ItemText.Pages[ItemText.Page]);
    return Page ? &Page->Text : nullptr;
}

void FWowPacketHandler::DeliverItemTextPage()
{
    if (!ItemText.Pages.IsValidIndex(ItemText.Page)) return;
    const uint32 PageId = ItemText.Pages[ItemText.Page];
    if (ItemTextPages.Contains(PageId))
    {
        OnItemTextReady.Broadcast();
        return;
    }
    const double Now = FPlatformTime::Seconds();
    if (!OnSendPacket.IsBound() || ExpectedItemTextPages.FindRef(PageId) > Now) return;
    ExpectedItemTextPages.Add(PageId, Now + RequestTimeout);
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(&PageId), sizeof(PageId));
    Body.Append(reinterpret_cast<const uint8*>(&ItemText.Guid), sizeof(ItemText.Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_PAGE_TEXT_QUERY, Body);
}

void FWowPacketHandler::HandlePageText(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    const uint32 PageId = R.ReadU32();
    if (!PageId || !ExpectedItemTextPages.Contains(PageId)) return;
    int32 TextBytes = 0;
    while (TextBytes < R.Remaining() && R.Data[R.Pos + TextBytes]) ++TextBytes;
    if (TextBytes >= MaxTextBytes || R.Remaining() != TextBytes + 5) return;
    FString Text = R.ReadCString();
    const uint32 Next = R.ReadU32();
    ExpectedItemTextPages.Remove(PageId);
    ItemTextPages.Add(PageId, FItemTextPage{MoveTemp(Text), Next});
    if (Next && !ItemTextPages.Contains(Next) && !ExpectedItemTextPages.Contains(Next)) ExpectedItemTextPages.Add(Next, 0.);
    if (ItemText.Pages.IsValidIndex(ItemText.Page) && ItemText.Pages[ItemText.Page] == PageId) OnItemTextReady.Broadcast();
}

bool FWowPacketHandler::HasNextItemTextPage() const
{
    if (!ItemText.Pages.IsValidIndex(ItemText.Page)) return false;
    if (ItemText.Pages.IsValidIndex(ItemText.Page + 1)) return true;
    const auto* Page = ItemTextPages.Find(ItemText.Pages[ItemText.Page]);
    return Page && Page->Next && ItemText.Pages.Num() < MaxPageCount && !ItemText.Pages.Contains(Page->Next);
}

void FWowPacketHandler::MoveItemTextPage(int32 Delta)
{
    if (Delta == 1 && HasNextItemTextPage())
    {
        if (!ItemText.Pages.IsValidIndex(ItemText.Page + 1))
            ItemText.Pages.Add(ItemTextPages.FindChecked(ItemText.Pages[ItemText.Page]).Next);
        ++ItemText.Page;
    }
    else if (Delta == -1 && ItemText.Page > 0) --ItemText.Page;
    else return;
    DeliverItemTextPage();
}

void FWowPacketHandler::CloseItemText()
{
    PendingItemReadGuid = 0;
    PendingItemReadUntil = 0.;
    PendingWorldItemText = 0;
    if (!ItemText.Guid) return;
    ItemText = {};
    OnItemTextClosed.Broadcast();
}

void FWowPacketHandler::ResetItemText()
{
    CloseItemText();
    ResetLetterTexts();
    ItemTextPages.Reset();
    ExpectedItemTextPages.Reset();
    ApprovedItemTextGuids.Reset();
}
