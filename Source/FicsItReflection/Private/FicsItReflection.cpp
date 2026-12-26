#include "FicsItReflection.h"
#include "Reflection/FIRFuncProperty.h"
#include "Reflection/FIRStructProperty.h"
#include "Reflection/Source/FIRSourceStatic.h"
#include "Reflection/Source/FIRSourceUObject.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "FGFactoryConnectionComponent.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FIRSubsystem.h"
#include "Patching/NativeHookManager.h"
#include "UObject/CoreRedirects.h"
#include "FIRGlobalRegisterHelper.h"
#include "FIRHypertubeSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "FGCharacterPlayer.h"
#include "FGCharacterMovementComponent.h"
#include "Buildables/FGBuildablePipeHyperJunction.h"
#include "Buildables/FGPipeHyperStart.h"
#include "Reflection/Source/Static/FIRSourceStaticHooks.h"

DEFINE_LOG_CATEGORY(LogFicsItReflection);

UFIRClass* UFicsItReflection::FindClass(UClass* Clazz, bool bRecursive) {
	return FFicsItReflectionModule::Get().FindClass(Clazz, bRecursive);
}

UFIRStruct* UFicsItReflection::FindStruct(UScriptStruct* Struct, bool bRecursive) {
	return FFicsItReflectionModule::Get().FindStruct(Struct, bRecursive);
}

void UFGRailroadTrackConnectionComponent_SetSwitchPosition_Hook(CallScope<void(*)(UFGRailroadTrackConnectionComponent*,int32)>& Scope, UFGRailroadTrackConnectionComponent* self, int32 Index) {
	FFIRRailroadSwitchForce* ForcedTrack = AFIRSubsystem::GetReflectionSubsystem(self)->GetForcedRailroadSwitch(self);
	if (ForcedTrack) {
		Scope(self, 0);
	}
}

void UFGRailroadTrackConnectionComponent_AddConnection_Hook(CallScope<void(*)(UFGRailroadTrackConnectionComponent*,UFGRailroadTrackConnectionComponent*)>& Scope, UFGRailroadTrackConnectionComponent* self, UFGRailroadTrackConnectionComponent* Connection) {
	AFIRSubsystem::GetReflectionSubsystem(self)->AddRailroadSwitchConnection(Scope, self, Connection);
}

void UFGRailroadTrackConnectionComponent_RemoveConnection_Hook(CallScope<void(*)(UFGRailroadTrackConnectionComponent*,UFGRailroadTrackConnectionComponent*)>& Scope, UFGRailroadTrackConnectionComponent* self, UFGRailroadTrackConnectionComponent* Connection) {
	AFIRSubsystem::GetReflectionSubsystem(self)->RemoveRailroadSwitchConnection(Scope, self, Connection);
}

void UFGFactoryConnectionComponent_PeekOutput_Hook(CallScope<bool(*)(const UFGFactoryConnectionComponent*,TArray<FInventoryItem>&,TSubclassOf<UFGItemDescriptor>)>& Scope, const UFGFactoryConnectionComponent* const_self, TArray<FInventoryItem>& out_items, TSubclassOf<UFGItemDescriptor> type) {
	UFGFactoryConnectionComponent* self = const_cast<UFGFactoryConnectionComponent*>(const_self);
	if (!IsValid(self->GetOuterBuildable())) {
		Scope(const_self, out_items, type);
		return;
	}

	auto reflectionSubsystem = AFIRSubsystem::GetReflectionSubsystem(self);
	fgcheck(reflectionSubsystem);
	TOptional<TTuple<TSharedRef<FRWScopeLock>, FFIRFactoryConnectorSettings&>> OptionalSettings = reflectionSubsystem->GetFactoryConnectorSettings(self);
	if (OptionalSettings.IsSet()) {
		FFIRFactoryConnectorSettings& Settings = OptionalSettings.GetValue().Value;
		if ((Settings.bBlocked && Settings.UnblockedTransfers == 0) || (Settings.AllowedItem != nullptr && Settings.AllowedItem != type)) {
			Scope.Override(false);
		} else {
			bool bSuccess = Scope(self, out_items, Settings.AllowedItem ? Settings.AllowedItem : type);
		}
	}
}

void UFGFactoryConnectionComponent_GrabOutput_Hook(CallScope<bool(*)(UFGFactoryConnectionComponent*,FInventoryItem&,float&,TSubclassOf<UFGItemDescriptor>)>& Scope, UFGFactoryConnectionComponent* self, FInventoryItem& out_item, float& out_OffsetBeyond, TSubclassOf<UFGItemDescriptor> type) {
	if (!IsValid(self->GetOuterBuildable())) {
		Scope(self, out_item, out_OffsetBeyond, type);
		return;
	}
	TOptional<TTuple<TSharedRef<FRWScopeLock>, FFIRFactoryConnectorSettings&>> OptionalSettings = AFIRSubsystem::GetReflectionSubsystem(self)->GetFactoryConnectorSettings(self);
	if (OptionalSettings.IsSet()) {
		FFIRFactoryConnectorSettings& Settings = OptionalSettings.GetValue().Value;
		if ((Settings.bBlocked && Settings.UnblockedTransfers == 0) || (Settings.AllowedItem != nullptr && type != nullptr && Settings.AllowedItem != type)) {
			Scope.Override(false);
		} else {
			bool bSuccess = Scope(self, out_item, out_OffsetBeyond, Settings.AllowedItem ? Settings.AllowedItem : type);
			if (bSuccess) Settings.UnblockedTransfers = FMath::Max(0, Settings.UnblockedTransfers-1);
		}
	}
}

void UFGFactoryConnectionComponent_InternalGrabOutputInventory_Hook(CallScope<bool(*)(UFGFactoryConnectionComponent*,FInventoryItem&,TSubclassOf<UFGItemDescriptor>)>& Scope, UFGFactoryConnectionComponent* self, FInventoryItem& out_item, TSubclassOf<UFGItemDescriptor> type) {
	TOptional<TTuple<TSharedRef<FRWScopeLock>, FFIRFactoryConnectorSettings&>> OptionalSettings = AFIRSubsystem::GetReflectionSubsystem(self)->GetFactoryConnectorSettings(self);
	if (OptionalSettings.IsSet()) {
		FFIRFactoryConnectorSettings& Settings = OptionalSettings.GetValue().Value;
		if ((Settings.bBlocked && Settings.UnblockedTransfers == 0) || (Settings.AllowedItem != nullptr && type != nullptr && Settings.AllowedItem != type)) {
			Scope.Override(false);
		} else {
			bool bSuccess = Scope(self, out_item, Settings.AllowedItem ? Settings.AllowedItem : type);
			if (bSuccess) Settings.UnblockedTransfers = FMath::Max(0, Settings.UnblockedTransfers-1);
		}
	}
}

/** The player currently entering a hypertube junction (set while OnPipeEnterReal runs), GetDefaultOutputConnection has no player parameter. */
static thread_local const AFGCharacterPlayer* GFIRHypertubeEnteringPlayer = nullptr;

/**
 * Returns the given player, or on a client the locally controlled character if no player is given.
 * A client only predicts the hypertube movement of its own character, so that is the player a call without player is about.
 */
static const AFGCharacterPlayer* FIRResolveHypertubePlayer(const UObject* Context, const AFGCharacterPlayer* Player) {
	if (Player) return Player;
	UWorld* World = Context ? Context->GetWorld() : nullptr;
	if (!World || World->GetNetMode() != NM_Client) return nullptr;
	APlayerController* Controller = World->GetFirstPlayerController();
	return Controller ? Cast<AFGCharacterPlayer>(Controller->GetPawn()) : nullptr;
}

void AFGBuildablePipeHyperJunction_GetAvailableOutputConnections_Hook(CallScope<TArray<FFGHypertubeJunctionOutputConnectionInfo>(*)(const AFGBuildablePipeHyperJunction*, const UFGPipeConnectionComponentBase*, AFGCharacterPlayer*)>& Scope, const AFGBuildablePipeHyperJunction* self, const UFGPipeConnectionComponentBase* Input, AFGCharacterPlayer* Player) {
	AFIRHypertubeSubsystem* Subsystem = AFIRHypertubeSubsystem::Get(self);
	UFGPipeConnectionComponentBase* Forced = Subsystem ? Subsystem->GetForcedOutputForInput(self, Input, FIRResolveHypertubePlayer(self, Player)) : nullptr;
	if (!Forced) return;

	TArray<FFGHypertubeJunctionOutputConnectionInfo> Outputs = Scope(self, Input, Player);
	TArray<FFGHypertubeJunctionOutputConnectionInfo> Filtered = Outputs.FilterByPredicate([Forced](const FFGHypertubeJunctionOutputConnectionInfo& Info) {
		return Info.Connection == Forced;
	});
	Scope.Override(Filtered.Num() > 0 ? Filtered : Outputs);
}

void AFGBuildablePipeHyperJunction_GetDefaultOutputConnection_Hook(CallScope<UFGPipeConnectionComponentBase*(*)(const AFGBuildablePipeHyperJunction*, const UFGPipeConnectionComponentBase*)>& Scope, const AFGBuildablePipeHyperJunction* self, const UFGPipeConnectionComponentBase* Input) {
	AFIRHypertubeSubsystem* Subsystem = AFIRHypertubeSubsystem::Get(self);
	UFGPipeConnectionComponentBase* Forced = Subsystem ? Subsystem->GetForcedOutputForInput(self, Input, FIRResolveHypertubePlayer(self, GFIRHypertubeEnteringPlayer)) : nullptr;
	if (Forced) Scope.Override(Forced);
}

/**
 * OnPipeEnterReal is an IFGPipeHyperInterface function. MSVC calls it with `this` pointing to the interface sub object and SML passes
 * that pointer on unchanged, so RawSelf must not be used as junction. The junction is the owner of the connection the player entered through.
 *
 * The route is decided here. The game doesn't always pick an output of the (filtered) available outputs, e.g. it can take the output
 * the player picked before, so if the route doesn't lead to the forced output, it gets replaced. This runs on the server and for the
 * client prediction.
 */
void AFGBuildablePipeHyperJunction_OnPipeEnterReal_Hook(CallScope<EPipeHyperEnterResult(*)(AFGBuildablePipeHyperJunction*, AFGCharacterPlayer*, UFGPipeConnectionComponentBase*, FFGDynamicStruct&, const FFGDynamicStruct&)>& Scope, AFGBuildablePipeHyperJunction* RawSelf, AFGCharacterPlayer* Player, UFGPipeConnectionComponentBase* Input, FFGDynamicStruct& OutPipeData, const FFGDynamicStruct& PredictionPipeData) {
	const AFGCharacterPlayer* PreviousPlayer = GFIRHypertubeEnteringPlayer;
	GFIRHypertubeEnteringPlayer = Player;
	const EPipeHyperEnterResult Result = Scope(RawSelf, Player, Input, OutPipeData, PredictionPipeData);
	GFIRHypertubeEnteringPlayer = PreviousPlayer;

	if (Result != EPipeHyperEnterResult::PHR_Success || !IsValid(Input)) return;
	AFGBuildablePipeHyperJunction* Junction = Cast<AFGBuildablePipeHyperJunction>(Input->GetOwner());
	if (!IsValid(Junction)) return;

	UScriptStruct* DataStruct = OutPipeData.GetStruct();
	FIntProperty* RouteProp = DataStruct ? FindFProperty<FIntProperty>(DataStruct, TEXT("TravelRouteIndex")) : nullptr;
	if (!RouteProp) return;
	void* RouteData = OutPipeData.GetStructValueRaw();
	int32 RouteIndex = RouteProp->GetPropertyValue_InContainer(RouteData);

	AFIRHypertubeSubsystem* Subsystem = AFIRHypertubeSubsystem::Get(Junction);
	UFGPipeConnectionComponentBase* Forced = Subsystem ? Subsystem->GetForcedOutputForInput(Junction, Input, FIRResolveHypertubePlayer(Junction, Player)) : nullptr;
	if (Forced && AFIRHypertubeSubsystem::GetRouteOutput(Junction, RouteIndex, Input) != Forced) {
		const int32 ForcedRouteIndex = AFIRHypertubeSubsystem::GetRouteIndex(Junction, Input, Forced);
		if (ForcedRouteIndex != INDEX_NONE) {
			RouteProp->SetPropertyValue_InContainer(RouteData, ForcedRouteIndex);
			RouteIndex = ForcedRouteIndex;
		}
	}

	if (!Junction->HasAuthority()) return;
	UFIRPipeHyperJunctionHook::PlayerPassed(Junction, AFIRHypertubeSubsystem::GetPlayerName(Player), Input, AFIRHypertubeSubsystem::GetRouteOutput(Junction, RouteIndex, Input));
}

TMulticastDelegate<void()> FFicsItReflectionModule::OnReflectionInitialized;

/**
 * The hypertube entrance overrides CanProduce without checking for standby, so in standby it kept running at full power.
 * Runs on the factory threads, so it must only read the flag.
 */
void AFGPipeHyperStart_CanProduce_Hook(CallScope<bool(*)(const AFGPipeHyperStart*)>& Scope, const AFGPipeHyperStart* self) {
	if (self->IsProductionPaused()) Scope.Override(false);
}

/** The hypertube entrance blueprint only checks for power before it lets a player enter, so standby has to be checked here too (client and server). */
void UFGCharacterMovementComponent_EnterPipeHyper_Hook(CallScope<bool(*)(UFGCharacterMovementComponent*, AFGPipeHyperStart*)>& Scope, UFGCharacterMovementComponent* self, AFGPipeHyperStart* HyperStart) {
	if (IsValid(HyperStart) && HyperStart->IsProductionPaused()) Scope.Override(false);
}

void FFicsItReflectionModule::StartupModule() {
	TArray<FCoreRedirect> redirects;
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINNetworkTrace"), TEXT("/Script/FicsItReflection.FIRTrace")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINInstancedStruct"), TEXT("/Script/FicsItReflection.FIRInstancedStruct")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINHook"), TEXT("/Script/FicsItReflection.FIRHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINHookData"), TEXT("/Script/FicsItReflection.FIRHookData")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINHookSubsystem"), TEXT("/Script/FicsItReflection.AFIRHookSubsystem")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINException"), TEXT("/Script/FicsItReflection.FIRException")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionException"), TEXT("/Script/FicsItReflection.FIRReflectionException")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINAnyValue"), TEXT("/Script/FicsItReflection.FIRAnyValue")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.FINNetworkValueType"), TEXT("/Script/FicsItReflection.FIRValueType")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINUFunction"), TEXT("/Script/FicsItReflection.FIRUFunction")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINTraceProperty"), TEXT("/Script/FicsItReflection.FIRTraceProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINStructProperty"), TEXT("/Script/FicsItReflection.FIRStructProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.FINStructFlags"), TEXT("/Script/FicsItReflection.FIRStructFlags")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINStruct"), TEXT("/Script/FicsItReflection.FIRStruct")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINStrProperty"), TEXT("/Script/FicsItReflection.FIRStrProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.FINSignalFlags"), TEXT("/Script/FicsItReflection.FIRSignalFlags")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINSignal"), TEXT("/Script/FicsItReflection.FIRSignal")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.FINRepPropertyFlags"), TEXT("/Script/FicsItReflection.FIRPropertyFlags")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINPropertyGetterFunc"), TEXT("/Script/FicsItReflection.FIRPropertyGetterFunc")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINPropertySetterFunc"), TEXT("/Script/FicsItReflection.FIRPropertySetterFunc")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINProperty"), TEXT("/Script/FicsItReflection.FIRProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINObjectProperty"), TEXT("/Script/FicsItReflection.FIRObjectProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINIntProperty"), TEXT("/Script/FicsItReflection.FIRIntProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.FINOperator"), TEXT("/Script/FicsItReflection.FIROperator")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINFunctionBadArgumentException"), TEXT("/Script/FicsItReflection.FIRFunctionBadArgumentException")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINFunction"), TEXT("/Script/FicsItReflection.FIRFunction")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINFuncProperty"), TEXT("/Script/FicsItReflection.FIRFuncProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINFloatProperty"), TEXT("/Script/FicsItReflection.FIRFloatProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINExecutionContext"), TEXT("/Script/FicsItReflection.FIRExecutionContext")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINClassProperty"), TEXT("/Script/FicsItReflection.FIRClassProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINClass"), TEXT("/Script/FicsItReflection.FIRClass")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINBoolProperty"), TEXT("/Script/FicsItReflection.FIRBoolProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINBase"), TEXT("/Script/FicsItReflection.FIRBase")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINArrayProperty"), TEXT("/Script/FicsItReflection.FIRArrayProperty")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINReflectionSource"), TEXT("/Script/FicsItReflection.FIRSource")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINStaticReflectionSource"), TEXT("/Script/FicsItReflection.FIRSourceStatic")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Enum, TEXT("/Script/FicsItNetworks.EFINReflectionMetaRuntimeState "), TEXT("/Script/FicsItReflection.EFIRMetaRuntimeState")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionBaseMeta"), TEXT("/Script/FicsItReflection.FIRBaseMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionPropertyMeta"), TEXT("/Script/FicsItReflection.FIRPropertyMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionFunctionParameterMeta"), TEXT("/Script/FicsItReflection.FIRFunctionParameterMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionFunctionMeta"), TEXT("/Script/FicsItReflection.FIRFunctionMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionSignalMeta"), TEXT("/Script/FicsItReflection.FIRSignalMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionTypeMeta"), TEXT("/Script/FicsItReflection.FIRTypeMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINReflectionClassMeta"), TEXT("/Script/FicsItReflection.FIRClassMeta")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINUReflectionSource"), TEXT("/Script/FicsItReflection.FIRSourceUObject")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINRailroadSignalBlock"), TEXT("/Script/FicsItReflection.FIRRailroadSignalBlock")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINTargetPoint"), TEXT("/Script/FicsItReflection.FIRTargetPoint")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINTimeTableStop"), TEXT("/Script/FicsItReflection.FIRTimeTableStop")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINTrackGraph"), TEXT("/Script/FicsItReflection.FIRTrackGraph")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINStaticReflectionHook"), TEXT("/Script/FicsItReflection.FIRStaticHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINFunctionHook"), TEXT("/Script/FicsItReflection.FIRFunctionHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINMultiFunctionHook"), TEXT("/Script/FicsItReflection.FIRMultiFunctionHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINBuildableHook"), TEXT("/Script/FicsItReflection.FIRBuildableHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINRailroadTrackHook"), TEXT("/Script/FicsItReflection.FIRRailroadTrackHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINTrainHook"), TEXT("/Script/FicsItReflection.FIRTrainHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINRailroadStationHook"), TEXT("/Script/FicsItReflection.FIRRailroadStationHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINRailroadSignalHook"), TEXT("/Script/FicsItReflection.FIRRailroadSignalHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINPipeHyperStartHook"), TEXT("/Script/FicsItReflection.FIRPipeHyperStartHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINFactoryConnectorHook"), TEXT("/Script/FicsItReflection.FIRFactoryConnectorHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINPipeConnectorHook"), TEXT("/Script/FicsItReflection.FIRPipeConnectorHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Class, TEXT("/Script/FicsItNetworks.FINPowerCircuitHook"), TEXT("/Script/FicsItReflection.FIRPowerCircuitHook")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINRailroadSwitchForce"), TEXT("/Script/FicsItReflection.FIRRailroadSwitchForce")});
	redirects.Add(FCoreRedirect{ECoreRedirectFlags::Type_Struct, TEXT("/Script/FicsItNetworks.FINFactoryConnectorSettings"), TEXT("/Script/FicsItReflection.FIRFactoryConnectorSettings")});

	FCoreRedirects::AddRedirectList(redirects, "FicsIt-Reflection");

	FCoreDelegates::OnPostEngineInit.AddStatic([]() {
#if !WITH_EDITOR
	SUBSCRIBE_METHOD(UFGRailroadTrackConnectionComponent::SetSwitchPosition, UFGRailroadTrackConnectionComponent_SetSwitchPosition_Hook);
	SUBSCRIBE_METHOD(UFGRailroadTrackConnectionComponent::AddConnection, UFGRailroadTrackConnectionComponent_AddConnection_Hook);
	SUBSCRIBE_METHOD(UFGRailroadTrackConnectionComponent::RemoveConnection, UFGRailroadTrackConnectionComponent_RemoveConnection_Hook);

	SUBSCRIBE_METHOD_VIRTUAL_AFTER(UFGRailroadTrackConnectionComponent::EndPlay, (void*)GetDefault<UFGRailroadTrackConnectionComponent>(), [](UActorComponent* self, EEndPlayReason::Type Reason) {
		if (Reason == EEndPlayReason::Destroyed && self->GetWorld()) {
			AFIRSubsystem* Subsystem = AFIRSubsystem::GetReflectionSubsystem(self);
			if (Subsystem) Subsystem->ForceRailroadSwitch(Cast<UFGRailroadTrackConnectionComponent>(self), -1);
		}
	});

	SUBSCRIBE_METHOD_VIRTUAL(UFGFactoryConnectionComponent::Factory_PeekOutput, GetDefault<UFGFactoryConnectionComponent>(), &UFGFactoryConnectionComponent_PeekOutput_Hook);
	SUBSCRIBE_METHOD_VIRTUAL(UFGFactoryConnectionComponent::Factory_Internal_PeekOutputInventory, GetDefault<UFGFactoryConnectionComponent>(), &UFGFactoryConnectionComponent_PeekOutput_Hook);
	SUBSCRIBE_METHOD_VIRTUAL(UFGFactoryConnectionComponent::Factory_GrabOutput, GetDefault<UFGFactoryConnectionComponent>(), &UFGFactoryConnectionComponent_GrabOutput_Hook);
	SUBSCRIBE_METHOD_VIRTUAL(UFGFactoryConnectionComponent::Factory_Internal_GrabOutputInventory, GetDefault<UFGFactoryConnectionComponent>(), &UFGFactoryConnectionComponent_InternalGrabOutputInventory_Hook);

	// Runs on server and clients, the client predicts the hypertube movement with the same junction outputs.
	// SML casts the hook of a function returning a struct by value (TArray) in a way MSVC reports as C4191.
#pragma warning(push)
#pragma warning(disable : 4191)
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildablePipeHyperJunction::GetAvailableOutputConnections, GetDefault<AFGBuildablePipeHyperJunction>(), &AFGBuildablePipeHyperJunction_GetAvailableOutputConnections_Hook);
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildablePipeHyperJunction::GetDefaultOutputConnection, GetDefault<AFGBuildablePipeHyperJunction>(), &AFGBuildablePipeHyperJunction_GetDefaultOutputConnection_Hook);
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildablePipeHyperJunction::OnPipeEnterReal, GetDefault<AFGBuildablePipeHyperJunction>(), &AFGBuildablePipeHyperJunction_OnPipeEnterReal_Hook);
#pragma warning(pop)

	SUBSCRIBE_METHOD_VIRTUAL(AFGPipeHyperStart::CanProduce_Implementation, GetDefault<AFGPipeHyperStart>(), &AFGPipeHyperStart_CanProduce_Hook);
	SUBSCRIBE_METHOD(UFGCharacterMovementComponent::EnterPipeHyper, &UFGCharacterMovementComponent_EnterPipeHyper_Hook);
#else
		FFIRGlobalRegisterHelper::Register();
		FFicsItReflectionModule::Get().PopulateSources();
		FFicsItReflectionModule::Get().LoadAllTypes();
#endif
	});
}

void FFicsItReflectionModule::ShutdownModule() {}

FFicsItReflectionModule& FFicsItReflectionModule::Get() {
	return FModuleManager::LoadModuleChecked<FFicsItReflectionModule>("FicsItReflection");
}

void FFicsItReflectionModule::PopulateSources() {
	Sources.Add(const_cast<UFIRSourceUObject*>(GetDefault<UFIRSourceUObject>()));
	Sources.Add(const_cast<UFIRSourceStatic*>(GetDefault<UFIRSourceStatic>()));
}

void FFicsItReflectionModule::LoadAllTypes() {
	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(FName("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

#if WITH_EDITOR
	TArray<FString> PathsToScan;
	PathsToScan.Add(TEXT("/FicsItNetworks/"));
	AssetRegistry.ScanPathsSynchronous(PathsToScan, true);

	TArray<FAssetData> AssetData;
	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths.Add("/");
	Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	Filter.ClassPaths.Add(UBlueprintGeneratedClass::StaticClass()->GetClassPathName());
	Filter.ClassPaths.Add(UClass::StaticClass()->GetClassPathName());
	AssetRegistry.GetAssets(Filter, AssetData);

	for (const FAssetData& Asset : AssetData) {
		FString Path = Asset.GetObjectPathString();
		if (!Path.EndsWith("_C")) Path += "_C";
		UClass* Class = LoadClass<UObject>(NULL, *Path);
		if (!Class) {
			Class = LoadClass<UObject>(NULL, *Path);
		}
		if (!Class) continue;
		FindClass(Class);
	}
#else
	TArray<FTopLevelAssetPath> BaseNames;
	BaseNames.Add(UObject::StaticClass()->GetClassPathName());
	TSet<FTopLevelAssetPath> Excluded;
	TSet<FTopLevelAssetPath> DerivedNames;
	AssetRegistry.GetDerivedClassNames(BaseNames, Excluded, DerivedNames);

	for (const FTopLevelAssetPath& ClassName : DerivedNames) {
		UClass* Class = TSoftClassPtr(FSoftObjectPath(ClassName)).LoadSynchronous();
		if (!Class || Class->GetClassFlags() & (CLASS_Abstract | CLASS_Hidden) || Class->GetName().StartsWith("SKEL_")) continue;
		FindClass(Class);
	}
#endif

	for (TObjectIterator<UClass> Class; Class; ++Class) {
		if (!Class->GetName().StartsWith("SKEL_") && !Class->GetName().StartsWith("REINST_")) FindClass(*Class);
	}

	for (TObjectIterator<UScriptStruct> Struct; Struct; ++Struct) {
		if (!Struct->GetName().StartsWith("SKEL_") && !Struct->GetName().StartsWith("REINST_")) FindStruct(*Struct);
	}

	OnReflectionInitialized.Broadcast();
}

UFIRClass* FFicsItReflectionModule::FindClass(UClass* Clazz, bool bRecursive, bool bTryToReflect) {
	if (!Clazz) return nullptr;
	do {
		// Find class in cache and retrun if found
		{
			UFIRClass** Class = Classes.Find(Clazz);
			if (Class) return *Class;
		}

		// try to load this exact class into cache and return it
		if (bTryToReflect) {
			UFIRClass* Class = nullptr;
			for (const UFIRSource* Source : Sources) {
				if (Source->ProvidesRequirements(Clazz)) {
					Class = NewObject<UFIRClass>(Clazz);
					break;
				}
			}
			if (Class) {
				Clazz->AddToRoot();
				Class->AddToRoot();
				Classes.Add(Clazz, Class);
				ClassesReversed.Add(Class, Clazz);
				for (const UFIRSource* Source : Sources) {
					Source->FillData(this, Class, Clazz);
				}
				ClassNames.Add(Class->GetInternalName(), Class);
				return Class;
			}
		}

		// go to the next super class
		if (Clazz == UObject::StaticClass()) Clazz = nullptr;
		else Clazz = Clazz->GetSuperClass();
	} while (Clazz && bRecursive);
	return nullptr;
}

UFIRClass* FFicsItReflectionModule::FindClass(const FString& ClassName) const {
	const FString* TryClass = &ClassName;
	TSet<const FString*> TriedClassNames;
	while (TryClass) {
		UFIRClass* const* Class = ClassNames.Find(*TryClass);
		if (Class) return *Class;

		TriedClassNames.Add(TryClass);
		TryClass = ClassRedirects.Find(*TryClass);
		if (TriedClassNames.Contains(TryClass)) {
			return nullptr;
		}
	}
	return nullptr;
}

UClass* FFicsItReflectionModule::FindUClass(UFIRClass* Class) const {
	UClass* const* UClass = ClassesReversed.Find(Class);
	if (UClass) return *UClass;
	return nullptr;
}

UFIRStruct* FFicsItReflectionModule::FindStruct(UScriptStruct* Struct, bool bRecursive, bool bTryToReflect) {
	if (!Struct) return nullptr;
	do {
		// Find class in cache and retrun if found
		{
			UFIRStruct** FIRStruct = Structs.Find(Struct);
			if (FIRStruct) return *FIRStruct;
		}

		// try to load this exact class into cache and return it
		if (bTryToReflect) {
			UFIRStruct* FIRStruct = nullptr;
			for (const UFIRSource* Source : Sources) {
				if (Source->ProvidesRequirements(Struct)) {
					FIRStruct = NewObject<UFIRStruct>(Struct);
					break;
				}
			}
			if (FIRStruct) {
				Struct->AddToRoot();
				FIRStruct->AddToRoot();
				Structs.Add(Struct, FIRStruct);
				StructsReversed.Add(FIRStruct, Struct);
				for (const UFIRSource* Source : Sources) {
					Source->FillData(this, FIRStruct, Struct);
				}
				StructNames.Add(FIRStruct->GetInternalName(), FIRStruct);
				return FIRStruct;
			}
		}

		// go to the next super class
		Struct = Cast<UScriptStruct>(Struct->GetSuperStruct());
	} while (Struct && bRecursive);
	return nullptr;
}

UFIRStruct* FFicsItReflectionModule::FindStruct(const FString& StructName) const {
	const FString* TryStruct = &StructName;
	TSet<const FString*> TriedStructNames;
	while (TryStruct) {
		UFIRStruct* const* Struct = StructNames.Find(StructName);
		if (Struct) return *Struct;

		TriedStructNames.Add(TryStruct);
		TryStruct = StructRedirects.Find(*TryStruct);
		if (TriedStructNames.Contains(TryStruct)) {
			return nullptr;
		}
	}
	return nullptr;
}

UScriptStruct* FFicsItReflectionModule::FindScriptStruct(UFIRStruct* Struct) const {
	UScriptStruct* const* ScriptStruct = StructsReversed.Find(Struct);
	if (ScriptStruct) return *ScriptStruct;
	else return nullptr;
}

void FFicsItReflectionModule::AddClassRedirect(const FString& From, const FString& To) {
	ClassRedirects.Add(From, To);
}

void FFicsItReflectionModule::AddStructRedirect(const FString& From, const FString& To) {
	StructRedirects.Add(From, To);
}

void PrintProperty(FString Prefix, UFIRProperty* Property) {
	FString Log = Prefix;
	if (Property->GetPropertyFlags() & FIR_Prop_Attrib) Log += "Attrib";
	else if (Property->GetPropertyFlags() & FIR_Prop_Param) Log += "Param";
	Log += " " + Property->GetInternalName() + " '" + Property->GetDisplayName().ToString() + "' Desc:'" + Property->GetDescription().ToString() + "' " + FString::FromInt(Property->GetType()) + " '" + Property->GetClass()->GetName() + "'";
	if (Property->GetPropertyFlags() & FIR_Prop_OutParam) Log += " Out";
	if (Property->GetPropertyFlags() & FIR_Prop_RetVal) Log += " RetVal";
	if (Property->GetPropertyFlags() & FIR_Prop_ReadOnly) Log += " ReadOnly";
	if (UFIRFuncProperty* FIRFuncProp = Cast<UFIRFuncProperty>(Property)) {
		if (FIRFuncProp->GetterFunc.Function) Log += " UFuncGetter";
		if (FIRFuncProp->SetterFunc.Function) Log += " UFuncSetter";
		if ((bool)FIRFuncProp->GetterFunc.GetterFunc) Log += " FuncGetter";
		if ((bool)FIRFuncProp->SetterFunc.SetterFunc) Log += " FuncSetter";
	}
	if (UFIRStructProperty* FIRStructProp = Cast<UFIRStructProperty>(Property)) {
		if (FIRStructProp->Struct) Log += " " + FIRStructProp->Struct->GetName();
	}
	if (Property->GetPropertyFlags() & FIR_Prop_RT_Sync) Log += " Sync";
	if (Property->GetPropertyFlags() & FIR_Prop_RT_Parallel) Log += " Parallel";
	if (Property->GetPropertyFlags() & FIR_Prop_RT_Async) Log += " Async";
	if (Property->GetPropertyFlags() & FIR_Prop_ClassProp) Log += " Class";
	UE_LOG(LogFicsItReflection, Display, TEXT("%s"), *Log);
}

void PrintFunction(FString Prefix, UFIRFunction* Function) {
	FString Log = Prefix;
	Log += "Function: " + Function->GetInternalName();
	Log += " '" + Function->GetDisplayName().ToString() + "'";
	Log += " Desc:'" + Function->GetDescription().ToString() + "'";
	if (Function->GetFunctionFlags() & FIR_Func_VarArgs) Log += " Varargs";
	if (Function->GetFunctionFlags() & FIR_Func_RT_Sync) Log += " Sync";
	if (Function->GetFunctionFlags() & FIR_Func_RT_Parallel) Log += " Parallel";
	if (Function->GetFunctionFlags() & FIR_Func_RT_Async) Log += " Async";
	if (Function->GetFunctionFlags() & FIR_Func_ClassFunc) Log += " Class";
	if (Function->GetFunctionFlags() & FIR_Func_StaticFunc) Log += " Static";
	UE_LOG(LogFicsItReflection, Display, TEXT("%s"), *Log);
	Prefix += " ";
	for (UFIRProperty* Param : Function->GetParameters()) {
		PrintProperty(Prefix, Param);
	}
}

void PrintSignal(FString Prefix, UFIRSignal* Signal) {
	FString Log = Prefix;
	Log += "Signal: " + Signal->GetInternalName();
	Log += " '" + Signal->GetDisplayName().ToString() + "'";
	Log += " Desc:'" + Signal->GetDescription().ToString() + "'";
	UE_LOG(LogFicsItReflection, Display, TEXT("%s"), *Log);
	Prefix += " ";
	for (UFIRProperty* Param : Signal->GetParameters()) {
		PrintProperty(Prefix, Param);
	}
}

void FFicsItReflectionModule::PrintReflection() {
	for (TPair<UClass*, UFIRClass*> Class : Classes) {
		UE_LOG(LogFicsItReflection, Display, TEXT("Class: %s '%s' Desc:'%s'"), *Class.Value->GetInternalName(), *Class.Value->GetDisplayName().ToString(), *Class.Value->GetDescription().ToString());
		for (UFIRFunction* Function : Class.Value->GetFunctions()) {
			PrintFunction(" ", Function);
		}
		for (UFIRProperty* Prop : Class.Value->GetProperties()) {
			PrintProperty(" ", Prop);
		}
		for (UFIRSignal* Signal : Class.Value->GetSignals()) {
			PrintSignal(" ", Signal);
		}
	}

	for (TPair<UScriptStruct*, UFIRStruct*> FIRStruct : Structs) {
		FString Log = "Struct:";
		Log += " " + FIRStruct.Value->GetInternalName();
		Log += " '" + FIRStruct.Value->GetDisplayName().ToString() + "'";
		Log += " Desc:'" + FIRStruct.Value->GetDescription().ToString() + "'";
		for (UFIRFunction* Function : FIRStruct.Value->GetFunctions()) {
			PrintFunction(" ", Function);
		}
		for (UFIRProperty* Prop : FIRStruct.Value->GetProperties()) {
			PrintProperty(" ", Prop);
		}
		UE_LOG(LogFicsItReflection, Display, TEXT("Class: %s"), *Log);
	}
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FFicsItReflectionModule, FicsItReflection)
