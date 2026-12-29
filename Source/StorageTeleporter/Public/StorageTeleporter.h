// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Modules/ModuleManager.h"
#include "STWidgetController.h"

class FStorageTeleporterModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	bool TickSubsystems(float DeltaTime);
	bool TickWidgets(float DeltaTime);
	void EnsureWorldRegistrations(class UWorld* World);

	FTSTicker::FDelegateHandle SubsystemTickerHandle;
	FTSTicker::FDelegateHandle WidgetTickerHandle;
	FSTWidgetManager WidgetManager;
};
