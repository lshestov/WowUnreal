#pragma once
#include "CoreMinimal.h"

struct lua_State;

class WOWUI_API FWowLuaVM
{
    struct FAddonMemory;
public:
    FWowLuaVM();
    ~FWowLuaVM();
    // The allocator retains this VM and its owner records until lua_close.
    FWowLuaVM(const FWowLuaVM&) = delete;
    FWowLuaVM& operator=(const FWowLuaVM&) = delete;
    /** Data-only VMs do not register gameplay APIs or save addon variables. */
    bool Initialize(bool bGameplay = true);
    void Shutdown();
    /** Save all addon SavedVariables to disk */
    void SaveAllVariables();
    bool ExecuteString(const FString& Code, const FString& ChunkName = TEXT("="));
    FString GetGlobalString(const FString& Name) const;
    bool ExecuteBuffer(const TArray<uint8>& Buffer, const FString& ChunkName);
    void FireEvent(const FString& EventName, const TArray<FString>& Args = {});
    lua_State* GetState() const { return L; }
    bool IsInitialized() const { return L != nullptr; }
    /** Start an independent engine callback without resetting nested Lua work. */
    void BeginCallback();
    void StepGarbageCollector(int32 StepSize = 1024);
    void CollectGarbage();
    bool CollectGarbageIfNeeded(double PressureThreshold = 0.75);

    class FAddonMemoryScope
    {
    public:
        FAddonMemoryScope(FWowLuaVM& VM, const FString& AddonName);
        ~FAddonMemoryScope();
        FAddonMemoryScope(const FAddonMemoryScope&) = delete;
        FAddonMemoryScope& operator=(const FAddonMemoryScope&) = delete;

    private:
        FWowLuaVM& VM;
        FAddonMemory* Previous;
    };

    static FWowLuaVM* FromState(lua_State* State);
    static int32 CallWithAddonMemory(lua_State* State, int32 Args, int32 Results);
    FString GetAddonChunkName(const FString& ChunkName) const;
    void UpdateAddonMemoryUsage();
    SIZE_T GetAddonMemoryUsage(const FString& Name) const;

    /** Memory limit in bytes (default 128 MB, 0 = unlimited) */
    void SetMemoryLimit(SIZE_T LimitBytes) { MemoryLimit = LimitBytes; PressureCollectionWatermark=0; }
    SIZE_T GetMemoryUsage() const { return MemoryUsed; }
    SIZE_T GetMemoryLimit() const { return MemoryLimit; }

    /** Execution timeout in instructions per script call (default 10M, 0 = unlimited) */
    void SetInstructionLimit(int32 Limit) { InstructionLimit = Limit; }
    int32 GetInstructionLimit() const { return InstructionLimit; }

private:
    void RegisterWowApi();
    void SandboxGlobals();
    void InstallInstructionHook();

    lua_State* L = nullptr;
    bool bGameplayVm = true;

    struct FAddonMemory
    {
        FString Name;
        SIZE_T LiveBytes = 0;
        SIZE_T SampledBytes = 0;
    };

    // Allocation headers refer to stable entries until lua_close frees the heap.
    TMap<FString, TUniquePtr<FAddonMemory>> AddonMemory;
    FAddonMemory* ActiveAddonMemory = nullptr;
    FAddonMemory* FindAddonBySource(const ANSICHAR* Source) const;

    // Memory sandbox
    SIZE_T MemoryUsed = 0;
    SIZE_T MemoryLimit = 128 * 1024 * 1024; // 128 MB default
    SIZE_T PressureCollectionWatermark=0;

    // Execution timeout
    int32 InstructionLimit = 100000000; // 100M instructions — WoW FrameXML OnUpdate scripts need headroom

    static void* LuaAlloc(void* ud, void* ptr, size_t osize, size_t nsize);
};
