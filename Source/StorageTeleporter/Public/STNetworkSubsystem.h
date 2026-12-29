#pragma once

#include "CoreMinimal.h"
#include "FGRemoteCallObject.h"
#include "Subsystem/ModSubsystem.h"
#include "STNetworkSubsystem.generated.h"

USTRUCT(BlueprintType)
struct FSTTeleporterEntry
{
	GENERATED_BODY()

	UPROPERTY()
	FString ActorPath;

	UPROPERTY()
	FString Channel;

	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	UPROPERTY()
	float DistanceMeters = 0.0f;

	UPROPERTY()
	float PowerMW = 0.0f;

	UPROPERTY()
	bool bSwitchedOn = true;

	bool operator==(const FSTTeleporterEntry& Other) const
	{
		return ActorPath == Other.ActorPath
			&& Channel == Other.Channel
			&& Location.Equals(Other.Location, 1.0f)
			&& FMath::IsNearlyEqual(DistanceMeters, Other.DistanceMeters, 0.5f)
			&& FMath::IsNearlyEqual(PowerMW, Other.PowerMW, 0.05f)
			&& bSwitchedOn == Other.bSwitchedOn;
	}
};

/**
 * Authoritative C++ subsystem for StorageTeleporter:
 * - Replicates all channels & teleporter metadata globally (fixes 750m net-relevancy cutoff & "Default" UI bug)
 * - Removes distance limits & repeaters; scales central Hub power consumption smoothly with distance
 * - Keeps Blueprint STSubsystem::StorageDataMap clean (prunes stale pointers, cleans up old keys on rename/dismantle)
 */
UCLASS()
class STORAGETELEPORTER_API ASTNetworkSubsystem : public AModSubsystem
{
	GENERATED_BODY()

public:
	ASTNetworkSubsystem();

	static constexpr float HubBasePowerMW = 20.0f;
	static constexpr float TeleporterBasePowerMW = 5.0f;
	static constexpr float TeleporterPowerPer100mMW = 2.5f;

	static ASTNetworkSubsystem* Get(const UObject* WorldContext);
	static FString SanitizeChannelName(const FString& RawName);
	static float ComputeTeleporterPowerMW(float DistanceMeters, bool bSwitchedOn);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Server-authoritative mutations (called by USTNetworkRCO or locally in singleplayer)
	void ServerSetTeleporterChannel(AActor* Teleporter, const FString& NewChannel);
	void ServerCreateChannel(const FString& ChannelName);
	void ServerRenameChannel(const FString& OldChannel, const FString& NewChannel);
	void ServerDeleteChannel(const FString& ChannelName);
	void ServerSetTeleporterSwitchedOn(AActor* Teleporter, bool bSwitchedOn);

	// Client & server queries
	const TArray<FString>& GetReplicatedChannels() const { return ReplicatedChannels; }
	const TArray<FSTTeleporterEntry>& GetReplicatedTeleporters() const { return ReplicatedTeleporters; }
	bool FindTeleporterEntry(const AActor* Teleporter, FSTTeleporterEntry& OutEntry) const;
	FString GetAuthoritativeChannelForTeleporter(const AActor* Teleporter) const;
	int32 GetChannelTeleporterCount(const FString& ChannelName) const;
	float GetTotalHubPowerMW() const { return TotalHubPowerMW; }
	bool HasHub() const { return bHasHub; }
	bool DoesHubHavePower() const { return bHubHasPower; }
	uint32 GetStateRevision() const { return StateRevision; }

	// Periodic server sync (called on timer)
	void SyncServerState();

protected:
	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	TArray<FString> ReplicatedChannels;

	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	TArray<FSTTeleporterEntry> ReplicatedTeleporters;

	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	float TotalHubPowerMW = HubBasePowerMW;

	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	FVector HubLocation = FVector::ZeroVector;

	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	bool bHasHub = false;

	UPROPERTY(ReplicatedUsing = OnRep_StateChanged)
	bool bHubHasPower = false;

	UFUNCTION()
	void OnRep_StateChanged();

private:
	// Explicitly created empty channels kept until deleted by the user
	TSet<FString> CustomChannels;
	FTimerHandle SyncTimerHandle;
	uint32 StateRevision = 0;

	// Cached Blueprint classes (avoids repeated LoadClass / full-world actor scans)
	UPROPERTY(Transient)
	UClass* CachedSTSubsystemClass = nullptr;

	UPROPERTY(Transient)
	UClass* CachedHubClass = nullptr;

	UPROPERTY(Transient)
	UClass* CachedTeleporterClass = nullptr;

	UPROPERTY(Transient)
	UClass* CachedTeleporterInfoClass = nullptr;

	void EnsureCachedClasses();
	AActor* FindBPSubsystem(UWorld* World) const;
	AActor* FindPrimaryHub(UWorld* World) const;
	void CollectTeleporters(UWorld* World, TArray<AActor*>& OutTeleporters) const;

	static UObject* ReadTeleporterInfo(AActor* Teleporter);
	UObject* EnsureTeleporterInfo(AActor* BPSubsystem, AActor* Teleporter);
	static void CleanAndSyncStorageDataMap(AActor* BPSubsystem, const TArray<AActor*>& Teleporters, const TMap<AActor*, UObject*>& TeleporterInfos);
	static void ApplyHubPowerConsumption(AActor* Hub, float TargetMW, int32 TeleporterCount);
};

UCLASS()
class STORAGETELEPORTER_API USTNetworkRCO : public UFGRemoteCallObject
{
	GENERATED_BODY()

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	static USTNetworkRCO* Get(APlayerController* PC);

	UFUNCTION(Server, Reliable)
	void Server_SetTeleporterChannel(AActor* Teleporter, const FString& NewChannel);

	UFUNCTION(Server, Reliable)
	void Server_CreateChannel(const FString& ChannelName);

	UFUNCTION(Server, Reliable)
	void Server_RenameChannel(const FString& OldChannel, const FString& NewChannel);

	UFUNCTION(Server, Reliable)
	void Server_DeleteChannel(const FString& ChannelName);

	UFUNCTION(Server, Reliable)
	void Server_SetTeleporterSwitchedOn(AActor* Teleporter, bool bSwitchedOn);

private:
	// Required by Satisfactory's RCO replication validation
	UPROPERTY(Replicated)
	bool bDummy = false;
};
