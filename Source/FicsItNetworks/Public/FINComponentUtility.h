#pragma once

#include "Kismet/BlueprintFunctionLibrary.h"
#include "FINComponentUtility.generated.h"

/**
 * Provides Utility functions for BP implemented network components
 */
UCLASS()
class FICSITNETWORKS_API UFINComponentUtility : public UBlueprintFunctionLibrary {
	GENERATED_BODY()

public:
	/**
	 * Sets the clipboard to the given string
	 *
	 * @param	str		the string you want to put into the clipboard
	 */
	UFUNCTION(BlueprintCallable, Category = "Utility")
	static void ClipboardCopy(FString str);

	UFUNCTION(BlueprintCallable, Category = "Utility", meta=(WorldContext="WorldContext"))
	static bool GetNoUnlockCost(UObject* WorldContext);

	UFUNCTION(BlueprintCallable)
	static FGuid GetFileSystemStateFromSlotWidget(UWidget* InSlot);

	UFUNCTION(BlueprintCallable)
	static FString GetLabelFromSlot(UWidget* InSlot, bool& CanGetLabel);

	/**
	 * Checks if a text field (single or multi line) has the keyboard focus.
	 * Used by windows to close on Escape while the user types in a text field.
	 *
	 * @return	true if the keyboard focused widget is a text field
	 */
	UFUNCTION(BlueprintPure, Category = "Utility")
	static bool IsTextInputFocused();
};