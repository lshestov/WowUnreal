#include "WowUIManager.h"
#include "WowChatColors.h"
#include "WowLuaVM.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowFontManager.h"
#include "WowFrameXmlParser.h"
#include "WowUiModelRenderer.h"
#include "WowUiMapRenderer.h"
#include "WowMinimapUi.h"
#include "WowUiCursorRenderer.h"
#include "WowModifiedClicks.h"
#include "WowAddonLoader.h"
#include "LuaApi/LuaApiRegistry.h"
#include "LuaApi/LuaHelpApi.h"
#include "LuaApi/LuaTicketApi.h"
#include "Mpq/MpqManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "WowEntity.h"
#include "WowEntityManager.h"
#include "WowConnectionManager.h"
#include "Widgets/SOverlay.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Layout/SDPIScaler.h"
#include "Engine/UserInterfaceSettings.h"
#include "Engine/GameViewportClient.h"
#include "WowSavedVariables.h"
#include "WowMacros.h"
#include "WowCombatLogUi.h"
#include "WowCombatTextUi.h"
#include "WowMirrorTimerUi.h"
#include "WowPetActionUi.h"
#include "Misc/Paths.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowUIManager, Log, All);

namespace
{
FString ResolveFrameXmlAssetPath(const FString& InPath)
{
	FString ResolvedPath = InPath;
	ResolvedPath.ReplaceInline(TEXT("/"), TEXT("\\"));

	if (!ResolvedPath.StartsWith(TEXT("Interface\\"), ESearchCase::IgnoreCase))
	{
		ResolvedPath = TEXT("Interface\\FrameXML\\") + ResolvedPath;
	}

	return ResolvedPath;
}

bool TryReadUiAssetFile(FMpqManager* Mpq, const FString& InPath, TArray<uint8>& OutData)
{
	if (!Mpq)
	{
		return false;
	}

	FString NormalizedPath = InPath;
	NormalizedPath.ReplaceInline(TEXT("/"), TEXT("\\"));

	TArray<FString> Candidates;
	Candidates.AddUnique(NormalizedPath);
	Candidates.AddUnique(NormalizedPath.ToLower());
	Candidates.AddUnique(NormalizedPath.Replace(TEXT("\\"), TEXT("/")));
	Candidates.AddUnique(NormalizedPath.ToLower().Replace(TEXT("\\"), TEXT("/")));

	for (const FString& Candidate : Candidates)
	{
		if (Mpq->ReadFile(Candidate, OutData))
		{
			return true;
		}
	}

	return false;
}
}

UWowUIManager::UWowUIManager()
{
}

void UWowUIManager::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	InitializeCore();
}

void UWowUIManager::InitializeCore()
{
    LastGuildUiRevision = 0;
	// Create core UI systems
	LuaVM = MakeUnique<FWowLuaVM>();
	FrameManager = MakeUnique<FWowFrameManager>();
	EventSystem = MakeUnique<FWowEventSystem>();
	FontManager = MakeUnique<FWowFontManager>();
	if(!InventoryManager) InventoryManager = MakeShareable(new FWowInventoryManager());

	// Initialize the Lua VM
	if (!LuaVM->Initialize())
	{
		UE_LOG(LogWowUIManager, Error, TEXT("Failed to initialize Lua VM"));
		return;
	}

	// Wire the systems together
	EventSystem->SetLuaVM(LuaVM.Get());
	EventSystem->SetFrameManager(FrameManager.Get());
	FrameManager->SetEventSystem(EventSystem.Get());

	// Set up the Lua context so API functions can access game systems
	// EntityManager and ConnectionManager will be set later when networking is ready
	UIContext = new FWowLuaContext();
	UIContext->EventSystem = EventSystem.Get();
	UIContext->FrameManager = FrameManager.Get();
	UIContext->ReloadUI = [this] { bReloadRequested = true; };
    UIContext->InWorldCinematic = [this] { return IsWorldCinematicActive(); };
    UIContext->StopWorldCinematic = [this] { RequestWorldCinematicStop(); };
	WowLuaApi::SetContext(LuaVM->GetState(), UIContext);
	ModelRenderer=MakeShared<FWowUiModelRenderer>(*FrameManager,*UIContext);
	MapRenderer=MakeShared<FWowUiMapRenderer>(*FrameManager,*UIContext);
    if (!CursorCanvas)
    {
        CursorCanvas = NewObject<UCanvasPanel>(this);
        CursorCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
    }
    CursorRenderer=MakeShared<FWowUiCursorRenderer>(*FrameManager,*UIContext,*CursorCanvas);
	FrameManager->OnMapCommand=[this](int32 Command){ MapCommand(Command); };
	FrameManager->OnPortrait=[this](const FString& Name,UImage* Image,uint64 Guid){ ModelRenderer->Portrait(Name,Image,Guid); };
	FrameManager->OnUnitModel=[this](int64 Handle,uint64 Guid){ ModelRenderer->Model(Handle,Guid); };
	FrameManager->OnCreatureModel=[this](int64 Handle,uint32 Display){ ModelRenderer->CreatureModel(Handle,Display); };
	FrameManager->OnCreatureModelEntry = [this](int64 Handle, uint32 Entry) { ModelRenderer->CreatureModelEntry(Handle, Entry); };
	FrameManager->OnModelFacing=[this](int64 Handle,float Yaw){ ModelRenderer->Facing(Handle,Yaw); };
    FrameManager->OnModelScale=[this](int64 Handle,float Value){ ModelRenderer->Scale(Handle,Value); };
    FrameManager->OnModelPosition=[this](int64 Handle,const FVector& Value){ ModelRenderer->Position(Handle,Value); };
    FrameManager->OnModelTryOn=[this](int64 Handle,uint32 Id,uint32 Type){ ModelRenderer->TryOn(Handle,Id,Type); };
    FrameManager->OnModelDress=[this](int64 Handle,bool Dressed){ ModelRenderer->Dress(Handle,Dressed); };
    FrameManager->OnModelIcon=[this](int64 Handle,const FString& Icon){ ModelRenderer->SetItemModelIcon(Handle,Icon); };
    FrameManager->OnModelSequence=[this](int64 Handle,uint32 Sequence,int32 Time){ ModelRenderer->PlayItemModelSequence(Handle,Sequence,Time); };
    UIContext->TabardPreview=[this](int64 Handle,const FWowGuildEmblem& Value,uint32 Display){ModelRenderer->Tabard(Handle,Value,Display);};

	UE_LOG(LogWowUIManager, Log, TEXT("WoW UI Manager initialized (Lua VM + FrameManager + EventSystem)"));
}

void UWowUIManager::Deinitialize()
{
    EndWorldCinematic();
    if (WorldCinematicOverlay && GEngine && GEngine->GameViewport)
        GEngine->GameViewport->RemoveViewportWidgetContent(WorldCinematicOverlay.ToSharedRef());
    WorldCinematicOverlay.Reset();
	if (ConnectionManager)
	{
        ConnectionManager->ClassifySelection.Unbind();
        auto& CalendarPackets = ConnectionManager->PacketHandler;
        CalendarPackets.OnCalendarEventCreated.RemoveAll(this);
        CalendarPackets.OnCalendarEventClosed.RemoveAll(this);
        CalendarPackets.OnCalendarInvitesChanged.RemoveAll(this);
        CalendarPackets.OnCalendarCommandError.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRunePowerChanged.RemoveAll(this);
        ConnectionManager->PacketHandler.OnArenaUnitDestroyed.RemoveAll(this);
        ConnectionManager->PacketHandler.OnPetSpellNotice.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRuneTypeChanged.RemoveAll(this);
		ConnectionManager->PacketHandler.OnServerMotdReceived.RemoveAll(this);
		ConnectionManager->PacketHandler.OnMirrorTimer.RemoveAll(this);
        ConnectionManager->OnItemBindPrompt.Unbind();
        ConnectionManager->ClearPendingItemBinding();
        ConnectionManager->PacketHandler.OnInventoryFailure.RemoveAll(this);
	}
	ModelRenderer.Reset();
	MapRenderer.Reset();
    CursorRenderer.Reset();
    if (RaisedFrameViewportRoot && GEngine && GEngine->GameViewport)
        GEngine->GameViewport->RemoveViewportWidgetContent(RaisedFrameViewportRoot.ToSharedRef());
    RaisedFrameViewportRoot.Reset();
    RaisedFrameCanvas = nullptr;
    if (CursorViewportRoot && GEngine && GEngine->GameViewport)
        GEngine->GameViewport->RemoveViewportWidgetContent(CursorViewportRoot.ToSharedRef());
    CursorViewportRoot.Reset();
    CursorCanvas = nullptr;
	if (NativeWindowRoot.IsValid() && GEngine && GEngine->GameViewport) GEngine->GameViewport->RemoveViewportWidgetContent(NativeWindowRoot.ToSharedRef());
	NativeWindowRoot.Reset();
	if (LuaVM && LuaVM->GetState())
	{
		// The VM's shutdown save runs after its context is detached.
		if (bUILoaded && FrameManager) FrameManager->SaveUserPlacedFrames();
		WowLuaApi::ClearContext(LuaVM->GetState());
	}

	delete UIContext;
	UIContext = nullptr;

	if (LuaVM)
	{
		LuaVM->Shutdown();
	}

	EventSystem.Reset();
	FrameManager.Reset();
	FontManager.Reset();
	LuaVM.Reset();

	bUILoaded = false;

	UE_LOG(LogWowUIManager, Log, TEXT("WoW UI Manager deinitialized"));

	Super::Deinitialize();
}


void UWowUIManager::LoadUI(FMpqManager* Mpq, FWowAssetCache* AssetCache)
{
	LoadedMpq=Mpq; LoadedCache=AssetCache;
	if (!Mpq || !AssetCache || !LuaVM || !LuaVM->IsInitialized())
	{
		UE_LOG(LogWowUIManager, Error, TEXT("Cannot load UI: null MPQ/AssetCache or Lua VM not initialized"));
		return;
	}

	if (bUILoaded)
	{
		UE_LOG(LogWowUIManager, Warning, TEXT("UI already loaded, skipping"));
		return;
	}

	UE_LOG(LogWowUIManager, Log, TEXT("Loading WoW UI from MPQ..."));

	// 0. Initialize font manager first (required for FrameXML font rendering)
	if (!FontManager->Initialize(Mpq))
	{
		UE_LOG(LogWowUIManager, Error, TEXT("Failed to initialize font manager"));
		return;
	}

	// Wire dependencies to frame manager
	FrameManager->SetFontManager(FontManager.Get());
	FrameManager->SetMpqManager(Mpq);
	FrameManager->SetAssetCache(AssetCache);
    ModelRenderer->SetAssets(Mpq,AssetCache);

	if (FrameManager->FindFrame(TEXT("UIParent")) == -1)
	{
		UE_LOG(LogWowUIManager, Error, TEXT("Cannot load UI before SetRootCanvas initializes the FrameManager/UIParent"));
		return;
	}

	if(ConnectionManager) FWowSavedVariables::SetIdentity(ConnectionManager->GetAccountName(),ConnectionManager->GetRealmName(),ConnectionManager->GetCharacterName());
	FWowTocData Preferences; Preferences.SavedVariablesPerCharacter.Add(TEXT("IdleWowUIState"));
	FWowSavedVariables::RegisterAddon(LuaVM->GetState(),TEXT("IdleWowUI"),Preferences);
	FWowSavedVariables::LoadForAddon(LuaVM->GetState(),TEXT("IdleWowUI"),Preferences);
	WowLuaApi::SetAddonLoaderContext(Mpq, *LuaVM);
	WowLuaApi::ApplySavedUiSettings(LuaVM->GetState(), GetGameInstance()->GetWorld());
	FWowMacros::LoadSavedVariables(LuaVM->GetState());
	if(ConnectionManager) ConnectionManager->PacketHandler.OnResolveCombatFlags.BindWeakLambda(this,[this](uint64 Guid)->uint32
	{ return LuaVM?WowLuaApi::CombatLogFlags(WowLuaApi::GetContext(LuaVM->GetState()),Guid):0x80000000u; });
	if(ConnectionManager) ConnectionManager->PacketHandler.OnCombatLog.BindWeakLambda(this,[this](const FWowCombatEntry& Entry)
	{ if(LuaVM) FWowCombatLogUi::Dispatch(LuaVM->GetState(),Entry); });
    if (ConnectionManager) ConnectionManager->PacketHandler.OnDirectCastFailureMessage.BindWeakLambda(this, [this](const FWowCombatEntry& Entry)
    {
        if (bUILoaded && LuaVM) FWowCombatLogUi::ShowDirectCastError(LuaVM->GetState(), Entry);
    });
    if (ConnectionManager) ConnectionManager->PacketHandler.OnPetTameFailure.BindWeakLambda(this, [this](uint8 Reason)
    {
        if (bUILoaded && EventSystem) EventSystem->FirePetTameFailure(Reason);
    });
    if(ConnectionManager) ConnectionManager->PacketHandler.OnAttackModeChanged.BindWeakLambda(this,[this](bool Ranged,bool Active)
    {
        if(!bUILoaded || !EventSystem) return;
        if(Ranged) EventSystem->FireEvent(Active?TEXT("START_AUTOREPEAT_SPELL"):TEXT("STOP_AUTOREPEAT_SPELL"));
        else EventSystem->FireEvent(Active?TEXT("PLAYER_ENTER_COMBAT"):TEXT("PLAYER_LEAVE_COMBAT"));
    });
    if(ConnectionManager) ConnectionManager->PacketHandler.OnActionStateChanged.BindWeakLambda(this,[this]()
    {if(bUILoaded && EventSystem) EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_STATE"));});
	if(ConnectionManager) ConnectionManager->OnMacroUse.BindWeakLambda(this,[this](uint32 Id)
	{
		if(!LuaVM) return false;
		LuaVM->BeginCallback();
		return FWowMacros::RunWireMacro(LuaVM->GetState(),Id);
	});
	if (ConnectionManager) ConnectionManager->OnEquipmentSetAction.BindWeakLambda(this, [this](const FString& Name)
	{
		if (!LuaVM || !bUILoaded) return false;
		LuaVM->BeginCallback();
		return WowLuaApi::UseEquipmentSetAction(LuaVM->GetState(), Name);
	});
    if (ConnectionManager) ConnectionManager->OnOpenTradeSkill.BindWeakLambda(this, [this](uint32 Spell)
    {
        if (!LuaVM || !bUILoaded) return false;
        LuaVM->BeginCallback();
        return WowLuaApi::TryOpenTradeSkill(LuaVM->GetState(), Spell);
    });
	if(ConnectionManager) ConnectionManager->OnLocalCastSent.BindWeakLambda(this,[this](uint32 Spell,uint8 Counter)
	{if(LuaVM) FWowMacros::CastSent(LuaVM->GetState(),Spell,Counter);});
    if (ConnectionManager) ConnectionManager->CanContinueMeleeOnTarget.BindWeakLambda(this, [this](uint64 Guid)
    {
        const auto* Context = LuaVM ? WowLuaApi::GetContext(LuaVM->GetState()) : nullptr;
        const auto* Entities = Context ? Context->EntityManager : nullptr;
        const auto* Target = Entities ? Entities->Find(Guid) : nullptr;
        const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
        return Player && Player->GetHealth() > 0 && Target && Target->GetHealth() > 0
            && WowLuaApi::CanUnitAttack(Context, Player, Target);
    });
    if (ConnectionManager) ConnectionManager->ResolveFriendlySpellTarget.BindWeakLambda(this,
        [this](uint32 Spell, uint64 Target, bool bAutoSelf) -> TOptional<uint64>
    {
        return WowLuaApi::ResolveFriendlySpellTarget(LuaVM ? WowLuaApi::GetContext(LuaVM->GetState()) : nullptr,
            Spell, Target, bAutoSelf);
    });
    if(ConnectionManager) ConnectionManager->OnResolveActionTarget.BindWeakLambda(this,[this](uint64 Selected)->uint64
    {return LuaVM?WowModifiedClicks::ActionTarget(LuaVM->GetState(),Selected):Selected;});
	if(ConnectionManager) ConnectionManager->PacketHandler.OnCastResult.BindWeakLambda(this,[this](uint64 Caster,uint32 Spell,uint8 Counter,bool Success,uint8 Reason)
    {
        if (!LuaVM || !ConnectionManager || Caster != ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid) return;
        LuaVM->BeginCallback();
        auto* L = LuaVM->GetState();
        WowLuaApi::NotifyTradeSkillCast(L, Spell, Counter, Success);
        FWowMacros::CastResult(L, Spell, Counter, Success, Reason);
    });
	if(ConnectionManager) ConnectionManager->PacketHandler.OnCastState.BindWeakLambda(this,[this](uint64 Caster,uint32 Spell,uint8 Kind,uint8 Counter)
	{if(LuaVM && ConnectionManager && (Caster!=ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid || (Kind!=1 && Kind!=2 && Kind!=7))) {LuaVM->BeginCallback(); WowLuaApi::NotifyCastState(LuaVM->GetState(),Caster,Spell,Kind,true,Counter);}});

	// 1. Load FrameXML (Interface/FrameXML/FrameXML.toc) — the core UI system
	TArray<FWowXmlDirective> FrameXmlDirectives = FWowFrameXmlParser::LoadFrameXml(Mpq);
	UE_LOG(LogWowUIManager, Log, TEXT("LoadFrameXml returned %d directives"), FrameXmlDirectives.Num());

	int32 FrameCount = 0;
	if (EventSystem)
	{
		EventSystem->BeginOnLoadBatch();
	}

	for (const FWowXmlDirective& Dir : FrameXmlDirectives)
	{
		switch (Dir.Type)
		{
		case FWowXmlDirective::EType::Script:
		{
			if (!Dir.FilePath.IsEmpty())
			{
				const FString ScriptPath = ResolveFrameXmlAssetPath(Dir.FilePath);
				TArray<uint8> ScriptData;
				if (TryReadUiAssetFile(Mpq, ScriptPath, ScriptData))
				{
					LuaVM->ExecuteBuffer(ScriptData, ScriptPath);
				}
				else
				{
					UE_LOG(LogWowUIManager, Warning, TEXT("Failed to load FrameXML script: %s"), *ScriptPath);
				}
			}
			else if(!Dir.ScriptCode.IsEmpty()) LuaVM->ExecuteString(Dir.ScriptCode,TEXT("FrameXML:inline"));
			break;
		}
		case FWowXmlDirective::EType::Frame:
		{
			if (FrameManager)
			{
				FrameManager->CreateFrame(Dir.FrameDef);
				FrameCount++;
			}
			break;
		}
		case FWowXmlDirective::EType::Include:
			// LoadFrameXml now expands includes recursively; keep this as a no-op guard.
			break;
		case FWowXmlDirective::EType::Texture:
            if(FrameManager) FrameManager->LoadTextureDefinition(Dir.TextureDef,Dir.TextureParent);
            break;
		case FWowXmlDirective::EType::FontStringTemplate:
			if (FrameManager) FrameManager->RegisterFontStringTemplate(Dir.FontStringDef);
			break;
        case FWowXmlDirective::EType::Font:
            FWowEventSystem::RegisterFontDefinition(LuaVM.Get(),FontManager.Get(),Dir);
            break;
		}
	}

	if (EventSystem)
	{
		EventSystem->EndOnLoadBatch();
	}
	WowMirrorTimerUi::FixFrameHandlers(*LuaVM);
	WowPetActionUi::InstallTooltipRefresh(*LuaVM);
    WowLuaApi::InstallQuestConfirmationDialog(*LuaVM);
    WowLuaApi::InstallMailConfirmations(*LuaVM);
    WowLuaApi::InstallHunterPetDialogs(*LuaVM);
    WowLuaApi::InstallUnitMenuGuards(*LuaVM);
    WowLuaApi::InstallVehicleSeatMenu(*LuaVM);
    WowLuaApi::InstallArenaBannerColorPicker(*LuaVM);
    WowLuaHelp::InstallLagReportGuard(*LuaVM);
    WowLuaTickets::InstallGuards(*LuaVM);

    // The stock name is centred over a slightly wider painted strip. Use its
    // available width so Slate's glyph advances don't cut off the two ends.
    if (FrameManager && FrameManager->GetNamedFontString(TEXT("TargetFrameTextureFrameName")))
    {
        const float StripWidth=FrameManager->GetRegionSize(TEXT("TargetFrameNameBackground")).X;
        if (StripWidth>4) FrameManager->SetRegionSize(TEXT("TargetFrameTextureFrameName"),StripWidth-4,-1);
    }

	UE_LOG(LogWowUIManager, Log, TEXT("FrameXML: processed %d directives, created %d frames"),
		FrameXmlDirectives.Num(), FrameCount);

	// 2. Load startup addons (Blizzard + user addons) in dependency order.
	// Each addon fires ADDON_LOADED(addonName) as it finishes loading.
	// Each addon fires ADDON_LOADED(addonName) after loading
	FWowAddonLoader::LoadAllAddons(Mpq, LuaVM.Get(), FrameManager.Get(), EventSystem.Get());

	if (FrameManager)
	{
		FrameManager->SyncChildVisibility();
	}

	// 2.5. Post-load Lua fixups: initialize fields that OnLoad should have set
	// but didn't (e.g., frame templates missing from MPQ XML, OnLoad not reaching
	// child frames, etc.). This runs after all frames and addons are loaded.
#if HAS_LUA
	if (LuaVM && LuaVM->IsInitialized())
	{
		const char* PostLoadFixup = R"LUA(
            SHOW_BUFF_DURATIONS = GetCVar("buffDurations")
            IdleWowInstallPresentationPanel()
			-- BuffFrame: ensure OnLoad fields exist (OnLoad may have run on wrong self)
			if BuffFrame and BuffFrame.BuffFrameUpdateTime == nil then
				BuffFrame.BuffFrameUpdateTime = 0
				BuffFrame.BuffFrameFlashTime = 0
				BuffFrame.BuffFrameFlashState = 1
				BuffFrame.BuffAlphaValue = 1
				BuffFrame.numEnchants = 0
				BuffFrame.numConsolidated = 0
			end
			-- TemporaryEnchantFrame: needs TempEnchant button references
			if TemporaryEnchantFrame and TemporaryEnchantFrame.TemporaryEnchantFrameUpdateTime == nil then
				TemporaryEnchantFrame.TemporaryEnchantFrameUpdateTime = 0
			end
			-- CombatFeedback: initialize feedbackText directly on frames that have
			-- CombatFeedback_OnUpdate but never had CombatFeedback_Initialize called.
			-- The OnUpdate runs on these frames, not their child HitIndicator frames.
			local function EnsureCombatFeedback(frameName)
				local f = _G[frameName]
				if f and not f.feedbackText then
					-- Create a stub FontString that safely no-ops all method calls
					local noop = function() end
					local fs = setmetatable({ __objectType = "FontString" }, { __index = function(_, key)
						if key == "IsShown" or key == "IsVisible" then return function() return false end end
						return noop
					end })
					f.feedbackText = fs
					f.feedbackFontHeight = 20
				end
			end
			EnsureCombatFeedback("PlayerFrame")
			EnsureCombatFeedback("TargetFrame")
			EnsureCombatFeedback("PetFrame")
		)LUA";

		lua_State* L = LuaVM->GetState();
		if (L && luaL_dostring(L, PostLoadFixup) != 0)
		{
			UE_LOG(LogWowUIManager, Warning, TEXT("Post-load fixup error: %hs"), lua_tostring(L, -1));
			lua_pop(L, 1);
		}
	}
#endif

	// 3. Fire post-addon startup events in WoW order.
	FrameManager->LoadUserPlacedFrames(FPaths::Combine(FWowSavedVariables::GetCharacterDirectory(), TEXT("layout-local.txt")));
	WowChatColors::Publish(LuaVM->GetState(), *EventSystem);
	EventSystem->FireEvent(TEXT("VARIABLES_LOADED"));
	EventSystem->FireEvent(TEXT("PLAYER_LOGIN"));
    bWorldEntryPending = true;
    DispatchWorldEntryEvents();

	// Second visibility pass — catches addon frames (GMChatUI etc.) created after first SyncChildVisibility
	if (FrameManager)
	{
		const int64 Tutorial = FrameManager->FindFrame(TEXT("TutorialFrame"));
		const auto* TutorialDef = FrameManager->GetFrameDef(Tutorial);
		if (RaisedFrameCanvas && TutorialDef && TutorialDef->Strata == EWowFrameStrata::HIGH)
			FrameManager->PlaceFrameAboveNativeWindows(Tutorial, *RaisedFrameCanvas);
		FrameManager->SyncChildVisibility();
	}

	bUILoaded = true;
    if (bWorldCinematicActive) ShowWorldCinematicUi();

	UE_LOG(LogWowUIManager, Log, TEXT("WoW UI loaded successfully (%d frames total)"),
		FrameManager ? FrameManager->GetFrameCount() : 0);
	DispatchPendingServerMotd();

	if (FrameManager)
	{
		FrameManager->DebugDumpLayout();
	}
}

void UWowUIManager::SetRootCanvas(UCanvasPanel* Canvas)
{
	RootCanvas=Canvas;
	// First, initialize the frame manager with the canvas if provided
	if (FrameManager && Canvas)
	{
		FrameManager->Initialize(Canvas);
		UE_LOG(LogWowUIManager, Log, TEXT("Root canvas set for FrameManager"));
	}

	// Create the UI overlay for Slate widgets
	if (FSlateApplication::IsInitialized())
	{
		UIOverlay = SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible); // Pass clicks through to 3D world

		// Create bag window (right side, padded from edge)
		BagWindow = SNew(SWowBagWindow, InventoryManager);
		UIOverlay->AddSlot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Center)
		.Padding(0, 0, 20, 0)  // 20px from right edge
		[
			BagWindow.ToSharedRef()
		];

		BankWindow = SNew(SWowBankWindow, InventoryManager);
		UIOverlay->AddSlot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Center)
		.Padding(0, 0, 220, 0)
		[
			BankWindow.ToSharedRef()
		];

		// Create character panel (left side, padded from edge)
		CharacterPanel = SNew(SWowCharacterPanel, InventoryManager, ConnectionManager.Get());
		UIOverlay->AddSlot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(20, 0, 0, 0)  // 20px from left edge
		[
			CharacterPanel.ToSharedRef()
		];

		// Add the overlay to the viewport
		if (GEngine && GEngine->GameViewport)
		{
			NativeWindowRoot=SNew(SDPIScaler).Visibility(EVisibility::SelfHitTestInvisible)
				.DPIScale_Lambda([]()->float
				{
					FVector2D Viewport;
					if (!GEngine || !GEngine->GameViewport) return 1.f;
					GEngine->GameViewport->GetViewportSize(Viewport);
					if (Viewport.Y<100) return 1.f;
					const float Dpi=GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(FIntPoint(Viewport.X,Viewport.Y));
					return Viewport.Y/768.f/FMath::Max(Dpi,.01f);
				})[UIOverlay.ToSharedRef()];
			GEngine->GameViewport->AddViewportWidgetContent(NativeWindowRoot.ToSharedRef(), 80);
            if (!RaisedFrameViewportRoot)
            {
                RaisedFrameCanvas = NewObject<UCanvasPanel>(this);
                RaisedFrameCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
                RaisedFrameViewportRoot = RaisedFrameCanvas->TakeWidget();
                // TutorialFrame is HIGH in FrameXML, above ordinary quest and
                // interaction windows on layer 90. Tooltips and cursors stay above it.
                GEngine->GameViewport->AddViewportWidgetContent(RaisedFrameViewportRoot.ToSharedRef(), 91);
            }
            // The pointing glove and held items share one visual above both FrameXML and native windows.
            if (CursorCanvas && !CursorViewportRoot)
            {
                CursorViewportRoot = CursorCanvas->TakeWidget();
                GEngine->GameViewport->AddViewportWidgetContent(CursorViewportRoot.ToSharedRef(), MAX_int32);
            }
		}

		UE_LOG(LogWowUIManager, Log, TEXT("Created bag and character panel UI"));
	}
    ApplyWorldUiVisibility();
}

void UWowUIManager::RaiseItemTooltips()
{
    if (!FrameManager || !CursorCanvas || !RootCanvas) return;
    // These stock TOOLTIP-strata frames normally share the HUD canvas below
    // native windows. Both canvases cover the same viewport in UMG units.
    for (const TCHAR* Name : {TEXT("GameTooltip"), TEXT("ShoppingTooltip1"), TEXT("ShoppingTooltip2"), TEXT("ShoppingTooltip3")})
    {
        const int64 Handle = FrameManager->FindFrame(Name);
        const auto* Frame = FrameManager->GetFrameDef(Handle);
        auto* Widget = FrameManager->GetWidgetForHandle(Handle);
        if (!Widget || Widget->GetParent() == CursorCanvas || !Frame || Frame->Parent != TEXT("UIParent")) continue;
        auto* OldSlot = Cast<UCanvasPanelSlot>(Widget->Slot);
        if (!OldSlot) continue;
        const auto Layout = OldSlot->GetLayout();
        const int32 Order = OldSlot->GetZOrder();
        Widget->RemoveFromParent();
        auto* NewSlot = CursorCanvas->AddChildToCanvas(Widget);
        NewSlot->SetLayout(Layout);
        NewSlot->SetZOrder(Order);
        FrameManager->InvalidateTextLayout();
    }
}

void UWowUIManager::ToggleBagWindow()
{
	if (BagWindow.IsValid())
	{
		BagWindow->ToggleVisibility();
	}
}

void UWowUIManager::SetActorResolver(TFunction<AActor*(uint64)> Resolver)
{
    if(UIContext) UIContext->ResolveActor=MoveTemp(Resolver);
}
void UWowUIManager::SetAreaResolver(TFunction<uint32()> Resolver) {if(UIContext) UIContext->ResolveArea=MoveTemp(Resolver);}
void UWowUIManager::SetKeyResolver(TFunction<bool(const FKey&)> Resolver) {if(UIContext) UIContext->KeyDown=MoveTemp(Resolver);}

void UWowUIManager::SetBindingCommandDispatcher(TFunction<void(const FString&, bool)> Dispatch, TFunction<void()> Cancel)
{
    if (!UIContext) return;
    UIContext->RunBindingCommand = MoveTemp(Dispatch);
    UIContext->CancelScriptBindings = MoveTemp(Cancel);
}

void UWowUIManager::TickWorldImages(UWorld* World, uint64 MouseoverGuid, bool bWorldItemTargetUnderPointer)
{
    DispatchWorldEntryEvents();
    if (bWorldCinematicActive)
    {
        UpdateWorldCinematicBars();
        MouseoverGuid = 0;
        bWorldItemTargetUnderPointer = false;
    }
    if (bUILoaded && ConnectionManager && ConnectionManager->GetState() == EWowSessionState::WorldInGame)
    {
        ConnectionManager->PacketHandler.RefreshQuestResetTimer(FPlatformTime::Seconds());
        ConnectionManager->PacketHandler.TickCalendarAction();
    }
    if (bUILoaded && UIContext && LuaVM)
    {
        UIContext->bWorldItemTargetUnderPointer = bWorldItemTargetUnderPointer;
        const bool Changed=UIContext->WorldMouseoverGuid!=MouseoverGuid;
        const auto* Unit=MouseoverGuid && ConnectionManager ? ConnectionManager->PacketHandler.EntityManager.FindUnit(MouseoverGuid) : nullptr;
        const uint32 Type=Unit && !Unit->IsPlayer() ? ConnectionManager->PacketHandler.CreatureTypes.FindRef(Unit->Entry) : 0;
        // A creature query can complete while the pointer is stationary.
        const uint32 LootRevision = Unit && Unit->IsDead() ? ConnectionManager->PacketHandler.LootAssignmentRevision : 0;
        if(Changed || Type!=WorldMouseoverType || LootRevision!=WorldLootAssignmentRevision)
        {
            UIContext->WorldMouseoverGuid=MouseoverGuid;
            WorldMouseoverType=Type;
            WorldLootAssignmentRevision=LootRevision;
            LuaVM->ExecuteString(TEXT(R"LUA(
                if GameTooltip and GameTooltip_SetDefaultAnchor then
                    if UnitExists('mouseover') then
                        if not GameTooltip:IsVisible() or GameTooltip:IsOwned(UIParent) then
                            GameTooltip_SetDefaultAnchor(GameTooltip, UIParent)
                            GameTooltip:SetUnit('mouseover')
                        end
                    elseif GameTooltip:IsOwned(UIParent) and select(2, GameTooltip:GetUnit())=='mouseover' then
                        GameTooltip:FadeOut()
                    end
                end
            )LUA"),TEXT("=world_mouseover_tooltip"));
            if(Changed) EventSystem->FireEvent(TEXT("UPDATE_MOUSEOVER_UNIT"));
        }
    }
    // Coalesce slot and item changes from the same world update before notifying FrameXML.
    if (bInventoryAlertsDirty && bUILoaded && LuaVM && UIContext && UIContext->EntityManager &&
        UIContext->EntityManager->GetLocalPlayer())
    {
        bInventoryAlertsDirty = false;
        WowLuaApi::UpdateInventoryAlerts(LuaVM->GetState());
    }
    if(bUILoaded && LuaVM) WowLuaHelp::DispatchKnowledgeBaseEvents(LuaVM->GetState());
    if(bUILoaded && LuaVM) WowLuaApi::UpdateMapArt(LuaVM->GetState());
    if(bUILoaded && LuaVM) WowLuaApi::UpdateThreatEvents(LuaVM->GetState());
    if(bUILoaded && LuaVM) WowLuaApi::UpdateVehicleAim(LuaVM->GetState());
    if (bUILoaded && LuaVM && UIContext && ConnectionManager)
    {
        auto& Packets = ConnectionManager->PacketHandler;
        if (Packets.Barber.Deadline > 0 && FPlatformTime::Seconds() >= Packets.Barber.Deadline)
            Packets.UpdateBarberShop();
        if (!Packets.Barber.Events.IsEmpty() || UIContext->bBarberShopOpenPublished != Packets.Barber.Open)
        {
            LuaVM->BeginCallback();
            WowLuaApi::UpdateBarberShopUi(LuaVM->GetState());
        }
    }
    if(bUILoaded && CursorRenderer && LuaVM && !bWorldCinematicActive) CursorRenderer->Tick(LuaVM->GetState());
    if(ModelRenderer) ModelRenderer->Tick(World);
    if(bUILoaded && LuaVM) FWowCombatTextUi::Tick(LuaVM->GetState(),World);
    const double Now=FPlatformTime::Seconds();
    if (ConnectionManager && bUILoaded && EventSystem)
    {
        auto& Packets = ConnectionManager->PacketHandler;
        Packets.UpdateRuneTimers(Now);
#if HAS_LUA
        if (const char* Key = Packets.PollMeleeSwingError(Now))
            EventSystem->FireEventTyped(TEXT("UI_ERROR_MESSAGE"), [Key](lua_State* L) { lua_getglobal(L,Key); return 1; });
#endif
    }
    if(bUILoaded && LuaVM && Now>=NextItemComparisonUpdate)
    {
        NextItemComparisonUpdate=Now+.2; LuaVM->BeginCallback();
        WowLuaApi::UpdateGroupState(LuaVM->GetState());
        WowLuaApi::UpdateVehicleState(LuaVM->GetState());
        WowLuaApi::UpdatePossessionState(LuaVM->GetState());
        WowLuaApi::UpdateDeathState(LuaVM->GetState());
        WowLuaApi::UpdateLootState(LuaVM->GetState());
        LastGuildUiRevision = ConnectionManager ? ConnectionManager->PacketHandler.GuildRevision : 0;
        WowLuaApi::UpdateGuildState(LuaVM->GetState());
        WowLuaApi::UpdateGuildBank(LuaVM->GetState());
        WowLuaApi::UpdateSocialState(LuaVM->GetState());
        WowLuaApi::UpdateWhoState(LuaVM->GetState());
        FWowCombatLogUi::UpdatePendingCastErrors(LuaVM->GetState());
        WowLuaApi::UpdateEquipmentSets(LuaVM->GetState());
        WowLuaApi::UpdateSocketing(LuaVM->GetState());
        WowLuaApi::UpdateInspectState(LuaVM->GetState());
        WowLuaApi::UpdateTabardState(LuaVM->GetState());
        WowLuaApi::UpdatePetitionState(LuaVM->GetState());
        WowLuaApi::UpdatePvpState(LuaVM->GetState());
        WowLuaApi::UpdateCurrencyState(LuaVM->GetState());
        WowLuaApi::UpdateWatchedFaction(LuaVM->GetState());
        DispatchInstanceResetNotices();
        WowLuaApi::UpdateWorldConfirmations(LuaVM->GetState());
        WowLuaApi::UpdateLfgState(LuaVM->GetState());
        WowLuaApi::UpdateAchievementState(LuaVM->GetState());
        WowLuaApi::UpdateUnitReactions(LuaVM->GetState());
        WowLuaApi::UpdateCharacterStats(LuaVM->GetState());
        WowLuaApi::UpdateSkillPanel(LuaVM->GetState());
        WowLuaApi::UpdateChatLanguages(LuaVM->GetState());
        WowLuaTickets::Update(LuaVM->GetState());
        WowLuaApi::UpdateMultiCastBar(LuaVM->GetState());
        WowLuaApi::UpdateMinimapState(LuaVM->GetState());
        WowLuaApi::UpdateMapState(LuaVM->GetState());
        WowLuaApi::UpdateItemComparisons(LuaVM->GetState());
        WowLuaApi::UpdateDynamicItemTooltips(LuaVM->GetState());
        WowLuaApi::UpdateMerchant(LuaVM->GetState());
        WowLuaApi::UpdateTradeSkill(LuaVM->GetState());
        WowLuaApi::UpdateBank(LuaVM->GetState());
        WowLuaApi::UpdateTaxi(LuaVM->GetState());
        WowLuaApi::UpdateMail(LuaVM->GetState());
        WowLuaApi::UpdateAuction(LuaVM->GetState());
        WowLuaApi::UpdateTrade(LuaVM->GetState());
        WowLuaApi::UpdateChannels(LuaVM->GetState());
    }
    else if (bUILoaded && LuaVM && ConnectionManager &&
             LastGuildUiRevision != ConnectionManager->PacketHandler.GuildRevision)
    {
        // Publish new guild data on the UI tick, after packet handling has finished.
        LastGuildUiRevision = ConnectionManager->PacketHandler.GuildRevision;
        LuaVM->BeginCallback();
        WowLuaApi::UpdateGuildState(LuaVM->GetState());
    }
    if(MapRenderer) MapRenderer->Tick(World);
}

void UWowUIManager::GetNpcOverheadSettings(bool& ShowNames, bool& TrackTrivial) const
{
    ShowNames = LuaVM && LuaVM->GetState() && WowLuaApi::GetUiPreference(LuaVM->GetState(), TEXT("cvar_unitnamenpc"), 0) != 0;
    TrackTrivial = UIContext && WowMinimapUi::View(UIContext).CommonKey == TEXT("MINIMAP_TRACKING_TRIVIAL_QUESTS");
}

bool UWowUIManager::ShouldDeselectOnClick() const
{
    return !LuaVM || !LuaVM->GetState() || WowLuaApi::GetUiPreference(LuaVM->GetState(),TEXT("cvar_deselectonclick"),1)!=0;
}

bool UWowUIManager::ShouldBlockIncomingTrades() const
{
    return LuaVM && LuaVM->GetState() && WowLuaApi::GetUiPreference(LuaVM->GetState(), TEXT("cvar_blocktrades")) != 0;
}

uint8 UWowUIManager::GetQuestGiverStatus(uint64 Guid) const
{
    const auto* Unit = UIContext && UIContext->EntityManager ? UIContext->EntityManager->Find(Guid) : nullptr;
    return Unit ? WowMinimapUi::QuestStatus(UIContext, *Unit) : 0;
}

FLinearColor UWowUIManager::GetUnitSelectionColor(uint64 Guid) const
{
    const auto* Unit=UIContext && UIContext->EntityManager?UIContext->EntityManager->Find(Guid):nullptr;
    return WowLuaApi::UnitSelectionColor(UIContext,Unit);
}

bool UWowUIManager::MatchesTargetSearch(UWowConnectionManager& Connection, uint64 Searcher, uint64 Candidate,
    EWowTargetSearch Search)
{
    auto& Handler = Connection.PacketHandler;
    auto& Entities = Handler.EntityManager;
    const auto* From = Entities.FindUnit(Searcher);
    const auto* Unit = Entities.FindUnit(Candidate);
    if (!From || !Unit || From == Unit) return false;
    if ((Unit->GetField(UnitField::FLAGS) & 0x02000000u) &&
        !(Candidate == Entities.GetLocalPetGuid() && Unit->GetField64(UnitField::CREATEDBY) == Entities.LocalPlayerGuid))
        return false;
    if (!Unit->IsPlayer())
        if (const auto* Type = Handler.CreatureTypes.Find(Unit->Entry); Type && FDbcStore::Get().ExcludesNearestTarget(*Type))
            return false;

    FWowLuaContext Context;
    Context.ConnectionManager = &Connection;
    Context.EntityManager = &Entities;
    switch (Search)
    {
    case EWowTargetSearch::Any:
        return true;
    case EWowTargetSearch::EnemyPlayer:
        if (!Unit->IsPlayer()) return false;
        [[fallthrough]];
    case EWowTargetSearch::Enemy:
        return !Unit->IsDead() && !(Unit->GetDynamicFlags() & WowDynFlags::DEAD)
            && WowLuaApi::CanUnitAttack(&Context, From, Unit);
    case EWowTargetSearch::FriendPlayer:
        if (!Unit->IsPlayer()) return false;
        [[fallthrough]];
    case EWowTargetSearch::Friend:
        return Unit->GetHealth() > 0 && WowLuaApi::UnitReactionRank(&Context, From, Unit) >= 5;
    case EWowTargetSearch::Party:
    case EWowTargetSearch::Raid:
        if (Candidate == Entities.LocalPlayerGuid) return true;
        if (const auto* Member = Handler.GroupInfo.FindMember(Candidate))
            return Search == EWowTargetSearch::Raid || Member->Group == Handler.GroupInfo.SelfSubgroup;
        return false;
    }
    return false;
}

void UWowUIManager::MapCommand(int32 Command)
{
    if(!LuaVM) return;
    const TCHAR* Script=Command==3?TEXT("if WorldMapFrame then HideUIPanel(WorldMapFrame) end"):
        Command==2?TEXT("SetMapToCurrentZone()"):
        Command==1?TEXT("ZoomOut()"):
        TEXT("if WorldMapFrame then if WorldMapFrame:IsShown() then HideUIPanel(WorldMapFrame) else ShowUIPanel(WorldMapFrame) end end");
    LuaVM->ExecuteString(Script,TEXT("=world_map_command"));
}

void UWowUIManager::ProcessPendingReload()
{
    if(!bReloadRequested || !bUILoaded || !RootCanvas || !LoadedMpq || !LoadedCache || bWorldCinematicActive) return;
    bReloadRequested=false;
    // The popup and its callbacks belong to the VM that is about to be retired.
    if(ConnectionManager) ConnectionManager->ClearPendingItemBinding();
    if(ConnectionManager) ConnectionManager->CloseMerchant();
    if(ConnectionManager) ConnectionManager->CloseBank();
    if(ConnectionManager) { ConnectionManager->CloseMail(); ConnectionManager->SendCancelTrade(); }
    // Recreate the VM only after its active callback has returned to the game loop.
    FWowSavedVariables::SaveAll(LuaVM->GetState());
    auto Resolver=UIContext->ResolveActor;
    auto AreaResolver=UIContext->ResolveArea;
    auto KeyResolver=UIContext->KeyDown;
    if (UIContext->CancelScriptBindings) UIContext->CancelScriptBindings();
    auto RunBindingCommand=MoveTemp(UIContext->RunBindingCommand);
    auto CancelScriptBindings=MoveTemp(UIContext->CancelScriptBindings);
    auto FloorResolver=UIContext->ResolveDungeonFloor;
    auto Rows=UIContext->SelectedRows;
    // Focus belongs to the world session, not the Lua VM. The replacement
    // FrameXML must see it during OnLoad to rebuild its unit frame correctly.
    const uint64 FocusGuid=UIContext->FocusGuid;
    const int32 OfflineActionBarPage = UIContext->OfflineActionBarPage;
    const auto StartupDisplay = UIContext->StartupDisplay;
    auto Action=FrameManager->OnSecureActionDispatch;
    auto Spell=FrameManager->OnSecureSpellDispatch;
    ModelRenderer.Reset(); MapRenderer.Reset(); CursorRenderer.Reset();
    RootCanvas->ClearChildren();
    if (RaisedFrameCanvas) RaisedFrameCanvas->ClearChildren();
    CursorCanvas->ClearChildren();
    WowLuaApi::ClearContext(LuaVM->GetState());
    delete UIContext; UIContext=nullptr;
    auto PreviousEvents = MoveTemp(EventSystem);
    LuaVM->Shutdown(); FrameManager.Reset(); FontManager.Reset(); LuaVM.Reset();
    bUILoaded=false;
    InitializeCore();
    EventSystem->RestoreChatHistory(*PreviousEvents);
    EventSystem->RestorePlayerLogging(*PreviousEvents);
    UIContext->ResolveActor=MoveTemp(Resolver); UIContext->SelectedRows=MoveTemp(Rows);
    UIContext->ResolveArea=MoveTemp(AreaResolver);
    UIContext->KeyDown=MoveTemp(KeyResolver);
    SetBindingCommandDispatcher(MoveTemp(RunBindingCommand), MoveTemp(CancelScriptBindings));
    UIContext->ResolveDungeonFloor=MoveTemp(FloorResolver);
    UIContext->FocusGuid=FocusGuid;
    UIContext->OfflineActionBarPage = OfflineActionBarPage;
    UIContext->StartupDisplay = StartupDisplay;
    FrameManager->OnSecureActionDispatch=Action; FrameManager->OnSecureSpellDispatch=Spell;
    FrameManager->Initialize(RootCanvas);
    SetConnectionManager(ConnectionManager);
    LoadUI(LoadedMpq,LoadedCache);
    if(FSlateApplication::IsInitialized()) FSlateApplication::Get().SetAllUserFocusToGameViewport();
    UE_LOG(LogWowUIManager,Log,TEXT("Interface reload completed"));
}

void UWowUIManager::SetWorldUiVisible(bool Visible)
{
    bWorldUiVisible = Visible;
    if (!Visible)
    {
        bWorldEntryPending = false;
        EndWorldCinematic();
    }
    ApplyWorldUiVisibility();
}

void UWowUIManager::ApplyWorldUiVisibility()
{
    const bool bShowHud = bWorldUiVisible && !bWorldCinematicActive;
    if (RootCanvas) RootCanvas->SetVisibility(bWorldUiVisible ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
    if (RaisedFrameCanvas) RaisedFrameCanvas->SetVisibility(bShowHud ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
    if (CursorCanvas) CursorCanvas->SetVisibility(bShowHud ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (UIOverlay) UIOverlay->SetVisibility(bShowHud ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed);
}

bool UWowUIManager::HasSoftwareCursor() const
{
    return !bWorldCinematicActive && bUILoaded && UIContext && (UIContext->SoftwareCursorVisible || UIContext->CursorHidden);
}

bool UWowUIManager::CancelGuildBankItemCursor()
{
    uint32 Count = 0;
    if (!WowLuaApi::GetGuildBankItemCursor(UIContext, Count)) return false;
    WowLuaApi::ClearGuildBankItemCursor(UIContext);
    return true;
}

void UWowUIManager::ToggleCharacterPanel()
{
	if (CharacterPanel.IsValid())
	{
		CharacterPanel->ToggleVisibility();
	}
}

void UWowUIManager::ShowBankWindow()
{
	UpdateInventory();

	if (BankWindow.IsValid())
	{
		BankWindow->Show();
	}
}

void UWowUIManager::HideBankWindow()
{
	if (BankWindow.IsValid())
	{
		BankWindow->Hide();
	}
}

bool UWowUIManager::IsPointerOverWindow(FVector2D DesktopPosition) const
{
    if (!UIOverlay || !UIOverlay->GetVisibility().IsVisible()) return false;
    for (const TSharedPtr<SWidget>& Widget : {TSharedPtr<SWidget>(BagWindow),TSharedPtr<SWidget>(CharacterPanel),TSharedPtr<SWidget>(BankWindow)})
        if (Widget.IsValid() && Widget->GetVisibility().IsVisible() && Widget->GetCachedGeometry().IsUnderLocation(DesktopPosition)) return true;
    return false;
}

void UWowUIManager::UpdateInventory()
{
    InvalidateInventoryAlerts();
	if (!InventoryManager.IsValid() || !ConnectionManager)
		return;

	FWowPlayerEntity* LocalPlayer = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
	if (!LocalPlayer)
	{
		UE_LOG(LogWowUIManager, Verbose, TEXT("UpdateInventory skipped: local player entity not ready"));
		return;
	}

	InventoryManager->UpdateFromPlayerEntity(*LocalPlayer, ConnectionManager->PacketHandler.EntityManager);
    DispatchWorldEntryEvents();
}

void UWowUIManager::SetConnectionManager(UWowConnectionManager* InConnectionManager)
{
	if (ConnectionManager && ConnectionManager != InConnectionManager)
	{
        ConnectionManager->ClassifySelection.Unbind();
        auto& CalendarPackets = ConnectionManager->PacketHandler;
        CalendarPackets.OnCalendarEventCreated.RemoveAll(this);
        CalendarPackets.OnCalendarEventClosed.RemoveAll(this);
        CalendarPackets.OnCalendarInvitesChanged.RemoveAll(this);
        CalendarPackets.OnCalendarCommandError.RemoveAll(this);
        ConnectionManager->PacketHandler.OnArenaUnitDestroyed.RemoveAll(this);
        ConnectionManager->PacketHandler.OnPetSpellNotice.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRunePowerChanged.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRuneTypeChanged.RemoveAll(this);
		ConnectionManager->PacketHandler.OnServerMotdReceived.RemoveAll(this);
		ConnectionManager->PacketHandler.OnMirrorTimer.RemoveAll(this);
        ConnectionManager->OnItemBindPrompt.Unbind();
        ConnectionManager->ClearPendingItemBinding();
        ConnectionManager->PacketHandler.OnInventoryFailure.RemoveAll(this);
	}
    if (ConnectionManager != InConnectionManager)
        LastGuildUiRevision = 0;
	ConnectionManager = InConnectionManager;
    if(FrameManager) FrameManager->SetSpellSource(InConnectionManager);

	// Update the Lua context with connection manager and entity manager
	if (UIContext)
	{
        if (UIContext->ConnectionManager != ConnectionManager)
        {
            UIContext->PendingEquip.Reset();
            UIContext->CalendarDraft.Reset();
            UIContext->CalendarContextEvent = 0;
            UIContext->CalendarSelectedGuest = 0;
        }
		UIContext->ConnectionManager = ConnectionManager;
		UIContext->EntityManager = ConnectionManager ? &ConnectionManager->PacketHandler.EntityManager : nullptr;
	}
	if (UIContext && ConnectionManager)
	{
        ConnectionManager->ClassifySelection.BindWeakLambda(this, [this](uint64 Guid)
        {
            const auto* Player = UIContext->EntityManager->GetLocalPlayer();
            const auto* Unit = UIContext->EntityManager->Find(Guid);
            if (Unit && Unit->GetHealth() > 0 && !(Unit->GetField(UnitField::DYNAMIC_FLAGS) & WowDynFlags::DEAD)
                && WowLuaApi::CanUnitAttack(UIContext, Player, Unit))
                return UWowConnectionManager::ESelectionRelation::Enemy;
            if (Unit && WowLuaApi::UnitReactionRank(UIContext, Player, Unit) >= 5)
                return UWowConnectionManager::ESelectionRelation::Friend;
            return UWowConnectionManager::ESelectionRelation::None;
        });
        auto& CalendarPackets = ConnectionManager->PacketHandler;
        CalendarPackets.OnCalendarEventCreated.RemoveAll(this);
        CalendarPackets.OnCalendarEventCreated.AddWeakLambda(this, [this]
        {
            if (UIContext) UIContext->CalendarDraft.Reset();
            if (bUILoaded && EventSystem) EventSystem->FireEvent(TEXT("CALENDAR_NEW_EVENT"));
        });
        CalendarPackets.OnCalendarEventClosed.RemoveAll(this);
        CalendarPackets.OnCalendarEventClosed.AddWeakLambda(this, [this]
        {
            if (bUILoaded && EventSystem) EventSystem->FireEvent(TEXT("CALENDAR_CLOSE_EVENT"));
        });
        CalendarPackets.OnCalendarInvitesChanged.RemoveAll(this);
        CalendarPackets.OnCalendarInvitesChanged.AddWeakLambda(this, [this]
        {
            if (bUILoaded && EventSystem) EventSystem->FireEvent(TEXT("CALENDAR_UPDATE_INVITE_LIST"));
        });
        CalendarPackets.OnCalendarCommandError.RemoveAll(this);
        CalendarPackets.OnCalendarCommandError.AddWeakLambda(this, [this](uint8 Code, const FString& Name)
        {
            if (bUILoaded && LuaVM && LuaVM->GetState()) WowLuaApi::ShowCalendarCommandError(LuaVM->GetState(), Code, Name);
        });
        ConnectionManager->PacketHandler.OnMailLockItems.RemoveAll(this);
        ConnectionManager->PacketHandler.OnMailLockItems.AddUObject(this,&UWowUIManager::OnMailLockItems);
        ConnectionManager->PacketHandler.OnServerMotdReceived.RemoveAll(this);
        ConnectionManager->PacketHandler.OnServerMotdReceived.AddUObject(this, &UWowUIManager::DispatchPendingServerMotd);
        ConnectionManager->PacketHandler.OnMirrorTimer.RemoveAll(this);
        ConnectionManager->PacketHandler.OnMirrorTimer.AddUObject(this, &UWowUIManager::OnMirrorTimer);
        ConnectionManager->PacketHandler.OnInventoryFailure.RemoveAll(this);
        ConnectionManager->PacketHandler.OnInventoryFailure.AddUObject(this, &UWowUIManager::OnInventoryFailure);
        ConnectionManager->OnItemBindPrompt.BindWeakLambda(this, [this](EWowItemBindPrompt Prompt, uint32 Index)
        {
            if (!bUILoaded || !LuaVM || !LuaVM->GetState()) return false;
            LuaVM->BeginCallback();
            return WowLuaApi::DispatchItemBindPrompt(LuaVM->GetState(), Prompt, Index);
        });
        ConnectionManager->PacketHandler.OnRunePowerChanged.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRunePowerChanged.AddUObject(this, &UWowUIManager::OnRunePowerChanged);
        ConnectionManager->PacketHandler.OnArenaUnitDestroyed.RemoveAll(this);
        ConnectionManager->PacketHandler.OnArenaUnitDestroyed.AddUObject(this, &UWowUIManager::OnArenaUnitDestroyed);
        ConnectionManager->PacketHandler.OnPetSpellNotice.RemoveAll(this);
        ConnectionManager->PacketHandler.OnPetSpellNotice.AddWeakLambda(this, [this](uint32 SpellId, bool bLearned)
        {
            if (bUILoaded && EventSystem) EventSystem->FirePetSpellNotice(SpellId, bLearned);
        });
        ConnectionManager->PacketHandler.OnRuneTypeChanged.RemoveAll(this);
        ConnectionManager->PacketHandler.OnRuneTypeChanged.AddUObject(this, &UWowUIManager::OnRuneTypeChanged);

		UE_LOG(LogWowUIManager, Log, TEXT("Updated Lua context with ConnectionManager and EntityManager"));
	}

	if (InventoryManager.IsValid())
	{
		InventoryManager->SetConnectionManager(ConnectionManager);
	}

	if (CharacterPanel.IsValid())
	{
		CharacterPanel->SetConnectionManager(ConnectionManager);
	}
	DispatchPendingServerMotd();
}

void UWowUIManager::DispatchWorldEntryEvents()
{
    if (!bWorldEntryPending || bReloadRequested || !EventSystem) return;
    // LOGIN_VERIFY_WORLD precedes the player's object update. FrameXML reads
    // the actual inventory on entry, including the free slots in the backpack.
    if (ConnectionManager && !ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer()) return;

    bWorldEntryPending = false;
    EventSystem->FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    // PetPaperDollFrame sets its availability on bar updates. An empty
    // initial bar has no GUID transition and may receive no PET_SPELLS.
    EventSystem->FireEvent(TEXT("PET_BAR_UPDATE"));
    EventSystem->FireEvent(TEXT("UPDATE_CHAT_WINDOWS"));
    DispatchPendingServerMotd();
}

void UWowUIManager::DispatchPendingServerMotd()
{
    if (!bUILoaded || bWorldEntryPending || bReloadRequested || !ConnectionManager || !EventSystem ||
        ConnectionManager->GetState() != EWowSessionState::WorldInGame) return;

    const auto Lines = ConnectionManager->PacketHandler.TakePendingServerMotd();
    if (!Lines.IsSet()) return;

    for (const FString& Line : Lines.GetValue())
        EventSystem->FireChatMessage(0, 0, 0, FString(), Line, FString(), 0, TEXT("MOTD"));
    // The 12340 event table uses UPDATED. KnowledgeBaseFrame.lua listens for UPDATE.
    EventSystem->FireEvent(TEXT("KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATED"));
    EventSystem->FireEvent(TEXT("KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATE"));
}

void UWowUIManager::OnMirrorTimer(EWowMirrorTimerEvent Event, uint32 Slot)
{
    if (bUILoaded && EventSystem && ConnectionManager)
        WowMirrorTimerUi::Dispatch(*EventSystem, ConnectionManager->PacketHandler, Event, Slot);
}

void UWowUIManager::OnMailLockItems(int32 Index,uint64 Guid)
{
#if HAS_LUA
    if(!EventSystem || !UIContext || !ConnectionManager) return;
    const auto* Item=ConnectionManager->PacketHandler.EntityManager.FindItem(Guid); if(!Item) return;
    const FString Link=WowLuaApi::ItemLinkForUi(UIContext,Item->Entry);
    EventSystem->FireEventTyped(TEXT("MAIL_LOCK_SEND_ITEMS"),[&](lua_State* L){lua_pushinteger(L,Index); lua_pushstring(L,TCHAR_TO_UTF8(*Link)); return 2;});
#endif
}

void UWowUIManager::OnInventoryFailure(const FWowInventoryFailure& Failure)
{
    if (!bUILoaded || !LuaVM || !LuaVM->GetState()) return;
    LuaVM->BeginCallback();
    WowLuaApi::DispatchInventoryFailure(LuaVM->GetState(), Failure);
}

void UWowUIManager::OnRunePowerChanged(int32 Slot, bool Ready)
{
#if HAS_LUA
    if (!bUILoaded || !EventSystem) return;
    EventSystem->FireEventTyped(TEXT("RUNE_POWER_UPDATE"), [=](lua_State* L) {
        lua_pushinteger(L,Slot); lua_pushboolean(L,Ready); return 2;
    });
    EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_COOLDOWN"));
    EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
    EventSystem->FireEvent(TEXT("SPELL_UPDATE_USABLE"));
#endif
}

void UWowUIManager::OnArenaUnitDestroyed(uint64 Guid)
{
    if (!bUILoaded || !LuaVM || !LuaVM->GetState()) return;
    LuaVM->BeginCallback();
    WowLuaApi::NotifyArenaUnitDestroyed(LuaVM->GetState(), Guid);
}

void UWowUIManager::DispatchInstanceResetNotices()
{
    if (!ConnectionManager || !EventSystem) return;
    auto Notices = MoveTemp(ConnectionManager->PacketHandler.InstanceResetNotices);
    ConnectionManager->PacketHandler.InstanceResetNotices.Reset();
    for (const auto& Notice : Notices)
    {
        static const TCHAR* Keys[] = {TEXT("INSTANCE_RESET_SUCCESS"), TEXT("INSTANCE_RESET_FAILED"),
            TEXT("INSTANCE_RESET_FAILED_OFFLINE"), TEXT("INSTANCE_RESET_FAILED_ZONING")};
        const TCHAR* Key = Keys[Notice.Reason + 1];
        FString Message = EventSystem->ResolveText(Key);
        if (Message == Key) continue;
        const auto* Map = FDbcStore::Get().Maps().GetById(Notice.Map);
        const FString Name = Map ? Map->Name : FString::Printf(TEXT("%u"), Notice.Map);
        Message.ReplaceInline(TEXT("%1$s"), *Name);
        Message.ReplaceInline(TEXT("%s"), *Name);
        EventSystem->FireChatMessage(0, 0, 0, FString(), Message, FString());
    }
}

void UWowUIManager::OnRuneTypeChanged(int32 Slot)
{
#if HAS_LUA
    if (!bUILoaded || !EventSystem) return;
    EventSystem->FireEventTyped(TEXT("RUNE_TYPE_UPDATE"), [Slot](lua_State* L) { lua_pushinteger(L,Slot); return 1; });
    EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
    EventSystem->FireEvent(TEXT("SPELL_UPDATE_USABLE"));
#endif
}
