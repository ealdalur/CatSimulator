// Player controller: Enhanced Input built programmatically (gameplay + selection contexts), selection flow,
// pause menu / Switch Cat, render-mode hotkeys and photo mode.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "CatPlayerController.generated.h"

class UInputAction;
class UInputMappingContext;
class UCatHUDWidget;
class UCatSelectionWidget;
struct FInputActionValue;

UCLASS()
class CATSIMULATOR_API ACatPlayerController : public APlayerController
{
	GENERATED_BODY()
public:
	ACatPlayerController();

	void TogglePauseMenu();
	void SwitchCat();
	void StartSelection(bool bBlend);
	UCatHUDWidget* GetHUDWidget() const { return HUD; }

	/** Mapping contexts (exposed for verification of key bindings). */
	UInputMappingContext* GetGameplayContext() const { return IMC_Gameplay; }
	UInputMappingContext* GetSelectionContext() const { return IMC_Selection; }

	virtual void PlayerTick(float DeltaTime) override;

protected:
	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;
	virtual void OnPossess(APawn* InPawn) override;

private:
	void BuildInput();
	UInputAction* MakeAction(const TCHAR* Name, int32 ValueType);
	void UpdateContexts();

	void OnMove(const FInputActionValue& V);
	void OnLook(const FInputActionValue& V);
	void OnLookKeys(const FInputActionValue& V);
	void OnLookKeysEnd();
	void OnSprintStart();
	void OnSprintStop();
	void OnJump();
	void OnJumpReleased();
	void OnCrouch();
	void OnSwipe();
	void OnSocial();
	void OnDance();
	void OnLegend();
	void OnPhoto();
	void OnPause();
	void OnSelPrev();
	void OnSelNext();
	void OnSel1();
	void OnSel2();
	void OnSel3();
	void OnSelConfirm();

	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> IMC_Gameplay;
	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> IMC_Selection;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Move;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Look;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_LookKeys;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Sprint;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Jump;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Crouch;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Swipe;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Social;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Dance;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Legend;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Photo;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Pause;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_SelPrev;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_SelNext;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Sel1;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Sel2;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_Sel3;
	UPROPERTY(Transient) TObjectPtr<UInputAction> IA_SelConfirm;

	UPROPERTY(Transient) TObjectPtr<UCatHUDWidget> HUD;
	UPROPERTY(Transient) TObjectPtr<UCatSelectionWidget> SelectionWidget;

	bool bSelectionContext = false;
	bool bLoadingContext = false;
	bool bDemoContext = false;
	bool bPaused = false;
	FVector2D PendingMove = FVector2D::ZeroVector;
	float LookKeysHeld = 0.f; // seconds the arrow-key orbit has been held (speed ramp)
};
