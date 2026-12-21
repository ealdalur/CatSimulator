// Selection overlay: header, live nameplates projected under each cat (hover = focus, click = choose), a pulsing
// frame around the focused cat, key hint.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "CatSelectionWidget.generated.h"

UCLASS()
class CATSIMULATOR_API UCatSelectionWidget : public UUserWidget
{
	GENERATED_BODY()
protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
private:
	FVector2D NameplatePosition(int32 Index) const;
	/** Screen-space box (top-left, size) around a staged cat's slot volume, in widget units. */
	bool CatScreenRect(int32 Index, FVector2D& OutPos, FVector2D& OutSize) const;
	EVisibility OverlayVisibility() const;
};
