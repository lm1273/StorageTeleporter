#include "StorageTeleporter.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "FGRemoteCallObject.h"
#include "Registry/RemoteCallObjectRegistry.h"
#include "STNetworkSubsystem.h"
#include "Subsystem/ModSubsystem.h"
#include "Subsystem/SubsystemActorManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogStorageTeleporterRepair, Log, All);

namespace
{
	constexpr float SubsystemRegistrationIntervalSeconds = 2.0f;
	constexpr float WidgetSyncIntervalSeconds = 0.2f;

	template <typename T>
	void PruneStaleWeakPtrs(TSet<TWeakObjectPtr<T>>& Set)
	{
		for (auto It = Set.CreateIterator(); It; ++It)
		{
			if (!It->IsValid())
			{
				It.RemoveCurrent();
			}
		}
	}
}

void FStorageTeleporterModule::StartupModule()
{
	UE_LOG(LogStorageTeleporterRepair, Log, TEXT("Storage Teleporter v1.2.3 (fork) module started."));

	SubsystemTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FStorageTeleporterModule::TickSubsystems),
		SubsystemRegistrationIntervalSeconds);

	WidgetTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FStorageTeleporterModule::TickWidgets),
		WidgetSyncIntervalSeconds);
}

void FStorageTeleporterModule::ShutdownModule()
{
	if (SubsystemTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(SubsystemTickerHandle);
		SubsystemTickerHandle.Reset();
	}
	if (WidgetTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(WidgetTickerHandle);
		WidgetTickerHandle.Reset();
	}
	WidgetManager.Reset();
}

bool FStorageTeleporterModule::TickSubsystems(float DeltaTime)
{
	if (GEngine)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE))
			{
				EnsureWorldRegistrations(World);
			}
		}
	}
	return true;
}

bool FStorageTeleporterModule::TickWidgets(float DeltaTime)
{
	if (GEngine && !IsRunningDedicatedServer())
	{
		WidgetManager.Tick();
	}
	return true;
}

void FStorageTeleporterModule::EnsureWorldRegistrations(UWorld* World)
{
	static TSet<TWeakObjectPtr<UGameInstance>> RegisteredRcoGameInstances;
	static TSet<TWeakObjectPtr<UWorld>> RegisteredSubsystemWorlds;

	PruneStaleWeakPtrs(RegisteredRcoGameInstances);
	PruneStaleWeakPtrs(RegisteredSubsystemWorlds);

	if (UGameInstance* GameInstance = World->GetGameInstance())
	{
		if (!RegisteredRcoGameInstances.Contains(GameInstance))
		{
			if (URemoteCallObjectRegistry* Registry = GameInstance->GetSubsystem<URemoteCallObjectRegistry>())
			{
				Registry->RegisterRemoteCallObject(USTNetworkRCO::StaticClass());
				if (UClass* LegacyRcoClass = LoadClass<UFGRemoteCallObject>(
					nullptr, TEXT("/StorageTeleporter/RCO_StorageTeleporter.RCO_StorageTeleporter_C")))
				{
					Registry->RegisterRemoteCallObject(LegacyRcoClass);
				}
				RegisteredRcoGameInstances.Add(GameInstance);
				UE_LOG(LogStorageTeleporterRepair, Log,
					TEXT("Registered USTNetworkRCO + RCO_StorageTeleporter for game instance %s."),
					*GameInstance->GetName());
			}
		}
	}

	if (!RegisteredSubsystemWorlds.Contains(World))
	{
		if (USubsystemActorManager* SubsystemManager = World->GetSubsystem<USubsystemActorManager>())
		{
			if (!SubsystemManager->GetSubsystemActor<ASTNetworkSubsystem>())
			{
				SubsystemManager->RegisterSubsystemActor(ASTNetworkSubsystem::StaticClass());
			}
			if (UClass* BPSubClass = LoadClass<AModSubsystem>(
				nullptr, TEXT("/StorageTeleporter/STSubsystem.STSubsystem_C")))
			{
				if (!SubsystemManager->K2_GetSubsystemActor(BPSubClass))
				{
					SubsystemManager->RegisterSubsystemActor(BPSubClass);
				}
			}
			RegisteredSubsystemWorlds.Add(World);
			UE_LOG(LogStorageTeleporterRepair, Log,
				TEXT("Registered ASTNetworkSubsystem + STSubsystem in world %s (NetMode=%d)."),
				*World->GetName(), static_cast<int32>(World->GetNetMode()));
		}
	}
}

IMPLEMENT_MODULE(FStorageTeleporterModule, StorageTeleporter)
