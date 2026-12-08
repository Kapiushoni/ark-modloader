#include "ArkPlaceholdersCommandlet.h"
#include "AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/Texture2D.h"
#include "Factories/TextureFactory.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogArkPlaceholders, Log, All);

namespace
{
struct FPropStats
{
	int32 Set = 0, Unknown = 0, Failed = 0;
	TMap<FString, int32> UnknownNames;  // property names the stub classes don't have (blueprint variables)
	TMap<FString, int32> FailedNames;
};

bool SetValue(UProperty* Prop, void* Addr, const TSharedPtr<FJsonValue>& V, FPropStats& S);

bool SetEnum(UEnum* Enum, UNumericProperty* Num, void* Addr, const FString& Str)
{
	int64 Value = Enum->GetValueByNameString(Str);
	if (Value == INDEX_NONE)
	{
		int32 Sep = Str.Find(TEXT("::"));
		if (Sep != INDEX_NONE) Value = Enum->GetValueByNameString(Str.Mid(Sep + 2));
	}
	if (Value == INDEX_NONE) return false;
	Num->SetIntPropertyValue(Addr, Value);
	return true;
}

bool SetStruct(UStruct* Struct, void* Addr, const TSharedPtr<FJsonObject>& Obj, FPropStats& S)
{
	bool Any = false;
	for (const auto& Pair : Obj->Values)
	{
		FString Name = Pair.Key;
		int32 Index = 0, Bracket;
		if (Name.FindChar(TEXT('['), Bracket))
		{
			Index = FCString::Atoi(*Name.Mid(Bracket + 1));
			Name = Name.Left(Bracket);
		}
		UProperty* Prop = FindField<UProperty>(Struct, FName(*Name));
		if (!Prop)
		{
			// CUE4Parse writes some fields with other capitalization
			for (TFieldIterator<UProperty> It(Struct); It; ++It)
				if (It->GetName().Equals(Name, ESearchCase::IgnoreCase)) { Prop = *It; break; }
		}
		if (!Prop || Index >= Prop->ArrayDim)
		{
			S.Unknown++;
			S.UnknownNames.FindOrAdd(Struct->GetName() + TEXT(".") + Name)++;
			continue;
		}
		if (SetValue(Prop, Prop->ContainerPtrToValuePtr<void>(Addr, Index), Pair.Value, S))
		{
			S.Set++;
			Any = true;
		}
		else
		{
			S.Failed++;
			S.FailedNames.FindOrAdd(Struct->GetName() + TEXT(".") + Name)++;
		}
	}
	return Any || Obj->Values.Num() == 0;
}

bool SetValue(UProperty* Prop, void* Addr, const TSharedPtr<FJsonValue>& V, FPropStats& S)
{
	if (!V.IsValid()) return false;
	if (UBoolProperty* B = Cast<UBoolProperty>(Prop))
	{
		bool Value;
		if (!V->TryGetBool(Value)) return false;
		B->SetPropertyValue(Addr, Value);
		return true;
	}
	if (UEnumProperty* E = Cast<UEnumProperty>(Prop))
	{
		FString Str;
		if (V->TryGetString(Str)) return SetEnum(E->GetEnum(), E->GetUnderlyingProperty(), Addr, Str);
		double N;
		if (!V->TryGetNumber(N)) return false;
		E->GetUnderlyingProperty()->SetIntPropertyValue(Addr, (int64)N);
		return true;
	}
	if (UNumericProperty* Num = Cast<UNumericProperty>(Prop))
	{
		FString Str;
		if (Num->GetIntPropertyEnum() && V->Type == EJson::String && V->TryGetString(Str))
			return SetEnum(Num->GetIntPropertyEnum(), Num, Addr, Str);
		double N;
		if (!V->TryGetNumber(N)) return false;
		if (Num->IsFloatingPoint()) Num->SetFloatingPointPropertyValue(Addr, N);
		else Num->SetIntPropertyValue(Addr, (int64)N);
		return true;
	}
	if (UTextProperty* T = Cast<UTextProperty>(Prop))
	{
		FString Str;
		if (!V->TryGetString(Str)) return false;
		T->SetPropertyValue(Addr, FText::FromString(Str));
		return true;
	}
	if (UStrProperty* Str = Cast<UStrProperty>(Prop))
	{
		FString Value;
		if (!V->TryGetString(Value)) return false;
		Str->SetPropertyValue(Addr, Value);
		return true;
	}
	if (UNameProperty* N = Cast<UNameProperty>(Prop))
	{
		FString Value;
		if (!V->TryGetString(Value)) return false;
		N->SetPropertyValue(Addr, FName(*Value));
		return true;
	}
	if (UObjectPropertyBase* O = Cast<UObjectPropertyBase>(Prop))
	{
		if (V->IsNull())
		{
			O->SetObjectPropertyValue(Addr, nullptr);
			return true;
		}
		FString Path;
		if (!V->TryGetString(Path)) return false;
		UObject* Obj = StaticLoadObject(UObject::StaticClass(), nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Obj && Obj->IsA(O->PropertyClass))
		{
			if (UClassProperty* C = Cast<UClassProperty>(O))
				if (!Cast<UClass>(Obj) || !Cast<UClass>(Obj)->IsChildOf(C->MetaClass)) return false;
			O->SetObjectPropertyValue(Addr, Obj);
			return true;
		}
		// not in the editor project (a sound, a mesh...): soft references can still keep the path
		if (!Obj && !Cast<UObjectProperty>(O) && !Cast<UClassProperty>(O))
			return O->ImportText(*Path, Addr, PPF_None, nullptr) != nullptr;
		return false;
	}
	if (UStructProperty* St = Cast<UStructProperty>(Prop))
	{
		const TSharedPtr<FJsonObject>* Obj;
		if (V->TryGetObject(Obj)) return SetStruct(St->Struct, Addr, *Obj, S);
		FString Str;
		if (V->TryGetString(Str)) return St->ImportText(*Str, Addr, PPF_None, nullptr) != nullptr;
		return false;
	}
	if (UArrayProperty* A = Cast<UArrayProperty>(Prop))
	{
		const TArray<TSharedPtr<FJsonValue>>* Items;
		if (!V->TryGetArray(Items)) return false;
		FScriptArrayHelper Helper(A, Addr);
		Helper.Resize(Items->Num());
		bool Ok = true;
		for (int32 i = 0; i < Items->Num(); i++)
			Ok &= SetValue(A->Inner, Helper.GetRawPtr(i), (*Items)[i], S);
		return Ok;
	}
	return false;
}

// Counts errors logged while a package is saved.
struct FErrorCounter : public FOutputDevice
{
	int32 Errors = 0;
	virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
	{
		if (Verbosity <= ELogVerbosity::Error) Errors++;
	}
};
FErrorCounter GSaveErrors;
int32 GResaved = 0;

bool SaveOnce(UPackage* Pkg, UObject* Asset)
{
	FString File = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
	Pkg->MarkPackageDirty();
	return UPackage::SavePackage(Pkg, Asset, RF_Public | RF_Standalone, *File, GError, nullptr, false, true, SAVE_NoError);
}

// In a long run UE 4.17 sometimes writes a package with a name missing from its name map
// ("Ensure condition failed: Save != INDEX_NONE", then "Bad name index" on load). The second save is right.
bool Save(UPackage* Pkg, UObject* Asset)
{
	GSaveErrors.Errors = 0;
	bool Ok = SaveOnce(Pkg, Asset);
	if (GSaveErrors.Errors > 0)
	{
		UE_LOG(LogArkPlaceholders, Display, TEXT("%s: errors while saving, saving again"), *Pkg->GetName());
		GResaved++;
		GSaveErrors.Errors = 0;
		Ok = SaveOnce(Pkg, Asset);
		if (GSaveErrors.Errors > 0)
			UE_LOG(LogArkPlaceholders, Warning, TEXT("%s: still errors on the second save"), *Pkg->GetName());
	}
	return Ok;
}

bool Exists(const FString& LongName)
{
	return FPackageName::DoesPackageExist(LongName);
}

FString AssetName(const FString& LongName)
{
	return FPackageName::GetLongPackageAssetName(LongName);
}
}

UArkPlaceholdersCommandlet::UArkPlaceholdersCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 UArkPlaceholdersCommandlet::Main(const FString& Params)
{
	FString ManifestPath;
	if (!FParse::Value(*Params, TEXT("manifest="), ManifestPath))
	{
		UE_LOG(LogArkPlaceholders, Error, TEXT("usage: -run=ArkPlaceholders -manifest=<placeholders.json> [-force]"));
		return 1;
	}
	const bool bForce = FParse::Param(*Params, TEXT("force"));
	// -mods: the manifest describes a mod's own blueprints (tests): /Game/Mods is allowed then
	const bool bMods = FParse::Param(*Params, TEXT("mods"));
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Text, *ManifestPath) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogArkPlaceholders, Error, TEXT("can't read %s"), *ManifestPath);
		return 1;
	}

	GLog->AddOutputDevice(&GSaveErrors);

	// 1. textures
	UTextureFactory* Factory = NewObject<UTextureFactory>();
	Factory->AddToRoot();
	Factory->SuppressImportOverwriteDialog();
	int32 TexMade = 0, TexKept = 0, TexFailed = 0;
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("textures")))
	{
		const TSharedPtr<FJsonObject>& T = V->AsObject();
		FString Path = T->GetStringField(TEXT("path")), Png = T->GetStringField(TEXT("png"));
		if (Path.StartsWith(TEXT("/Game/Mods/"))) continue;
		if (Exists(Path) && !bForce) { TexKept++; continue; }
		TArray<uint8> Data;
		if (!FFileHelper::LoadFileToArray(Data, *Png)) { TexFailed++; continue; }
		UPackage* Pkg = CreatePackage(nullptr, *Path);
		const uint8* Ptr = Data.GetData();
		UTexture2D* Tex = Cast<UTexture2D>(Factory->FactoryCreateBinary(UTexture2D::StaticClass(), Pkg, FName(*AssetName(Path)),
			RF_Public | RF_Standalone, nullptr, TEXT("png"), Ptr, Ptr + Data.Num(), GWarn));
		if (!Tex) { TexFailed++; continue; }
		Tex->LODGroup = TEXTUREGROUP_UI;
		Tex->CompressionSettings = TC_EditorIcon;
		Tex->PostEditChange();
		FAssetRegistryModule::AssetCreated(Tex);
		if (Save(Pkg, Tex)) TexMade++; else TexFailed++;
	}
	Factory->RemoveFromRoot();
	UE_LOG(LogArkPlaceholders, Display, TEXT("textures: %d made, %d already there, %d failed"), TexMade, TexKept, TexFailed);

	// 2. blueprints, parents first (the manifest is ordered)
	struct FMade { UBlueprint* BP; TSharedPtr<FJsonObject> Props; };
	TArray<FMade> Made;
	int32 BPKept = 0, BPFailed = 0;
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("classes")))
	{
		const TSharedPtr<FJsonObject>& C = V->AsObject();
		FString Path = C->GetStringField(TEXT("path")), Parent = C->GetStringField(TEXT("parent"));
		if (Path.StartsWith(TEXT("/Game/Mods/")) != bMods) continue;
		FString Name = AssetName(Path);
		UBlueprint* BP = nullptr;
		if (Exists(Path))
		{
			BP = LoadObject<UBlueprint>(nullptr, *(Path + TEXT(".") + Name), nullptr, LOAD_NoWarn);
			if (!BP) { BPFailed++; UE_LOG(LogArkPlaceholders, Warning, TEXT("%s exists and is not a blueprint"), *Path); continue; }
			if (!bForce) { BPKept++; continue; }
		}
		else
		{
			UClass* ParentClass = LoadObject<UClass>(nullptr, *Parent, nullptr, LOAD_NoWarn | LOAD_Quiet);
			if (!ParentClass)
			{
				BPFailed++;
				UE_LOG(LogArkPlaceholders, Warning, TEXT("%s: no parent %s"), *Path, *Parent);
				continue;
			}
			UPackage* Pkg = CreatePackage(nullptr, *Path);
			BP = FKismetEditorUtilities::CreateBlueprint(ParentClass, Pkg, FName(*Name), BPTYPE_Normal,
				UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), FName(TEXT("ArkPlaceholders")));
			if (!BP || !BP->GeneratedClass) { BPFailed++; continue; }
			FAssetRegistryModule::AssetCreated(BP);
		}
		Made.Add({BP, C->GetObjectField(TEXT("props"))});
	}

	// 3. class defaults, once every class exists (they point at each other)
	FPropStats S;
	for (const FMade& M : Made)
		SetStruct(M.BP->GeneratedClass, M.BP->GeneratedClass->GetDefaultObject(), M.Props, S);
	int32 BPMade = 0;
	for (const FMade& M : Made)
		if (Save(M.BP->GetOutermost(), M.BP)) BPMade++; else BPFailed++;

	GLog->RemoveOutputDevice(&GSaveErrors);
	UE_LOG(LogArkPlaceholders, Display, TEXT("blueprints: %d saved, %d already there, %d failed"), BPMade, BPKept, BPFailed);
	if (GResaved) UE_LOG(LogArkPlaceholders, Display, TEXT("saved twice (engine errors on the first save): %d"), GResaved);
	UE_LOG(LogArkPlaceholders, Display, TEXT("defaults: %d set, %d not in the classes, %d not converted"), S.Set, S.Unknown, S.Failed);
	auto Top = [](TMap<FString, int32>& Map, const TCHAR* What)
	{
		Map.ValueSort([](int32 A, int32 B) { return A > B; });
		int32 n = 0;
		for (const auto& P : Map)
		{
			if (n++ == 25) break;
			UE_LOG(LogArkPlaceholders, Display, TEXT("  %s %s x%d"), What, *P.Key, P.Value);
		}
	};
	Top(S.UnknownNames, TEXT("missing"));
	Top(S.FailedNames, TEXT("not converted"));
	return BPFailed + TexFailed > 0 && BPMade + TexMade == 0 ? 1 : 0;
}
