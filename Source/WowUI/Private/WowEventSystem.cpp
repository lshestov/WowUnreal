#include "WowEventSystem.h"
#include "WowChatColors.h"
#include "WowChatLanguage.h"
#include "WowLuaVM.h"
#include "WowFrameTypes.h"
#include "WowFrameManager.h"
#include "WowFontManager.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowUpdateFields.h"
#include "Formats/Dbc/DbcStore.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowEvent, Log, All);

#if HAS_LUA
namespace
{
	constexpr int32 MaxLegacyLuaArgs = 9;
	const char* LegacyArgNames[MaxLegacyLuaArgs] = {
		"arg1", "arg2", "arg3", "arg4", "arg5", "arg6", "arg7", "arg8", "arg9"
	};

	struct FLuaSavedGlobal
	{
		const char* Name = nullptr;
		int32 Ref = LUA_NOREF;
	};

	static void SaveAndSetLuaGlobal(lua_State* L, const char* Name, int32 StackIndex, TArray<FLuaSavedGlobal>& SavedGlobals)
	{
		lua_getglobal(L, Name);
		FLuaSavedGlobal& Saved = SavedGlobals.AddDefaulted_GetRef();
		Saved.Name = Name;
		Saved.Ref = luaL_ref(L, LUA_REGISTRYINDEX);

		if (StackIndex != 0)
		{
			lua_pushvalue(L, StackIndex);
		}
		else
		{
			lua_pushnil(L);
		}
		lua_setglobal(L, Name);
	}

	static int32 GetLuaAbsIndex(lua_State* L, int32 StackIndex)
	{
		return StackIndex > 0 || StackIndex <= LUA_REGISTRYINDEX
			? StackIndex
			: lua_gettop(L) + StackIndex + 1;
	}

	static void RestoreLuaGlobals(lua_State* L, TArray<FLuaSavedGlobal>& SavedGlobals)
	{
		for (int32 Index = SavedGlobals.Num() - 1; Index >= 0; --Index)
		{
			const FLuaSavedGlobal& Saved = SavedGlobals[Index];
			lua_rawgeti(L, LUA_REGISTRYINDEX, Saved.Ref);
			lua_setglobal(L, Saved.Name);
			luaL_unref(L, LUA_REGISTRYINDEX, Saved.Ref);
		}
		SavedGlobals.Reset();
	}

	static const char* GetLuaErrorText(lua_State* L, size_t* Length = nullptr)
	{
		if (lua_type(L, -1) == LUA_TSTRING)
		{
			return lua_tolstring(L, -1, Length);
		}
		static constexpr char Fallback[] = "non-string Lua error";
		if (Length)
		{
			*Length = sizeof(Fallback) - 1;
		}
		return Fallback;
	}

	struct FLuaErrorMessage
	{
		const char* Text = nullptr;
		size_t Length = 0;
	};

	static int CallInstalledLuaErrorHandler(lua_State* L)
	{
		const auto* Message = static_cast<const FLuaErrorMessage*>(lua_touserdata(L, 1));
		lua_pushliteral(L, "_ERRORHANDLER");
		lua_rawget(L, LUA_GLOBALSINDEX);
		if (lua_isfunction(L, -1))
		{
			lua_pushlstring(L, Message->Text, Message->Length);
			lua_call(L, 1, 0);
		}
		return 0;
	}

	static void SetWowHandlerGlobals(lua_State* L, int32 SelfIndex, int32 EventIndex, const TArray<int32>& ArgIndices, TArray<FLuaSavedGlobal>& SavedGlobals)
	{
		SavedGlobals.Reset();
		SavedGlobals.Reserve(2 + MaxLegacyLuaArgs);

		const int32 AbsSelfIndex = SelfIndex != 0 ? GetLuaAbsIndex(L, SelfIndex) : 0;
		const int32 AbsEventIndex = EventIndex != 0 ? GetLuaAbsIndex(L, EventIndex) : 0;

		SaveAndSetLuaGlobal(L, "this", AbsSelfIndex, SavedGlobals);
		SaveAndSetLuaGlobal(L, "event", AbsEventIndex, SavedGlobals);

		for (int32 ArgIndex = 0; ArgIndex < MaxLegacyLuaArgs; ++ArgIndex)
		{
			const int32 StackIndex = ArgIndex < ArgIndices.Num() && ArgIndices[ArgIndex] != 0
				? GetLuaAbsIndex(L, ArgIndices[ArgIndex])
				: 0;
			SaveAndSetLuaGlobal(L, LegacyArgNames[ArgIndex], StackIndex, SavedGlobals);
		}
	}

	static bool RunOnLoadHandler(
		lua_State* L,
		FWowFrameManager* FrameManager,
		TMap<int64, TMap<FString, int32>>& ScriptRefs,
		TMap<int64, int32>& FrameObjectRefs,
		int64 Handle,
		const FString& FrameName)
	{
		TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
		if (!FrameScripts)
		{
			return false;
		}

		int32* OnLoadRef = FrameScripts->Find(TEXT("OnLoad"));
		if (!OnLoadRef)
		{
			return false;
		}

		lua_rawgeti(L, LUA_REGISTRYINDEX, *OnLoadRef);
		if (!lua_isfunction(L, -1))
		{
			lua_pop(L, 1);
			return false;
		}

		int32* FrameRef = FrameObjectRefs.Find(Handle);
		if (FrameRef)
		{
			lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
		}
		else
		{
			lua_newtable(L);
		}

		TArray<FLuaSavedGlobal> SavedGlobals;
		SetWowHandlerGlobals(L, lua_gettop(L), 0, TArray<int32>(), SavedGlobals);

		const double Started=FPlatformTime::Seconds();
		if (FWowLuaVM::CallWithAddonMemory(L, 1, 0) != 0)
		{
			RestoreLuaGlobals(L, SavedGlobals);
			UE_LOG(LogWowEvent, Error, TEXT("OnLoad error [%lld] %s: %hs"),
				Handle, *FrameName, lua_tostring(L, -1));
			lua_pop(L, 1);

			if (FrameManager)
			{
				FrameManager->SetFrameVisible(Handle, false);
			}
		}
		else
		{
			RestoreLuaGlobals(L, SavedGlobals);
		}

		const double Milliseconds=(FPlatformTime::Seconds()-Started)*1000;
		if(Milliseconds>100) UE_LOG(LogWowEvent,Log,TEXT("Slow OnLoad %s: %.1f ms"),*FrameName,Milliseconds);
		return true;
	}
}
#endif

void FWowEventSystem::RegisterEvent(int64 FrameHandle, const FString& EventName)
{
	if (auto* Excluded = AllEventExclusions.Find(FrameHandle))
	{
		Excluded->Remove(EventName);
		return;
	}
	EventRegistrations.FindOrAdd(EventName).Add(FrameHandle);
	UE_LOG(LogWowEvent, Verbose, TEXT("Frame %lld registered for event: %s"), FrameHandle, *EventName);
}

void FWowEventSystem::RegisterAllEvents(int64 FrameHandle)
{
	UnregisterAllEvents(FrameHandle);
	AllEventExclusions.Add(FrameHandle);
}

bool FWowEventSystem::IsEventRegistered(int64 FrameHandle, const FString& EventName) const
{
	if (const auto* Excluded = AllEventExclusions.Find(FrameHandle))
		return !Excluded->Contains(EventName);
	const auto* Handles = EventRegistrations.Find(EventName);
	return Handles && Handles->Contains(FrameHandle);
}

void FWowEventSystem::UnregisterEvent(int64 FrameHandle, const FString& EventName)
{
	if (auto* Excluded = AllEventExclusions.Find(FrameHandle))
	{
		Excluded->Add(EventName);
		return;
	}
	if (TSet<int64>* Handles = EventRegistrations.Find(EventName))
	{
		Handles->Remove(FrameHandle);
		if (Handles->Num() == 0)
		{
			EventRegistrations.Remove(EventName);
		}
	}
}

void FWowEventSystem::UnregisterAllEvents(int64 FrameHandle)
{
	if (AllEventExclusions.Remove(FrameHandle)) return;
	TArray<FString> EmptyKeys;
	for (auto& Pair : EventRegistrations)
	{
		Pair.Value.Remove(FrameHandle);
		if (Pair.Value.Num() == 0)
		{
			EmptyKeys.Add(Pair.Key);
		}
	}
	for (const FString& Key : EmptyKeys)
	{
		EventRegistrations.Remove(Key);
	}
}

void FWowEventSystem::FireChatMessage(uint8 Type, uint32 Language, uint64 SenderGuid,
	const FString& SenderName, const FString& Message, const FString& Channel, uint32 Achievement, const FString& Flags, uint32 SenderContext)
{
	const TCHAR* Kind = WowChatColors::GetPacketTypeName(Type);
	const FString Event = FString(TEXT("CHAT_MSG_")) + Kind;
	FString Body=Message;
	if((Type==48 || Type==49) && Achievement)
		if(const auto* Row=FDbcStore::Get().Achievements().Achievement(Achievement))
			Body.ReplaceInline(TEXT("$a"),*FString::Printf(TEXT("|cffffff00|Hachievement:%u:%016llX:1:0:0:0:0:0:0:0|h[%s]|h|r"),Achievement,SenderGuid,*Row->Name),ESearchCase::CaseSensitive);
    uint32 ChannelId=0; int32 ChannelNumber=0; FString Display=Channel;
#if HAS_LUA
    const auto* Context = LuaVM && LuaVM->GetState() ? WowLuaApi::GetContext(LuaVM->GetState()) : nullptr;
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    if (Type == 17 && Connection)
        if (const auto* Row = Connection->PacketHandler.FindChannel(Channel)) {ChannelId=Row->Id; ChannelNumber=Row->Number; Display=FString::Printf(TEXT("%d. %s"),ChannelNumber,*Row->Name);}
    const auto* Entities = Context && Context->EntityManager ? Context->EntityManager :
        (Connection ? &Connection->PacketHandler.EntityManager : nullptr);
    const uint64 LocalGuid = Entities ? Entities->LocalPlayerGuid : 0;
    const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
    if (Player && Language && Language != MAX_uint32)
    {
        constexpr uint32 GameMaster = 0x8;
        if (Player->GetField(PlayerField::FLAGS) & GameMaster)
            Language = 0;
        else if (Connection && FDbcStore::Get().AreChatLanguagesReady())
        {
            const auto Ranks = WowChatLanguage::SkillRanks(*Player, Connection->PacketHandler.KnownSpells);
            Body = WowChatLanguage::Translate(Body, Language, Ranks.FindRef(Language));
        }
    }
#else
    const uint64 LocalGuid = 0;
#endif
	const auto* LanguageEntry = FDbcStore::Get().ChatLanguage(Language);
	const FString LanguageName = LanguageEntry ? LanguageEntry->Name : FString();
    if (ChatLogFile) WriteChatLog(Type, Language, Kind, SenderName, Body, Display);
    const uint32 LineId = RecordChat(Type, SenderGuid, SenderContext, ChannelId, SenderName, Body, Channel, LocalGuid);
	FireEvent(Event, {Body,SenderName,LanguageName,Display,TEXT(""),Flags,FString::FromInt(ChannelId),FString::FromInt(ChannelNumber),Channel,TEXT(""),LexToString(LineId),
        (SenderGuid & 0xF000000000000000ull) == 0 && (SenderGuid & 0xF07FFFFFFFFFFFFFull) != 0
            ? FString::Printf(TEXT("0x%016llX"), SenderGuid) : FString()});
}

void FWowEventSystem::FireExperienceGain(FWowPacketHandler& Packets, const FWowExperienceGain& Gain)
{
#if HAS_LUA
    if (!LuaVM || !LuaVM->GetState()) return;
    const auto* Player=Packets.EntityManager.GetLocalPlayer();
    FString Key;
    TArray<FString> Args;
    const int64 Amount=int32(Gain.Amount);
    if (Player && Player->Guid==Gain.Victim)
    {
        Key=TEXT("COMBATLOG_XPLOSS_FIRSTPERSON_UNNAMED");
        Args.Add(LexToString(-Amount));
    }
    else
    {
        const auto* Unit=Packets.EntityManager.FindUnit(Gain.Victim);
        FString Name;
        if (Unit) Name=Unit->IsPlayer() ? Packets.PlayerNameCache.FindRef(Unit->Guid) : Packets.CreatureNameCache.FindRef(Unit->Entry);
        if (Unit && Name.IsEmpty()) Name=ResolveText(TEXT("UNKNOWNOBJECT"));
        const uint32 Rest=Gain.Recruit ? 6 : Player ? Player->GetFieldByte(PlayerField::BYTES_2,3) : 0;
        const auto* Rested=FDbcStore::Get().RestState(Rest);
        int64 GroupDifference=0;
        if (Unit && Gain.Kind==0 && Rested && Rest>0 && Rest!=3 && Rest<=6 && Rested->Factor!=0.f && Rested->Factor!=1.f)
        {
            Key=FString::Printf(TEXT("COMBATLOG_XPGAIN_EXHAUSTION%u"),Rest==6 ? 1u : Rest);
            const int64 Bonus=Amount-int64(Gain.Base);
            Args={Name,LexToString(Amount),FString::Printf(TEXT("%+lld"),Bonus),Rested->Name};
            GroupDifference=int64(Gain.Base)-int64(double(Gain.Base)/Gain.GroupRate);
        }
        else if (Gain.Recruit && (Gain.Kind==1 || Gain.Kind==6) && Rested)
        {
            Key=TEXT("COMBATLOG_XPGAIN_QUEST");
            const int64 Bonus=FMath::RoundToInt64(Amount*(2./3.));
            Args={LexToString(Amount),FString::Printf(TEXT("%+lld"),Bonus),Rested->Name};
        }
        else
        {
            Key=Unit ? TEXT("COMBATLOG_XPGAIN_FIRSTPERSON") : TEXT("COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED");
            if (Unit) Args.Add(Name);
            Args.Add(LexToString(Amount));
            GroupDifference=Amount-int64(double(Amount)/Gain.GroupRate);
        }
        if (GroupDifference)
        {
            Key+=GroupDifference>0 ? TEXT("_GROUP") : TEXT("_RAID");
            Args.Add(LexToString(FMath::Abs(GroupDifference)));
        }
    }
    lua_State* L=LuaVM->GetState();
    const int32 Top=lua_gettop(L);
    lua_getglobal(L,"format");
    lua_getglobal(L,TCHAR_TO_UTF8(*Key));
    for (const FString& Arg : Args) lua_pushstring(L,TCHAR_TO_UTF8(*Arg));
    FString Text;
    if (lua_pcall(L,Args.Num()+1,1,0)==0 && lua_isstring(L,-1)) Text=UTF8_TO_TCHAR(lua_tostring(L,-1));
    lua_settop(L,Top);
    if (!Text.IsEmpty()) FireChatMessage(0x21,0,0,FString(),Text,FString());
#endif
}

void FWowEventSystem::FireExplorationExperience(const FString& AreaName, uint32 Experience, bool bExperienceEnabled)
{
	if (AreaName.IsEmpty()) return;

	const FString DiscoveryKey = TEXT("ERR_ZONE_EXPLORED");
	const FString DiscoveryFormat = ResolveText(DiscoveryKey);
	if (DiscoveryFormat != DiscoveryKey)
		FireEvent(TEXT("UI_INFO_MESSAGE"), {DiscoveryFormat.Replace(TEXT("%s"), *AreaName, ESearchCase::CaseSensitive)});

	if (Experience == 0 || !bExperienceEnabled) return;

	const FString ExperienceKey = TEXT("ERR_ZONE_EXPLORED_XP");
	const FString ExperienceFormat = ResolveText(ExperienceKey);
	if (ExperienceFormat != ExperienceKey)
	{
		const FString Message = ExperienceFormat.Replace(TEXT("%d"), *LexToString(Experience), ESearchCase::CaseSensitive)
			.Replace(TEXT("%s"), *AreaName, ESearchCase::CaseSensitive);
		FireChatMessage(0, 0, 0, FString(), Message, FString());
	}
}

void FWowEventSystem::FireEvent(const FString& EventName,const TArray<FString>& Args)
{
    if (EventName == TEXT("PLAYER_LEAVING_WORLD"))
    {
        ChatLogFile.Reset();
        CombatLogFile.Reset();
    }
#if HAS_LUA
    FireEventTyped(EventName,[&](lua_State* L)
    {
        // The channel suffix (arg10) is numeric even for unsuffixed channels.
        // ChatFrame compares it to zero before displaying a join or leave.
        const bool bChat = EventName.StartsWith(TEXT("CHAT_MSG_"));
		for (int32 Index = 0; Index < Args.Num(); ++Index)
		{
            if ((bChat && (Index == 6 || Index == 7 || Index == 9 || Index == 10 || Index == 12))
                || ((EventName==TEXT("BAG_UPDATE") || EventName==TEXT("ACTIONBAR_SLOT_CHANGED")) && Index==0))
				lua_pushnumber(L, FCString::Atoi64(*Args[Index]));
			else
			{
				FTCHARToUTF8 UTF8Arg(*Args[Index]);
				lua_pushstring(L, UTF8Arg.Get());
			}
		}

        if (bChat && Args.Num() == 12)
        {
            lua_pushinteger(L, 0); // No Battle.net presence for ordinary messages.
            return 13;
        }
        return Args.Num();
    });
#endif
}

void FWowEventSystem::FireEventNumbers(const FString& EventName,const TArray<double>& Args)
{
#if HAS_LUA
    FireEventTyped(EventName,[&](lua_State* L) { for(const auto Value:Args) lua_pushnumber(L,Value); return Args.Num(); });
#endif
}

void FWowEventSystem::FireEventStringNumber(const FString& EventName,const FString& Text,double Number)
{
#if HAS_LUA
    FireEventTyped(EventName,[&](lua_State* L) { lua_pushstring(L,TCHAR_TO_UTF8(*Text)); lua_pushnumber(L,Number); return 2; });
#endif
}
void FWowEventSystem::FireEventBoolean(const FString& EventName,bool Value)
{
#if HAS_LUA
    FireEventTyped(EventName,[&](lua_State* L){lua_pushboolean(L,Value); return 1;});
#endif
}

void FWowEventSystem::NotifyLuaErrorHandler(lua_State* L, int32 ErrorStatus)
{
#if HAS_LUA
	if (ErrorStatus == LUA_ERRMEM || bInLuaErrorHandler)
	{
		return;
	}

	TGuardValue<bool> InHandler(bInLuaErrorHandler, true);
	// The failed call's error stays on the caller's stack. Protect both handler lookup and execution.
	FLuaErrorMessage Message;
	Message.Text = GetLuaErrorText(L, &Message.Length);
	if (lua_cpcall(L, CallInstalledLuaErrorHandler, &Message) != 0)
	{
		lua_pop(L, 1);
		UE_LOG(LogWowEvent, Warning, TEXT("Lua error handler failed"));
	}
#endif
}

void FWowEventSystem::FireEventTyped(const FString& EventName,TFunctionRef<int32(lua_State*)> PushArguments)
{
	const TSet<int64>* Handles = EventRegistrations.Find(EventName);
	// Take a single snapshot before Lua can change subscriptions on a callback.
	TArray<int64> HandlesCopy;
	if (Handles) HandlesCopy = Handles->Array();
	for (const auto& Pair : AllEventExclusions)
		if (!Pair.Value.Contains(EventName)) HandlesCopy.Add(Pair.Key);
	if (HandlesCopy.IsEmpty())
	{
		// ActionButton_Update unregisters ACTIONBAR_UPDATE_STATE when a
		// slot empties. Even the last listener can leave on vehicle exit.
		if (EventName == TEXT("ACTIONBAR_SLOT_CHANGED") ||
		    EventName == TEXT("UNIT_HEALTH") || EventName == TEXT("UNIT_MANA"))
		{
			UE_LOG(LogWowEvent, Warning, TEXT("Event %s has NO registered frames"), *EventName);
		}
		return;
	}

	UE_LOG(LogWowEvent, Verbose, TEXT("Firing event %s to %d frames"), *EventName, HandlesCopy.Num());

#if HAS_LUA
	if (!LuaVM || !LuaVM->IsInitialized())
	{
		return;
	}

	lua_State* L = LuaVM->GetState();
	if (!L)
	{
		return;
	}

	LuaVM->CollectGarbageIfNeeded(0.60);

	for (int32 HandleIndex = 0; HandleIndex < HandlesCopy.Num(); ++HandleIndex)
	{
		LuaVM->BeginCallback();
		const int64 Handle = HandlesCopy[HandleIndex];
		// Look up compiled OnEvent function
		TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
		if (!FrameScripts) continue;

		int32* ScriptRef = FrameScripts->Find(TEXT("OnEvent"));
		if (!ScriptRef) continue;

		// Push the compiled OnEvent function
		lua_rawgeti(L, LUA_REGISTRYINDEX, *ScriptRef);
		if (!lua_isfunction(L, -1))
		{
			lua_pop(L, 1);
			continue;
		}

		// Push self (frame table)
		int32* FrameRef = FrameObjectRefs.Find(Handle);
		if (FrameRef)
		{
			lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
		}
		else
		{
			lua_newtable(L); // fallback empty table
		}

		// Push event name
		FTCHARToUTF8 UTF8Event(*EventName);
		lua_pushstring(L, UTF8Event.Get());

		const int32 ArgumentCount=PushArguments(L);
		// Call: func(self, event, arg1, arg2, ...)
		int32 NumArgs = 2 + ArgumentCount;
		const int32 FunctionIndex = lua_gettop(L) - NumArgs;
		const int32 SelfIndex = FunctionIndex + 1;
		const int32 EventIndex = FunctionIndex + 2;
		TArray<int32> LegacyArgIndices;
		LegacyArgIndices.Reserve(FMath::Min(ArgumentCount, MaxLegacyLuaArgs));
		for (int32 ArgIndex = 0; ArgIndex < ArgumentCount && ArgIndex < MaxLegacyLuaArgs; ++ArgIndex)
		{
			LegacyArgIndices.Add(FunctionIndex + 3 + ArgIndex);
		}

		TArray<FLuaSavedGlobal> SavedGlobals;
		SetWowHandlerGlobals(L, SelfIndex, EventIndex, LegacyArgIndices, SavedGlobals);
		const double Started=FPlatformTime::Seconds();
		const int32 ErrorStatus = FWowLuaVM::CallWithAddonMemory(L, NumArgs, 0);
		RestoreLuaGlobals(L, SavedGlobals);
		if (ErrorStatus != 0)
		{
			UE_LOG(LogWowEvent, Error, TEXT("OnEvent error [frame %lld] %s: %s"),
				Handle, *EventName, UTF8_TO_TCHAR(GetLuaErrorText(L)));
			NotifyLuaErrorHandler(L, ErrorStatus);
			lua_pop(L, 1);
		}

		const double Milliseconds=(FPlatformTime::Seconds()-Started)*1000;
		if(Milliseconds>100) UE_LOG(LogWowEvent,Log,TEXT("Slow event %s on %s: %.1f ms"),*EventName,FrameManager?*FrameManager->GetFrameName(Handle):TEXT("unknown"),Milliseconds);
		if ((HandleIndex & 15) == 15)
		{
			LuaVM->CollectGarbageIfNeeded(0.60);
			LuaVM->StepGarbageCollector();
		}
	}

	LuaVM->StepGarbageCollector();
#endif
}

void FWowEventSystem::SetFrameScript(int64 Handle, const FString& ScriptName, const FString& Code)
{
#if HAS_LUA
    if (!LuaVM) return;

	lua_State* L = LuaVM->GetState();
	if (!L) return;
	if(Code.IsEmpty())
	{
		if(auto* Scripts=ScriptRefs.Find(Handle)) if(auto* Ref=Scripts->Find(ScriptName)) { luaL_unref(L,LUA_REGISTRYINDEX,*Ref); Scripts->Remove(ScriptName); }
		if(ScriptName==TEXT("OnUpdate")) OnUpdateFrames.Remove(Handle);
		const FString Key=FString::Printf(TEXT("__WowScript_%lld_%s"),Handle,*ScriptName); lua_pushnil(L); lua_setglobal(L,TCHAR_TO_UTF8(*Key)); return;
	}

	// Wrap the script code with the correct function signature for each script type.
	// WoW scripts have different parameter names depending on their type:
	//   OnEvent:  function(self, event, ...)
	//   OnUpdate: function(self, elapsed)
	//   OnClick:  function(self, button, down)
	//   OnShow/OnHide/OnLoad: function(self)
	//   OnEnter/OnLeave: function(self, motion)
	//   OnMouseDown/Up: function(self, button)
    //   OnKeyDown/Up: function(self, key)
	//   OnValueChanged: function(self, value)
	//   OnTextChanged: function(self, userInput)
	//   OnChar: function(self, text)
	//   OnSizeChanged: function(self, w, h)
	//   OnScrollRangeChanged: function(self, xrange, yrange)
	// All WoW script handlers include ... for forward compatibility.
	// FrameXML code frequently uses ... even in handlers that don't formally have varargs.
	FString Params;
	if (ScriptName == TEXT("OnEvent"))
		Params = TEXT("self, event, ...");
	else if (ScriptName == TEXT("OnUpdate"))
		Params = TEXT("self, elapsed, ...");
	else if(ScriptName==TEXT("OnMinMaxChanged"))
        Params=TEXT("self, min, max, ...");
	else if (ScriptName == TEXT("OnClick") || ScriptName == TEXT("PreClick") || ScriptName == TEXT("PostClick"))
		Params = TEXT("self, button, down, ...");
	else if (ScriptName == TEXT("OnHyperlinkClick"))
		Params = TEXT("self, link, text, button, ...");
	else if (ScriptName == TEXT("OnHyperlinkEnter") || ScriptName == TEXT("OnHyperlinkLeave"))
		Params = TEXT("self, link, text, ...");
	else if (ScriptName == TEXT("OnEnter") || ScriptName == TEXT("OnLeave"))
		Params = TEXT("self, motion, ...");
	else if (ScriptName == TEXT("OnMouseDown") || ScriptName == TEXT("OnMouseUp"))
		Params = TEXT("self, button, ...");
    else if (ScriptName == TEXT("OnKeyDown") || ScriptName == TEXT("OnKeyUp"))
        Params = TEXT("self, key, ...");
	else if (ScriptName == TEXT("OnValueChanged"))
		Params = TEXT("self, value, ...");
    else if (ScriptName == TEXT("OnColorSelect"))
        Params = TEXT("self, r, g, b, ...");
	else if (ScriptName == TEXT("OnTextChanged"))
		Params = TEXT("self, userInput, ...");
	else if (ScriptName == TEXT("OnMouseWheel"))
		Params = TEXT("self, delta, ...");
	else if (ScriptName == TEXT("OnVerticalScroll") || ScriptName == TEXT("OnHorizontalScroll"))
		Params = TEXT("self, offset, ...");
	else if (ScriptName == TEXT("OnChar"))
		Params = TEXT("self, text, ...");
	else if (ScriptName == TEXT("OnCursorChanged"))
		Params=TEXT("self, x, y, width, height, ...");
	else if (ScriptName == TEXT("OnSizeChanged"))
		Params = TEXT("self, w, h, ...");
	else if (ScriptName == TEXT("OnScrollRangeChanged"))
		Params = TEXT("self, xrange, yrange, ...");
    else if (ScriptName == TEXT("OnTooltipAddMoney"))
        Params = TEXT("self, cost, maxcost, ...");
	else if (ScriptName == TEXT("OnDragStart") || ScriptName == TEXT("OnDragStop"))
		Params = TEXT("self, button, ...");
	else if (ScriptName == TEXT("OnReceiveDrag"))
		Params = TEXT("self, ...");
	else
		Params = TEXT("self, ...");

	// For function="..." handlers generated by BuildFunctionHandlerWrapper, use
	// vararg (...) instead of named params so all args are forwarded correctly.
	// Named params like (self, elapsed, ...) consume args, making ... incomplete.
	// Detect by checking for the exact pattern our wrapper generates.
	const bool bIsFunctionHandler = Code.StartsWith(TEXT("local fn = _G[\""));
	// MailFrame and GuildBankUI read w and h in inline XML. Preserve the
	// long names for existing handlers and the original arguments for function=.
	const TCHAR* CursorAliases = ScriptName == TEXT("OnCursorChanged") ? TEXT("local w, h = width, height\n") : TEXT("");
	FString Wrapped = bIsFunctionHandler
		? FString::Printf(TEXT("return function(...)\n%s\nend"), *Code)
		: FString::Printf(TEXT("return function(%s)\n%s%s\nend"), *Params, CursorAliases, *Code);
	FTCHARToUTF8 UTF8Code(*Wrapped);
	const FString ChunkName = LuaVM->GetAddonChunkName(FString::Printf(TEXT("=[%lld]:%s"), Handle, *ScriptName));
	FTCHARToUTF8 UTF8Chunk(*ChunkName);

	if (luaL_loadbuffer(L, UTF8Code.Get(), UTF8Code.Length(), UTF8Chunk.Get()) != 0)
	{
		UE_LOG(LogWowEvent, Error, TEXT("Script compile error [%lld] %s: %s"),
			Handle, *ScriptName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
		lua_pop(L, 1);
		return;
	}

	// Execute the chunk to get the function on the stack
	if (lua_pcall(L, 0, 1, 0) != 0)
	{
		UE_LOG(LogWowEvent, Error, TEXT("Script load error [%lld] %s: %s"),
			Handle, *ScriptName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
		lua_pop(L, 1);
		return;
	}

	// Store the function as a registry reference
	int32 Ref = luaL_ref(L, LUA_REGISTRYINDEX);

	// Remove old ref if any
	TMap<FString, int32>& FrameScripts = ScriptRefs.FindOrAdd(Handle);
	if (int32* OldRef = FrameScripts.Find(ScriptName))
	{
		luaL_unref(L, LUA_REGISTRYINDEX, *OldRef);
	}
	FrameScripts.Add(ScriptName, Ref);

	// Store in a global key so frame:GetScript() can retrieve it.
	// This matches what LF_SetScript does in LuaFrameApi.cpp.
	FString GlobalKey = FString::Printf(TEXT("__WowScript_%lld_%s"), Handle, *ScriptName);
	FTCHARToUTF8 UTF8Key(*GlobalKey);
	lua_rawgeti(L, LUA_REGISTRYINDEX, Ref);
	lua_setglobal(L, UTF8Key.Get());

	// Track frames with OnUpdate handlers for tick dispatch
	if (ScriptName == TEXT("OnUpdate"))
	{
		OnUpdateFrames.Add(Handle);
	}

	UE_LOG(LogWowEvent, Verbose, TEXT("Compiled script [%lld] %s (ref %d)"), Handle, *ScriptName, Ref);
#endif
}

FString FWowEventSystem::ResolveText(const FString& Text) const
{
#if HAS_LUA
	if (LuaVM && LuaVM->GetState())
	{
		auto* State = LuaVM->GetState();
		lua_getglobal(State, TCHAR_TO_UTF8(*Text));
		const FString Result = lua_type(State, -1) == LUA_TSTRING ? UTF8_TO_TCHAR(lua_tostring(State, -1)) : Text;
		lua_pop(State, 1);
		return Result;
	}
#endif
	return Text;
}

void FWowEventSystem::SetFrameScriptRef(int64 Handle, const FString& ScriptName, int32 LuaRef)
{
#if HAS_LUA
	if (!LuaVM) return;
	lua_State* L = LuaVM->GetState();
	if (!L) return;

	// Remove old ref if any
	TMap<FString, int32>& FrameScripts = ScriptRefs.FindOrAdd(Handle);
	if (int32* OldRef = FrameScripts.Find(ScriptName))
	{
		luaL_unref(L, LUA_REGISTRYINDEX, *OldRef);
	}
	FrameScripts.Add(ScriptName, LuaRef);

	// Track OnUpdate frames
	if (ScriptName == TEXT("OnUpdate"))
	{
		OnUpdateFrames.Add(Handle);
	}

	UE_LOG(LogWowEvent, Verbose, TEXT("Stored script ref [%lld] %s (ref %d)"), Handle, *ScriptName, LuaRef);
#endif
}

void FWowEventSystem::CreateFrameObject(int64 Handle, const FString& FrameName, int32 FrameID)
{
#if HAS_LUA
	if (!LuaVM) return;

	lua_State* L = LuaVM->GetState();
	if (!L) return;

	const auto PopulateFrameTable = [&](int32 TableIndex)
	{
		const int32 AbsTableIndex = GetLuaAbsIndex(L, TableIndex);

		lua_pushinteger(L, Handle);
		lua_setfield(L, AbsTableIndex, "__handle");

		if (!FrameName.IsEmpty())
		{
			FTCHARToUTF8 UTF8Name(*FrameName);
			lua_pushstring(L, UTF8Name.Get());
			lua_setfield(L, AbsTableIndex, "__name");
		}
		const auto* Definition = FrameManager ? FrameManager->GetFrameDef(Handle) : nullptr;
		if (Definition)
		{
			if (Definition->bAnonymous)
			{
				lua_pushnil(L);
				lua_setfield(L, AbsTableIndex, "__name");
			}
		}

		if (FrameID != 0)
		{
			lua_pushnumber(L, FrameID);
			lua_setfield(L, AbsTableIndex, "__id");
		}

		if (FrameName == TEXT("UIParent"))
		{
			const struct
			{
				const TCHAR* Name;
				lua_Number Value;
			} DefaultUiParentAttributes[] = {
				{ TEXT("DEFAULT_FRAME_WIDTH"), 384.0 },
				{ TEXT("TOP_OFFSET"), -104.0 },
				{ TEXT("LEFT_OFFSET"), 0.0 },
				{ TEXT("CENTER_OFFSET"), 384.0 },
				{ TEXT("RIGHT_OFFSET"), 768.0 },
				{ TEXT("RIGHT_OFFSET_BUFFER"), 80.0 },
			};

			for (const auto& Attribute : DefaultUiParentAttributes)
			{
				const FString AttributeKey = FString::Printf(TEXT("__attr_%s"), Attribute.Name);
				FTCHARToUTF8 UTF8AttributeKey(*AttributeKey);
				lua_pushnumber(L, Attribute.Value);
				lua_setfield(L, AbsTableIndex, UTF8AttributeKey.Get());
			}
		}

		luaL_getmetatable(L, Definition && Definition->Type == EWowFrameType::ColorSelect
            ? WowLuaApi::COLOR_SELECT_METATABLE : WowLuaApi::FRAME_METATABLE);
		if (!lua_isnil(L, -1))
		{
			lua_setmetatable(L, AbsTableIndex);
		}
		else
		{
			lua_pop(L, 1);
		}
	};

	if (int32* ExistingRef = FrameObjectRefs.Find(Handle))
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, *ExistingRef);
		if (lua_istable(L, -1))
		{
			PopulateFrameTable(-1);

			if (!FrameName.IsEmpty())
			{
				lua_pushvalue(L, -1);
				FTCHARToUTF8 UTF8Name(*FrameName);
				lua_setglobal(L, UTF8Name.Get());
			}

			lua_pop(L, 1);
			UE_LOG(LogWowEvent, Verbose, TEXT("Updated frame object [%lld] %s"), Handle, *FrameName);
			return;
		}

		lua_pop(L, 1);
		luaL_unref(L, LUA_REGISTRYINDEX, *ExistingRef);
		FrameObjectRefs.Remove(Handle);
	}

	lua_newtable(L);
	PopulateFrameTable(-1);

	// Store as registry ref
	int32 Ref = luaL_ref(L, LUA_REGISTRYINDEX);

	FrameObjectRefs.Add(Handle, Ref);

	// Also register as a global variable if the frame has a name
	if (!FrameName.IsEmpty())
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, Ref);
		FTCHARToUTF8 UTF8Name(*FrameName);
		lua_setglobal(L, UTF8Name.Get());
	}

	UE_LOG(LogWowEvent, Verbose, TEXT("Created frame object [%lld] %s"), Handle, *FrameName);
#endif
}

bool FWowEventSystem::PushFrameObject(int64 Handle, lua_State* TargetState)
{
#if HAS_LUA
	lua_State* L = TargetState ? TargetState : (LuaVM ? LuaVM->GetState() : nullptr);
	const int32* Ref = FrameObjectRefs.Find(Handle);
	if (L && Ref)
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, *Ref);
		return true;
	}
#endif
	return false;
}

void FWowEventSystem::AliasGlobalObject(const FString& ExistingName, const FString& AliasName)
{
#if HAS_LUA
	if (!LuaVM || ExistingName.IsEmpty() || AliasName.IsEmpty() || ExistingName == AliasName)
	{
		return;
	}

	lua_State* L = LuaVM->GetState();
	if (!L)
	{
		return;
	}

	FTCHARToUTF8 UTF8Alias(*AliasName);
	lua_getglobal(L, UTF8Alias.Get());
	const bool bAliasExists = !lua_isnil(L, -1);
	lua_pop(L, 1);
	if (bAliasExists)
	{
		return;
	}

	FTCHARToUTF8 UTF8Existing(*ExistingName);
	lua_getglobal(L, UTF8Existing.Get());
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		return;
	}

	lua_setglobal(L, UTF8Alias.Get());
#endif
}

void FWowEventSystem::CreateTextureRegionGlobal(const FString& RegionName, int64 ParentHandle, const FString& ObjectType,
    const FString& InitialText, bool bStatusBarFill, bool bAnonymous, bool bKeepAnonymousAlias)
{
#if HAS_LUA
	if (!LuaVM || RegionName.IsEmpty()) return;

	lua_State* L = LuaVM->GetState();
	if (!L) return;

	if(ObjectType==TEXT("Animation"))
    {
        lua_getglobal(L,TCHAR_TO_UTF8(*RegionName)); const bool Exists=lua_istable(L,-1)!=0; lua_pop(L,1);
        if(Exists) return;
    }
    // Create a Lua table for this texture region with the frame metatable
	lua_newtable(L);

	// Store the name
	FTCHARToUTF8 UTF8Name(*RegionName);
	lua_pushstring(L, UTF8Name.Get());
	lua_setfield(L, -2, "__name");

	if (ParentHandle >= 0)
	{
		lua_pushinteger(L, ParentHandle);
		lua_setfield(L, -2, "__parentHandle");
	}

	if (!ObjectType.IsEmpty())
	{
		FTCHARToUTF8 UTF8ObjectType(*ObjectType);
		lua_pushstring(L, UTF8ObjectType.Get());
		lua_setfield(L, -2, "__objectType");
	}

	if (!InitialText.IsEmpty())
	{
		lua_pushstring(L,TCHAR_TO_UTF8(*InitialText));
		lua_setfield(L,-2,"__text");
	}
	// Set the frame metatable so region:SetTexture() etc work
	luaL_getmetatable(L, WowLuaApi::FRAME_METATABLE);
	if (!lua_isnil(L, -1))
	{
		lua_setmetatable(L, -2);
	}
	else
	{
		lua_pop(L, 1);
	}

    const bool bTextureOrText = ObjectType == TEXT("Texture") || ObjectType == TEXT("FontString");
    const bool bAnonymousFill = bStatusBarFill && RegionName.StartsWith(TEXT("__WowStatusFill_"));
    if (bAnonymous || bAnonymousFill)
    {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "__anonymous");
    }
    if (bTextureOrText)
    {
        ReleaseRegionObject(RegionName);
        lua_pushvalue(L, -1);
        RegionObjectRefs.Add(RegionName, luaL_ref(L, LUA_REGISTRYINDEX));
    }
    if (bStatusBarFill) RegisterStatusBarTextureObject(RegionName, L, -1);
    if (bAnonymous && !bKeepAnonymousAlias) lua_pop(L, 1);
    else lua_setglobal(L, UTF8Name.Get());
#endif
}

bool FWowEventSystem::PushRegionObject(const FString& RegionName, lua_State* Target)
{
#if HAS_LUA
    if (const int32* Ref = RegionObjectRefs.Find(RegionName); Target && Ref)
    {
        lua_rawgeti(Target, LUA_REGISTRYINDEX, *Ref);
        return true;
    }
#endif
    return false;
}

void FWowEventSystem::SetRegionObjectParent(const FString& RegionName, int64 ParentHandle)
{
#if HAS_LUA
    lua_State* L = LuaVM ? LuaVM->GetState() : nullptr;
    if (PushRegionObject(RegionName, L))
    {
        lua_pushinteger(L, ParentHandle);
        lua_setfield(L, -2, "__parentHandle");
        lua_pop(L, 1);
    }
#endif
}

void FWowEventSystem::ReleaseRegionObject(const FString& RegionName)
{
#if HAS_LUA
    int32 Ref;
    if (lua_State* L = LuaVM ? LuaVM->GetState() : nullptr;
        L && RegionObjectRefs.RemoveAndCopyValue(RegionName, Ref))
        luaL_unref(L, LUA_REGISTRYINDEX, Ref);
#endif
}

void FWowEventSystem::RegisterStatusBarTextureObject(const FString& RegionName, lua_State* Source, int32 ObjectIndex)
{
#if HAS_LUA
    if (!Source || RegionName.IsEmpty() || !lua_istable(Source, ObjectIndex)) return;
    lua_pushvalue(Source, ObjectIndex);
    const int32 Ref = luaL_ref(Source, LUA_REGISTRYINDEX);
    if (const int32* Previous = StatusBarTextureRefs.Find(RegionName))
        luaL_unref(Source, LUA_REGISTRYINDEX, *Previous);
    StatusBarTextureRefs.Add(RegionName, Ref);
#endif
}

bool FWowEventSystem::PushStatusBarTextureObject(const FString& RegionName, lua_State* Target)
{
#if HAS_LUA
    const int32* Ref = StatusBarTextureRefs.Find(RegionName);
    if (Target && Ref)
    {
        lua_rawgeti(Target, LUA_REGISTRYINDEX, *Ref);
        return true;
    }
#endif
    return false;
}

void FWowEventSystem::ReleaseStatusBarTextureObject(const FString& RegionName, bool bClearGlobalAlias)
{
#if HAS_LUA
    int32 Ref;
    if (!StatusBarTextureRefs.RemoveAndCopyValue(RegionName, Ref)) return;
    lua_State* L = LuaVM ? LuaVM->GetState() : nullptr;
    if (!L) return;
    if (bClearGlobalAlias)
    {
        const FTCHARToUTF8 Name(*RegionName);
        lua_rawgeti(L, LUA_REGISTRYINDEX, Ref);
        lua_pushstring(L, Name.Get());
        lua_rawget(L, LUA_GLOBALSINDEX);
        const bool bAliasIsFill = lua_rawequal(L, -1, -2) != 0;
        lua_pop(L, 2);
        if (bAliasIsFill)
        {
            lua_pushstring(L, Name.Get());
            lua_pushnil(L);
            lua_rawset(L, LUA_GLOBALSINDEX);
        }
    }
    luaL_unref(L, LUA_REGISTRYINDEX, Ref);
#endif
}

void FWowEventSystem::InitializeTextureRegion(const FWowTextureElement& Texture,const FString& Layer)
{
#if HAS_LUA
    if(!LuaVM || Texture.Name.IsEmpty()) return;
    auto* L=LuaVM->GetState();
    if (!PushRegionObject(Texture.Name, L)) return;
    if(lua_istable(L,-1))
    {
        if(!Texture.File.IsEmpty()) { lua_pushstring(L,TCHAR_TO_UTF8(*Texture.File)); lua_setfield(L,-2,"__texture"); }
        lua_pushstring(L,TCHAR_TO_UTF8(*Layer)); lua_setfield(L,-2,"__drawLayer");
        lua_pushnumber(L,Texture.Alpha); lua_setfield(L,-2,"__alpha");
        for(const auto& Definition:Texture.Animations) if(CreateAnimationGroup(Definition)) lua_pop(L,1);
        lua_pushstring(L,Texture.bAdditive?"ADD":"BLEND"); lua_setfield(L,-2,"__blendMode");
        const double Values[]={Texture.Left,Texture.Right,Texture.Top,Texture.Bottom}; const char* Keys[]={"__texLeft","__texRight","__texTop","__texBottom"};
        for(int32 I=0;I<4;++I) { lua_pushnumber(L,Values[I]); lua_setfield(L,-2,Keys[I]); }
    }
    lua_pop(L,1);
#endif
}

void FWowEventSystem::RemoveFrameScripts(int64 Handle)
{
#if HAS_LUA
	if (!LuaVM) return;
	lua_State* L = LuaVM->GetState();
	if (!L) return;

	// Remove script refs
	if (TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle))
	{
		for (auto& Pair : *FrameScripts)
		{
			luaL_unref(L, LUA_REGISTRYINDEX, Pair.Value);
		}
		ScriptRefs.Remove(Handle);
	}

	// Remove from OnUpdate tracking
	OnUpdateFrames.Remove(Handle);

	// Remove frame object ref
	if (int32* FrameRef = FrameObjectRefs.Find(Handle))
	{
		luaL_unref(L, LUA_REGISTRYINDEX, *FrameRef);
		FrameObjectRefs.Remove(Handle);
	}
#endif
}

void FWowEventSystem::ApplyRegionFont(const FString& RegionName, const FString& FontName, const FWowFontStringElement* Overrides)
{
#if HAS_LUA
    if (!LuaVM || !LuaVM->GetState()) return;
    lua_State* L = LuaVM->GetState();
    const int32 Top = lua_gettop(L);
    if (!PushRegionObject(RegionName, L)) lua_getglobal(L, TCHAR_TO_UTF8(*RegionName));
    if (!lua_istable(L, -1))
    {
        lua_settop(L, Top);
        return;
    }
    const int32 Region = lua_gettop(L);
    const auto Apply = [&](const char* Method, TFunctionRef<int32()> PushArgs)
    {
        lua_getfield(L, Region, Method);
        lua_pushvalue(L, Region);
        const int32 ArgumentCount = PushArgs();
        if (lua_pcall(L, 1 + ArgumentCount, 0, 0) == 0) return;
        UE_LOG(LogWowEvent, Warning, TEXT("%s:%hs() for font %s failed: %hs"),
            *RegionName, Method, *FontName, lua_tostring(L, -1));
        lua_pop(L, 1);
    };
    if (!FontName.IsEmpty())
    {
        Apply("SetFontObject", [&]
        {
            lua_getglobal(L, TCHAR_TO_UTF8(*FontName));
            return 1;
        });
    }

    // Use the ordinary setters to keep track of the region's local XML properties.
    if (Overrides)
    {
        const auto SetJustify = [&](const char* Method, const FString& Value)
        {
            Apply(Method, [&] { lua_pushstring(L, TCHAR_TO_UTF8(*Value)); return 1; });
        };
        if (Overrides->bHasJustifyH) SetJustify("SetJustifyH", Overrides->JustifyH);
        if (Overrides->bHasJustifyV) SetJustify("SetJustifyV", Overrides->JustifyV);
        if (Overrides->bHasColor)
        {
            Apply("SetTextColor", [&]
            {
                const FLinearColor& Color = Overrides->Color;
                lua_pushnumber(L, Color.R);
                lua_pushnumber(L, Color.G);
                lua_pushnumber(L, Color.B);
                lua_pushnumber(L, Color.A);
                return 4;
            });
        }
        if (Overrides->FontHeight > 0)
        {
            lua_getfield(L, Region, "__fontPath");
            const bool bHasFile = lua_isstring(L, -1) != 0;
            lua_pop(L, 1);
            if (bHasFile)
            {
                Apply("SetFont", [&]
                {
                    lua_getfield(L, Region, "__fontPath");
                    lua_pushnumber(L, Overrides->FontHeight);
                    lua_getfield(L, Region, "__fontFlags");
                    return 3;
                });
            }
        }
    }
    lua_settop(L, Top);
#endif
}

TOptional<FLinearColor> FWowEventSystem::GetFontObjectColor(const FString& FontName) const
{
#if HAS_LUA
    if (!LuaVM || FontName.IsEmpty()) return {};
    lua_State* L = LuaVM->GetState();
    if (!L) return {};
    TOptional<FLinearColor> Color;
    lua_getglobal(L, TCHAR_TO_UTF8(*FontName));
    if (lua_istable(L, -1))
    {
        FLinearColor Value = FLinearColor::White;
        float* Channels[] = {&Value.R, &Value.G, &Value.B, &Value.A};
        const char* Keys[] = {"__textColorR", "__textColorG", "__textColorB", "__textColorA"};
        bool bHasRgb = true;
        for (int32 I = 0; I < UE_ARRAY_COUNT(Keys); ++I)
        {
            lua_getfield(L, -1, Keys[I]);
            if (lua_isnumber(L, -1)) *Channels[I] = lua_tonumber(L, -1);
            else if (I < 3) bHasRgb = false;
            lua_pop(L, 1);
        }
        if (bHasRgb) Color = Value;
    }
    lua_pop(L, 1);
    return Color;
#else
    return {};
#endif
}

FString FWowEventSystem::GetFontObjectHorizontalJustification(const FString& FontName) const
{
#if HAS_LUA
    if (!LuaVM || FontName.IsEmpty()) return {};
    lua_State* L = LuaVM->GetState();
    if (!L) return {};
    FString Justification;
    lua_getglobal(L, TCHAR_TO_UTF8(*FontName));
    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, "__justifyH");
        if (const char* Value = lua_tostring(L, -1)) Justification = UTF8_TO_TCHAR(Value);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return Justification;
#else
    return {};
#endif
}

void FWowEventSystem::RegisterFontDefinition(FWowLuaVM* VM, FWowFontManager* Fonts, const FWowXmlDirective& Definition)
{
    if (Definition.FontName.IsEmpty()) return;
    if (Fonts) Fonts->RegisterFontMapping(Definition.FontName, Definition.FontInherits,
        int32(Definition.FontHeight), Definition.FontFile);
#if HAS_LUA
    if (!VM || !VM->GetState()) return;
    auto* L = VM->GetState();
    const int32 Top = lua_gettop(L);
    lua_getglobal(L, "CreateFont");
    lua_pushstring(L, TCHAR_TO_UTF8(*Definition.FontName));
    if (lua_pcall(L, 1, 1, 0) != 0)
    {
        UE_LOG(LogWowEvent, Error, TEXT("Cannot create font %s: %hs"), *Definition.FontName, lua_tostring(L, -1));
        lua_settop(L, Top);
        return;
    }

    const int32 Font = lua_gettop(L);
    const auto Begin = [&](const char* Method)
    {
        lua_getfield(L, Font, Method);
        lua_pushvalue(L, Font);
    };
    const auto Finish = [&](int32 ArgumentCount)
    {
        if (lua_pcall(L, 1 + ArgumentCount, 0, 0) == 0) return;
        UE_LOG(LogWowEvent, Warning, TEXT("Font %s: %hs"), *Definition.FontName, lua_tostring(L, -1));
        lua_pop(L, 1);
    };
    const auto SetString = [&](const char* Method, const FString& Value)
    {
        Begin(Method);
        lua_pushstring(L, TCHAR_TO_UTF8(*Value));
        Finish(1);
    };
    const auto SetColor = [&](const char* Method, const FLinearColor& Color)
    {
        Begin(Method);
        lua_pushnumber(L, Color.R);
        lua_pushnumber(L, Color.G);
        lua_pushnumber(L, Color.B);
        lua_pushnumber(L, Color.A);
        Finish(4);
    };
    if (!Definition.FontInherits.IsEmpty()) SetString("SetFontObject", Definition.FontInherits);
    bool bFilePath = !Definition.FontFile.IsEmpty();
    if (bFilePath)
    {
        lua_getglobal(L, TCHAR_TO_UTF8(*Definition.FontFile));
        bool bNamedFont = false;
        if (lua_istable(L, -1))
        {
            lua_getfield(L, -1, "__objectType");
            bNamedFont = FCStringAnsi::Strcmp(luaL_optstring(L, -1, ""), "Font") == 0;
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        if (bNamedFont)
        {
            SetString("SetFontObject", Definition.FontFile);
            bFilePath = false;
        }
    }
    if ((bFilePath && Definition.FontHeight > 0) ||
        (!bFilePath && (Definition.FontHeight > 0 || !Definition.FontFlags.IsEmpty())))
    {
        Begin("SetFont");
        if (bFilePath) lua_pushstring(L, TCHAR_TO_UTF8(*Definition.FontFile));
        else lua_getfield(L, Font, "__fontPath");
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 3);
        }
        else
        {
            if (Definition.FontHeight > 0) lua_pushnumber(L, Definition.FontHeight);
            else lua_getfield(L, Font, "__fontSize");
            if (bFilePath || !Definition.FontFlags.IsEmpty()) lua_pushstring(L, TCHAR_TO_UTF8(*Definition.FontFlags));
            else lua_getfield(L, Font, "__fontFlags");
            Finish(3);
        }
    }
    if (Definition.FontShadowOffset.IsSet())
    {
        const auto Offset = Definition.FontShadowOffset.GetValue();
        Begin("SetShadowOffset");
        lua_pushnumber(L, Offset.X);
        lua_pushnumber(L, Offset.Y);
        Finish(2);
    }
    if (Definition.FontShadowColor.IsSet()) SetColor("SetShadowColor", Definition.FontShadowColor.GetValue());
    if (!Definition.FontJustifyH.IsEmpty()) SetString("SetJustifyH", Definition.FontJustifyH);
    if (!Definition.FontJustifyV.IsEmpty()) SetString("SetJustifyV", Definition.FontJustifyV);
    if (Definition.FontColor.IsSet()) SetColor("SetTextColor", Definition.FontColor.GetValue());
    lua_settop(L, Top);
#endif
}
bool FWowEventSystem::RunFrameScript(int64 Handle, const FString& ScriptName, const TArray<FString>& StringArgs)
{
#if HAS_LUA
	if (!LuaVM) return false;
	LuaVM->BeginCallback();
	lua_State* L = LuaVM->GetState();
	if (!L) return false;

	TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
	if (!FrameScripts) return false;

	int32* ScriptRef = FrameScripts->Find(ScriptName);
	if (!ScriptRef) return false;

	// Push the compiled script function
	lua_rawgeti(L, LUA_REGISTRYINDEX, *ScriptRef);
	if (!lua_isfunction(L, -1))
	{
		lua_pop(L, 1);
		return false;
	}

	// Push self (frame table)
	int32* FrameRef = FrameObjectRefs.Find(Handle);
	if (FrameRef)
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
	}
	else
	{
		lua_newtable(L);
	}

	// Preserve the numeric/boolean contracts used by FrameXML controls.
	for (const FString& Arg : StringArgs)
	{
		if(ScriptName==TEXT("OnMinMaxChanged") || ScriptName==TEXT("OnCursorChanged") || ScriptName==TEXT("OnMouseWheel") || ScriptName==TEXT("OnVerticalScroll") || ScriptName==TEXT("OnHorizontalScroll") || ScriptName==TEXT("OnValueChanged") || ScriptName==TEXT("OnSizeChanged") || ScriptName==TEXT("OnScrollRangeChanged") || ScriptName==TEXT("OnTooltipAddMoney") || ScriptName==TEXT("OnColorSelect")) lua_pushnumber(L,FCString::Atod(*Arg));
		else if(ScriptName==TEXT("OnEnter") || ScriptName==TEXT("OnLeave") || ScriptName==TEXT("OnTextChanged")) lua_pushboolean(L,FCString::Atoi(*Arg)!=0);
		else { FTCHARToUTF8 UTF8Arg(*Arg); lua_pushstring(L,UTF8Arg.Get()); }
	}

	// Call: func(self, arg1, arg2, ...)
	int32 NumArgs = 1 + StringArgs.Num();
	const int32 FunctionIndex = lua_gettop(L) - NumArgs;
	const int32 SelfIndex = FunctionIndex + 1;
	TArray<int32> LegacyArgIndices;
	LegacyArgIndices.Reserve(FMath::Min(StringArgs.Num(), MaxLegacyLuaArgs));
	for (int32 ArgIndex = 0; ArgIndex < StringArgs.Num() && ArgIndex < MaxLegacyLuaArgs; ++ArgIndex)
	{
		LegacyArgIndices.Add(FunctionIndex + 2 + ArgIndex);
	}

	TArray<FLuaSavedGlobal> SavedGlobals;
	SetWowHandlerGlobals(L, SelfIndex, 0, LegacyArgIndices, SavedGlobals);
	const int32 ErrorStatus = FWowLuaVM::CallWithAddonMemory(L, NumArgs, 0);
	RestoreLuaGlobals(L, SavedGlobals);
	if (ErrorStatus != 0)
	{
		UE_LOG(LogWowEvent, Error, TEXT("RunFrameScript error [%lld] %s: %s"),
			Handle, *ScriptName, UTF8_TO_TCHAR(GetLuaErrorText(L)));
		NotifyLuaErrorHandler(L, ErrorStatus);
		lua_pop(L, 1);
		return false;
	}
	return true;
#else
	return false;
#endif
}

bool FWowEventSystem::RunFrameClickScript(int64 Handle, const FString& ScriptName, const FString& Button, bool bMouseDown)
{
#if HAS_LUA
	if (!LuaVM) return false;
	LuaVM->BeginCallback();
	lua_State* L = LuaVM->GetState();
	if (!L) return false;

	TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
	if (!FrameScripts) return false;

	int32* ScriptRef = FrameScripts->Find(ScriptName);
	if (!ScriptRef) return false;

	lua_rawgeti(L, LUA_REGISTRYINDEX, *ScriptRef);
	if (!lua_isfunction(L, -1))
	{
		lua_pop(L, 1);
		return false;
	}

	int32* FrameRef = FrameObjectRefs.Find(Handle);
	if (FrameRef)
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
	}
	else
	{
		lua_newtable(L);
	}

	FTCHARToUTF8 UTF8Button(*Button);
	lua_pushstring(L, UTF8Button.Get());
	lua_pushboolean(L, bMouseDown ? 1 : 0);

	const int32 NumArgs = 3;
	const int32 FunctionIndex = lua_gettop(L) - NumArgs;
	const int32 SelfIndex = FunctionIndex + 1;
	TArray<int32> LegacyArgIndices;
	LegacyArgIndices.Add(FunctionIndex + 2);
	LegacyArgIndices.Add(FunctionIndex + 3);

	TArray<FLuaSavedGlobal> SavedGlobals;
	SetWowHandlerGlobals(L, SelfIndex, 0, LegacyArgIndices, SavedGlobals);
	const int32 ErrorStatus = FWowLuaVM::CallWithAddonMemory(L, NumArgs, 0);
	RestoreLuaGlobals(L, SavedGlobals);
	if (ErrorStatus != 0)
	{
		UE_LOG(LogWowEvent, Error, TEXT("RunFrameClickScript error [%lld] %s: %s"),
			Handle, *ScriptName, UTF8_TO_TCHAR(GetLuaErrorText(L)));
		NotifyLuaErrorHandler(L, ErrorStatus);
		lua_pop(L, 1);
		return false;
	}
	return true;
#else
	return false;
#endif
}

FString FWowEventSystem::GetFrameAttribute(int64 Handle, const FString& AttrName) const
{
#if HAS_LUA
	if (!LuaVM) return FString();
	lua_State* L = LuaVM->GetState();
	if (!L) return FString();

	const int32* FrameRef = FrameObjectRefs.Find(Handle);
	if (!FrameRef) return FString();

	lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
	FString Key = FString::Printf(TEXT("__attr_%s"), *AttrName);
	FTCHARToUTF8 UTF8Key(*Key);
	lua_getfield(L, -1, UTF8Key.Get());
	FString Result;
	if (lua_isstring(L, -1))
	{
		Result = UTF8_TO_TCHAR(lua_tostring(L, -1));
	}
	lua_pop(L, 2); // pop value and table
	return Result;
#else
	return FString();
#endif
}

int32 FWowEventSystem::GetFrameID(int64 Handle) const
{
#if HAS_LUA
	if (!LuaVM) return 0;
	lua_State* L = LuaVM->GetState();
	if (!L) return 0;

	const int32* FrameRef = FrameObjectRefs.Find(Handle);
	if (!FrameRef) return 0;

	lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
	lua_getfield(L, -1, "__id");
	int32 Result = lua_isnumber(L, -1) ? static_cast<int32>(lua_tonumber(L, -1)) : 0;
	lua_pop(L, 2);
	return Result;
#else
	return 0;
#endif
}

// Helper: given "PlayerFrameHealthBar" and parent "PlayerFrame", return "healthBar"
static FString GetChildFieldKey(const FString& ChildName, const FString& ParentName)
{
	if (ParentName.IsEmpty() || ChildName.Len() <= ParentName.Len()) return FString();
	if (!ChildName.StartsWith(ParentName)) return FString();
	FString Suffix = ChildName.Mid(ParentName.Len());
	if (Suffix.IsEmpty()) return FString();
	// Lowercase first character of suffix
	Suffix[0] = FChar::ToLower(Suffix[0]);
	return Suffix;
}

static FString MakeChildGlobalName(const FString& ParentName, const FString& FieldKey)
{
	if (ParentName.IsEmpty() || FieldKey.IsEmpty())
	{
		return FString();
	}

	FString Suffix = FieldKey;
	Suffix[0] = FChar::ToUpper(Suffix[0]);
	return ParentName + Suffix;
}

static FString BuildFunctionHandlerWrapper(const FString& FunctionName)
{
	if (FunctionName.IsEmpty())
	{
		return FString();
	}

	FString EscapedName = FunctionName;
	EscapedName.ReplaceInline(TEXT("\\"), TEXT("\\\\"));
	EscapedName.ReplaceInline(TEXT("\""), TEXT("\\\""));

	// Create a simple forwarding call. The outer SetFrameScript wrapper uses
	// named params (self, elapsed, ...) or (self, event, ...). To forward ALL
	// args correctly, we use a vararg function that captures everything.
	// This is compiled by SetFrameScriptDirect which uses "..." for all params.
	return FString::Printf(
		TEXT("local fn = _G[\"%s\"]; if type(fn) == \"function\" then return fn(...) end"),
		*EscapedName);
}

#if HAS_LUA
static bool BindDirectGlobalField(lua_State* L, const FString& GlobalName, const char* FieldName)
{
	if (GlobalName.IsEmpty() || !FieldName)
	{
		return false;
	}

	lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		return false;
	}

	lua_setfield(L, -2, FieldName);
	return true;
}
#endif

void FWowEventSystem::CompileFrameScripts(int64 Handle, const FWowFrameDef& Def)
{
	// Create the Lua frame object first
	CreateFrameObject(Handle, Def.Name, Def.FrameID);

#if HAS_LUA
	// Set child element references on the parent frame table.
	// WoW expects frame.healthBar, frame.text, frame.icon etc. to be set
	// based on named children (ChildName minus ParentName prefix, first letter lowercased).
	if (LuaVM && !Def.Name.IsEmpty())
	{
		lua_State* L = LuaVM->GetState();
		int32* FrameRef = FrameObjectRefs.Find(Handle);
		if (L && FrameRef)
		{
			lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef); // push frame table
            if(!Def.Animations.IsEmpty())
            {
                lua_getfield(L,-1,"__xmlAnimationsReady"); const bool Ready=lua_toboolean(L,-1)!=0; lua_pop(L,1);
                if(!Ready)
                {
                    for(const auto& Animation:Def.Animations) if(CreateAnimationGroup(Animation)) lua_pop(L,1);
                    lua_pushboolean(L,1); lua_setfield(L,-2,"__xmlAnimationsReady");
                }
            }

			auto GetPreferredFieldKey = [&](const FString& ParentKey, const FString& ChildName) -> FString
			{
				if (!ParentKey.IsEmpty())
				{
					return ParentKey;
				}

				return GetChildFieldKey(ChildName, Def.Name);
			};

			auto BindRegionField = [&](const FString& ParentKey, const FString& RegionName, const FString& ObjectType)
			{
				const FString FieldKey = GetPreferredFieldKey(ParentKey, RegionName);
				if (FieldKey.IsEmpty())
				{
					return;
				}

				FString GlobalName = RegionName;
				if (GlobalName.IsEmpty())
				{
					GlobalName = MakeChildGlobalName(Def.Name, FieldKey);
				}
				if (GlobalName.IsEmpty())
				{
					return;
				}

				lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
				if (lua_isnil(L, -1))
				{
					lua_pop(L, 1);
					CreateTextureRegionGlobal(GlobalName, Handle, ObjectType);
					lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
				}

				if (!lua_isnil(L, -1))
				{
					lua_setfield(L, -2, TCHAR_TO_UTF8(*FieldKey));
				}
				else
				{
					lua_pop(L, 1);
				}
			};

				auto BindFrameField = [&](const FString& ParentKey, const FString& ChildName)
				{
					const FString FieldKey = GetPreferredFieldKey(ParentKey, ChildName);
					if (FieldKey.IsEmpty() || ChildName.IsEmpty())
					{
					return;
				}

				lua_getglobal(L, TCHAR_TO_UTF8(*ChildName));
				if (!lua_isnil(L, -1))
				{
					lua_setfield(L, -2, TCHAR_TO_UTF8(*FieldKey));
				}
				else
				{
						lua_pop(L, 1);
					}
				};

				TFunction<void(const FWowFrameDef&)> BindDescendantFields;
				BindDescendantFields = [&](const FWowFrameDef& CurrentDef)
				{
					for (const FWowLayer& CurrentLayer : CurrentDef.Layers)
					{
						for (const FWowTextureElement& CurrentTex : CurrentLayer.Textures)
						{
							BindRegionField(CurrentTex.ParentKey, CurrentTex.Name, TEXT("Texture"));
						}

						for (const FWowFontStringElement& CurrentFontString : CurrentLayer.FontStrings)
						{
							BindRegionField(CurrentFontString.ParentKey, CurrentFontString.Name, TEXT("FontString"));
						}
					}

					for (const FWowFrameDef& CurrentChild : CurrentDef.Children)
					{
						BindFrameField(CurrentChild.ParentKey, CurrentChild.Name);
						BindDescendantFields(CurrentChild);
					}
				};

				auto BindButtonTextureField = [&](const FString& TextureName, const FString& ParentKey, const TCHAR* DefaultField)
				{
					FString FieldKey = ParentKey;
					if (FieldKey.IsEmpty())
				{
					FieldKey = GetChildFieldKey(TextureName, Def.Name);
				}
				if (FieldKey.IsEmpty() && DefaultField)
				{
					FieldKey = DefaultField;
				}
				if (FieldKey.IsEmpty())
				{
					return;
				}

				FString GlobalName = TextureName;
				if (GlobalName.IsEmpty())
				{
					GlobalName = MakeChildGlobalName(Def.Name, FieldKey);
				}

				if (GlobalName.IsEmpty())
				{
					return;
				}

				lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
				if (lua_isnil(L, -1))
				{
					lua_pop(L, 1);
					CreateTextureRegionGlobal(GlobalName, Handle, TEXT("Texture"));
					lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
				}

				if (!lua_isnil(L, -1))
				{
					lua_setfield(L, -2, TCHAR_TO_UTF8(*FieldKey));
				}
				else
				{
					lua_pop(L, 1);
				}
			};

			const bool bDebugThisFrame = UE_LOG_ACTIVE(LogWowEvent, Verbose) &&
			                       (Def.Name.Contains(TEXT("OptionsFrameTemplateCategoryFrameButton1")) ||
			                        Def.Name.Contains(TEXT("TargetFrame")) ||
			                        Def.Name.Contains(TEXT("PartyMemberFrame1")));
			if (bDebugThisFrame)
			{
				UE_LOG(LogWowEvent, Verbose, TEXT("CHILDMAP: %s has %d layers, %d children"), *Def.Name, Def.Layers.Num(), Def.Children.Num());
				for (const FWowLayer& DL : Def.Layers) {
					for (const FWowTextureElement& DT : DL.Textures) UE_LOG(LogWowEvent, Verbose, TEXT("  TEX: '%s' parentKey='%s'"), *DT.Name, *DT.ParentKey);
					for (const FWowFontStringElement& DFS : DL.FontStrings) UE_LOG(LogWowEvent, Verbose, TEXT("  FS: '%s' parentKey='%s'"), *DFS.Name, *DFS.ParentKey);
				}
				for (const FWowFrameDef& DC : Def.Children) UE_LOG(LogWowEvent, Verbose, TEXT("  CHILD: '%s' parentKey='%s'"), *DC.Name, *DC.ParentKey);
			}
				for (const FWowLayer& Layer : Def.Layers)
				{
					for (const FWowTextureElement& Tex : Layer.Textures)
					{
						BindRegionField(Tex.ParentKey, Tex.Name, TEXT("Texture"));
				}
				for (const FWowFontStringElement& FS : Layer.FontStrings)
				{
					BindRegionField(FS.ParentKey, FS.Name, TEXT("FontString"));
				}
			}

				// Map named child frames
				for (const FWowFrameDef& Child : Def.Children)
				{
					BindFrameField(Child.ParentKey, Child.Name);
				}

				// Named descendants can live under anonymous wrapper frames.
				// Walk the full subtree so globals like $parentName or nested regions
				// are surfaced to the owning named frame before OnLoad fires.
				for (const FWowFrameDef& Child : Def.Children)
				{
					BindDescendantFields(Child);
				}

				// Map button texture names
				BindButtonTextureField(Def.NormalTextureName, Def.NormalTextureParentKey, TEXT("normalTexture"));
				BindButtonTextureField(Def.PushedTextureName, Def.PushedTextureParentKey, TEXT("pushedTexture"));
				BindButtonTextureField(Def.HighlightTextureName, Def.HighlightTextureParentKey, TEXT("highlightTexture"));
			BindButtonTextureField(Def.DisabledTextureName, Def.DisabledTextureParentKey, TEXT("disabledTexture"));

			// NOTE: Do NOT set self.name = self:GetName() here.
			// In WoW, self.name refers to the child FontString (FrameNameName),
			// NOT the frame name string. self:GetName() returns the name via __name.

			// For buttons: auto-create child references for common WoW patterns.
			// WoW buttons have ButtonText -> creates FrameNameText fontstring
			// Also NormalTexture/PushedTexture/etc. -> creates FrameNameNormalTexture etc.
			if (!Def.Name.IsEmpty())
			{
				// Auto-create "text" field pointing to _G[frameName.."Text"] (button text fontstring)
				FString TextGlobalName = Def.Name + TEXT("Text");
				lua_getglobal(L, TCHAR_TO_UTF8(*TextGlobalName));
				if (lua_isnil(L, -1))
				{
					lua_pop(L, 1);
					// Create a stub FontString table for FrameNameText and set as global + field
					CreateTextureRegionGlobal(TextGlobalName, Handle, TEXT("FontString"));
					lua_getglobal(L, TCHAR_TO_UTF8(*TextGlobalName));
				}
				if (!lua_isnil(L, -1))
				{
					lua_setfield(L, -2, "text");
				}
				else
				{
					lua_pop(L, 1);
				}

				// Auto-create common child fields: icon, background, checkButton, normalTexture, etc.
				auto TrySetChildField = [&](const char* suffix) {
					FString GlobalName = Def.Name + UTF8_TO_TCHAR(suffix);
					lua_getglobal(L, TCHAR_TO_UTF8(*GlobalName));
					if (!lua_isnil(L, -1))
					{
						// Lowercase first char of suffix for the field key
						FString Key = UTF8_TO_TCHAR(suffix);
						Key[0] = FChar::ToLower(Key[0]);
						lua_setfield(L, -2, TCHAR_TO_UTF8(*Key));
					}
					else
					{
						lua_pop(L, 1);
					}
				};
				TrySetChildField("Icon");
				TrySetChildField("Background");
				TrySetChildField("CheckButton");
				TrySetChildField("Check");
				TrySetChildField("NormalText");
				TrySetChildField("HighlightText");
				TrySetChildField("DisabledText");
				TrySetChildField("Count");
				TrySetChildField("Name");
				TrySetChildField("HealthBar");
				TrySetChildField("ManaBar");
				TrySetChildField("Portrait");
				TrySetChildField("Texture");
				TrySetChildField("Border");
				TrySetChildField("Flash");
				TrySetChildField("Cooldown");
				TrySetChildField("HotKey");
				TrySetChildField("StatusBar");
				TrySetChildField("ScrollBar");
				TrySetChildField("ScrollBarBackground");
				TrySetChildField("OverflowButton");
				TrySetChildField("EnableButton");
				TrySetChildField("ButtonFrame");

				// For critical children that FrameXML expects but may not exist as
				// globals (e.g., dock manager overflow button), create stub tables
				// so OnLoad handlers don't crash.
				auto EnsureChildField = [&](const char* fieldName) {
					lua_getfield(L, -1, fieldName);
					if (lua_isnil(L, -1))
					{
						lua_pop(L, 1);
						// Create a stub table with metatable
						lua_newtable(L);
						luaL_getmetatable(L, WowLuaApi::FRAME_METATABLE);
						if (!lua_isnil(L, -1))
							lua_setmetatable(L, -2);
						else
							lua_pop(L, 1);
						lua_setfield(L, -2, fieldName);
					}
					else
					{
						lua_pop(L, 1);
					}
				};
				EnsureChildField("overflowButton");
					EnsureChildField("buttonFrame");
					EnsureChildField("scrollBar");
					EnsureChildField("scrollBarBackground");
					EnsureChildField("scrollBarArtTop");
					EnsureChildField("scrollBarArtBottom");
				// UnitFrame-critical: name, portrait, healthbar, manabar, etc.
				EnsureChildField("name");
				// Create alias globals for FrameName+Suffix patterns.
				// WoW FrameXML code like UnitFrame_OnLoad does:
				//   self.name = _G[self:GetName().."Name"]
				// But the actual FontString might be nested deeper (e.g.,
				// Boss1TargetFrameTextureFrameName instead of Boss1TargetFrameName).
				// Create an alias or stub if the direct global doesn't exist.
					auto EnsureGlobalOrAlias = [&](const char* suffix) {
						FString DirectName = Def.Name + UTF8_TO_TCHAR(suffix);
						lua_getglobal(L, TCHAR_TO_UTF8(*DirectName));
						if (!lua_isnil(L, -1))
						{
						lua_pop(L, 1);
						return; // Direct global exists
					}
						lua_pop(L, 1);

						// Search the full descendant tree for a nested named child
						// global that ends with the suffix, e.g.
						// Boss1TargetFrameTextureFrameName for suffix "Name".
						bool bFound = false;
						TFunction<bool(const FWowFrameDef&)> TryAliasDescendant = [&](const FWowFrameDef& CurrentDef) -> bool
						{
							if (!CurrentDef.Name.IsEmpty())
							{
								FString ChildGlobal = CurrentDef.Name + UTF8_TO_TCHAR(suffix);
								lua_getglobal(L, TCHAR_TO_UTF8(*ChildGlobal));
								if (!lua_isnil(L, -1))
								{
									lua_setglobal(L, TCHAR_TO_UTF8(*DirectName));
									return true;
								}
								lua_pop(L, 1);
							}

							for (const FWowFrameDef& NestedChild : CurrentDef.Children)
							{
								if (TryAliasDescendant(NestedChild))
								{
									return true;
								}
							}

							return false;
						};

						for (const FWowFrameDef& Child : Def.Children)
						{
							if (TryAliasDescendant(Child))
							{
								bFound = true;
								break;
							}
						}

						if (!bFound)
						{
							CreateTextureRegionGlobal(DirectName);
						}
					};
					EnsureGlobalOrAlias("Name");
					EnsureGlobalOrAlias("HealthBar");
					EnsureGlobalOrAlias("ManaBar");
					EnsureGlobalOrAlias("Portrait");
					EnsureGlobalOrAlias("NumericalThreat");
					EnsureGlobalOrAlias("NormalText");
					EnsureGlobalOrAlias("HighlightText");
					EnsureGlobalOrAlias("DisabledText");
					EnsureGlobalOrAlias("Text");
					EnsureGlobalOrAlias("DropDown");

					// Alias creation happens after the initial direct child binding.
					// Re-bind the common fields now that direct globals may exist.
					TrySetChildField("Name");
					TrySetChildField("HealthBar");
					TrySetChildField("ManaBar");
					TrySetChildField("Portrait");
					TrySetChildField("NormalText");
					TrySetChildField("HighlightText");
					TrySetChildField("DisabledText");
					TrySetChildField("Text");
					TrySetChildField("DropDown");
					BindDirectGlobalField(L, Def.Name + TEXT("DropDown"), "dropdownMenu");

					EnsureChildField("portrait");
					EnsureChildField("deadText");
					EnsureChildField("unconsciousText");
					EnsureChildField("threatIndicator");
					EnsureChildField("leaderIcon");
					EnsureChildField("raidTargetIcon");
					EnsureChildField("readyCheckIcon");
					// ChatFrame/DockManager
					EnsureChildField("list");
					EnsureChildField("editBox");
					// LFD/LFR role buttons
					EnsureChildField("checkButton");
					// Dropdown menu
					EnsureChildField("normalText");
					EnsureChildField("highlightText");
					EnsureChildField("disabledText");
					// Unit popup / dropdown
					EnsureChildField("dropdownMenu");
					EnsureChildField("dropDown");
					// ScrollFrame child
					EnsureChildField("scrollFrame");
					// Class color legend
					EnsureChildField("firstClass");
					// Chat config class color legend
					EnsureChildField("header");
					// ChatFrame selected textures (FloatingChatFrame.lua)
					EnsureChildField("leftSelectedTexture");
					EnsureChildField("middleSelectedTexture");
					EnsureChildField("rightSelectedTexture");
					EnsureChildField("leftHighlightTexture");
					EnsureChildField("middleHighlightTexture");
					EnsureChildField("rightHighlightTexture");
				}

				lua_pop(L, 1); // pop frame table
			}
		}
#endif

	TArray<FString> ScriptEventOrder;
	TMap<FString, FString> FinalScripts;

	// WoW FrameXML treats later same-event handlers as overrides once templates
	// are merged into a concrete frame definition. Chaining duplicate merged
	// handlers breaks controls like ChatFrameEditBox and GMChatFrame, where the
	// child script is expected to replace the inherited template script.
	for (const FWowScriptHandler& Script : Def.Scripts)
	{
		FString ScriptCode;
		if (!Script.Code.IsEmpty())
		{
			ScriptCode = Script.Code;
		}
		else if (!Script.File.IsEmpty())
		{
			ScriptCode = BuildFunctionHandlerWrapper(Script.File);
		}

		if (!FinalScripts.Contains(Script.Event))
		{
			ScriptEventOrder.Add(Script.Event);
		}
		// SetFrameScript clears the handler when the last declaration is empty.
		FinalScripts.Add(Script.Event, MoveTemp(ScriptCode));
	}

	for (const FString& ScriptEvent : ScriptEventOrder)
	{
		if (const FString* FinalCode = FinalScripts.Find(ScriptEvent))
		{
			SetFrameScript(Handle, ScriptEvent, *FinalCode);
		}
	}

	UE_LOG(LogWowEvent, Verbose, TEXT("Compiled %d scripts for frame [%lld] %s"),
		Def.Scripts.Num(), Handle, *Def.Name);

	// Fire OnLoad after compilation unless we're inside a batch that needs
	// sibling/top-level globals available before handlers run.
	TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
	if (FrameScripts)
	{
		int32* OnLoadRef = FrameScripts->Find(TEXT("OnLoad"));
		if (OnLoadRef)
		{
			if (DeferredOnLoadDepth > 0)
			{
				DeferredOnLoadHandles.Add(Handle);
			}
			else
			{
				lua_State* L = LuaVM ? LuaVM->GetState() : nullptr;
				if (L)
				{
					LuaVM->BeginCallback();
					RunOnLoadHandler(L, FrameManager, ScriptRefs, FrameObjectRefs, Handle, Def.Name);
				}
			}
		}
	}
}

void FWowEventSystem::BindFrameParentKey(int64 Parent,int64 Child,const FString& Key)
{
#if HAS_LUA
    auto* L=LuaVM?LuaVM->GetState():nullptr; if(!L || Key.IsEmpty()) return;
    const int32 Top=lua_gettop(L);
    if(PushFrameObject(Parent) && PushFrameObject(Child)) lua_setfield(L,-2,TCHAR_TO_UTF8(*Key));
    lua_settop(L,Top);
#endif
}

void FWowEventSystem::BeginOnLoadBatch()
{
	++DeferredOnLoadDepth;
}

void FWowEventSystem::EndOnLoadBatch()
{
	if (DeferredOnLoadDepth <= 0)
	{
		return;
	}

	--DeferredOnLoadDepth;
	if (DeferredOnLoadDepth > 0)
	{
		return;
	}

#if HAS_LUA
	lua_State* L = LuaVM ? LuaVM->GetState() : nullptr;
	if (!L)
	{
		DeferredOnLoadHandles.Reset();
		return;
	}

	const TArray<int64> PendingHandles = MoveTemp(DeferredOnLoadHandles);
	DeferredOnLoadHandles.Reset();

	int32 Index=0;
	for (int64 Handle : PendingHandles)
	{
		LuaVM->BeginCallback();
		if((Index&15)==0) LuaVM->CollectGarbageIfNeeded(.60);
		const FString FrameName = FrameManager ? FrameManager->GetFrameName(Handle) : FString();
		RunOnLoadHandler(L, FrameManager, ScriptRefs, FrameObjectRefs, Handle, FrameName);
		// Lua already collects while allocating. A 1 MiB explicit GC step for
		// every small OnLoad repeatedly traverses the whole stock UI heap.
		if((++Index&15)==0) LuaVM->StepGarbageCollector(32);
	}
	LuaVM->StepGarbageCollector(32);
#endif
}

void FWowEventSystem::TickOnUpdate(float DeltaTime)
{
#if HAS_LUA
	if (!LuaVM || !LuaVM->IsInitialized())
	{
		return;
	}

	lua_State* L = LuaVM->GetState();
	if (!L) return;

	TickAnimations(DeltaTime);
	LuaVM->CollectGarbageIfNeeded(0.60);

	TArray<int64> Handles = OnUpdateFrames.Array();

	for (int32 HandleIndex = 0; HandleIndex < Handles.Num(); ++HandleIndex)
	{
		const int64 Handle = Handles[HandleIndex];
		TMap<FString, int32>* FrameScripts = ScriptRefs.Find(Handle);
		if (!FrameScripts) continue;

		int32* ScriptRef = FrameScripts->Find(TEXT("OnUpdate"));
		if (!ScriptRef) continue;

		if (FrameManager && !FrameManager->IsFrameHierarchyShown(Handle))
		{
			continue;
		}

		// Push the compiled OnUpdate function
		LuaVM->BeginCallback();
		lua_rawgeti(L, LUA_REGISTRYINDEX, *ScriptRef);
		if (!lua_isfunction(L, -1))
		{
			lua_pop(L, 1);
			continue;
		}

		// Push self (frame table)
		int32* FrameRef = FrameObjectRefs.Find(Handle);
		if (FrameRef)
		{
			lua_rawgeti(L, LUA_REGISTRYINDEX, *FrameRef);
		}
		else
		{
			lua_newtable(L);
		}

		// Push elapsed time
		lua_pushnumber(L, static_cast<double>(DeltaTime));

		// Call: func(self, elapsed)
		TArray<int32> LegacyArgIndices;
		LegacyArgIndices.Add(lua_gettop(L));
		TArray<FLuaSavedGlobal> SavedGlobals;
		SetWowHandlerGlobals(L, lua_gettop(L) - 1, 0, LegacyArgIndices, SavedGlobals);

		const int32 ErrorStatus = FWowLuaVM::CallWithAddonMemory(L, 2, 0);
		RestoreLuaGlobals(L, SavedGlobals);
		if (ErrorStatus != 0)
		{
			const FString FrameName = FrameManager ? FrameManager->GetFrameName(Handle) : FString();
			const FString ErrorText = UTF8_TO_TCHAR(GetLuaErrorText(L));
			if (ErrorStatus == LUA_ERRMEM)
			{
				lua_pop(L, 1);
				LuaVM->CollectGarbage();
				UE_LOG(LogWowEvent, Warning, TEXT("OnUpdate memory pressure [frame %lld] %s: %s — forced full GC, will retry next tick"),
					Handle, FrameName.IsEmpty() ? TEXT("<unnamed>") : *FrameName, *ErrorText);
				break;
			}

			UE_LOG(LogWowEvent, Warning, TEXT("OnUpdate error [frame %lld] %s: %s — disabling OnUpdate for this frame"),
				Handle, FrameName.IsEmpty() ? TEXT("<unnamed>") : *FrameName, *ErrorText);
			// Disable the failing frame before Lua can rebind scripts or dispatch more work.
			OnUpdateFrames.Remove(Handle);
			NotifyLuaErrorHandler(L, ErrorStatus);
			lua_pop(L, 1);
			break;
		}

		if ((HandleIndex & 15) == 15)
		{
			LuaVM->CollectGarbageIfNeeded(0.60);
			// OnUpdate is frequent: use small incremental slices rather than
			// repeatedly traversing megabytes of the live FrameXML heap.
			LuaVM->StepGarbageCollector(64);
		}
	}

	LuaVM->StepGarbageCollector(64);
#endif
}

FString FWowEventSystem::OpcodeToEvent(uint16 Opcode)
{
	// WoW 3.3.5 (build 12340) SMSG opcodes mapped to UI event names.
	switch (Opcode)
	{
	// Character / login
	case 0x0236: return FString(); // LoadUI fires login events after FrameXML is ready.
	case 0x004D: return FString(); // The logout transition owns PLAYER_LEAVING_WORLD.
	case 0x0329: case 0x04EB: return TEXT("PLAYER_DIFFICULTY_CHANGED");

	// Targeting
	case 0x0122: case 0x0123: case 0x0124: case 0x0313: case 0x02A5: return TEXT("UPDATE_FACTION");
	case 0x0078: return TEXT("");

	// Unit updates
	case WowOpcode::SMSG_POWER_UPDATE: return FString(); // The entity update supplies the unit token.
	case 0x0495: case 0x0496: return FString(); // The aura delegate supplies the actual unit token.
	case 0x0051: return TEXT("UNIT_NAME_UPDATE");                // SMSG_NAME_QUERY_RESPONSE (correct opcode)

	// Chat messages
	case 0x0096: return FString(); // The typed chat delegate supplies the event and payload.
	case WowOpcode::SMSG_MOTD: return FString(); // The HUD releases waiting lines when chat is ready.

	// Spells and actions
	case 0x012A: return TEXT("SPELLS_CHANGED");                  // SMSG_INITIAL_SPELLS (correct opcode)
	case 0x012B: case 0x012C: case 0x0203: return TEXT("SPELLS_CHANGED");
	case WowOpcode::SMSG_CAST_FAILED:
	case WowOpcode::SMSG_SPELL_COOLDOWN:
	case WowOpcode::SMSG_ITEM_COOLDOWN:
	case WowOpcode::SMSG_CLEAR_COOLDOWN: return FString(); // Typed spell and cooldown callbacks own UI updates.
	case 0x0129: return TEXT("ACTIONBAR_SLOT_CHANGED");          // SMSG_ACTION_BUTTONS (correct opcode)

	// Inventory
	case 0x0166: return TEXT("ITEM_LOCK_CHANGED");

	// Quest
	case 0x019B: return TEXT("QUEST_LOG_UPDATE");                // SMSG_QUESTLOG_FULL_UPDATE
	case 0x019C: return TEXT("QUEST_FINISHED");

	// Zone transitions come from resolved position, not world-state counters.
	case 0x02C2: case 0x02C3: return TEXT("UPDATE_WORLD_STATES");

	// Group / raid
	case 0x007D: case 0x007C: case 0x0079: return FString(); // Typed group-state bridge.
	case 0x0321: return TEXT("RAID_TARGET_UPDATE");              // MSG_RAID_TARGET_UPDATE
	case 0x0322: case 0x03AE: case 0x03C6: return FString(); // Typed ready-check bridge.
	case 0x0286: return FString(); // Instance boot and restriction events are dispatched after decoding.

	// Combat
	case 0x04D2: return TEXT("COMBAT_LOG_EVENT_UNFILTERED");     // SMSG_COMBAT_LOG_MULTIPLE

	// Error / notifications
	case 0x0060: case 0x0061: return FString(); // Creature queries are not UI error messages.

	// Trade / economy
    // Validated trade callbacks bind the stock window and typed slot/accept events.
	case 0x0257: return TEXT("PLAYER_MONEY");

	// Guild
	case 0x008A: case 0x0092: return TEXT(""); // Validated guild state is bridged with typed arguments.

	// Loot events follow validated state and retain typed display-slot arguments.

	// Mail callbacks fire only after validated mailbox/cache updates.

	// Talent / skills
	case 0x012F: return TEXT("CHARACTER_POINTS_CHANGED");
	case 0x04C0: return TEXT("PLAYER_TALENT_UPDATE");            // SMSG_TALENTS_INFO (correct opcode)
	case 0x0127: return TEXT("SKILL_LINES_CHANGED");             // SMSG_SET_PROFICIENCY

	// Merchant / vendor
    // Merchant callbacks fire after validated state, not directly from opcodes.
    case 0x03FE: return TEXT("GUILDBANK_UPDATE_WITHDRAWMONEY");

	// Friend list
	// Contact events follow validated snapshots, status changes and resolved names.

	// Battleground / PvP
	// Battleground status/list events are emitted after typed packet validation.

	// Achievement
    // Achievement events follow validated snapshots and carry the actual ID.

	// Player progression
	case 0x01D4: return FString(); // The level-up delegate supplies all nine FrameXML arguments.
	case 0x01F8: return FString(); // The exploration delegate supplies the area and XP.

	// Weather/Environment
	case 0x02F4: return TEXT("WEATHER_CHANGED");                 // SMSG_WEATHER

	default:
		return FString();
	}
}
