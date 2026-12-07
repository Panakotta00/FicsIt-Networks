#pragma once

#include "CoreMinimal.h"
#include "Patching/NativeHookManager.h"
#include "Subsystem/ModSubsystem.h"
#include "FGSaveInterface.h"
#include <atomic>
#include "FIRSubsystem.generated.h"

class UFGRailroadTrackConnectionComponent;
class UFGItemDescriptor;
class UFGFactoryConnectionComponent;

USTRUCT()
struct FICSITREFLECTION_API FFIRRailroadSwitchForce {
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	int64 ForcedPosition;

	UPROPERTY(SaveGame)
	TArray<UFGRailroadTrackConnectionComponent*> ActualConnections;
};

USTRUCT()
struct FICSITREFLECTION_API FFIRFactoryConnectorSettings {
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TSubclassOf<UFGItemDescriptor> AllowedItem;

	UPROPERTY(SaveGame)
	bool bBlocked = false;

	UPROPERTY(SaveGame)
	int64 UnblockedTransfers;
};

UCLASS()
class FICSITREFLECTION_API AFIRSubsystem : public AModSubsystem, public IFGSaveInterface {
	GENERATED_BODY()
public:
	UFUNCTION(BlueprintCallable, Category = "Computer", meta = (WorldContext = "WorldContext"))
	static AFIRSubsystem* GetReflectionSubsystem(UObject* WorldContext);

	// Begin AActor
	virtual void BeginPlay() override;
	// End AActor

	// Begin IFGSaveInterface
	virtual bool ShouldSave_Implementation() const override { return true; }
	virtual void PostLoadGame_Implementation(int32 saveVersion, int32 gameVersion) override;
	// End IFGSaveInterface

	void ForceRailroadSwitch(UFGRailroadTrackConnectionComponent* RailroadSwitch, int64 Track);
	FFIRRailroadSwitchForce* GetForcedRailroadSwitch(UFGRailroadTrackConnectionComponent* RailroadSwitch);
	FFIRRailroadSwitchForce* GetForcedRailroadSwitch_Unsafe(UFGRailroadTrackConnectionComponent* RailroadSwitch);

	static void AddRailroadSwitchConnection(CallScope<void(*)(UFGRailroadTrackConnectionComponent*,UFGRailroadTrackConnectionComponent*)>& Scope, UFGRailroadTrackConnectionComponent* Switch, UFGRailroadTrackConnectionComponent* Connection);
	static void RemoveRailroadSwitchConnection(CallScope<void(*)(UFGRailroadTrackConnectionComponent*,UFGRailroadTrackConnectionComponent*)>& Scope, UFGRailroadTrackConnectionComponent* Switch, UFGRailroadTrackConnectionComponent* Connection);

	TOptional<TTuple<TSharedRef<FRWScopeLock>, FFIRFactoryConnectorSettings&>> GetFactoryConnectorSettings(UFGFactoryConnectionComponent* InConnector);
	void SetFactoryConnectorAllowedItem(UFGFactoryConnectionComponent* InConnector, TSubclassOf<UFGItemDescriptor> InAllowedItem);
	TSubclassOf<UFGItemDescriptor> GetFactoryConnectorAllowedItem(UFGFactoryConnectionComponent* InConnector);
	void SetFactoryConnectorBlocked(UFGFactoryConnectionComponent* InConnector, bool bInBlocked);
	bool GetFactoryConnectorBlocked(UFGFactoryConnectionComponent* InConnector);
	int64 AddFactoryConnectorUnblockedTransfers(UFGFactoryConnectionComponent* InConnector, int64 InUnblockedTransfers);
	int64 GetFactoryConnectorUnblockedTransfers(UFGFactoryConnectionComponent* InConnector);
	bool IsAnyConnectorBlocked() const {
		for (const auto& settings : FactoryConnectorSettings) {
			if (settings.Value.bBlocked) return true;
		}
		return false;
	}

private:
	void UpdateRailroadSwitch(FFIRRailroadSwitchForce& Force, UFGRailroadTrackConnectionComponent* Switch);
	void ForcedRailroadSwitchCleanup(FFIRRailroadSwitchForce& Force, UFGRailroadTrackConnectionComponent* RailroadSwitch);

	void FactoryConnectorCleanup(UFGFactoryConnectionComponent* InConnector, FFIRFactoryConnectorSettings& Settings);
	/** Has to be called with the write lock held, after the connector settings changed */
	void UpdateFactoryConnectorSettingsCount();

	static FCriticalSection ForcedRailroadSwitchesMutex;

	UPROPERTY(SaveGame)
	TMap<UFGRailroadTrackConnectionComponent*, FFIRRailroadSwitchForce> ForcedRailroadSwitches;

	FRWLock FactoryConnectorSettingsMutex;
	UPROPERTY(SaveGame)
	TMap<UFGFactoryConnectionComponent*, FFIRFactoryConnectorSettings> FactoryConnectorSettings;
	/** Lets the factory connector hooks skip the lock when no connector has settings, they run for every connector in the game */
	std::atomic<int32> NumFactoryConnectorSettings{0};
};