#include "FILLogContainer.h"

#include "FGPlayerController.h"
#include "FicsItLogLibrary.h"
#include "TimerManager.h"

UFILLogContainer::UFILLogContainer() {
	SetIsReplicatedByDefault(true);
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UFILLogContainer::BeginPlay() {
	Super::BeginPlay();

	if (!GetOwner()->HasAuthority()) {
		RequestAllEntries();
	}
}

void UFILLogContainer::RequestAllEntries() {
	auto playerController = GetWorld()->GetFirstPlayerController<AFGPlayerController>();
	UFILRCO* RCO = playerController ? playerController->GetRemoteCallObjectOfClass<UFILRCO>() : nullptr;
	if (RCO) {
		RCO->LogRehandleAllEntries(this);
	} else {
		// While joining, the containers can get replicated before the player controller and its remote call objects
		GetWorld()->GetTimerManager().SetTimer(RequestAllEntriesTimer, FTimerDelegate::CreateUObject(this, &UFILLogContainer::RequestAllEntries), 0.5f, false);
	}
}

void UFILLogContainer::TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) {
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!GetOwner()->HasAuthority()) return;

	FScopeLock ScopeLock(&LogEntriesToAddMutex);
	if (!LogEntriesToAdd.IsEmpty()) {
		TArray<FFILEntry> Chunk(LogEntriesToAdd.GetData(), FMath::Min(10, LogEntriesToAdd.Num()));
		LogEntriesToAdd.RemoveAt(0, Chunk.Num());
		Multicast_AddLogEntries(Chunk);
	} else if (bForceEntriesUpdate) {
		bForceEntriesUpdate = false;
		LogEntriesToAdd = LogEntries;
		LogEntries.Empty();
		Multicast_EmptyLog();
	}
}

void UFILLogContainer::PushLogEntry(TEnumAsByte<EFILLogVerbosity> Verbosity, const FString& Content) {
	if (!this) return;
	FScopeLock ScopeLock(&LogEntriesToAddMutex);
	LogEntriesToAdd.Push(FFILEntry(FDateTime::UtcNow(), Verbosity, Content));

	// Only the last MaxLogEntries entries are kept, so older pending entries would get cut off anyway.
	// Trim in batches so a script logging in a loop doesn't fill up the memory.
	if (LogEntriesToAdd.Num() > 2 * MaxLogEntries) {
		LogEntriesToAdd.RemoveAt(0, LogEntriesToAdd.Num() - MaxLogEntries);
	}
}

void UFILLogContainer::EmptyLog() {
	FScopeLock ScopeLock(&LogEntriesToAddMutex);
	LogEntriesToAdd.Empty();
	LogEntries.Empty();
	bForceEntriesUpdate = true;
}

const TArray<FFILEntry>& UFILLogContainer::GetLogEntries() {
	return LogEntries;
}

FString UFILLogContainer::GetLogAsRichText() {
	FString Text;
	for (FFILEntry Entry : LogEntries) {
		FString TimestampText = Entry.Timestamp.ToString();
		FString VerbosityText = Entry.GetVerbosityAsText().ToString();
		Text.Append(FString::Printf(TEXT("<%s>%s [%s] %s</>\n"), *VerbosityText, *TimestampText, *VerbosityText, *Entry.Content));
	}
	return Text;
}

void UFILLogContainer::RehandleAllEntries() {
	bForceEntriesUpdate = true;
}

void UFILLogContainer::Multicast_EmptyLog_Implementation() {
	LogEntries.Empty();
	OnLogEntriesUpdated.Broadcast();
}

void UFILLogContainer::Multicast_AddLogEntries_Implementation(const TArray<FFILEntry>& InLogEntries) {
	LogEntries.Append(InLogEntries);
	if (LogEntries.Num() > MaxLogEntries) LogEntries.RemoveAt(0, LogEntries.Num() - MaxLogEntries);
	OnLogEntriesUpdated.Broadcast();
}
