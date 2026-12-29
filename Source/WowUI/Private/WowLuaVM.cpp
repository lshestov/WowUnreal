#include "WowLuaVM.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowSavedVariables.h"
#include "WowEventSystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowLua, Log, All);

// Lua headers - conditionally include
#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
typedef struct lua_State lua_State;
#endif

FWowLuaVM::FWowLuaVM() {}
FWowLuaVM::~FWowLuaVM() { Shutdown(); }

FString FWowLuaVM::GetGlobalString(const FString& Name) const
{
#if HAS_LUA
    if(!L) return {};
    lua_getglobal(L,TCHAR_TO_UTF8(*Name));
    const FString Value=lua_isstring(L,-1)?UTF8_TO_TCHAR(lua_tostring(L,-1)):FString(); lua_pop(L,1); return Value;
#else
    return {};
#endif
}

// ── Memory Allocator ─────────────────────────────────────────────────────────────

void* FWowLuaVM::LuaAlloc(void* UserData, void* Pointer, size_t, size_t NewSize)
{
    struct alignas(16) FBlock
    {
        FAddonMemory* Owner;
        SIZE_T PayloadSize;
    };
    constexpr SIZE_T HeaderSize = sizeof(FBlock);
    constexpr SIZE_T Maximum = TNumericLimits<SIZE_T>::Max();

    auto& VM = *static_cast<FWowLuaVM*>(UserData);
    auto* OldBlock = Pointer ? static_cast<FBlock*>(Pointer) - 1 : nullptr;
    const SIZE_T OldSize = OldBlock ? OldBlock->PayloadSize : 0;
    const SIZE_T Base = VM.MemoryUsed - (OldBlock ? OldSize + HeaderSize : 0);
    FAddonMemory* Owner = OldBlock ? OldBlock->Owner : VM.ActiveAddonMemory;
    if (!NewSize)
    {
        if (OldBlock)
        {
            if (Owner) Owner->LiveBytes -= OldSize;
            VM.MemoryUsed = Base;
            FMemory::Free(OldBlock);
        }
        return nullptr;
    }

    if (NewSize > Maximum - HeaderSize || Base > Maximum - HeaderSize - NewSize) return nullptr;

    const SIZE_T Next = Base + HeaderSize + NewSize;
    if (VM.MemoryLimit && Next > VM.MemoryLimit && (!OldBlock || NewSize > OldSize))
    {
        UE_LOG(LogWowLua, Error, TEXT("Lua memory limit exceeded (%zu / %zu bytes)"), Next, VM.MemoryLimit);
        return nullptr;
    }

    auto* Block = static_cast<FBlock*>(FMemory::Realloc(OldBlock, HeaderSize + NewSize, alignof(FBlock)));
    if (!Block) return nullptr;
    Block->Owner = Owner;
    Block->PayloadSize = NewSize;
    VM.MemoryUsed = Next;
    if (Owner) Owner->LiveBytes = Owner->LiveBytes - OldSize + NewSize;
    return Block + 1;
}

FWowLuaVM::FAddonMemoryScope::FAddonMemoryScope(FWowLuaVM& InVM, const FString& Name)
    : VM(InVM), Previous(VM.ActiveAddonMemory)
{
    auto& Entry = VM.AddonMemory.FindOrAdd(Name);
    if (!Entry)
    {
        Entry = MakeUnique<FAddonMemory>();
        Entry->Name = Name;
    }
    VM.ActiveAddonMemory = Entry.Get();
}

FWowLuaVM::FAddonMemoryScope::~FAddonMemoryScope()
{
    VM.ActiveAddonMemory = Previous;
}

FWowLuaVM* FWowLuaVM::FromState(lua_State* State)
{
#if HAS_LUA
    if (State)
    {
        void* UserData = nullptr;
        if (lua_getallocf(State, &UserData) == LuaAlloc) return static_cast<FWowLuaVM*>(UserData);
    }
#endif
    return nullptr;
}

FWowLuaVM::FAddonMemory* FWowLuaVM::FindAddonBySource(const ANSICHAR* Source) const
{
    if (!Source || AddonMemory.IsEmpty()) return nullptr;
    if (*Source == '@' || *Source == '=') ++Source;
    constexpr ANSICHAR Prefix[] = "Interface\\AddOns\\";
    constexpr int32 PrefixLength = UE_ARRAY_COUNT(Prefix) - 1;
    if (FCStringAnsi::Strnicmp(Source, Prefix, PrefixLength) != 0) return nullptr;
    Source += PrefixLength;
    const ANSICHAR* End = FCStringAnsi::Strchr(Source, '\\');
    if (!End || End == Source) return nullptr;
    const FUTF8ToTCHAR Name(Source, End - Source);
    const auto* Entry = AddonMemory.Find(FString(Name.Length(), Name.Get()));
    return Entry ? Entry->Get() : nullptr;
}

int32 FWowLuaVM::CallWithAddonMemory(lua_State* State, int32 Args, int32 Results)
{
#if HAS_LUA
    auto* VM = FromState(State);
    if (!VM || VM->AddonMemory.IsEmpty() || !lua_isfunction(State, -Args - 1) || !lua_checkstack(State, 1))
        return lua_pcall(State, Args, Results, 0);

    lua_Debug Info{};
    lua_pushvalue(State, -Args - 1);
    lua_getinfo(State, ">S", &Info);
    auto* Owner = VM->FindAddonBySource(Info.source);
    TGuardValue<FAddonMemory*> Attribution(VM->ActiveAddonMemory, Owner ? Owner : VM->ActiveAddonMemory);
    return lua_pcall(State, Args, Results, 0);
#else
    return 0;
#endif
}

FString FWowLuaVM::GetAddonChunkName(const FString& ChunkName) const
{
    return ActiveAddonMemory
        ? FString::Printf(TEXT("@Interface\\AddOns\\%s\\%s"), *ActiveAddonMemory->Name, *ChunkName)
        : ChunkName;
}

void FWowLuaVM::UpdateAddonMemoryUsage()
{
    for (auto& Pair : AddonMemory) Pair.Value->SampledBytes = Pair.Value->LiveBytes;
}

SIZE_T FWowLuaVM::GetAddonMemoryUsage(const FString& Name) const
{
    const auto* Entry = AddonMemory.Find(Name);
    return Entry ? (*Entry)->SampledBytes : 0;
}

// ── Instruction Hook ─────────────────────────────────────────────────────────────

#if HAS_LUA
static const char* INSTRUCTION_COUNT_KEY = "__WowInstructionCount";

static void WowLuaInstructionHook(lua_State* LS, lua_Debug* ar)
{
	// Get the VM instance from the registry
	lua_getfield(LS, LUA_REGISTRYINDEX, "__WowLuaVM");
	FWowLuaVM* VM = static_cast<FWowLuaVM*>(lua_touserdata(LS, -1));
	lua_pop(LS, 1);

	if (!VM || VM->GetInstructionLimit() <= 0) return;

	// Get and increment instruction counter
	lua_getfield(LS, LUA_REGISTRYINDEX, INSTRUCTION_COUNT_KEY);
	int32 Count = static_cast<int32>(lua_tointeger(LS, -1)) + 1000; // hook fires every 1000 instructions
	lua_pop(LS, 1);

	if (Count > VM->GetInstructionLimit())
	{
		luaL_error(LS, "Script execution exceeded instruction limit (%d)", VM->GetInstructionLimit());
	}

	lua_pushinteger(LS, Count);
	lua_setfield(LS, LUA_REGISTRYINDEX, INSTRUCTION_COUNT_KEY);
}
#endif

void FWowLuaVM::InstallInstructionHook()
{
#if HAS_LUA
	if (!L || InstructionLimit <= 0) return;

	// Store VM pointer in registry for the hook callback
	lua_pushlightuserdata(L, this);
	lua_setfield(L, LUA_REGISTRYINDEX, "__WowLuaVM");

	// Initialize counter
	lua_pushinteger(L, 0);
	lua_setfield(L, LUA_REGISTRYINDEX, INSTRUCTION_COUNT_KEY);

	// Set hook: fire every 1000 instructions
	lua_sethook(L, WowLuaInstructionHook, LUA_MASKCOUNT, 1000);

	UE_LOG(LogWowLua, Log, TEXT("Instruction hook installed (limit: %d)"), InstructionLimit);
#endif
}

// ── VM Lifecycle ─────────────────────────────────────────────────────────────────

bool FWowLuaVM::Initialize(bool bGameplay)
{
#if HAS_LUA
	if (L) Shutdown();
	bGameplayVm=bGameplay;

	// Include state creation in the same allocator budget.
	MemoryUsed = 0;
	L = lua_newstate(LuaAlloc, this);
	if (!L) return false;


	luaL_openlibs(L);
	SandboxGlobals();
	if(bGameplayVm) RegisterWowApi();
	InstallInstructionHook();
	lua_gc(L, LUA_GCSETPAUSE, 110);
	lua_gc(L, LUA_GCSETSTEPMUL, 300);

	UE_LOG(LogWowLua, Log, TEXT("Lua 5.1 VM initialized (memory limit: %zu MB, instruction limit: %d)"),
		MemoryLimit / (1024 * 1024), InstructionLimit);
	return true;
#else
	UE_LOG(LogWowLua, Warning, TEXT("Lua not available"));
	return false;
#endif
}

void FWowLuaVM::Shutdown()
{
#if HAS_LUA
	if (L)
	{
		if(bGameplayVm) FWowSavedVariables::SaveAll(L);
		lua_close(L);
		L = nullptr;
		ActiveAddonMemory = nullptr;
		AddonMemory.Reset();
		MemoryUsed = 0;
		PressureCollectionWatermark=0;
	}
#endif
}

void FWowLuaVM::SaveAllVariables()
{
#if HAS_LUA
	if (L && bGameplayVm) FWowSavedVariables::SaveAll(L);
#endif
}

void FWowLuaVM::SandboxGlobals()
{
#if HAS_LUA
	if (!L) return;

	// Save safe os functions before removing the module
	// WoW FrameXML needs: date(), time(), difftime(), clock()
	lua_getglobal(L, "os");
	if (lua_istable(L, -1))
	{
		// Save os.time, os.date, os.difftime, os.clock as globals
		lua_getfield(L, -1, "time");
		lua_setglobal(L, "time");

		lua_getfield(L, -1, "date");
		lua_setglobal(L, "date");

		lua_getfield(L, -1, "difftime");
		lua_setglobal(L, "difftime");

		lua_getfield(L, -1, "clock");
		lua_setglobal(L, "clock");
	}
	lua_pop(L, 1);

	// Save debug.traceback before removing debug module
	lua_getglobal(L, "debug");
	if (lua_istable(L, -1))
	{
		lua_getfield(L, -1, "traceback");
		lua_setglobal(L, "debugstack"); // WoW uses debugstack() instead of debug.traceback()
	}
	lua_pop(L, 1);

	// Remove dangerous modules
	for (const char* n : {"io","os","debug","loadfile","dofile","require","package"})
	{ lua_pushnil(L); lua_setglobal(L, n); }
#endif
}

void FWowLuaVM::RegisterWowApi()
{
#if HAS_LUA
	if (!L) return;
	WowLuaApi::RegisterAll(L);
	UE_LOG(LogWowLua, Log, TEXT("WoW Lua API registered"));
#endif
}

void FWowLuaVM::BeginCallback()
{
#if HAS_LUA
    if(!L) return;
    lua_Debug Frame;
    if(lua_getstack(L,0,&Frame)==0)
    {
        lua_pushinteger(L,0); lua_setfield(L,LUA_REGISTRYINDEX,INSTRUCTION_COUNT_KEY);
    }
#endif
}

void FWowLuaVM::StepGarbageCollector(int32 StepSize)
{
#if HAS_LUA
	if (!L) return;
	lua_gc(L, LUA_GCSTEP, FMath::Max(StepSize, 1));
#endif
}

void FWowLuaVM::CollectGarbage()
{
#if HAS_LUA
	if (!L) return;

	const SIZE_T MemoryBefore = MemoryUsed;
	lua_gc(L, LUA_GCCOLLECT, 0);
	const SIZE_T MemoryAfter = MemoryUsed;
	if (MemoryAfter < MemoryBefore)
	{
		UE_LOG(LogWowLua, Verbose, TEXT("Lua GC reclaimed %.2f MB (%.2f -> %.2f MB)"),
			static_cast<double>(MemoryBefore - MemoryAfter) / (1024.0 * 1024.0),
			static_cast<double>(MemoryBefore) / (1024.0 * 1024.0),
			static_cast<double>(MemoryAfter) / (1024.0 * 1024.0));
	}
#endif
}

bool FWowLuaVM::CollectGarbageIfNeeded(double PressureThreshold)
{
#if HAS_LUA
	if (!L || MemoryLimit == 0)
	{
		return false;
	}

	const double ClampedThreshold = FMath::Clamp(PressureThreshold, 0.0, 1.0);
    const SIZE_T PressureLimit = ClampedThreshold >= 1.0 ? MemoryLimit
        : static_cast<SIZE_T>(static_cast<double>(MemoryLimit) * ClampedThreshold);
    const SIZE_T EmergencyLimit = MemoryLimit - MemoryLimit / 10;
	if (MemoryUsed < PressureLimit || (MemoryUsed<PressureCollectionWatermark && MemoryUsed < EmergencyLimit))
	{
		return false;
	}

	CollectGarbage();
	// A stock addon may retain more than the soft threshold. Recollecting that
	// live heap on every callback cannot reclaim it and stalls every frame.
	// Allow bounded growth before the next pressure collection; the allocator's
	// hard limit and an emergency collection at 90% remain in force.
    const SIZE_T Headroom = FMath::Max<SIZE_T>(1024 * 1024, MemoryLimit / 20);
    PressureCollectionWatermark = MemoryUsed + FMath::Min(Headroom, TNumericLimits<SIZE_T>::Max() - MemoryUsed);
	return true;
#else
	return false;
#endif
}

bool FWowLuaVM::ExecuteString(const FString& Code, const FString& ChunkName)
{
#if HAS_LUA
	if (!L) return false;
	TGuardValue<FAddonMemory*> Attribution(ActiveAddonMemory, ActiveAddonMemory);

	// Reset instruction counter for this execution
	lua_pushinteger(L, 0);
	lua_setfield(L, LUA_REGISTRYINDEX, INSTRUCTION_COUNT_KEY);

	FTCHARToUTF8 C(*Code); FTCHARToUTF8 N(*ChunkName);
	if (luaL_loadbuffer(L, C.Get(), C.Length(), N.Get()) != 0)
	{ UE_LOG(LogWowLua, Error, TEXT("Lua load: %s"), UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); return false; }
	if (lua_pcall(L, 0, LUA_MULTRET, 0) != 0)
	{ UE_LOG(LogWowLua, Error, TEXT("Lua exec: %s"), UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); return false; }
	return true;
#else
	return false;
#endif
}

bool FWowLuaVM::ExecuteBuffer(const TArray<uint8>& Buffer, const FString& ChunkName)
{
#if HAS_LUA
	if (!L) return false;
	TGuardValue<FAddonMemory*> Attribution(ActiveAddonMemory, ActiveAddonMemory);

	// Reset instruction counter for this execution
	lua_pushinteger(L, 0);
	lua_setfield(L, LUA_REGISTRYINDEX, INSTRUCTION_COUNT_KEY);

	FTCHARToUTF8 N(*ChunkName);
	if (luaL_loadbuffer(L, (const char*)Buffer.GetData(), Buffer.Num(), N.Get()) != 0)
	{ UE_LOG(LogWowLua, Error, TEXT("Lua load %s: %s"), *ChunkName, UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); return false; }
	if (lua_pcall(L, 0, LUA_MULTRET, 0) != 0)
	{ UE_LOG(LogWowLua, Error, TEXT("Lua %s: %s"), *ChunkName, UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); return false; }
	return true;
#else
	return false;
#endif
}

void FWowLuaVM::FireEvent(const FString& Name, const TArray<FString>& Args)
{
	UE_LOG(LogWowLua, Verbose, TEXT("Event: %s (%d args)"), *Name, Args.Num());

#if HAS_LUA
	if (L)
	{
		// Get the EventSystem from the Lua context to dispatch the event
		FWowLuaContext* Context = WowLuaApi::GetContext(L);
		if (Context && Context->EventSystem)
		{
			Context->EventSystem->FireEvent(Name, Args);
		}
		else
		{
			UE_LOG(LogWowLua, Warning, TEXT("Cannot fire event '%s': EventSystem not available in Lua context"), *Name);
		}
	}
#endif
}
