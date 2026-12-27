// 
#include "Components/FINDynamicModuleSystemHolo.h"

#include "ModuleSystem/FINModuleSystemPanel.h"
#include "Net/UnrealNetwork.h"

/** Calculates the cells the smallest possible module covers along one panel axis, before it gets dragged. */
static void GetStartRange(const int Start, const bool bGrowPositive, const int MinSize, const int PanelSize, int& OutMin, int& OutMax) {
	OutMin = bGrowPositive ? Start : Start - MinSize + 1;
	// The minimum size can reach over the edge of the panel, so push it back in
	if (MinSize <= PanelSize) OutMin = FMath::Clamp(OutMin, 0, PanelSize - MinSize);
	OutMax = OutMin + MinSize - 1;
}

/** Extends the start cells along one panel axis up to the dragged cell. The start cells always stay covered. */
static void GetDragRange(const int StartMin, const int StartMax, const int End, const int MaxSize, int& OutMin, int& OutMax) {
	OutMin = FMath::Max(FMath::Min(StartMin, End), StartMax - MaxSize + 1);
	OutMax = FMath::Min(FMath::Max(StartMax, End), StartMin + MaxSize - 1);
}

// Sets default values
AFINDynamicModuleSystemHolo::AFINDynamicModuleSystemHolo() {
	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;
	SetActorTickEnabled(true);
}

void AFINDynamicModuleSystemHolo::OnConstruction(const FTransform& Transform) {
	Super::OnConstruction(Transform);
	
	ConstructParts();
}

// Called when the game starts or when spawned
void AFINDynamicModuleSystemHolo::BeginPlay() {
	Super::BeginPlay();
	
}

void AFINDynamicModuleSystemHolo::Tick(float DeltaSeconds) {
	Super::Tick(DeltaSeconds);

	if ((OldDynamicHeight != DynamicHeight || OldDynamicWidth != DynamicWidth)) {
		OldDynamicHeight = DynamicHeight;
		OldDynamicWidth = DynamicWidth;
		
		ConstructParts();
	}
}

void AFINDynamicModuleSystemHolo::EndPlay(const EEndPlayReason::Type EndPlayReason) {
	Super::EndPlay(EndPlayReason);

	SetActorTickEnabled(false);
	
	for (USceneComponent* Part : Parts) {
		Part->UnregisterComponent();
		Part->SetActive(false);
		Part->DestroyComponent();
	}
	Parts.Empty();
	SetActorHiddenInGame(true);
}

void AFINDynamicModuleSystemHolo::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const {
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	// The building player calculates the size locally, an older size from the server must not get mixed with the current origin
	DOREPLIFETIME_CONDITION(AFINDynamicModuleSystemHolo, DynamicWidth, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AFINDynamicModuleSystemHolo, DynamicHeight, COND_SkipOwner);
}


bool AFINDynamicModuleSystemHolo::DoMultiStepPlacement(bool isInputFromARelease) {
	if (bPlaced) {
		return true;
	} else {
		bPlaced = true;
		return false;
	}
}



AActor* AFINDynamicModuleSystemHolo::Construct(TArray<AActor*>& out_children, FNetConstructionID netConstructionID) {
	bPlaced = false;

	return Super::Construct(out_children, netConstructionID);
}

int32 AFINDynamicModuleSystemHolo::GetBaseCostMultiplier() const {
	// Has to match AFINDefaultDynamicSizedModule::GetDismantleRefundReturnsMultiplier
	return FMath::Max(FMath::Abs(DynamicWidth) * FMath::Abs(DynamicHeight) / 10, 1);
}

void AFINDynamicModuleSystemHolo::SerializeConstructMessage(FArchive& ar, FNetConstructionID id) {
	Super::SerializeConstructMessage(ar, id);

	// The server builds from its own copy of this hologram, so panel, origin and size have to be sent along together
	UObject* Panel = Snapped;
	int32 X = SnappedLoc.X, Y = SnappedLoc.Y, Rot = SnappedRot;
	ar << Panel << X << Y << Rot << DynamicWidth << DynamicHeight;

	if (ar.IsLoading()) {
		Snapped = Cast<UFINModuleSystemPanel>(Panel);
		SnappedLoc = FVector(X, Y, 0);
		SnappedRot = Rot;

		bIsPlacementValid = false;
		if (IsValid(Snapped) && DynamicWidth > 0 && DynamicHeight > 0) {
			FVector Min = FVector::ZeroVector, Max = FVector::ZeroVector;
			UFINModuleSystemPanel::GetModuleSpace(SnappedLoc, SnappedRot, getModuleSize(), Min, Max);
			bIsPlacementValid = checkSpace(Min, Max) && isModuleAllowed();
		}
	}
}

void AFINDynamicModuleSystemHolo::CheckValidFloor() {}


void AFINDynamicModuleSystemHolo::ConfigureActor(AFGBuildable* inBuildable) const {
	Super::ConfigureActor(inBuildable);

	if (IFINDynamicModuleBuildable* Buildable = Cast<IFINDynamicModuleBuildable>(inBuildable)) {
		Buildable->Execute_SetDynamicSize(inBuildable, DynamicWidth, DynamicHeight);
	}
}

void AFINDynamicModuleSystemHolo::ConstructParts() {
	// Clear Components
	for (USceneComponent* comp : Parts) {
		comp->UnregisterComponent();
		comp->SetActive(false);
		comp->DestroyComponent();
	}
	Parts.Empty();
	
	if (mBuildClass) {
		UObject* Object = mBuildClass->GetDefaultObject();
		auto q = Cast<IFINDynamicModuleBuildable>(Object);
		if (q) {
			q->Execute_SpawnComponents(Object, DynamicWidth, DynamicHeight, this, RootComponent, Parts);
			RootComponent->SetMobility(EComponentMobility::Movable);
			for (USceneComponent* Part : Parts) {
				Part->SetMobility(EComponentMobility::Movable);
				UMeshComponent* MeshComp = Cast<UMeshComponent>(Part);
				if (MeshComp) {
					MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				}
			}
		}
	}
}

void AFINDynamicModuleSystemHolo::OnInvalidHitResult() {
	if (bPlaced) {
		return;
	}
	Super::OnInvalidHitResult();
}

bool AFINDynamicModuleSystemHolo::TrySnapToActor(const FHitResult& hitResult) {
	if (!bPlaced) {
		return Super::TrySnapToActor(hitResult);
	}
	SetHologramLocationAndRotation(hitResult);
	return true;
}

FVector AFINDynamicModuleSystemHolo::getModuleSize() {
	return FVector(DynamicWidth, DynamicHeight, 0);
}

void AFINDynamicModuleSystemHolo::SetHologramLocationAndRotation(const FHitResult& hit) {
	if (!IsValid(Snapped)) {
		bIsPlacementValid = false;
		return;
	}

	const FVector Loc = Snapped->GetComponentToWorld().InverseTransformPosition(hit.Location) / 10.0;
	const FIntPoint Cell(
		FMath::Clamp(FMath::FloorToInt32(Loc.X), 0, Snapped->PanelHeight - 1),
		FMath::Clamp(FMath::FloorToInt32(Loc.Y), 0, Snapped->PanelWidth - 1));
	UpdateDragArea(Cell);

	Super::SetHologramLocationAndRotation(hit);
}

void AFINDynamicModuleSystemHolo::UpdateDragArea(const FIntPoint& Cell) {
	int MinWidth = 1, MinHeight = 1, MaxWidth = 1, MaxHeight = 1;
	UObject* Object = mBuildClass->GetDefaultObject();
	if (Object->Implements<UFINDynamicModuleBuildable>()) {
		IFINDynamicModuleBuildable::Execute_GetMinimumDynamicSize(Object, MinWidth, MinHeight);
		IFINDynamicModuleBuildable::Execute_GetMaximumDynamicSize(Object, MaxWidth, MaxHeight);
	}
	MinWidth = FMath::Max(MinWidth, 1);
	MinHeight = FMath::Max(MinHeight, 1);
	MaxWidth = FMath::Max(MaxWidth, MinWidth);
	MaxHeight = FMath::Max(MaxHeight, MinHeight);

	// The width of the module runs along the X axis of the panel, unless it is rotated by 90 or 270 degrees
	const bool bSwapped = SnappedRot % 2 != 0;
	const FIntPoint MinSize = bSwapped ? FIntPoint(MinHeight, MinWidth) : FIntPoint(MinWidth, MinHeight);
	const FIntPoint MaxSize = bSwapped ? FIntPoint(MaxHeight, MaxWidth) : FIntPoint(MaxWidth, MaxHeight);
	// Directions the module extends to from its origin, see UFINModuleSystemPanel::GetModuleSpace
	const bool bPositiveX = SnappedRot == 0 || SnappedRot == 3;
	const bool bPositiveY = SnappedRot == 0 || SnappedRot == 1;

	FIntPoint Min = FIntPoint::ZeroValue, Max = FIntPoint::ZeroValue;
	bool bFree = false;
	if (bPlaced) {
		GetDragRange(DragStartMin.X, DragStartMax.X, Cell.X, MaxSize.X, Min.X, Max.X);
		GetDragRange(DragStartMin.Y, DragStartMax.Y, Cell.Y, MaxSize.Y, Min.Y, Max.Y);
		bFree = checkSpace(FVector(Min.X, Min.Y, 0), FVector(Max.X, Max.Y, 0));
	} else {
		// Try the other sides of the cell as well if the default one is blocked
		for (int Try = 0; Try < 4 && !bFree; ++Try) {
			FIntPoint TryMin, TryMax;
			GetStartRange(Cell.X, bPositiveX != ((Try & 1) != 0), MinSize.X, Snapped->PanelHeight, TryMin.X, TryMax.X);
			GetStartRange(Cell.Y, bPositiveY != ((Try & 2) != 0), MinSize.Y, Snapped->PanelWidth, TryMin.Y, TryMax.Y);
			bFree = checkSpace(FVector(TryMin.X, TryMin.Y, 0), FVector(TryMax.X, TryMax.Y, 0));
			if (Try == 0 || bFree) {
				Min = TryMin;
				Max = TryMax;
			}
		}
		DragStartMin = Min;
		DragStartMax = Max;
	}
	bIsPlacementValid = bFree && isModuleAllowed();

	const FIntPoint Size = Max - Min + FIntPoint(1, 1);
	DynamicWidth = bSwapped ? Size.Y : Size.X;
	DynamicHeight = bSwapped ? Size.X : Size.Y;
	SnappedLoc = FVector(bPositiveX ? Min.X : Max.X, bPositiveY ? Min.Y : Max.Y, 0);
}
