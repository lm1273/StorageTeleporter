#include "STWidgetController.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/CheckBox.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/PanelWidget.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "STNetworkSubsystem.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace
{
	UObject* FindObjPropValue(UObject* Owner, const TCHAR* PropName)
	{
		if (!IsValid(Owner)) return nullptr;
		if (FObjectPropertyBase* Prop = FindFProperty<FObjectPropertyBase>(Owner->GetClass(), PropName))
		{
			return Prop->GetObjectPropertyValue_InContainer(Owner);
		}
		return nullptr;
	}

	void SetLocalStorageId(AActor* Teleporter, const FString& CleanId)
	{
		if (!IsValid(Teleporter)) return;
		if (FStrProperty* Prop = FindFProperty<FStrProperty>(Teleporter->GetClass(), TEXT("StorageID")))
		{
			Prop->SetPropertyValue_InContainer(Teleporter, CleanId);
		}
	}

	UButton* MakeStyledButton(UWidgetTree* Tree, const FName& Name, const FString& Label, const FLinearColor& BgColor)
	{
		UButton* Btn = Tree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
		Btn->SetBackgroundColor(BgColor);

		UTextBlock* Txt = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		Txt->SetText(FText::FromString(Label));
		FSlateFontInfo Font = Txt->GetFont();
		Font.Size = 11;
		Txt->SetFont(Font);
		Txt->SetColorAndOpacity(FSlateColor(FLinearColor::White));
		Btn->AddChild(Txt);
		return Btn;
	}
}

bool USTWidgetHandler::IsStillValid() const
{
	return Widget.IsValid() && Widget->IsInViewport();
}

AActor* USTWidgetHandler::ResolveTargetActor() const
{
	if (TargetActor.IsValid())
	{
		return TargetActor.Get();
	}
	UUserWidget* W = Widget.Get();
	if (!W) return nullptr;

	// Satisfactory UFGInteractWidget stores the interacted buildable in mInteractObject;
	// Blueprints also use Teleporter / Build_Teleporter / HUB / STHub / AsHUB.
	const TCHAR* CandidateProps[] = {
		TEXT("mInteractObject"),
		TEXT("Teleporter"),
		TEXT("Build_Teleporter"),
		TEXT("ItemTeleporter"),
		TEXT("HUB"),
		TEXT("STHub"),
		TEXT("AsHUB"),
	};
	for (const TCHAR* PropName : CandidateProps)
	{
		if (AActor* Found = Cast<AActor>(FindObjPropValue(W, PropName)))
		{
			return Found;
		}
	}
	return nullptr;
}

APlayerController* USTWidgetHandler::GetOwningPC() const
{
	return Widget.IsValid() ? Widget->GetOwningPlayer() : nullptr;
}

void USTWidgetHandler::AttachToTeleporterWidget(UUserWidget* InWidget)
{
	Widget = InWidget;
	bIsHubWidget = false;
	TargetActor = ResolveTargetActor();

	if (UWidgetTree* Tree = InWidget->WidgetTree)
	{
		IDBox = Cast<UEditableTextBox>(Tree->FindWidget(TEXT("IDBox")));
		IdList = Cast<UComboBoxString>(Tree->FindWidget(TEXT("idList")));
		SaveBtn = Cast<UButton>(Tree->FindWidget(TEXT("SaveBtn")));
		OnOffCheck = Cast<UCheckBox>(Tree->FindWidget(TEXT("OnOff")));
		IDTeleCountText = Cast<UTextBlock>(Tree->FindWidget(TEXT("IDTeleCount")));
	}

	// Replace fragile Blueprint click/selection handlers with authoritative C++ handlers
	if (SaveBtn.IsValid())
	{
		SaveBtn->OnClicked.Clear();
		SaveBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnSaveClicked);
	}
	if (IDBox.IsValid())
	{
		IDBox->OnTextCommitted.Clear();
		IDBox->OnTextCommitted.AddDynamic(this, &USTWidgetHandler::OnTextCommitted);
	}
	if (IdList.IsValid())
	{
		IdList->OnSelectionChanged.Clear();
		IdList->OnSelectionChanged.AddDynamic(this, &USTWidgetHandler::OnChannelSelected);
	}
	if (OnOffCheck.IsValid())
	{
		OnOffCheck->OnCheckStateChanged.Clear();
		OnOffCheck->OnCheckStateChanged.AddDynamic(this, &USTWidgetHandler::OnSwitchChanged);
	}

	InjectTeleporterControls(InWidget);
	SyncFromSubsystem(true);
}

void USTWidgetHandler::AttachToHubWidget(UUserWidget* InWidget)
{
	Widget = InWidget;
	bIsHubWidget = true;
	TargetActor = ResolveTargetActor();

	if (UWidgetTree* Tree = InWidget->WidgetTree)
	{
		HubIdList = Cast<UComboBoxString>(Tree->FindWidget(TEXT("IdList")));
		HubRenameTF = Cast<UEditableTextBox>(Tree->FindWidget(TEXT("renameTF")));
		HubRenameBtn = Cast<UButton>(Tree->FindWidget(TEXT("RenameButton")));
		HubPowerText = Cast<UTextBlock>(Tree->FindWidget(TEXT("HubPowerText")));
	}

	if (HubRenameBtn.IsValid())
	{
		HubRenameBtn->OnClicked.Clear();
		HubRenameBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnHubRenameClicked);
	}
	if (HubRenameTF.IsValid())
	{
		HubRenameTF->OnTextCommitted.Clear();
		HubRenameTF->OnTextCommitted.AddDynamic(this, &USTWidgetHandler::OnHubRenameCommitted);
	}

	InjectHubControls(InWidget);
	SyncFromSubsystem(true);
}

void USTWidgetHandler::InjectTeleporterControls(UUserWidget* InWidget)
{
	UWidgetTree* Tree = InWidget ? InWidget->WidgetTree : nullptr;
	if (!Tree || Tree->FindWidget(TEXT("ST_EnhancedBar"))) return;

	UPanelWidget* RootPanel = Cast<UPanelWidget>(Tree->RootWidget);
	if (!RootPanel) return;

	UBorder* BarBorder = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("ST_EnhancedBar"));
	BarBorder->SetBrushColor(FLinearColor(0.04f, 0.05f, 0.07f, 0.92f));
	BarBorder->SetPadding(FMargin(10.0f, 6.0f));

	UVerticalBox* VBox = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

	UTextBlock* InfoTxt = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("ST_StatusText"));
	InfoTxt->SetText(FText::FromString(TEXT("Csatorna betöltése...")));
	FSlateFontInfo InfoFont = InfoTxt->GetFont();
	InfoFont.Size = 11;
	InfoTxt->SetFont(InfoFont);
	InfoTxt->SetColorAndOpacity(FSlateColor(FLinearColor(0.85f, 0.93f, 1.0f, 1.0f)));
	StatusText = InfoTxt;
	VBox->AddChildToVerticalBox(InfoTxt);

	UHorizontalBox* BtnRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

	UButton* NewBtn = MakeStyledButton(Tree, TEXT("ST_NewChannelBtn"), TEXT("+ Új csatorna"), FLinearColor(0.12f, 0.48f, 0.25f, 1.0f));
	NewBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnCreateChannelClicked);
	if (UHorizontalBoxSlot* Slot = BtnRow->AddChildToHorizontalBox(NewBtn))
	{
		Slot->SetPadding(FMargin(0.0f, 4.0f, 6.0f, 0.0f));
	}

	UButton* RenBtn = MakeStyledButton(Tree, TEXT("ST_RenameChannelBtn"), TEXT("Átnevezés"), FLinearColor(0.15f, 0.38f, 0.65f, 1.0f));
	RenBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnRenameChannelClicked);
	if (UHorizontalBoxSlot* Slot = BtnRow->AddChildToHorizontalBox(RenBtn))
	{
		Slot->SetPadding(FMargin(0.0f, 4.0f, 6.0f, 0.0f));
	}

	UButton* DelBtn = MakeStyledButton(Tree, TEXT("ST_DeleteChannelBtn"), TEXT("Csatorna törlése"), FLinearColor(0.62f, 0.16f, 0.16f, 1.0f));
	DelBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnDeleteChannelClicked);
	if (UHorizontalBoxSlot* Slot = BtnRow->AddChildToHorizontalBox(DelBtn))
	{
		Slot->SetPadding(FMargin(0.0f, 4.0f, 0.0f, 0.0f));
	}

	VBox->AddChildToVerticalBox(BtnRow);
	BarBorder->AddChild(VBox);

	if (UCanvasPanel* Canvas = Cast<UCanvasPanel>(RootPanel))
	{
		if (UCanvasPanelSlot* CSlot = Canvas->AddChildToCanvas(BarBorder))
		{
			CSlot->SetAnchors(FAnchors(0.5f, 1.0f, 0.5f, 1.0f));
			CSlot->SetAlignment(FVector2D(0.5f, 1.0f));
			CSlot->SetPosition(FVector2D(0.0f, -14.0f));
			CSlot->SetAutoSize(true);
			CSlot->SetZOrder(50);
		}
	}
	else
	{
		RootPanel->AddChild(BarBorder);
	}
}

void USTWidgetHandler::InjectHubControls(UUserWidget* InWidget)
{
	UWidgetTree* Tree = InWidget ? InWidget->WidgetTree : nullptr;
	if (!Tree || Tree->FindWidget(TEXT("ST_HubEnhancedBar"))) return;

	UPanelWidget* RootPanel = Cast<UPanelWidget>(Tree->RootWidget);
	if (!RootPanel) return;

	UBorder* BarBorder = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("ST_HubEnhancedBar"));
	BarBorder->SetBrushColor(FLinearColor(0.04f, 0.05f, 0.07f, 0.92f));
	BarBorder->SetPadding(FMargin(10.0f, 6.0f));

	UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

	UTextBlock* InfoTxt = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("ST_HubStatusText"));
	InfoTxt->SetText(FText::FromString(TEXT("Korlátlan hatótáv — távolságarányos áramfogyasztás aktív")));
	FSlateFontInfo InfoFont = InfoTxt->GetFont();
	InfoFont.Size = 11;
	InfoTxt->SetFont(InfoFont);
	InfoTxt->SetColorAndOpacity(FSlateColor(FLinearColor(0.85f, 0.93f, 1.0f, 1.0f)));
	StatusText = InfoTxt;
	if (UHorizontalBoxSlot* Slot = Row->AddChildToHorizontalBox(InfoTxt))
	{
		Slot->SetPadding(FMargin(0.0f, 2.0f, 12.0f, 0.0f));
	}

	UButton* DelBtn = MakeStyledButton(Tree, TEXT("ST_HubDeleteChannelBtn"), TEXT("Kijelölt csatorna törlése"), FLinearColor(0.62f, 0.16f, 0.16f, 1.0f));
	DelBtn->OnClicked.AddDynamic(this, &USTWidgetHandler::OnHubDeleteChannelClicked);
	Row->AddChildToHorizontalBox(DelBtn);

	BarBorder->AddChild(Row);

	if (UCanvasPanel* Canvas = Cast<UCanvasPanel>(RootPanel))
	{
		if (UCanvasPanelSlot* CSlot = Canvas->AddChildToCanvas(BarBorder))
		{
			CSlot->SetAnchors(FAnchors(0.5f, 1.0f, 0.5f, 1.0f));
			CSlot->SetAlignment(FVector2D(0.5f, 1.0f));
			CSlot->SetPosition(FVector2D(0.0f, -14.0f));
			CSlot->SetAutoSize(true);
			CSlot->SetZOrder(50);
		}
	}
	else
	{
		RootPanel->AddChild(BarBorder);
	}
}

void USTWidgetHandler::RefreshComboOptions(UComboBoxString* Combo, const TArray<FString>& Channels, const FString& DesiredSelection)
{
	if (!IsValid(Combo)) return;

	TArray<FString> FinalOptions = Channels;
	if (!DesiredSelection.IsEmpty() && !FinalOptions.Contains(DesiredSelection))
	{
		FinalOptions.Add(DesiredSelection);
		FinalOptions.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::IgnoreCase) < 0; });
	}

	bool bNeedsRebuild = (Combo->GetOptionCount() != FinalOptions.Num());
	if (!bNeedsRebuild)
	{
		for (int32 i = 0; i < FinalOptions.Num(); ++i)
		{
			if (Combo->GetOptionAtIndex(i) != FinalOptions[i])
			{
				bNeedsRebuild = true;
				break;
			}
		}
	}

	bSuppressCallbacks = true;
	if (bNeedsRebuild)
	{
		Combo->ClearOptions();
		for (const FString& Opt : FinalOptions)
		{
			Combo->AddOption(Opt);
		}
	}
	if (!DesiredSelection.IsEmpty() && Combo->GetSelectedOption() != DesiredSelection)
	{
		Combo->SetSelectedOption(DesiredSelection);
	}
	bSuppressCallbacks = false;
}

void USTWidgetHandler::SyncFromSubsystem(bool bForceRefresh)
{
	UUserWidget* W = Widget.Get();
	if (!W) return;

	ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(W);
	if (!Sub) return;

	const uint32 Rev = Sub->GetStateRevision();
	if (!bForceRefresh && Rev == LastSyncedRevision)
	{
		return;
	}
	LastSyncedRevision = Rev;

	if (!bIsHubWidget)
	{
		AActor* TP = ResolveTargetActor();
		TargetActor = TP;
		if (!TP) return;

		const FString AuthChannel = Sub->GetAuthoritativeChannelForTeleporter(TP);
		const int32 ChannelCount = Sub->GetChannelTeleporterCount(AuthChannel);

		// Keep local actor's StorageID in sync with authoritative replicated channel
		SetLocalStorageId(TP, AuthChannel);

		// Always fix the "Default" display bug: update combo + textbox (unless user is actively typing)
		if (IdList.IsValid())
		{
			RefreshComboOptions(IdList.Get(), Sub->GetReplicatedChannels(), AuthChannel);
		}
		if (IDBox.IsValid() && (!IDBox->HasKeyboardFocus() || bForceRefresh || LastKnownChannel != AuthChannel))
		{
			bSuppressCallbacks = true;
			IDBox->SetText(FText::FromString(AuthChannel));
			bSuppressCallbacks = false;
		}
		LastKnownChannel = AuthChannel;

		if (IDTeleCountText.IsValid())
		{
			IDTeleCountText->SetText(FText::AsNumber(ChannelCount));
		}

		FSTTeleporterEntry Entry;
		const bool bHasEntry = Sub->FindTeleporterEntry(TP, Entry);
		if (OnOffCheck.IsValid() && bHasEntry)
		{
			bSuppressCallbacks = true;
			OnOffCheck->SetIsChecked(Entry.bSwitchedOn);
			bSuppressCallbacks = false;
		}

		if (StatusText.IsValid())
		{
			FString Status;
			if (!Sub->HasHub())
			{
				Status = FString::Printf(TEXT("Csatorna: %s (%d db) | Nincs központi HUB lerakva!"), *AuthChannel, ChannelCount);
			}
			else if (bHasEntry)
			{
				Status = FString::Printf(
					TEXT("Csatorna: %s (%d db) | HUB táv: %.0f m | +%.1f MW (HUB össz: %.1f MW%s)"),
					*AuthChannel,
					ChannelCount,
					Entry.DistanceMeters,
					Entry.PowerMW,
					Sub->GetTotalHubPowerMW(),
					Sub->DoesHubHavePower() ? TEXT("") : TEXT(" - NINCS ÁRAM"));
			}
			else
			{
				Status = FString::Printf(TEXT("Csatorna: %s (%d db) | HUB össz: %.1f MW"), *AuthChannel, ChannelCount, Sub->GetTotalHubPowerMW());
			}
			StatusText->SetText(FText::FromString(Status));
		}
	}
	else
	{
		const TArray<FString>& Channels = Sub->GetReplicatedChannels();
		if (HubIdList.IsValid())
		{
			FString CurSel = HubIdList->GetSelectedOption();
			if (CurSel.IsEmpty() && Channels.Num() > 0)
			{
				CurSel = Channels[0];
			}
			RefreshComboOptions(HubIdList.Get(), Channels, CurSel);
		}
		if (HubPowerText.IsValid())
		{
			HubPowerText->SetText(FText::FromString(FString::Printf(TEXT("%.1f MW"), Sub->GetTotalHubPowerMW())));
		}
		if (StatusText.IsValid())
		{
			StatusText->SetText(FText::FromString(FString::Printf(
				TEXT("Korlátlan hatótáv | %d teleporter, %d csatorna | Össz. fogyasztás: %.1f MW"),
				Sub->GetReplicatedTeleporters().Num(),
				Channels.Num(),
				Sub->GetTotalHubPowerMW())));
		}
	}
}

void USTWidgetHandler::ApplyChannelChange(const FString& NewChannel)
{
	AActor* TP = ResolveTargetActor();
	if (!TP) return;

	const FString Clean = ASTNetworkSubsystem::SanitizeChannelName(NewChannel);
	SetLocalStorageId(TP, Clean);
	LastKnownChannel = Clean;

	if (IDBox.IsValid())
	{
		bSuppressCallbacks = true;
		IDBox->SetText(FText::FromString(Clean));
		bSuppressCallbacks = false;
	}
	if (IdList.IsValid())
	{
		if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
		{
			RefreshComboOptions(IdList.Get(), Sub->GetReplicatedChannels(), Clean);
		}
	}

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_SetTeleporterChannel(TP, Clean);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerSetTeleporterChannel(TP, Clean);
	}
}

void USTWidgetHandler::OnSaveClicked()
{
	if (bSuppressCallbacks || !IDBox.IsValid()) return;
	ApplyChannelChange(IDBox->GetText().ToString());
}

void USTWidgetHandler::OnTextCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (bSuppressCallbacks) return;
	if (CommitMethod == ETextCommit::OnEnter)
	{
		ApplyChannelChange(Text.ToString());
	}
}

void USTWidgetHandler::OnChannelSelected(FString SelectedItem, ESelectInfo::Type SelectionType)
{
	if (bSuppressCallbacks || SelectionType == ESelectInfo::Direct) return;
	if (!SelectedItem.IsEmpty())
	{
		ApplyChannelChange(SelectedItem);
	}
}

void USTWidgetHandler::OnSwitchChanged(bool bIsChecked)
{
	if (bSuppressCallbacks) return;
	AActor* TP = ResolveTargetActor();
	if (!TP) return;

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_SetTeleporterSwitchedOn(TP, bIsChecked);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerSetTeleporterSwitchedOn(TP, bIsChecked);
	}
}

void USTWidgetHandler::OnCreateChannelClicked()
{
	if (!IDBox.IsValid()) return;
	const FString Clean = ASTNetworkSubsystem::SanitizeChannelName(IDBox->GetText().ToString());
	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_CreateChannel(Clean);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerCreateChannel(Clean);
	}
	ApplyChannelChange(Clean);
}

void USTWidgetHandler::OnRenameChannelClicked()
{
	if (!IDBox.IsValid() || !IdList.IsValid()) return;
	const FString OldName = IdList->GetSelectedOption();
	const FString NewName = ASTNetworkSubsystem::SanitizeChannelName(IDBox->GetText().ToString());
	if (OldName.IsEmpty() || OldName == NewName) return;

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_RenameChannel(OldName, NewName);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerRenameChannel(OldName, NewName);
	}
}

void USTWidgetHandler::OnDeleteChannelClicked()
{
	if (!IdList.IsValid()) return;
	const FString ToDelete = IdList->GetSelectedOption();
	if (ToDelete.IsEmpty() || ToDelete.Equals(TEXT("Default"), ESearchCase::IgnoreCase)) return;

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_DeleteChannel(ToDelete);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerDeleteChannel(ToDelete);
	}
}

void USTWidgetHandler::OnHubRenameClicked()
{
	if (!HubIdList.IsValid() || !HubRenameTF.IsValid()) return;
	const FString OldName = HubIdList->GetSelectedOption();
	const FString NewName = ASTNetworkSubsystem::SanitizeChannelName(HubRenameTF->GetText().ToString());
	if (OldName.IsEmpty() || OldName == NewName) return;

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_RenameChannel(OldName, NewName);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerRenameChannel(OldName, NewName);
	}
}

void USTWidgetHandler::OnHubRenameCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (CommitMethod == ETextCommit::OnEnter)
	{
		OnHubRenameClicked();
	}
}

void USTWidgetHandler::OnHubDeleteChannelClicked()
{
	if (!HubIdList.IsValid()) return;
	const FString ToDelete = HubIdList->GetSelectedOption();
	if (ToDelete.IsEmpty() || ToDelete.Equals(TEXT("Default"), ESearchCase::IgnoreCase)) return;

	if (USTNetworkRCO* RCO = USTNetworkRCO::Get(GetOwningPC()))
	{
		RCO->Server_DeleteChannel(ToDelete);
	}
	else if (ASTNetworkSubsystem* Sub = ASTNetworkSubsystem::Get(Widget.Get()))
	{
		Sub->ServerDeleteChannel(ToDelete);
	}
}

// ------------------------------------------------------------------
// FSTWidgetManager
// ------------------------------------------------------------------

void FSTWidgetManager::Tick()
{
	// Prune closed/destroyed widgets
	for (auto It = ActiveHandlers.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid() || !It.Value().IsValid() || !It.Value()->IsStillValid())
		{
			It.RemoveCurrent();
		}
	}

	// Discover newly opened ItemTeleporterWidget_C / STHub_Widget_C instances
	for (TObjectIterator<UUserWidget> It; It; ++It)
	{
		UUserWidget* W = *It;
		if (!IsValid(W) || W->HasAnyFlags(RF_ClassDefaultObject) || !W->IsInViewport())
		{
			continue;
		}
		UWorld* World = W->GetWorld();
		if (!World || (World->WorldType != EWorldType::Game && World->WorldType != EWorldType::PIE))
		{
			continue;
		}

		const FString ClassName = W->GetClass()->GetName();
		const bool bIsTP = ClassName.Equals(TEXT("ItemTeleporterWidget_C"));
		const bool bIsHub = !bIsTP && ClassName.Equals(TEXT("STHub_Widget_C"));
		if (!bIsTP && !bIsHub)
		{
			continue;
		}

		if (TStrongObjectPtr<USTWidgetHandler>* Existing = ActiveHandlers.Find(W))
		{
			(*Existing)->SyncFromSubsystem(false);
		}
		else
		{
			USTWidgetHandler* Handler = NewObject<USTWidgetHandler>(GetTransientPackage());
			if (bIsTP)
			{
				Handler->AttachToTeleporterWidget(W);
			}
			else
			{
				Handler->AttachToHubWidget(W);
			}
			ActiveHandlers.Add(W, TStrongObjectPtr<USTWidgetHandler>(Handler));
		}
	}
}

void FSTWidgetManager::Reset()
{
	ActiveHandlers.Empty();
}
