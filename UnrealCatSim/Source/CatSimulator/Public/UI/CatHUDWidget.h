// Minimal in-game HUD: F1 control legend, render-mode/FPS tag, toasts, contextual composure bars during brawls,
// tag-game timer, photo-mode hint and the Esc pause menu (Resume / Switch Cat / render mode / SPP / Quit).
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "CatHUDWidget.generated.h"

class ACatPlayerController;

UCLASS()
class CATSIMULATOR_API UCatHUDWidget : public UUserWidget
{
	GENERATED_BODY()
public:
	void ToggleLegend() { bLegend = !bLegend; }
	void SetPauseMenuVisible(bool bVisible) { bPauseMenu = bVisible; }
	bool IsPauseMenuVisible() const { return bPauseMenu; }
	void PushToast(const FText& Message, float Duration);
	bool IsLegendVisible() const { return bLegend; }

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

private:
	ACatPlayerController* CatPC() const;
	FText ModeText() const;
	FText ToastText() const;
	FText FightText(bool bOpponent) const;
	TOptional<float> Composure(bool bOpponent) const;
	/** The charged jump's predicted path, projected over the view; false when there is none. */
	bool PaintJumpTrajectory(const FGeometry& Geometry, FSlateWindowElementList& Out, int32 Layer) const;
	EVisibility FightVisibility() const;
	EVisibility InGameVisibility() const;
	FText TagText() const;

	bool bLegend = true;
	bool bPauseMenu = false;
	struct FToast { FText Text; double Expire; };
	TArray<FToast> Toasts;
	FDelegateHandle ToastHandle;
};
