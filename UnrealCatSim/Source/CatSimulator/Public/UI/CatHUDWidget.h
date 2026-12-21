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

private:
	ACatPlayerController* CatPC() const;
	FText ModeText() const;
	FText ToastText() const;
	FText FightText(bool bOpponent) const;
	TOptional<float> Composure(bool bOpponent) const;
	EVisibility FightVisibility() const;
	EVisibility InGameVisibility() const;
	FText TagText() const;

	bool bLegend = true;
	bool bPauseMenu = false;
	struct FToast { FText Text; double Expire; };
	TArray<FToast> Toasts;
	FDelegateHandle ToastHandle;
};
