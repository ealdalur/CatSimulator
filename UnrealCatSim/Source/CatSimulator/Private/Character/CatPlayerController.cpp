#include "CatPlayerController.h"
#include "CatCharacter.h"
#include "CatSocialComponent.h"
#include "CatGraphicsSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "CatHUDWidget.h"
#include "CatSelectionWidget.h"
#include "CatLoadingSubsystem.h"
#include "CatDemoSubsystem.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "TimerManager.h"

ACatPlayerController::ACatPlayerController()
{
	bAutoManageActiveCameraTarget = false;
	bShowMouseCursor = true;
	bEnableClickEvents = true;
	bEnableMouseOverEvents = true;
}

UInputAction* ACatPlayerController::MakeAction(const TCHAR* Name, int32 ValueType)
{
	UInputAction* A = NewObject<UInputAction>(this, FName(Name), RF_Transient);
	A->ValueType = ValueType == 2 ? EInputActionValueType::Axis2D : (ValueType == 1 ? EInputActionValueType::Axis1D : EInputActionValueType::Boolean);
	return A;
}

void ACatPlayerController::BuildInput()
{
	if (IMC_Gameplay)
	{
		return;
	}
	IMC_Gameplay = NewObject<UInputMappingContext>(this, TEXT("IMC_CatGameplay"), RF_Transient);
	IMC_Selection = NewObject<UInputMappingContext>(this, TEXT("IMC_CatSelection"), RF_Transient);

	IA_Move = MakeAction(TEXT("IA_Move"), 2);
	IA_Look = MakeAction(TEXT("IA_Look"), 2);
	IA_LookKeys = MakeAction(TEXT("IA_LookKeys"), 2);
	IA_Sprint = MakeAction(TEXT("IA_Sprint"), 0);
	IA_Jump = MakeAction(TEXT("IA_Jump"), 0);
	IA_Crouch = MakeAction(TEXT("IA_Crouch"), 0);
	IA_Swipe = MakeAction(TEXT("IA_Swipe"), 0);
	IA_Social = MakeAction(TEXT("IA_Social"), 0);
	IA_Dance = MakeAction(TEXT("IA_Dance"), 0);
	IA_Legend = MakeAction(TEXT("IA_Legend"), 0);
	IA_Photo = MakeAction(TEXT("IA_Photo"), 0);
	IA_Pause = MakeAction(TEXT("IA_Pause"), 0);
	IA_SelPrev = MakeAction(TEXT("IA_SelPrev"), 0);
	IA_SelNext = MakeAction(TEXT("IA_SelNext"), 0);
	IA_Sel1 = MakeAction(TEXT("IA_Sel1"), 0);
	IA_Sel2 = MakeAction(TEXT("IA_Sel2"), 0);
	IA_Sel3 = MakeAction(TEXT("IA_Sel3"), 0);
	IA_SelConfirm = MakeAction(TEXT("IA_SelConfirm"), 0);
	// menu / photo-mode / render toggles must work while the game is paused
	IA_Pause->bTriggerWhenPaused = true;
	IA_Photo->bTriggerWhenPaused = true;

	// WASD -> 2D (X = right, Y = forward)
	auto Swizzle = [this]() { UInputModifierSwizzleAxis* S = NewObject<UInputModifierSwizzleAxis>(this); S->Order = EInputAxisSwizzle::YXZ; return S; };
	auto Negate = [this]() { return NewObject<UInputModifierNegate>(this); };
	IMC_Gameplay->MapKey(IA_Move, EKeys::W).Modifiers.Add(Swizzle());
	{
		FEnhancedActionKeyMapping& S = IMC_Gameplay->MapKey(IA_Move, EKeys::S);
		S.Modifiers.Add(Swizzle());
		S.Modifiers.Add(Negate());
	}
	IMC_Gameplay->MapKey(IA_Move, EKeys::D);
	IMC_Gameplay->MapKey(IA_Move, EKeys::A).Modifiers.Add(Negate());
	IMC_Gameplay->MapKey(IA_Look, EKeys::Mouse2D);
	// arrow keys orbit the camera like the mouse (laptops without one): X = right, Y = up
	IMC_Gameplay->MapKey(IA_LookKeys, EKeys::Right);
	IMC_Gameplay->MapKey(IA_LookKeys, EKeys::Left).Modifiers.Add(Negate());
	IMC_Gameplay->MapKey(IA_LookKeys, EKeys::Up).Modifiers.Add(Swizzle());
	{
		FEnhancedActionKeyMapping& D = IMC_Gameplay->MapKey(IA_LookKeys, EKeys::Down);
		D.Modifiers.Add(Swizzle());
		D.Modifiers.Add(Negate());
	}
	IMC_Gameplay->MapKey(IA_Sprint, EKeys::LeftShift);
	IMC_Gameplay->MapKey(IA_Jump, EKeys::SpaceBar);
	IMC_Gameplay->MapKey(IA_Crouch, EKeys::C);
	IMC_Gameplay->MapKey(IA_Swipe, EKeys::LeftMouseButton);
	IMC_Gameplay->MapKey(IA_Social, EKeys::E);
	IMC_Gameplay->MapKey(IA_Dance, EKeys::V);
	IMC_Gameplay->MapKey(IA_Legend, EKeys::F1);
	IMC_Gameplay->MapKey(IA_Photo, EKeys::P);
	IMC_Gameplay->MapKey(IA_Pause, EKeys::Escape);

	IMC_Selection->MapKey(IA_SelPrev, EKeys::A);
	IMC_Selection->MapKey(IA_SelPrev, EKeys::Left);
	IMC_Selection->MapKey(IA_SelNext, EKeys::D);
	IMC_Selection->MapKey(IA_SelNext, EKeys::Right);
	IMC_Selection->MapKey(IA_SelNext, EKeys::Tab);
	IMC_Selection->MapKey(IA_Sel1, EKeys::One);
	IMC_Selection->MapKey(IA_Sel2, EKeys::Two);
	IMC_Selection->MapKey(IA_Sel3, EKeys::Three);
	IMC_Selection->MapKey(IA_SelConfirm, EKeys::Enter);
	IMC_Selection->MapKey(IA_SelConfirm, EKeys::SpaceBar);
}

void ACatPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	BuildInput();
	UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(InputComponent);
	if (!EIC)
	{
		UE_LOG(LogCatSim, Error, TEXT("Enhanced Input component missing (check DefaultInput.ini DefaultInputComponentClass)"));
		return;
	}
	EIC->BindAction(IA_Move, ETriggerEvent::Triggered, this, &ACatPlayerController::OnMove);
	EIC->BindAction(IA_Look, ETriggerEvent::Triggered, this, &ACatPlayerController::OnLook);
	EIC->BindAction(IA_LookKeys, ETriggerEvent::Triggered, this, &ACatPlayerController::OnLookKeys);
	EIC->BindAction(IA_LookKeys, ETriggerEvent::Completed, this, &ACatPlayerController::OnLookKeysEnd);
	EIC->BindAction(IA_Sprint, ETriggerEvent::Started, this, &ACatPlayerController::OnSprintStart);
	EIC->BindAction(IA_Sprint, ETriggerEvent::Completed, this, &ACatPlayerController::OnSprintStop);
	EIC->BindAction(IA_Jump, ETriggerEvent::Started, this, &ACatPlayerController::OnJump);
	EIC->BindAction(IA_Jump, ETriggerEvent::Completed, this, &ACatPlayerController::OnJumpReleased);
	EIC->BindAction(IA_Crouch, ETriggerEvent::Started, this, &ACatPlayerController::OnCrouch);
	EIC->BindAction(IA_Swipe, ETriggerEvent::Started, this, &ACatPlayerController::OnSwipe);
	EIC->BindAction(IA_Social, ETriggerEvent::Started, this, &ACatPlayerController::OnSocial);
	EIC->BindAction(IA_Dance, ETriggerEvent::Started, this, &ACatPlayerController::OnDance);
	EIC->BindAction(IA_Legend, ETriggerEvent::Started, this, &ACatPlayerController::OnLegend);
	EIC->BindAction(IA_Photo, ETriggerEvent::Started, this, &ACatPlayerController::OnPhoto);
	EIC->BindAction(IA_Pause, ETriggerEvent::Started, this, &ACatPlayerController::OnPause);
	EIC->BindAction(IA_SelPrev, ETriggerEvent::Started, this, &ACatPlayerController::OnSelPrev);
	EIC->BindAction(IA_SelNext, ETriggerEvent::Started, this, &ACatPlayerController::OnSelNext);
	EIC->BindAction(IA_Sel1, ETriggerEvent::Started, this, &ACatPlayerController::OnSel1);
	EIC->BindAction(IA_Sel2, ETriggerEvent::Started, this, &ACatPlayerController::OnSel2);
	EIC->BindAction(IA_Sel3, ETriggerEvent::Started, this, &ACatPlayerController::OnSel3);
	EIC->BindAction(IA_SelConfirm, ETriggerEvent::Started, this, &ACatPlayerController::OnSelConfirm);
}

void ACatPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (PlayerCameraManager)
	{
		PlayerCameraManager->ViewPitchMin = -65.f;
		PlayerCameraManager->ViewPitchMax = 75.f;
	}
	if (IsLocalController())
	{
		HUD = CreateWidget<UCatHUDWidget>(this, UCatHUDWidget::StaticClass());
		if (HUD)
		{
			HUD->AddToViewport(10);
		}
		SelectionWidget = CreateWidget<UCatSelectionWidget>(this, UCatSelectionWidget::StaticClass());
		if (SelectionWidget)
		{
			SelectionWidget->AddToViewport(20);
		}
		// let the level finish spawning the cats, then start the attract mode (it hands over to the selection screen
		// on any key) - or, when it is off, stage the selection screen right away
		FTimerHandle H;
		GetWorldTimerManager().SetTimer(H, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			UCatDemoSubsystem* Demo = UCatDemoSubsystem::Get(this);
			if (!(Demo && Demo->Begin(this)))
			{
				StartSelection(false);
			}
			UpdateContexts();
			// the loading screen warms Lumen up behind its overlay (and applies it); without it, apply it here
			UCatLoadingSubsystem* L = UCatLoadingSubsystem::Get(this);
			if (!(L && L->BeginWarmup(this)))
			{
				if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
				{
					G->ApplyMode(ECatRenderMode::LumenHWRT);
				}
			}
		}), 0.25f, false);
	}
}

void ACatPlayerController::StartSelection(bool bBlend)
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this))
	{
		S->BeginSelection(this, bBlend);
	}
	UpdateContexts();
}

void ACatPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	UpdateContexts();
}

void ACatPlayerController::UpdateContexts()
{
	UEnhancedInputLocalPlayerSubsystem* Sub = GetLocalPlayer() ? ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()) : nullptr;
	if (!Sub)
	{
		return;
	}
	BuildInput();
	const UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	const bool bSel = S && S->IsActive();
	const bool bLoading = UCatLoadingSubsystem::IsLoading(this);
	const bool bDemo = UCatDemoSubsystem::IsDemoActive(this);
	Sub->RemoveMappingContext(IMC_Gameplay);
	Sub->RemoveMappingContext(IMC_Selection);
	bLoadingContext = bLoading;
	bSelectionContext = bSel;
	bDemoContext = bDemo;
	if (HUD)
	{
		// the attract mode shows only its own titles (no fps / mode line, toasts or tag timer)
		HUD->SetVisibility(bDemo ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
	}
	if (bLoading || bDemo)
	{
		return; // no game input until the loading screen has faded out / while the attract mode plays
	}
	if (bSel)
	{
		Sub->AddMappingContext(IMC_Selection, 1);
	}
	else
	{
		Sub->AddMappingContext(IMC_Gameplay, 0);
	}
	bSelectionContext = bSel;
}

void ACatPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	const bool bSel = S && S->IsActive();
	const bool bLoading = UCatLoadingSubsystem::IsLoading(this);
	const bool bDemo = UCatDemoSubsystem::IsDemoActive(this);
	if (bSel != bSelectionContext || bLoading != bLoadingContext || bDemo != bDemoContext)
	{
		UpdateContexts();
	}
	if (S && !bLoading)
	{
		S->UpdateMusic(); // the selection music waits for the loading screen to go away
	}
	if (bSel && !bLoading)
	{
		S->UpdateHover(this);
		// LMB confirm while in selection (UI buttons also confirm on click)
		if (WasInputKeyJustPressed(EKeys::LeftMouseButton))
		{
			float MX, MY;
			if (GetMousePosition(MX, MY))
			{
				S->UpdateHover(this);
				S->Confirm(this);
			}
		}
	}
}

void ACatPlayerController::OnMove(const FInputActionValue& V)
{
	ACatCharacter* C = Cast<ACatCharacter>(GetPawn());
	if (!C || bPaused)
	{
		return;
	}
	const FVector2D In = V.Get<FVector2D>();
	if (C->IsMovementLocked())
	{
		// WASD breaks a cuddle (spec 6.2)
		if (In.SizeSquared() > 0.25f && C->SocialComp && C->SocialComp->IsCuddling())
		{
			C->SocialComp->CancelSocial();
		}
		return;
	}
	const FRotator Yaw(0.f, GetControlRotation().Yaw, 0.f);
	C->AddMovementInput(FRotationMatrix(Yaw).GetUnitAxis(EAxis::X), In.Y);
	C->AddMovementInput(FRotationMatrix(Yaw).GetUnitAxis(EAxis::Y), In.X);
}

void ACatPlayerController::OnLook(const FInputActionValue& V)
{
	if (bPaused)
	{
		return;
	}
	const FVector2D In = V.Get<FVector2D>();
	AddYawInput(In.X);
	AddPitchInput(-In.Y);
}

void ACatPlayerController::OnLookKeys(const FInputActionValue& V)
{
	// Held arrow keys: a fixed orbit rate in degrees per second (the mouse gives per-frame deltas instead). The
	// rate ramps from 35% to full over 0.3 s, so a tap nudges the camera and a hold swings it round. Up looks up,
	// as moving the mouse up does; the camera manager clamps the pitch as for the mouse.
	if (bPaused || IsLookInputIgnored())
	{
		return;
	}
	constexpr float YawRate = 120.f, PitchRate = 75.f, RampTime = 0.3f, RampStart = 0.35f;
	// a frame counts for at most 1/20 s, so a hitch while a key is held does not swing the camera in one jump
	const float Dt = GetWorld() ? FMath::Min(GetWorld()->GetDeltaSeconds(), 0.05f) : 0.f;
	LookKeysHeld += Dt;
	const float Ramp = FMath::Min(1.f, RampStart + (1.f - RampStart) * LookKeysHeld / RampTime);
	const FVector2D In = V.Get<FVector2D>();
	RotationInput.Yaw += In.X * YawRate * Ramp * Dt;
	RotationInput.Pitch += In.Y * PitchRate * Ramp * Dt;
}

void ACatPlayerController::OnLookKeysEnd()
{
	LookKeysHeld = 0.f;
}

void ACatPlayerController::OnSprintStart()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->SetSprinting(true);
}

void ACatPlayerController::OnSprintStop()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->SetSprinting(false);
}

void ACatPlayerController::OnJump()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->PressJump();
}

void ACatPlayerController::OnJumpReleased()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->ReleaseJump();
}

void ACatPlayerController::OnCrouch()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->ToggleCrouch();
}

void ACatPlayerController::OnSwipe()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->RequestSwipe();
}

void ACatPlayerController::OnSocial()
{
	if (ACatCharacter* C = Cast<ACatCharacter>(GetPawn())) C->RequestSocial();
}

void ACatPlayerController::OnDance()
{
	ACatCharacter* C = Cast<ACatCharacter>(GetPawn());
	if (!C)
	{
		return;
	}
	// Dance 1 -> Dance 2 -> Dance 3 -> Off
	if (C->IsDancing() && C->GetDanceClip() == ECatClip::Dance_03_Headspin_Breakdance)
	{
		C->StopDance();
		return;
	}
	C->CycleDance();
}

void ACatPlayerController::OnLegend()
{
	if (HUD) HUD->ToggleLegend();
}

void ACatPlayerController::OnPhoto()
{
	if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
	{
		G->SetPhotoMode(!G->IsPhotoMode());
	}
}

void ACatPlayerController::OnPause()
{
	if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
	{
		if (G->IsPhotoMode())
		{
			G->SetPhotoMode(false);
			return;
		}
	}
	TogglePauseMenu();
}

void ACatPlayerController::TogglePauseMenu()
{
	const UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	if (S && S->IsActive())
	{
		return;
	}
	bPaused = !bPaused;
	SetPause(bPaused);
	if (HUD) HUD->SetPauseMenuVisible(bPaused);
	SetShowMouseCursor(bPaused);
	if (bPaused)
	{
		FInputModeGameAndUI M;
		M.SetHideCursorDuringCapture(false);
		SetInputMode(M);
	}
	else
	{
		SetInputMode(FInputModeGameOnly());
	}
}

void ACatPlayerController::SwitchCat()
{
	if (bPaused)
	{
		bPaused = false;
		SetPause(false);
		if (HUD) HUD->SetPauseMenuVisible(false);
	}
	StartSelection(true);
}

void ACatPlayerController::OnSelPrev()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->FocusPrev();
}

void ACatPlayerController::OnSelNext()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->FocusNext();
}

void ACatPlayerController::OnSel1()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->SetFocus(0);
}

void ACatPlayerController::OnSel2()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->SetFocus(1);
}

void ACatPlayerController::OnSel3()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->SetFocus(2);
}

void ACatPlayerController::OnSelConfirm()
{
	if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this)) S->Confirm(this);
}
