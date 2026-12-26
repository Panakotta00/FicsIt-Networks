#include "Components/FINScreenHolo.h"
#include "FGColoredInstanceMeshProxy.h"
#include "Buildables/FGBuildableFactoryBuilding.h"
#include "Components/FINScreen.h"
#include "ModuleSystem/FINModuleSystemPanel.h"
#include "Net/UnrealNetwork.h"

/**
 * Rotation with X along the surface normal, upright if possible,
 * and with the edges aligned to the closest of the given axes (e.g. along a slanted beam).
 */
static FQuat GetAxesAlignedRotation(const FVector& Normal, const FQuat* Axes) {
	// On (nearly) horizontal surfaces there is no "up", so use the shortest rotation instead
	FVector Up = FVector::VectorPlaneProject(FVector::UpVector, Normal);
	if (!Up.Normalize(0.01)) Up = FQuat::FindBetweenNormals(FVector::ForwardVector, Normal).RotateVector(FVector::UpVector);

	FVector AlignedUp = Up;
	if (Axes) {
		double BestDot = 0.0;
		for (EAxis::Type Axis : {EAxis::Z, EAxis::X, EAxis::Y}) {
			FVector Direction = FVector::VectorPlaneProject(FQuatRotationMatrix(*Axes).GetUnitAxis(Axis), Normal);
			if (!Direction.Normalize(0.01)) continue;
			const double Dot = FVector::DotProduct(Direction, Up);
			// Tolerance prevents flickering if two axes are equally close
			if (FMath::Abs(Dot) > BestDot + 0.01) {
				BestDot = FMath::Abs(Dot);
				AlignedUp = Dot < 0.0 ? -Direction : Direction;
			}
		}
	}
	return FRotationMatrix::MakeFromXZ(Normal, AlignedUp).ToQuat();
}

static FQuat GetSurfaceAlignedRotation(const FVector& Normal, const AActor* Actor) {
	if (!IsValid(Actor)) return GetAxesAlignedRotation(Normal, nullptr);
	const FQuat Axes = Actor->GetActorQuat();
	return GetAxesAlignedRotation(Normal, &Axes);
}

/**
 * Returns the module panel (control panels, sectionable panels, ...) whose front surface got hit, or nullptr.
 */
static UFINModuleSystemPanel* FindModulePanel(const FHitResult& Hit) {
	USceneComponent* Component = Hit.GetComponent();
	while (IsValid(Component) && !Component->IsA<UFINModuleSystemPanel>()) Component = Component->GetAttachParent();
	UFINModuleSystemPanel* Panel = Cast<UFINModuleSystemPanel>(Component);
	if (!IsValid(Panel) && IsValid(Hit.GetActor())) {
		// Panel meshes are not always attached to the panel component, so pick the panel facing the hit
		double BestDot = 0.9;
		TInlineComponentArray<UFINModuleSystemPanel*> Panels(Hit.GetActor());
		for (UFINModuleSystemPanel* Candidate : Panels) {
			const double Dot = FVector::DotProduct(Candidate->GetUpVector(), Hit.ImpactNormal);
			if (Dot > BestDot) {
				BestDot = Dot;
				Panel = Candidate;
			}
		}
	}
	// Only the front surface, modules are placed along the panel's up vector
	if (IsValid(Panel) && FVector::DotProduct(Panel->GetUpVector(), Hit.ImpactNormal) > 0.5) return Panel;
	return nullptr;
}

/**
 * Snaps the center of a single screen tile along one axis of a module panel, so that the outer edge of the screen frame
 * lies on the 10 cm module grid and does not stick out of the panel. Panels smaller than the screen get it centered.
 */
static double SnapScreenToPanelAxis(double Position, int PanelCells) {
	constexpr double CellSize = 10.0;
	constexpr double HalfScreenSize = 55.0; // 100 cm tile + 5 cm frame on each side
	const double PanelSize = PanelCells * CellSize;
	if (PanelSize <= HalfScreenSize * 2.0) return PanelSize / 2.0;
	const double Edge = FMath::RoundToDouble((Position - HalfScreenSize) / CellSize) * CellSize;
	return FMath::Clamp(Edge, 0.0, PanelSize - HalfScreenSize * 2.0) + HalfScreenSize;
}

AFINScreenHolo::AFINScreenHolo() {
	PrimaryActorTick.bCanEverTick = true;
	SetActorTickEnabled(true);
}

void AFINScreenHolo::OnConstruction(const FTransform& Transform) {
	Super::OnConstruction(Transform);
	
	ConstructParts();
}

void AFINScreenHolo::Tick(float DeltaSeconds) {
	Super::Tick(DeltaSeconds);

	if ((OldScreenHeight != ScreenHeight || OldScreenWidth != ScreenWidth)) {
		OldScreenHeight = ScreenHeight;
		OldScreenWidth = ScreenWidth;
		
		ConstructParts();
	}
}

void AFINScreenHolo::BeginPlay() {
	Super::BeginPlay();
	
	//RerunConstructionScripts(); TODO: Check if really needed
}

void AFINScreenHolo::EndPlay(const EEndPlayReason::Type EndPlayReason) {
	Super::EndPlay(EndPlayReason);

	SetActorTickEnabled(false);
	
	for (UStaticMeshComponent* Part : Parts) {
		Part->UnregisterComponent();
		Part->SetActive(false);
		Part->DestroyComponent();
	}
	Parts.Empty();
	SetActorHiddenInGame(true);
}

void AFINScreenHolo::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const {
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AFINScreenHolo, ScreenWidth);
	DOREPLIFETIME(AFINScreenHolo, ScreenHeight);
}

bool AFINScreenHolo::DoMultiStepPlacement(bool isInputFromARelease) {
	if (bSnapped) {
		return true;
	} else {
		bSnapped = true;
		return false;
	}
}

int32 AFINScreenHolo::GetBaseCostMultiplier() const {
	return FMath::Abs(ScreenWidth) * FMath::Abs(ScreenHeight);
}

bool AFINScreenHolo::IsValidHitResult(const FHitResult& hitResult) const {
	if (bSnapped) return true;
	// Walls, foundations, ramps, pillars, beams, stairs, walkways, ...
	if (IsValid(Cast<AFGBuildableFactoryBuilding>(hitResult.GetActor()))) return true;
	// Front surface of control panels
	return IsValid(FindModulePanel(hitResult));
}

void AFINScreenHolo::SetHologramLocationAndRotation(const FHitResult& hitResult) {
	if (bSnapped) {
		// Calculate new Screen Size
		FVector PlaneNormal = Normal;
		PlaneNormal.Normalize(0.01);
		FVector PlanePosition = GetActorLocation();
		FVector LineDirection = (hitResult.TraceEnd - hitResult.TraceStart);
		LineDirection.Normalize(0.01);
		FVector LinePosition = hitResult.TraceStart;
		float PlaneDotLine = FVector::DotProduct(PlaneNormal, LineDirection);
		if (PlaneDotLine == 0.0) {
			ScreenHeight = 1;
			ScreenWidth = 1;
		} else {
			double t = (FVector::DotProduct(PlaneNormal, PlanePosition) - FVector::DotProduct(PlaneNormal, LinePosition)) / PlaneDotLine;
			FVector ViewPostion = LinePosition + (LineDirection * t);
			FVector ScreenDiagonal = ViewPostion - PlanePosition;
			FVector TestDiagonal = GetActorRotation().UnrotateVector(ScreenDiagonal);
			ScreenHeight = FMath::Clamp(FMath::RoundToInt((TestDiagonal.Z + (TestDiagonal.Z < 0 ? -100.0 : 100.0)) / 100.0), -10, 10);
			ScreenWidth = FMath::Clamp(FMath::RoundToInt((TestDiagonal.Y + (TestDiagonal.Y < 0 ? -100.0 : 100.0)) / 100.0), -10, 10);
			if (ScreenHeight == 0) ScreenHeight = 1;
			if (ScreenWidth == 0) ScreenWidth = 1;
		}
	} else if (UFINModuleSystemPanel* Panel = FindModulePanel(hitResult)) {
		// Snap to the module grid of the panel surface, so screens line up with the panel, its modules and each other
		const FTransform& PanelTransform = Panel->GetComponentTransform();
		FVector Local = PanelTransform.InverseTransformPosition(hitResult.ImpactPoint);
		Local.X = SnapScreenToPanelAxis(Local.X, Panel->PanelHeight);
		Local.Y = SnapScreenToPanelAxis(Local.Y, Panel->PanelWidth);
		Local.Z = 0.0;
		Normal = Panel->GetUpVector();
		ScreenHeight = 1;
		ScreenWidth = 1;
		const FQuat PanelAxes = Panel->GetComponentQuat();
		FQuat Quat = GetAxesAlignedRotation(Normal, &PanelAxes);
		// Every scroll step turns the screen by 90 degrees to stay on the grid
		const int32 Roll = GetScrollRotateValue() / FMath::Max(GetRotationStep(), 1) * 90;
		FQuat NewQuat = Quat * FRotator(0, 0, Roll).Quaternion();
		SetActorLocationAndRotation(PanelTransform.TransformPosition(Local), NewQuat.Rotator());
	} else {
		Normal = hitResult.ImpactNormal;
		ScreenHeight = 1;
		ScreenWidth = 1;
		FQuat Quat = GetSurfaceAlignedRotation(Normal, hitResult.GetActor());
		FQuat NewQuat = Quat * FRotator(0, 0, GetScrollRotateValue()).Quaternion();
		SetActorLocationAndRotation(hitResult.ImpactPoint, NewQuat.Rotator());
	}
}

AActor* AFINScreenHolo::Construct(TArray<AActor*>& out_children, FNetConstructionID netConstructionID) {
	bSnapped = false;

	return Super::Construct(out_children, netConstructionID);
}

void AFINScreenHolo::CheckValidFloor() {}

void AFINScreenHolo::ConfigureActor(AFGBuildable* inBuildable) const {
	Super::ConfigureActor(inBuildable);
	
	AFINScreen* Screen = Cast<AFINScreen>(inBuildable);
	Screen->ScreenHeight = ScreenHeight;
	Screen->ScreenWidth = ScreenWidth;
}

void AFINScreenHolo::ConstructParts() {
	// Clear Components
	for (UStaticMeshComponent* comp : Parts) {
		comp->UnregisterComponent();
		comp->SetActive(false);
		comp->DestroyComponent();
	}
	Parts.Empty();

	// Create Components
	if (mBuildClass) {
		UStaticMesh* MiddlePartMesh = Cast<AFINScreen>(mBuildClass->GetDefaultObject())->ScreenMiddle;
		UStaticMesh* EdgePartMesh = Cast<AFINScreen>(mBuildClass->GetDefaultObject())->ScreenEdge;
		UStaticMesh* CornerPartMesh = Cast<AFINScreen>(mBuildClass->GetDefaultObject())->ScreenCorner;
		AFINScreen::SpawnComponents(UStaticMeshComponent::StaticClass(), ScreenWidth, ScreenHeight, MiddlePartMesh, EdgePartMesh, CornerPartMesh, this, RootComponent, Parts);
		RootComponent->SetMobility(EComponentMobility::Movable);
		for (UStaticMeshComponent* Part : Parts) {
			Part->SetMobility(EComponentMobility::Movable);
			Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
	}
}
