#pragma once
#include "CoreMinimal.h"
#include "HAL/PlatformFile.h"

struct lua_State;
class FWowLuaVM;
class FWowFrameManager;
struct FWowFrameDef;
struct FWowFontStringElement;
struct FWowTextureElement;
struct FWowAnimationDef;
struct FWowXmlDirective;
class FWowFontManager;
struct lua_State;

struct FWowChatRecord
{
    uint32 LineId = 0;
    uint64 SenderGuid = 0;
    uint32 SenderContext = 0;
    uint32 ChannelId = 0;
    uint8 Type = 0;
    FString SenderName;
    FString Message;
    FString Description;
    double ReceivedAt = 0;
};

/**
 * Maps SMSG opcodes to WoW event names and dispatches events to registered frames.
 */
class WOWUI_API FWowEventSystem
{
public:
	/** Set the Lua VM and frame manager for event dispatch */
	void SetLuaVM(FWowLuaVM* InVM) { LuaVM = InVM; }
	void SetFrameManager(FWowFrameManager* InMgr) { FrameManager = InMgr; }
	FString ResolveText(const FString& Text) const;

	/** Register a frame to receive an event */
	void RegisterEvent(int64 FrameHandle, const FString& EventName);
	void RegisterAllEvents(int64 FrameHandle);
	bool IsEventRegistered(int64 FrameHandle, const FString& EventName) const;

	/** Unregister a frame from an event */
	void UnregisterEvent(int64 FrameHandle, const FString& EventName);

	/** Unregister a frame from all events */
	void UnregisterAllEvents(int64 FrameHandle);

	/** Fire an event to all registered frames, calling their OnEvent Lua handlers */
	void FireEvent(const FString& EventName, const TArray<FString>& Args = {});
	void FireEventTyped(const FString& EventName,TFunctionRef<int32(lua_State*)> PushArguments);
	void FireEventNumbers(const FString& EventName,const TArray<double>& Args);
    void FireEventBoolean(const FString& EventName,bool Value);
    void FireEventStringNumber(const FString& EventName,const FString& Text,double Number);
	void FireChatMessage(uint8 Type, uint32 Language, uint64 SenderGuid,
		const FString& SenderName, const FString& Message, const FString& Channel, uint32 Achievement=0,
		const FString& Flags = FString(), uint32 SenderContext = 0);
    const FWowChatRecord* FindChatRecord(uint32 LineId, const FString& Name, const FString& Text) const;
    void RestoreChatHistory(FWowEventSystem& Previous);
    static void RegisterPlayerLogging(lua_State* L);
    void RestorePlayerLogging(FWowEventSystem& Previous);
    bool IsCombatLogging() const { return CombatLogFile.IsValid(); }
    void WriteCombatLog(lua_State* L, int32 First, int32 Count, bool bHasSpell);
	void FireExplorationExperience(const FString& AreaName, uint32 Experience, bool bExperienceEnabled);
    void FireExperienceGain(class FWowPacketHandler& Packets, const struct FWowExperienceGain& Gain);
    void FirePetSpellNotice(uint32 SpellId, bool bLearned);
    void FirePetTameFailure(uint8 Reason);
    void FirePetCooldownUpdate();

	/** Compile a script handler for a frame and store the Lua function reference */
	void SetFrameScript(int64 Handle, const FString& ScriptName, const FString& Code);

	/** Store an already-ref'd Lua function as a script handler (for SetScript with function arg) */
	void SetFrameScriptRef(int64 Handle, const FString& ScriptName, int32 LuaRef);

	/** Create or update a Lua table representing a frame (sets it as a named global if the frame has a name) */
	void CreateFrameObject(int64 Handle, const FString& FrameName, int32 FrameID = 0);
    void BindFrameParentKey(int64 Parent,int64 Child,const FString& Key);
	/** Push the canonical Lua object, including unnamed frames, onto a stack in this Lua VM. */
	bool PushFrameObject(int64 Handle, lua_State* TargetState = nullptr);

	/** Create the canonical Lua texture/fontstring object and export its name when available. */
	void CreateTextureRegionGlobal(const FString& RegionName, int64 ParentHandle = -1, const FString& ObjectType = TEXT("Texture"),
        const FString& InitialText = FString(), bool bStatusBarFill = false, bool bAnonymous = false,
        bool bKeepAnonymousAlias = false);
    bool PushRegionObject(const FString& RegionName, lua_State* Target);
    void SetRegionObjectParent(const FString& RegionName, int64 ParentHandle);
    void ReleaseRegionObject(const FString& RegionName);
    void RegisterStatusBarTextureObject(const FString& RegionName, lua_State* Source, int32 ObjectIndex);
    bool PushStatusBarTextureObject(const FString& RegionName, lua_State* Target);
    void ReleaseStatusBarTextureObject(const FString& RegionName, bool bClearGlobalAlias);
	void ApplyRegionFont(const FString& RegionName, const FString& FontName, const FWowFontStringElement* Overrides = nullptr);
	TOptional<FLinearColor> GetFontObjectColor(const FString& FontName) const;
    FString GetFontObjectHorizontalJustification(const FString& FontName) const;
    static void RegisterFontDefinition(FWowLuaVM* VM,FWowFontManager* Fonts,const FWowXmlDirective& Definition);
	void InitializeTextureRegion(const FWowTextureElement& Texture,const FString& Layer);
    /** Parent is on top of the Lua stack; pushes its new animation group. */
    bool CreateAnimationGroup(const FWowAnimationDef& Definition);
    void TickAnimations(float DeltaTime);

	/** Alias an existing named Lua global object to another global name. */
	void AliasGlobalObject(const FString& ExistingName, const FString& AliasName);

	/** Remove all compiled scripts and the Lua frame object for a handle */
	void RemoveFrameScripts(int64 Handle);

	/** Compile all scripts from a frame definition */
	void CompileFrameScripts(int64 Handle, const FWowFrameDef& Def);

	/** Defer OnLoad execution until EndOnLoadBatch completes. */
	void BeginOnLoadBatch();
	void EndOnLoadBatch();

	/** Dispatch OnUpdate handlers on all frames that have one (call every tick) */
	void TickOnUpdate(float DeltaTime);

	/** Run a named script handler on a specific frame.
	 *  StringArgs are pushed as string arguments after self.
	 *  Returns true if the script existed and ran. */
	bool RunFrameScript(int64 Handle, const FString& ScriptName, const TArray<FString>& StringArgs = {});
	bool HasFrameScript(int64 Handle,const FString& Name) const { const auto* Scripts=ScriptRefs.Find(Handle); return Scripts && Scripts->Contains(Name); }

	/** Run a click-style handler with a string button arg and a real Lua boolean for `down`. */
	bool RunFrameClickScript(int64 Handle, const FString& ScriptName, const FString& Button, bool bMouseDown);

	/** Read a frame's Lua attribute (__attr_<name>) as a string. Returns empty if not set. */
	FString GetFrameAttribute(int64 Handle, const FString& AttrName) const;

	/** Read a frame's __id field as an integer. Returns 0 if not set. */
	int32 GetFrameID(int64 Handle) const;

	/** Map a server opcode to a WoW event name */
	static FString OpcodeToEvent(uint16 Opcode);

private:
    void WriteChatLog(uint8 Type, uint32 Language, const FString& Kind, const FString& Sender,
        const FString& Message, const FString& DisplayChannel);
    static int32 LuaPlayerLogging(lua_State* L, bool bCombat);
    TUniquePtr<IFileHandle> ChatLogFile;
    TUniquePtr<IFileHandle> CombatLogFile;
    uint32 NextChatLineId = 0;
    TArray<FWowChatRecord> ChatRecords;
    uint32 RecordChat(uint8 Type, uint64 SenderGuid, uint32 SenderContext, uint32 ChannelId,
        const FString& SenderName, const FString& Message, const FString& Channel, uint64 LocalGuid);
	void NotifyLuaErrorHandler(lua_State* L, int32 ErrorStatus);
	bool bInLuaErrorHandler = false;
	FWowLuaVM* LuaVM = nullptr;
	FWowFrameManager* FrameManager = nullptr;
    int32 AnimationFactoryRef=-2,AnimationTickRef=-2;

	/** Event name -> set of registered frame handles */
	TMap<FString, TSet<int64>> EventRegistrations;
	// All-event subscribers can opt out of individual events without enumerating
	// the entire event catalogue. They never also appear in EventRegistrations.
	TMap<int64, TSet<FString>> AllEventExclusions;

	/** Compiled script Lua references: Handle -> {ScriptName -> LuaRef} */
	TMap<int64, TMap<FString, int32>> ScriptRefs;

	/** Lua frame object references: Handle -> LuaRef */
	TMap<int64, int32> FrameObjectRefs;
    TMap<FString, int32> StatusBarTextureRefs;
    TMap<FString, int32> RegionObjectRefs;

	/** Frames that have an OnUpdate script handler */
	TSet<int64> OnUpdateFrames;

	int32 DeferredOnLoadDepth = 0;
	TArray<int64> DeferredOnLoadHandles;
};
