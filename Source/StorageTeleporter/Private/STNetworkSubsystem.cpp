#include "STNetworkSubsystem.h"

#include "Buildables/FGBuildableFactory.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGFactoryConnectionComponent.h"
#include "FGPlayerController.h"
#include "FGPowerInfoComponent.h"
#include "Net/UnrealNetwork.h"
#include "Subsystem/SubsystemActorManager.h"
#include "TimerManager.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogSTNetwork, Log, All);

namespace
{
	UObject* ReadObjProp(UObject* Owner, const TCHAR* PropName)
	{
		if (!IsValid(Owner)) return nullptr;
		if (FObjectPropertyBase* Prop = FindFProperty<FObjectPropertyBase>(Owner->GetClass(), PropName))
		{
			return Prop->GetObjectPropertyValue_InContainer(Owner);
		}
		return nullptr;
	}

	bool ReadBoolProp(const UObject* Owner, const TCHAR* PropName, bool DefaultVal = false)
	{
		if (!IsValid(Owner)) return DefaultVal;
		if (FBoolProperty* Prop = FindFProperty<FBoolProperty>(Owner->GetClass(), PropName))
		{
			return Prop->GetPropertyValue_InContainer(Owner);
		}
		return DefaultVal;
	}

	void WriteBoolProp(UObject* Owner, const TCHAR* PropName, bool Value)
	{
		if (!IsValid(Owner)) return;
		if (FBoolProperty* Prop = FindFProperty<FBoolProperty>(Owner->GetClass(), PropName))
		{
			Prop->SetPropertyValue_InContainer(Owner, Value);
		}
	}

	FString ReadStrProp(const UObject* Owner, const TCHAR* PropName, const FString& DefaultVal = FString())
	{
		if (!IsValid(Owner)) return DefaultVal;
		if (FStrProperty* Prop = FindFProperty<FStrProperty>(Owner->GetClass(), PropName))
		{
			return Prop->GetPropertyValue_InContainer(Owner);
		}
		return DefaultVal;
	}

	void WriteStrProp(UObject* Owner, const TCHAR* PropName, const FString& Value)
	{
		if (!IsValid(Owner)) return;
		if (FStrProperty* Prop = FindFProperty<FStrProperty>(Owner->GetClass(), PropName))
		{
			Prop->SetPropertyValue_InContainer(Owner, Value);
		}
	}

	void WriteFloatOrDoubleProp(UObject* Owner, const TCHAR* PropName, float Value)
	{
		if (!IsValid(Owner)) return;
		if (FFloatProperty* FProp = FindFProperty<FFloatProperty>(Owner->GetClass(), PropName))
		{
			FProp->SetPropertyValue_InContainer(Owner, Value);
		}
		else if (FDoubleProperty* DProp = FindFProperty<FDoubleProperty>(Owner->GetClass(), PropName))
		{
			DProp->SetPropertyValue_InContainer(Owner, static_cast<double>(Value));
		}
	}

	void WriteIntProp(UObject* Owner, const TCHAR* PropName, int32 Value)
	{
		if (!IsValid(Owner)) return;
		if (FIntProperty* IProp = FindFProperty<FIntProperty>(Owner->GetClass(), PropName))
		{
			IProp->SetPropertyValue_InContainer(Owner, Value);
		}
	}

	bool InvokeAddTeleporterId(UObject* BPSubsystem, UObject* TeleporterInfo, const FString& StorageId)
	{
		UFunction* Fn = BPSubsystem ? BPSubsystem->FindFunction(TEXT("AddTeleporterID")) : nullptr;
		if (!Fn || !IsValid(TeleporterInfo)) return false;

		FStructOnScope Params(Fn);
		uint8* Mem = Params.GetStructMemory();
		bool bSetInfo = false;
		bool bSetId = false;
		for (TFieldIterator<FProperty> It(Fn); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			FProperty* Prop = *It;
			if (Prop->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm)) continue;
			if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
			{
				ObjProp->SetObjectPropertyValue_InContainer(Mem, TeleporterInfo);
				bSetInfo = true;
			}
			else if (FStrProperty* StrProp = CastField<FStrProperty>(Prop))
			{
				StrProp->SetPropertyValue_InContainer(Mem, StorageId);
				bSetId = true;
			}
		}
		if (!bSetInfo || !bSetId) return false;
		BPSubsystem->ProcessEvent(Fn, Mem);
		return true;
	}
}

ASTNetworkSubsystem::ASTNetworkSubsystem()
{
	ReplicationPolicy = ESubsystemReplicationPolicy::SpawnOnServer_Replicate;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(4.0f);
}

ASTNetworkSubsystem* ASTNetworkSubsystem::Get(const UObject* WorldContext)
{
	if (!GEngine || !IsValid(WorldContext)) return nullptr;
	UWorld* World = GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull);
	if (!World) return nullptr;
	USubsystemActorManager* Manager = World->GetSubsystem<USubsystemActorManager>();
	if (!Manager) return nullptr;
	return Manager->GetSubsystemActor<ASTNetworkSubsystem>();
}

FString ASTNetworkSubsystem::SanitizeChannelName(const FString& RawName)
{
	FString Clean = RawName.TrimStartAndEnd();
	Clean.ReplaceInline(TEXT("\r"), TEXT(""));
	Clean.ReplaceInline(TEXT("\n"), TEXT(""));
	if (Clean.Len() > 48)
	{
		Clean.LeftInline(48);
	}
	return Clean.IsEmpty() ? TEXT("Default") : Clean;
}

float ASTNetworkSubsystem::ComputeTeleporterPowerMW(float DistanceMeters, bool bSwitchedOn)
{
	if (!bSwitchedOn)
	{
		return 0.0f;
	}
	const float ClampedDist = FMath::Max(0.0f, DistanceMeters);
	return TeleporterBasePowerMW + (ClampedDist / 100.0f) * TeleporterPowerPer100mMW;
}

void ASTNetworkSubsystem::BeginPlay()
{
	Super::BeginPlay();
	EnsureCachedClasses();

	if (HasAuthority())
	{
		SyncServerState();
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(
				SyncTimerHandle,
				this,
				&ASTNetworkSubsystem::SyncServerState,
				1.0f,
				true);
		}
	}
}

void ASTNetworkSubsystem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(SyncTimerHandle);
	}
	Super::EndPlay(EndPlayReason);
}

void ASTNetworkSubsystem::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASTNetworkSubsystem, ReplicatedChannels);
	DOREPLIFETIME(ASTNetworkSubsystem, ReplicatedTeleporters);
	DOREPLIFETIME(ASTNetworkSubsystem, TotalHubPowerMW);
	DOREPLIFETIME(ASTNetworkSubsystem, HubLocation);
	DOREPLIFETIME(ASTNetworkSubsystem, bHasHub);
	DOREPLIFETIME(ASTNetworkSubsystem, bHubHasPower);
}

void ASTNetworkSubsystem::OnRep_StateChanged()
{
	++StateRevision;
}

void ASTNetworkSubsystem::EnsureCachedClasses()
{
	if (!CachedSTSubsystemClass)
	{
		CachedSTSubsystemClass = LoadClass<AModSubsystem>(nullptr, TEXT("/StorageTeleporter/STSubsystem.STSubsystem_C"));
	}
	if (!CachedHubClass)
	{
		CachedHubClass = LoadClass<AActor>(nullptr, TEXT("/StorageTeleporter/Buildables/Hub/Build_STHub.Build_STHub_C"));
	}
	if (!CachedTeleporterClass)
	{
		CachedTeleporterClass = LoadClass<AActor>(nullptr, TEXT("/StorageTeleporter/Buildables/ItemTeleporter/ItemTeleporter_Build.ItemTeleporter_Build_C"));
	}
	if (!CachedTeleporterInfoClass)
	{
		CachedTeleporterInfoClass = LoadClass<UObject>(nullptr, TEXT("/StorageTeleporter/TeleporterInfo.TeleporterInfo_C"));
	}
}

AActor* ASTNetworkSubsystem::FindBPSubsystem(UWorld* World) const
{
	if (!World || !CachedSTSubsystemClass) return nullptr;
	if (USubsystemActorManager* Manager = World->GetSubsystem<USubsystemActorManager>())
	{
		if (AModSubsystem* Sub = Manager->K2_GetSubsystemActor(CachedSTSubsystemClass))
		{
			return Sub;
		}
	}
	for (TActorIterator<AActor> It(World, CachedSTSubsystemClass); It; ++It)
	{
		if (IsValid(*It)) return *It;
	}
	return nullptr;
}

AActor* ASTNetworkSubsystem::FindPrimaryHub(UWorld* World) const
{
	if (!World || !CachedHubClass) return nullptr;
	AActor* Fallback = nullptr;
	for (TActorIterator<AActor> It(World, CachedHubClass); It; ++It)
	{
		AActor* Hub = *It;
		if (!IsValid(Hub)) continue;
		if (!Fallback) Fallback = Hub;
		if (ReadBoolProp(Hub, TEXT("isMainHub"), true))
		{
			return Hub;
		}
	}
	return Fallback;
}

void ASTNetworkSubsystem::CollectTeleporters(UWorld* World, TArray<AActor*>& OutTeleporters) const
{
	OutTeleporters.Reset();
	if (!World || !CachedTeleporterClass) return;
	for (TActorIterator<AActor> It(World, CachedTeleporterClass); It; ++It)
	{
		if (IsValid(*It))
		{
			OutTeleporters.Add(*It);
		}
	}
}

UObject* ASTNetworkSubsystem::ReadTeleporterInfo(AActor* Teleporter)
{
	if (!IsValid(Teleporter)) return nullptr;
	if (UObject* Info = ReadObjProp(Teleporter, TEXT("TeleporterInfo")))
	{
		return Info;
	}
	for (TFieldIterator<FObjectPropertyBase> It(Teleporter->GetClass()); It; ++It)
	{
		FObjectPropertyBase* Prop = *It;
		if (Prop->PropertyClass && Prop->PropertyClass->GetName().Equals(TEXT("TeleporterInfo_C")))
		{
			if (UObject* Val = Prop->GetObjectPropertyValue_InContainer(Teleporter))
			{
				return Val;
			}
		}
	}
	return nullptr;
}

UObject* ASTNetworkSubsystem::EnsureTeleporterInfo(AActor* BPSubsystem, AActor* Teleporter)
{
	if (UObject* Existing = ReadTeleporterInfo(Teleporter))
	{
		return Existing;
	}
	if (!CachedTeleporterInfoClass || !IsValid(BPSubsystem) || !IsValid(Teleporter))
	{
		return nullptr;
	}

	UObject* Info = NewObject<UObject>(BPSubsystem, CachedTeleporterInfoClass);
	UFunction* SetInfo = Info ? Info->FindFunction(TEXT("SetInfo")) : nullptr;
	if (!SetInfo) return nullptr;

	FStructOnScope Params(SetInfo);
	uint8* Mem = Params.GetStructMemory();
	for (TFieldIterator<FProperty> It(SetInfo); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		FProperty* Prop = *It;
		if (Prop->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm)) continue;

		if (FStructProperty* StructProp = CastField<FStructProperty>(Prop))
		{
			if (StructProp->Struct == TBaseStructure<FVector>::Get())
			{
				*StructProp->ContainerPtrToValuePtr<FVector>(Mem) = Teleporter->GetActorLocation();
			}
		}
		else if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
		{
			UObject* Val = nullptr;
			if (Prop->GetName().Contains(TEXT("Teleporter"), ESearchCase::IgnoreCase))
			{
				Val = Teleporter;
			}
			else if (Prop->GetName().Contains(TEXT("Input"), ESearchCase::IgnoreCase))
			{
				Val = ReadObjProp(Teleporter, TEXT("InputConnection"));
				if (!Val) Val = ReadObjProp(Teleporter, TEXT("In"));
			}
			else if (Prop->GetName().Contains(TEXT("Output"), ESearchCase::IgnoreCase))
			{
				Val = ReadObjProp(Teleporter, TEXT("OutputConnection"));
				if (!Val) Val = ReadObjProp(Teleporter, TEXT("Out"));
			}
			ObjProp->SetObjectPropertyValue_InContainer(Mem, Val);
		}
	}

	Info->ProcessEvent(SetInfo, Mem);
	if (FObjectPropertyBase* InfoProp = FindFProperty<FObjectPropertyBase>(Teleporter->GetClass(), TEXT("TeleporterInfo")))
	{
		InfoProp->SetObjectPropertyValue_InContainer(Teleporter, Info);
	}
	return Info;
}

void ASTNetworkSubsystem::CleanAndSyncStorageDataMap(
	AActor* BPSubsystem,
	const TArray<AActor*>& Teleporters,
	const TMap<AActor*, UObject*>& TeleporterInfos)
{
	if (!IsValid(BPSubsystem)) return;
	FMapProperty* MapProp = FindFProperty<FMapProperty>(BPSubsystem->GetClass(), TEXT("StorageDataMap"));
	if (!MapProp) return;

	FStrProperty* KeyProp = CastField<FStrProperty>(MapProp->KeyProp);
	FStructProperty* ValProp = CastField<FStructProperty>(MapProp->ValueProp);
	if (!KeyProp || !ValProp) return;

	FArrayProperty* InfoArrProp = nullptr;
	for (TFieldIterator<FArrayProperty> It(ValProp->Struct); It; ++It)
	{
		if (CastField<FObjectPropertyBase>((*It)->Inner))
		{
			InfoArrProp = *It;
			break;
		}
	}
	if (!InfoArrProp) return;
	FObjectPropertyBase* InnerObjProp = CastFieldChecked<FObjectPropertyBase>(InfoArrProp->Inner);

	// Build desired Info -> Channel lookup for all live teleporters
	TMap<UObject*, FString> DesiredChannelByInfo;
	for (AActor* TP : Teleporters)
	{
		if (UObject* const* InfoPtr = TeleporterInfos.Find(TP))
		{
			if (IsValid(*InfoPtr))
			{
				const FString Channel = SanitizeChannelName(ReadStrProp(TP, TEXT("StorageID"), TEXT("Default")));
				DesiredChannelByInfo.Add(*InfoPtr, Channel);
			}
		}
	}

	// 1. Prune dead/invalid pointers and entries sitting under stale/wrong channel keys
	FScriptMapHelper MapHelper(MapProp, MapProp->ContainerPtrToValuePtr<void>(BPSubsystem));
	TArray<int32> EmptyMapIndices;
	TSet<UObject*> AlreadyPlacedCorrectly;

	for (int32 Idx = 0; Idx < MapHelper.GetMaxIndex(); ++Idx)
	{
		if (!MapHelper.IsValidIndex(Idx)) continue;
		const FString KeyChannel = KeyProp->GetPropertyValue(MapHelper.GetKeyPtr(Idx));
		void* ArrAddr = InfoArrProp->ContainerPtrToValuePtr<void>(MapHelper.GetValuePtr(Idx));
		FScriptArrayHelper ArrHelper(InfoArrProp, ArrAddr);

		for (int32 j = ArrHelper.Num() - 1; j >= 0; --j)
		{
			UObject* Obj = InnerObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(j));
			const FString* WantedChannel = IsValid(Obj) ? DesiredChannelByInfo.Find(Obj) : nullptr;
			if (!WantedChannel || *WantedChannel != KeyChannel)
			{
				ArrHelper.RemoveValues(j, 1);
			}
			else if (AlreadyPlacedCorrectly.Contains(Obj))
			{
				// Remove duplicate pointer in same channel
				ArrHelper.RemoveValues(j, 1);
			}
			else
			{
				AlreadyPlacedCorrectly.Add(Obj);
			}
		}

		if (ArrHelper.Num() == 0)
		{
			EmptyMapIndices.Add(Idx);
		}
	}

	for (int32 Idx : EmptyMapIndices)
	{
		if (MapHelper.IsValidIndex(Idx))
		{
			MapHelper.RemoveAt(Idx);
		}
	}

	// 2. Add any teleporter missing from its desired channel key
	for (const TPair<UObject*, FString>& Pair : DesiredChannelByInfo)
	{
		if (!AlreadyPlacedCorrectly.Contains(Pair.Key))
		{
			InvokeAddTeleporterId(BPSubsystem, Pair.Key, Pair.Value);
		}
	}
}

void ASTNetworkSubsystem::ApplyHubPowerConsumption(AActor* Hub, float TargetMW, int32 TeleporterCount)
{
	if (!IsValid(Hub)) return;

	if (AFGBuildableFactory* HubFactory = Cast<AFGBuildableFactory>(Hub))
	{
		if (UFGPowerInfoComponent* PowerInfo = HubFactory->GetPowerInfo())
		{
			if (!FMath::IsNearlyEqual(PowerInfo->GetTargetConsumption(), TargetMW, 0.05f))
			{
				PowerInfo->SetTargetConsumption(TargetMW);
			}
		}
	}

	// Keep Blueprint display properties in sync with real power draw
	WriteFloatOrDoubleProp(Hub, TEXT("mPowerConsumption"), TargetMW);
	WriteFloatOrDoubleProp(Hub, TEXT("lastPowerConsumption"), TargetMW);
	WriteFloatOrDoubleProp(Hub, TEXT("nextPowerConsumption"), TargetMW);
	WriteIntProp(Hub, TEXT("curCount"), TeleporterCount);
}

void ASTNetworkSubsystem::SyncServerState()
{
	if (!HasAuthority()) return;
	UWorld* World = GetWorld();
	if (!World) return;

	EnsureCachedClasses();
	AActor* BPSubsystem = FindBPSubsystem(World);
	AActor* Hub = FindPrimaryHub(World);

	if (BPSubsystem && Hub)
	{
		if (FObjectPropertyBase* HubProp = FindFProperty<FObjectPropertyBase>(BPSubsystem->GetClass(), TEXT("HUB")))
		{
			if (HubProp->GetObjectPropertyValue_InContainer(BPSubsystem) != Hub)
			{
				HubProp->SetObjectPropertyValue_InContainer(BPSubsystem, Hub);
			}
		}
	}

	TArray<AActor*> Teleporters;
	CollectTeleporters(World, Teleporters);

	// Ensure every teleporter has a sanitized StorageID and valid TeleporterInfo
	TMap<AActor*, UObject*> TeleporterInfos;
	if (BPSubsystem)
	{
		for (AActor* TP : Teleporters)
		{
			const FString RawId = ReadStrProp(TP, TEXT("StorageID"), TEXT("Default"));
			const FString CleanId = SanitizeChannelName(RawId);
			if (CleanId != RawId)
			{
				WriteStrProp(TP, TEXT("StorageID"), CleanId);
				TP->ForceNetUpdate();
			}
			if (UObject* Info = EnsureTeleporterInfo(BPSubsystem, TP))
			{
				TeleporterInfos.Add(TP, Info);
			}
		}
		CleanAndSyncStorageDataMap(BPSubsystem, Teleporters, TeleporterInfos);
	}

	// Build replicated teleporter & channel arrays + compute distance-scaled Hub power
	const bool bNewHasHub = IsValid(Hub);
	const FVector NewHubLoc = bNewHasHub ? Hub->GetActorLocation() : FVector::ZeroVector;
	const AFGBuildableFactory* HubFactory = Cast<AFGBuildableFactory>(Hub);
	const bool bNewHubPowered = HubFactory ? HubFactory->HasPower() : false;

	TSet<FString> ChannelSet = CustomChannels;
	TArray<FSTTeleporterEntry> NewEntries;
	NewEntries.Reserve(Teleporters.Num());

	float NewTotalPowerMW = bNewHasHub ? HubBasePowerMW : 0.0f;

	for (AActor* TP : Teleporters)
	{
		const FString Channel = SanitizeChannelName(ReadStrProp(TP, TEXT("StorageID"), TEXT("Default")));
		const bool bOn = ReadBoolProp(TP, TEXT("isSwitchedOn"), true);
		const FVector TPLoc = TP->GetActorLocation();
		const float DistMeters = bNewHasHub ? (FVector::Dist(NewHubLoc, TPLoc) / 100.0f) : 0.0f;
		const float PowerMW = ComputeTeleporterPowerMW(DistMeters, bOn);

		ChannelSet.Add(Channel);
		NewTotalPowerMW += PowerMW;

		FSTTeleporterEntry Entry;
		Entry.ActorPath = TP->GetPathName();
		Entry.Channel = Channel;
		Entry.Location = TPLoc;
		Entry.DistanceMeters = DistMeters;
		Entry.PowerMW = PowerMW;
		Entry.bSwitchedOn = bOn;
		NewEntries.Add(MoveTemp(Entry));
	}

	if (ChannelSet.IsEmpty())
	{
		ChannelSet.Add(TEXT("Default"));
	}

	TArray<FString> NewChannels = ChannelSet.Array();
	NewChannels.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::IgnoreCase) < 0; });

	NewEntries.Sort([](const FSTTeleporterEntry& A, const FSTTeleporterEntry& B) { return A.ActorPath < B.ActorPath; });

	// Apply distance-scaled power to the central Hub (no distance limit!)
	if (bNewHasHub)
	{
		ApplyHubPowerConsumption(Hub, NewTotalPowerMW, Teleporters.Num());
	}

	const bool bChanged = (NewChannels != ReplicatedChannels)
		|| (NewEntries != ReplicatedTeleporters)
		|| !FMath::IsNearlyEqual(NewTotalPowerMW, TotalHubPowerMW, 0.05f)
		|| !NewHubLoc.Equals(HubLocation, 1.0f)
		|| (bNewHasHub != bHasHub)
		|| (bNewHubPowered != bHubHasPower);

	if (bChanged)
	{
		ReplicatedChannels = MoveTemp(NewChannels);
		ReplicatedTeleporters = MoveTemp(NewEntries);
		TotalHubPowerMW = NewTotalPowerMW;
		HubLocation = NewHubLoc;
		bHasHub = bNewHasHub;
		bHubHasPower = bNewHubPowered;
		++StateRevision;
		ForceNetUpdate();
	}
}

void ASTNetworkSubsystem::ServerSetTeleporterChannel(AActor* Teleporter, const FString& NewChannel)
{
	if (!HasAuthority() || !IsValid(Teleporter)) return;
	const FString Clean = SanitizeChannelName(NewChannel);
	WriteStrProp(Teleporter, TEXT("StorageID"), Clean);
	Teleporter->ForceNetUpdate();
	CustomChannels.Add(Clean);
	SyncServerState();
	UE_LOG(LogSTNetwork, Log, TEXT("Teleporter '%s' channel set to '%s'."), *Teleporter->GetName(), *Clean);
}

void ASTNetworkSubsystem::ServerCreateChannel(const FString& ChannelName)
{
	if (!HasAuthority()) return;
	const FString Clean = SanitizeChannelName(ChannelName);
	CustomChannels.Add(Clean);
	SyncServerState();
	UE_LOG(LogSTNetwork, Log, TEXT("Channel '%s' created."), *Clean);
}

void ASTNetworkSubsystem::ServerRenameChannel(const FString& OldChannel, const FString& NewChannel)
{
	if (!HasAuthority()) return;
	const FString CleanOld = SanitizeChannelName(OldChannel);
	const FString CleanNew = SanitizeChannelName(NewChannel);
	if (CleanOld == CleanNew) return;

	CustomChannels.Remove(CleanOld);
	CustomChannels.Add(CleanNew);

	if (UWorld* World = GetWorld())
	{
		EnsureCachedClasses();
		TArray<AActor*> Teleporters;
		CollectTeleporters(World, Teleporters);
		for (AActor* TP : Teleporters)
		{
			if (SanitizeChannelName(ReadStrProp(TP, TEXT("StorageID"), TEXT("Default"))) == CleanOld)
			{
				WriteStrProp(TP, TEXT("StorageID"), CleanNew);
				TP->ForceNetUpdate();
			}
		}
	}

	SyncServerState();
	UE_LOG(LogSTNetwork, Log, TEXT("Channel renamed '%s' -> '%s'."), *CleanOld, *CleanNew);
}

void ASTNetworkSubsystem::ServerDeleteChannel(const FString& ChannelName)
{
	if (!HasAuthority()) return;
	const FString Clean = SanitizeChannelName(ChannelName);
	CustomChannels.Remove(Clean);

	if (UWorld* World = GetWorld())
	{
		EnsureCachedClasses();
		TArray<AActor*> Teleporters;
		CollectTeleporters(World, Teleporters);
		for (AActor* TP : Teleporters)
		{
			if (SanitizeChannelName(ReadStrProp(TP, TEXT("StorageID"), TEXT("Default"))) == Clean)
			{
				WriteStrProp(TP, TEXT("StorageID"), TEXT("Default"));
				TP->ForceNetUpdate();
			}
		}
	}

	SyncServerState();
	UE_LOG(LogSTNetwork, Log, TEXT("Channel '%s' deleted (teleporters moved to Default)."), *Clean);
}

void ASTNetworkSubsystem::ServerSetTeleporterSwitchedOn(AActor* Teleporter, bool bSwitchedOn)
{
	if (!HasAuthority() || !IsValid(Teleporter)) return;
	WriteBoolProp(Teleporter, TEXT("isSwitchedOn"), bSwitchedOn);
	Teleporter->ForceNetUpdate();
	SyncServerState();
}

bool ASTNetworkSubsystem::FindTeleporterEntry(const AActor* Teleporter, FSTTeleporterEntry& OutEntry) const
{
	if (!IsValid(Teleporter)) return false;
	const FString Path = Teleporter->GetPathName();
	for (const FSTTeleporterEntry& Entry : ReplicatedTeleporters)
	{
		if (Entry.ActorPath == Path)
		{
			OutEntry = Entry;
			return true;
		}
	}
	return false;
}

FString ASTNetworkSubsystem::GetAuthoritativeChannelForTeleporter(const AActor* Teleporter) const
{
	FSTTeleporterEntry Entry;
	if (FindTeleporterEntry(Teleporter, Entry) && !Entry.Channel.IsEmpty())
	{
		return Entry.Channel;
	}
	return SanitizeChannelName(ReadStrProp(Teleporter, TEXT("StorageID"), TEXT("Default")));
}

int32 ASTNetworkSubsystem::GetChannelTeleporterCount(const FString& ChannelName) const
{
	const FString Clean = SanitizeChannelName(ChannelName);
	int32 Count = 0;
	for (const FSTTeleporterEntry& Entry : ReplicatedTeleporters)
	{
		if (Entry.Channel == Clean)
		{
			++Count;
		}
	}
	return Count;
}

// ------------------------------------------------------------------
// USTNetworkRCO
// ------------------------------------------------------------------

void USTNetworkRCO::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(USTNetworkRCO, bDummy);
}

USTNetworkRCO* USTNetworkRCO::Get(APlayerController* PC)
{
	if (AFGPlayerController* FGPC = Cast<AFGPlayerController>(PC))
	{
		return FGPC->GetRemoteCallObjectOfClass<USTNetworkRCO>();
	}
	return nullptr;
}

void USTNetworkRCO::Server_SetTeleporterChannel_Implementation(AActor* Teleporter, const FString& NewChannel)
{
	if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(this))
	{
		Sub->ServerSetTeleporterChannel(Teleporter, NewChannel);
	}
}

void USTNetworkRCO::Server_CreateChannel_Implementation(const FString& ChannelName)
{
	if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(this))
	{
		Sub->ServerCreateChannel(ChannelName);
	}
}

void USTNetworkRCO::Server_RenameChannel_Implementation(const FString& OldChannel, const FString& NewChannel)
{
	if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(this))
	{
		Sub->ServerRenameChannel(OldChannel, NewChannel);
	}
}

void USTNetworkRCO::Server_DeleteChannel_Implementation(const FString& ChannelName)
{
	if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(this))
	{
		Sub->ServerDeleteChannel(ChannelName);
	}
}

void USTNetworkRCO::Server_SetTeleporterSwitchedOn_Implementation(AActor* Teleporter, bool bSwitchedOn)
{
	if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(this))
	{
		Sub->ServerSetTeleporterSwitchedOn(Teleporter, bSwitchedOn);
	}
}
