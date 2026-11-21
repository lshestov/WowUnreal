#pragma once
#include "CoreMinimal.h"

class FMpqManager;
class FWowAssetCache;
class USkeletalMeshComponent;
class AActor;
class USceneComponent;
struct FM2Data;

/**
 * Loads and attaches equipment (weapons, shoulders, helmets) to character models.
 * Uses ItemDisplayInfo.dbc to find model paths, then loads M2 models and
 * parents them to attachment points on the character skeleton.
 */
class WOWASSETS_API FWowEquipmentManager
{
public:
    /** Well-known attachment point IDs from M2 format (wowdev.wiki/M2#Attachments)
     *  0=MountPoint/LeftWrist, 1=RightPalm, 2=LeftPalm, 5=RShoulder, 6=LShoulder,
     *  11=Helmet, 12=Back, 26=RightBackSheath */
    enum class EAttachmentPoint : uint32
    {
        ShieldInHand = 0,   // LEFT_WRIST — shield drawn in the character screen
        RightHand = 1,       // RIGHT_PALM — main-hand weapon grip
        LeftHand = 2,        // LEFT_PALM — off-hand weapon grip
        RightShoulder = 5,
        LeftShoulder = 6,
        Helmet = 11,
        Back = 12,           // BACK — cape/cloak attachment
        Shield = 26,         // Existing preview attachment
        MainHandSheath = 26,
        OffHandSheath = 27,
        ShieldSheath = 28,
        MainHandBack = 30,
        OffHandBack = 31,
        MainHandHip = 32,
        OffHandHip = 33,
        None = MAX_uint32
    };

    // Slots are main hand, off hand and ranged, in UNIT_VIRTUAL_ITEM_SLOT_ID order.
    static EAttachmentPoint GetWorldHandAttachment(uint8 Slot, uint32 InventoryType, uint32 Sheath, uint8 SheathState);

    struct FWorldHandSlot
    {
        uint32 DisplayId = 0;
        EAttachmentPoint Attachment = EAttachmentPoint::None;
        TWeakObjectPtr<USceneComponent> Component;
    };
    static void UpdateWorldHandSlot(FMpqManager* Mpq, FWowAssetCache* Cache,
        USkeletalMeshComponent* Mesh, const FM2Data& Model, FWorldHandSlot& Slot,
        uint32 DisplayId, EAttachmentPoint Attachment);

    /**
     * Attach a weapon or equipment model to a character's attachment point.
     * Loads the item's M2 model and parents it to the specified bone.
     * @param ItemDisplayId  ItemDisplayInfo.dbc ID
     * @param AttachPoint    Which attachment point to use
     * @param CharacterMesh  The character's skeletal mesh component
     * @param CharacterM2    The character's parsed M2 data (for attachment bone lookup)
     * @return The spawned static/skeletal mesh component, or nullptr
     */
    static USceneComponent* AttachEquipment(FMpqManager* Mpq, FWowAssetCache* Cache,
        uint32 ItemDisplayId, EAttachmentPoint AttachPoint,
        USkeletalMeshComponent* CharacterMesh, const FM2Data& CharacterM2, uint32 RaceId, uint32 Gender,
        bool bWorldHandItem = false);

    /** Get the bone name for a given attachment point from M2 data */
    static FName GetAttachmentBoneName(const FM2Data& M2Data, EAttachmentPoint AttachPoint);
    static FVector GetAttachmentOffset(const FM2Data& M2Data, EAttachmentPoint AttachPoint);
    static void ClearEquipment(USkeletalMeshComponent* Mesh);
    static void CopyEquipment(USkeletalMeshComponent* Source, USkeletalMeshComponent* Target);

    /** Resolve a display ID into a concrete M2/BLP pair for a specific attachment point. */
    static bool ResolveEquipmentPaths(FMpqManager* Mpq, uint32 ItemDisplayId, EAttachmentPoint AttachPoint,
        FString& OutModelPath, FString* OutTexturePath = nullptr, uint32 RaceId = 0, uint32 Gender = 0,
        bool bWorldHandItem = false);
};
