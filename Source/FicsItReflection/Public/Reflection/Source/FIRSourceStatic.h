#pragma once

#include "CoreMinimal.h"
#include "FIRSource.h"
#include "FIRSourceStatic.generated.h"

/**
 * FNV-1a hash of a string, used to make static registration IDs unique across source files.
 */
constexpr uint32 FIRStaticFileHash(const char* Str) {
	uint32 Hash = 2166136261u;
	for (; *Str; ++Str) {
		Hash = (Hash ^ (uint8)*Str) * 16777619u;
	}
	return Hash;
}

/**
 * Creates an ID for a statically registered function, property or signal.
 * __COUNTER__ alone is only unique within one source file (or unity blob), but a type can be
 * extended in several files (ExtendClass), so the hash of the file name goes into the upper 32 bits.
 */
#define FIR_STATIC_ID() ((((uint64)FIRStaticFileHash(__FILE__)) << 32) | (uint64)(uint32)(__COUNTER__))

struct FICSITREFLECTION_API FFIRStaticFuncParamReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	int ParamType;
	UFIRProperty*(*PropConstructor)(UObject*);
};

struct FICSITREFLECTION_API FFIRStaticFuncReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	bool VarArgs;
	TFunction<void(const FFIRExecutionContext&, TArray<FIRAny>&)> Function;
	int Runtime;
	int FuncType;
	TMap<int, FFIRStaticFuncParamReg> Parameters;
};

struct FICSITREFLECTION_API FFIRStaticPropReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	TFunction<FIRAny(const FFIRExecutionContext&)>Get;
	int Runtime;
	int PropType;
	UFIRProperty*(*PropConstructor)(UObject*);
	TFunction<void(const FFIRExecutionContext&, const FIRAny&)> Set;
};

struct FICSITREFLECTION_API FFIRStaticSignalParamReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	UFIRProperty*(*PropConstructor)(UObject*);
};

struct FICSITREFLECTION_API FFIRStaticSignalReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	bool bIsVarArgs;
	TMap<int, FFIRStaticSignalParamReg> Parameters;
};

struct FICSITREFLECTION_API FFIRStaticClassReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	TMap<uint64, FFIRStaticFuncReg> Functions;
	TMap<uint64, FFIRStaticPropReg> Properties;
	TMap<uint64, FFIRStaticSignalReg> Signals;
};

struct FICSITREFLECTION_API FFIRStaticStructReg {
	FString InternalName;
	FText DisplayName;
	FText Description;
	bool bConstructable;
	TMap<uint64, FFIRStaticFuncReg> Functions;
	TMap<uint64, FFIRStaticPropReg> Properties;

	FFIRStaticStructReg() = default;
	FFIRStaticStructReg(const FString& InternalName, const FText& DisplayName, const FText& Description, bool bConstructable) : InternalName(InternalName), DisplayName(DisplayName), Description(Description), bConstructable(bConstructable) {}
};

UCLASS()
class FICSITREFLECTION_API UFIRSourceStatic : public UFIRSource {
	GENERATED_BODY()
	
	static TMap<UClass*, FFIRStaticClassReg> Classes;
	static TMap<UScriptStruct*, FFIRStaticStructReg> Structs;

	/** Logs a warning if a registration ID is already used by another entry, which would get overwritten. */
	static void WarnDuplicateID(const TCHAR* Kind, const UStruct* Type, uint64 ID, const FString& ExistingName, const FString& NewName);
	
public:
	static void AddClass(UClass* Class, const FFIRStaticClassReg& ClassReg) {
		Classes.FindOrAdd(Class) = ClassReg;
	}
	static void AddStruct(UScriptStruct* Struct, const FFIRStaticStructReg& StructReg) {
		Structs.Add(Struct, StructReg);
	}
	static void AddFunction(UClass* Class, uint64 FuncID, const FFIRStaticFuncReg& FuncReg) {
		FFIRStaticFuncReg& Reg = Classes.Find(Class)->Functions.FindOrAdd(FuncID);
		WarnDuplicateID(TEXT("function"), Class, FuncID, Reg.InternalName, FuncReg.InternalName);
		Reg = FuncReg;
	}
	static void AddFunction(UScriptStruct* Struct, uint64 FuncID, const FFIRStaticFuncReg& FuncReg) {
		FFIRStaticStructReg* StructReg = Structs.Find(Struct);
		if (const FFIRStaticFuncReg* Existing = StructReg->Functions.Find(FuncID)) {
			WarnDuplicateID(TEXT("function"), Struct, FuncID, Existing->InternalName, FuncReg.InternalName);
		}
		FFIRStaticFuncReg& Reg = StructReg->Functions.FindOrAdd(FuncID, FuncReg);
		Reg.InternalName.RemoveFromEnd(TEXT("_0"));
	}
	static void AddFuncParam(UClass* Class, uint64 FuncID, int ParamPos, const FFIRStaticFuncParamReg& ParamReg) {
		Classes.FindOrAdd(Class).Functions.FindOrAdd(FuncID).Parameters.FindOrAdd(ParamPos) = ParamReg;
	}
	static void AddFuncParam(UScriptStruct* Struct, uint64 FuncID, int ParamPos, const FFIRStaticFuncParamReg& ParamReg) {
		Structs.FindOrAdd(Struct).Functions.FindOrAdd(FuncID).Parameters.FindOrAdd(ParamPos) = ParamReg;
	}
	static void AddProp(UClass* Class, uint64 PropID, const FFIRStaticPropReg& PropReg) {
		FFIRStaticPropReg& Reg = Classes.FindOrAdd(Class).Properties.FindOrAdd(PropID);
		WarnDuplicateID(TEXT("property"), Class, PropID, Reg.InternalName, PropReg.InternalName);
		Reg = PropReg;
	}
	static void AddProp(UScriptStruct* Struct, uint64 PropID, const FFIRStaticPropReg& PropReg) {
		FFIRStaticPropReg& Reg = Structs.FindOrAdd(Struct).Properties.FindOrAdd(PropID);
		WarnDuplicateID(TEXT("property"), Struct, PropID, Reg.InternalName, PropReg.InternalName);
		Reg = PropReg;
	}
	static void AddPropSetter(UClass* Class, uint64 PropID, const TFunction<void(const FFIRExecutionContext&, const FIRAny&)>& Set) {
		FFIRStaticPropReg& Reg = Classes.FindOrAdd(Class).Properties.FindOrAdd(PropID);
		Reg.Set = Set;
	}
	static void AddPropSetter(UScriptStruct* Struct, uint64 PropID, const TFunction<void(const FFIRExecutionContext&, const FIRAny&)>& Set) {
		FFIRStaticPropReg& Reg = Structs.FindOrAdd(Struct).Properties.FindOrAdd(PropID);
		Reg.Set = Set;
	}
	static void AddSignal(UClass* Class, uint64 SignalID, const FFIRStaticSignalReg& SignalReg) {
		FFIRStaticSignalReg& Reg = Classes.FindOrAdd(Class).Signals.FindOrAdd(SignalID);
		WarnDuplicateID(TEXT("signal"), Class, SignalID, Reg.InternalName, SignalReg.InternalName);
		Reg = SignalReg;
	}
	static void AddSignalParam(UClass* Class, uint64 SignalID, int ParamPos, const FFIRStaticSignalParamReg& SignalParamReg) {
		Classes.FindOrAdd(Class).Signals.FindOrAdd(SignalID).Parameters.FindOrAdd(ParamPos) = SignalParamReg;
	}

	// Begin UFINReflectionSource
	virtual bool ProvidesRequirements(UClass* Class) const override;
	virtual bool ProvidesRequirements(UScriptStruct* Struct) const override;
	virtual void FillData(FFicsItReflectionModule* Ref, UFIRClass* ToFillClass, UClass* Class) const override;
	virtual void FillData(FFicsItReflectionModule* Ref, UFIRStruct* ToFillStruct, UScriptStruct* Struct) const override;
	// End UFINReflectionSource
};
