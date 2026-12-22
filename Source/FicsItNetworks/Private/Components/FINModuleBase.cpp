#include "Components/FINModuleBase.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "FGCharacterPlayer.h"
#include "GameFramework/PlayerController.h"
#include "InputMappingContext.h"
#include "ModuleSystem/FINModuleSystemHolo.h"
#include "ModuleSystem/FINModuleSystemPanel.h"
#include "Net/UnrealNetwork.h"

TWeakObjectPtr<AFINModuleBase> AFINModuleBase::LocallyLookedAtModule;

void AFINModuleBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const {
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	
	DOREPLIFETIME(AFINModuleBase, ModuleName);
}

void AFINModuleBase::EndPlay(EEndPlayReason::Type reason) {
	// StopIsLookedAt is not called if the module gets removed while the player looks at it.
	ReleaseLocalInput();
	Super::EndPlay(reason);
	if (HasAuthority() && ModulePanel) ModulePanel->RemoveModule(this);
}

void AFINModuleBase::StartIsLookedAt_Implementation(AFGCharacterPlayer* byCharacter, const FUseState& state) {
	Super::StartIsLookedAt_Implementation(byCharacter, state);
	if (IsValid(byCharacter) && byCharacter->IsLocallyControlled()) {
		LocalViewer = byCharacter;
		LocallyLookedAtModule = this;
	}
}

void AFINModuleBase::StopIsLookedAt_Implementation(AFGCharacterPlayer* byCharacter, const FUseState& state) {
	Super::StopIsLookedAt_Implementation(byCharacter, state);
	// The character may already be unpossessed (f.e. entered a vehicle), so compare with the one that started looking.
	if (byCharacter && LocalViewer.Get(true) == byCharacter) ReleaseLocalInput();
}

void AFINModuleBase::ReleaseLocalInput() {
	LocalViewer.Reset();
	if (LocallyLookedAtModule.Get(true) != this) return;
	LocallyLookedAtModule.Reset();

	APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!Controller || !Controller->IsLocalController()) return;
	DisableInput(Controller);

	UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(Controller->GetLocalPlayer());
	const UInputMappingContext* Context = FindObject<UInputMappingContext>(nullptr, TEXT("/FicsItNetworks/Buildings/ModularPanel/Modules/-Shared/FGMicroControlContext.FGMicroControlContext"));
	if (Subsystem && Context && Subsystem->HasMappingContext(Context)) Subsystem->RemoveMappingContext(Context);
}

bool AFINModuleBase::ShouldSave_Implementation() const {
	return true;
}

void AFINModuleBase::setPanel_Implementation(UFINModuleSystemPanel* Panel, const int X, const int Y, const int Rot) {
	ModulePanel = Panel;
	ModulePos = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Rot));
	if (IsValid(ModulePanel)) ModulePanel->AddModule(this, X, Y, Rot);
}

void AFINModuleBase::getModuleSize_Implementation(int& Width, int& Height) const {
	Width = static_cast<int>(ModuleSize.X);
	Height = static_cast<int>(ModuleSize.Y);
}

FName AFINModuleBase::getName_Implementation() const {
	return ModuleName;
}

UObject* AFINModuleBase::GetSignalSenderOverride_Implementation() {
	UObject* obj = Cast<UObject>(this);
	return obj;
}
