#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Types/SlateEnums.h"
#include "STWidgetController.generated.h"

class UButton;
class UCheckBox;
class UComboBoxString;
class UEditableTextBox;
class UTextBlock;

/**
 * Per-widget C++ handler attached to open ItemTeleporterWidget_C and STHub_Widget_C instances.
 * - Fixes the "Default" display bug by syncing IDBox / idList from ASTNetworkSubsystem's authoritative replicated state
 * - Lists ALL channels globally (no 750m net-relevancy limit)
 * - Adds user-friendly Channel Create / Rename / Delete controls and live Distance + MW display
 */
UCLASS()
class STORAGETELEPORTER_API USTWidgetHandler : public UObject
{
	GENERATED_BODY()

public:
	void AttachToTeleporterWidget(UUserWidget* InWidget);
	void AttachToHubWidget(UUserWidget* InWidget);
	void SyncFromSubsystem(bool bForceRefresh);
	bool IsStillValid() const;

	UFUNCTION()
	void OnSaveClicked();

	UFUNCTION()
	void OnTextCommitted(const FText& Text, ETextCommit::Type CommitMethod);

	UFUNCTION()
	void OnChannelSelected(FString SelectedItem, ESelectInfo::Type SelectionType);

	UFUNCTION()
	void OnSwitchChanged(bool bIsChecked);

	UFUNCTION()
	void OnCreateChannelClicked();

	UFUNCTION()
	void OnRenameChannelClicked();

	UFUNCTION()
	void OnDeleteChannelClicked();

	UFUNCTION()
	void OnHubRenameClicked();

	UFUNCTION()
	void OnHubRenameCommitted(const FText& Text, ETextCommit::Type CommitMethod);

	UFUNCTION()
	void OnHubDeleteChannelClicked();

private:
	TWeakObjectPtr<UUserWidget> Widget;
	TWeakObjectPtr<AActor> TargetActor;

	// Teleporter widget bindings
	TWeakObjectPtr<UEditableTextBox> IDBox;
	TWeakObjectPtr<UComboBoxString> IdList;
	TWeakObjectPtr<UButton> SaveBtn;
	TWeakObjectPtr<UCheckBox> OnOffCheck;
	TWeakObjectPtr<UTextBlock> IDTeleCountText;

	// Hub widget bindings
	TWeakObjectPtr<UComboBoxString> HubIdList;
	TWeakObjectPtr<UEditableTextBox> HubRenameTF;
	TWeakObjectPtr<UButton> HubRenameBtn;
	TWeakObjectPtr<UTextBlock> HubPowerText;

	// Injected UX controls
	TWeakObjectPtr<UTextBlock> StatusText;

	bool bIsHubWidget = false;
	bool bSuppressCallbacks = false;
	uint32 LastSyncedRevision = 0;
	FString LastKnownChannel;

	AActor* ResolveTargetActor() const;
	APlayerController* GetOwningPC() const;
	void InjectTeleporterControls(UUserWidget* InWidget);
	void InjectHubControls(UUserWidget* InWidget);
	void ApplyChannelChange(const FString& NewChannel);
	void RefreshComboOptions(UComboBoxString* Combo, const TArray<FString>& Channels, const FString& DesiredSelection);
};

class FSTWidgetManager
{
public:
	void Tick();
	void Reset();

private:
	TMap<TWeakObjectPtr<UUserWidget>, TStrongObjectPtr<USTWidgetHandler>> ActiveHandlers;
};
