#include "FINComputerRCO.h"

#include "FINComputerCase.h"
#include "FINComputerEEPROMDesc.h"
#include "FicsItKernel/Processor/FINItemStateEEPROMText.h"
#include "FINNetworkComponent.h"
#include "ComputerModules/FINComputerDriveHolder.h"
#include "ComputerModules/PCI/FINComputerGPUT1.h"
#include "ComputerModules/PCI/FINComputerGPUT2.h"
#include "FicsItKernel/Processor/FINStateEEPROM_Legacy.h"
#include "Net/UnrealNetwork.h"

void UFINComputerRCO::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const {
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	
	DOREPLIFETIME(UFINComputerRCO, bDummy);
}

void UFINComputerRCO::SetCaseLastTab_Implementation(AFINComputerCase* Case, int LastTab) {
	Case->LastTabIndex = LastTab;
	Case->ForceNetUpdate();
}

void UFINComputerRCO::SetDriveHolderLocked_Implementation(AFINComputerDriveHolder* Holder, bool bLocked) {
	Holder->SetLocked(bLocked);
}

void UFINComputerRCO::ToggleCase_Implementation(AFINComputerCase* Case) {
	Case->Toggle();
}

void UFINComputerRCO::SetNick_Implementation(UObject* Component, const FString& Nick) {
	if (Component->Implements<UFINNetworkComponent>() && IsValid(Component)) IFINNetworkComponent::Execute_SetNick(Component, Nick);
}

void UFINComputerRCO::GPUMouseEvent_Implementation(AFINComputerGPUT1* GPU, int type, int x, int y, int btn) {
	switch (type) {
	case 0:
		GPU->netSig_OnMouseDown(x, y, btn);
		break;
	case 1:
		GPU->netSig_OnMouseUp(x, y, btn);
		break;
	case 2:
		GPU->netSig_OnMouseMove(x, y, btn);
		break;
	default: break;
	}
}

void UFINComputerRCO::GPUKeyEvent_Implementation(AFINComputerGPUT1* GPU, int type, int64 c, int64 code, int btn) {
	switch (type) {
	case 0:
		GPU->netSig_OnKeyDown(c, code, btn);
		break;
	case 1:
		GPU->netSig_OnKeyUp(c, code, btn);
		break;
	default: break;
	}
}

void UFINComputerRCO::GPUKeyCharEvent_Implementation(AFINComputerGPUT1* GPU, const FString& c, int btn) {
	GPU->netSig_OnKeyChar(c, btn);
}

void UFINComputerRCO::CreateEEPROMState_Implementation(UFGInventoryComponent* Inv, int SlotIdx) {
	FInventoryStack stack;
	if (!IsValid(Inv) || !Inv->GetStackFromIndex(SlotIdx, stack) || !IsValid(stack.Item.GetItemClass()) || stack.Item.HasState()) return;
	UFINComputerEEPROMDesc* desc = Cast<UFINComputerEEPROMDesc>(stack.Item.GetItemClass()->GetDefaultObject());
	if (!IsValid(desc)) return;
	FFGDynamicStruct state = desc->CreateEEPROMState();
	Inv->SetStateOnIndex(SlotIdx, state);
}

void UFINComputerRCO::CopyDataItem_Implementation(UFGInventoryComponent* InProviderInc, int InProviderIdx, UFGInventoryComponent* InFromInv, int InFromIdx, UFGInventoryComponent* InToInv, int InToIdx) {
	FInventoryStack Provider;
	if (!InProviderInc->GetStackFromIndex(InProviderIdx, Provider)) return;
	FInventoryStack From;
	if (!InFromInv->GetStackFromIndex(InFromIdx, From)) return;
	if (!InToInv->IsIndexEmpty(InToIdx)) return;
	if (!Provider.Item.GetItemClass() || !From.Item.GetItemClass()) return;
	UObject* Descriptor = const_cast<UObject*>(GetDefault<UObject>(Provider.Item.GetItemClass()));
	if (!Descriptor->Implements<UFINCopyableItemInterface>()) return;
	bool bDone = IFINCopyableItemInterface::Execute_CopyData(Descriptor, InProviderInc, Provider.Item, From.Item, From.Item);
	if (bDone) {
		InFromInv->RemoveAllFromIndex(InFromIdx);
		InToInv->AddStackToIndex(InToIdx, From);
	}
}

void UFINComputerRCO::GPUT2MouseEvent_Implementation(AFINComputerGPUT2* GPU, int Type, FVector2D Position, int Modifiers) {
	switch (Type) {
	case 0:
		GPU->netSig_OnMouseDown(Position, Modifiers);
		break;
	case 1:
		GPU->netSig_OnMouseUp(Position, Modifiers);
		break;
	case 2:
		GPU->netSig_OnMouseMove(Position, Modifiers);
		break;
	case 3:
		GPU->netSig_OnMouseEnter(Position, Modifiers);
		break;
	case 4:
		GPU->netSig_OnMouseLeave(Position, Modifiers);
		break;
	default: break;
	}
}

void UFINComputerRCO::GPUT2KeyEvent_Implementation(AFINComputerGPUT2* GPU, int Type, int64 C, int64 Code, int Modifiers) {
	switch (Type) {
	case 0:
		GPU->netSig_OnKeyDown(C, Code, Modifiers);
		break;
	case 1:
		GPU->netSig_OnKeyUp(C, Code, Modifiers);
		break;
	default: break;
	}
}

void UFINComputerRCO::GPUT2KeyCharEvent_Implementation(AFINComputerGPUT2* GPU, const FString& C, int Modifiers) {
	GPU->netSig_OnKeyChar(C, Modifiers);
}

void UFINComputerRCO::GPUT2MouseWheelEvent_Implementation(AFINComputerGPUT2* GPU, FVector2D Position, float Delta, int Modifiers) {
	GPU->netSig_OnMouseWheel(Position, Delta, Modifiers);
}

void UFINComputerRCO::GPUT2RequestImage_Implementation(AFINComputerGPUT2* GPU, int32 Revision, int32 Offset) {
	constexpr int32 BlockSize = 8 * 1024;

	if (!IsValid(GPU)) return;

	TSharedPtr<const FFINGPUT2EncodedImage> Image;
	if (Offset > 0) Image = GPUT2Transfers.FindRef(GPU);
	if (!Image || Image->Revision != Revision || Offset >= Image->Data.Num()) {
		for (auto It = GPUT2Transfers.CreateIterator(); It; ++It) {
			if (!It.Key().IsValid()) It.RemoveCurrent();
		}
		Image = GPU->GetEncodedImage();
		Offset = 0;
	}

	const int32 TotalSize = Image->Data.Num();
	const int32 Size = FMath::Min(BlockSize, TotalSize - Offset);
	if (Offset + Size < TotalSize) GPUT2Transfers.Add(GPU, Image);
	else GPUT2Transfers.Remove(GPU);
	GPUT2ReceiveImageBlock(GPU, Image->Revision, TotalSize, Offset, TArray<uint8>(Image->Data.GetData() + Offset, Size));
}

void UFINComputerRCO::GPUT2ReceiveImageBlock_Implementation(AFINComputerGPUT2* GPU, int32 Revision, int32 TotalSize, int32 Offset, const TArray<uint8>& Block) {
	if (IsValid(GPU)) GPU->ReceiveImageBlock(Revision, TotalSize, Offset, Block);
}

bool UFINComputerRCO::EnterGPUT2ImageQueue(AFINComputerGPUT2* GPU) {
	constexpr int32 MaxTransfers = 16;

	GPUT2ImageQueue.RemoveAll([](const TWeakObjectPtr<AFINComputerGPUT2>& Entry) { return !Entry.IsValid(); });
	return GPUT2ImageQueue.AddUnique(GPU) < MaxTransfers;
}

void UFINComputerRCO::LeaveGPUT2ImageQueue(AFINComputerGPUT2* GPU) {
	GPUT2ImageQueue.Remove(GPU);
}

void UFINComputerRCO::SetLabel_Implementation(UFGInventoryComponent* Inventory, int32 Index, const FString& Label) {
	FInventoryStack stack;
	Inventory->GetStackFromIndex(Index, stack);
	FFGDynamicStruct state = stack.Item.GetItemState();
	if (auto labelContainer = FFINStructInterfaces::Get().GetInterface<FFINLabelContainerInterface>(state)) {
		labelContainer->SetLabel(Label);
		Inventory->SetStateOnIndex(Index, state);
	}
}

void UFINComputerRCO::SetTextEEPROMCode_Implementation(UFGInventoryComponent* Inventory, int32 Index, const FString& NewCode) {
	FInventoryStack stack;
	if (!Inventory->GetStackFromIndex(Index, stack)) return;
	UFINComputerEEPROMDesc::CreateEEPROMStateInItem(stack.Item);
	if (const FFINItemStateEEPROMText* luaState = stack.Item.GetItemState().GetValuePtr<FFINItemStateEEPROMText>()) {
		FFINItemStateEEPROMText state = *luaState;
		state.Code = NewCode;
		Inventory->SetStateOnIndex(Index, FFGDynamicStruct(state));
		Inventory->OnSlotUpdatedDelegate.Broadcast(Index);
	}
}

void UFINComputerRCO::Multicast_ItemStateUpdated_Implementation(class UFGInventoryComponent* Inventory, int32 Index, FFIRInstancedStruct state) {
	Inventory->OnSlotUpdatedDelegate.Broadcast(Index);
}

void UFINComputerRCO::GPUUpdateScreenSize_Implementation(AFINComputerGPU* GPU, FVector2D Size) {
	FScopeLock Lock(&GPU->MutexScreenSize);
	GPU->bScreenSizeUpdated = true;
	GPU->LastScreenSize = Size;
}
