#pragma once

#include "Misc/Variant.h"
#include "Module/GameInstanceModule.h"
#include "FINGameInstanceModule.generated.h"

UCLASS()
class UFINGameInstanceModule : public UGameInstanceModule {
	GENERATED_BODY()
public:
	UFINGameInstanceModule();

	// Begin UGameInstanceModule
	virtual void DispatchLifecycleEvent(ELifecyclePhase Phase) override;
	// End UGameInstanceModule

	/** Submix all FIN sounds play through, the game's master volume gets applied to it */
	static class USoundSubmix* GetSoundSubmix();

private:
	/**
	 * Applies the game's master volume to the FIN sound submix. The game's volume options only control Wwise,
	 * but the speaker pole, buzzers and panel modules play through Unreal audio.
	 * Only the FIN submix gets changed, so Unreal audio of other mods stays untouched.
	 */
	void UpdateMasterVolume();

	/** Keeps the submix loaded */
	UPROPERTY()
	class USoundSubmix* SoundSubmix = nullptr;

	float AppliedMasterVolume = -1.f;
};
