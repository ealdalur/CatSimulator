#include "CatSelectionWidget.h"
#include "CatSelectionSubsystem.h"
#include "CatCharacter.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "HAL/PlatformTime.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCanvas.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "CatSelect"

EVisibility UCatSelectionWidget::OverlayVisibility() const
{
	const UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	return S && S->IsActive() ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed;
}

namespace
{
	constexpr float PlateW = 380.f;
	constexpr float PlateH = 74.f;
	const FLinearColor Gold(1.f, 0.74f, 0.22f);
}

bool UCatSelectionWidget::CatScreenRect(int32 Index, FVector2D& OutPos, FVector2D& OutSize) const
{
	const UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	APlayerController* PC = GetOwningPlayer();
	const ACatCharacter* C = S ? S->GetCat(Index) : nullptr;
	if (!C || !PC)
	{
		return false;
	}
	// The staged slot, not the animated bounds: the frame stays still while the focused cat dances.
	const FTransform& T = C->SelectionTransform;
	const FVector Feet = T.GetLocation() - FVector(0, 0, 13.f);
	const FVector Side = T.GetRotation().GetRightVector();
	const FVector Fwd = T.GetRotation().GetForwardVector();
	FVector2D Min(BIG_NUMBER, BIG_NUMBER), Max(-BIG_NUMBER, -BIG_NUMBER);
	for (int32 K = 0; K < 8; ++K)
	{
		const FVector P = Feet + Side * ((K & 1) ? 27.f : -27.f) + Fwd * ((K & 2) ? 27.f : -27.f) + FVector(0, 0, (K & 4) ? 52.f : -2.f);
		FVector2D Scr;
		if (!PC->ProjectWorldLocationToScreen(P, Scr, true))
		{
			return false;
		}
		Min = FVector2D::Min(Min, Scr);
		Max = FVector2D::Max(Max, Scr);
	}
	const float Scale = FMath::Max(0.01f, UWidgetLayoutLibrary::GetViewportScale(PC));
	OutPos = Min / Scale;
	OutSize = (Max - Min) / Scale;
	return true;
}

FVector2D UCatSelectionWidget::NameplatePosition(int32 Index) const
{
	FVector2D Pos, Size;
	APlayerController* PC = GetOwningPlayer();
	if (!PC || !CatScreenRect(Index, Pos, Size))
	{
		return FVector2D(-2000, -2000);
	}
	const float Scale = FMath::Max(0.01f, UWidgetLayoutLibrary::GetViewportScale(PC));
	int32 VX = 0, VY = 0;
	PC->GetViewportSize(VX, VY);
	const FVector2D View(VX / Scale, VY / Scale);
	// centred under the cat, kept fully on screen (the old fixed 180 px box clipped the taglines)
	FVector2D P(Pos.X + Size.X * 0.5f - PlateW * 0.5f, Pos.Y + Size.Y + 10.f);
	P.X = FMath::Clamp(P.X, 12.f, FMath::Max(12.f, View.X - PlateW - 12.f));
	P.Y = FMath::Clamp(P.Y, 12.f, FMath::Max(12.f, View.Y - PlateH - 96.f));
	return P;
}

TSharedRef<SWidget> UCatSelectionWidget::RebuildWidget()
{
	TWeakObjectPtr<UCatSelectionWidget> Self(this);
	TSharedRef<SCanvas> Canvas = SNew(SCanvas);
	static const TCHAR* Names[] = { TEXT("CHEEZIT"), TEXT("OREO"), TEXT("TOKOYAMI") };
	static const TCHAR* Taglines[] = { TEXT("sunbeam lounger \u00B7 heavyweight brawler"), TEXT("counter-cruiser \u00B7 zoomies instigator"), TEXT("high-perch climber \u00B7 scrappy fighter") };
	auto IsFocus = [Self](int32 I)
	{
		const UCatSelectionSubsystem* S = Self.IsValid() ? UCatSelectionSubsystem::Get(Self.Get()) : nullptr;
		return S && S->GetFocusIndex() == I;
	};
	auto Pulse = []() { return 0.75f + 0.25f * FMath::Sin((float)FPlatformTime::Seconds() * 5.f); };

	// focus frame: four bars + a tag, following the focused cat's slot
	auto FrameRect = [Self](bool bPos) -> FVector2D
	{
		const UCatSelectionSubsystem* S = Self.IsValid() ? UCatSelectionSubsystem::Get(Self.Get()) : nullptr;
		FVector2D Pos(-2000, -2000), Size(1, 1);
		if (S && Self->CatScreenRect(S->GetFocusIndex(), Pos, Size))
		{
			Pos -= FVector2D(10, 10);
			Size += FVector2D(20, 20);
		}
		return bPos ? Pos : Size;
	};
	auto Bar = [Pulse](float W, float Hgt)
	{
		return SNew(SBox).WidthOverride(W > 0 ? FOptionalSize(W) : FOptionalSize()).HeightOverride(Hgt > 0 ? FOptionalSize(Hgt) : FOptionalSize())
			.HAlign(HAlign_Fill).VAlign(VAlign_Fill)
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor_Lambda([Pulse]() { return FSlateColor(Gold.CopyWithNewOpacity(Pulse())); })
			];
	};
	Canvas->AddSlot()
		.Position(TAttribute<FVector2D>::CreateLambda([FrameRect]() { return FrameRect(true); }))
		.Size(TAttribute<FVector2D>::CreateLambda([FrameRect]() { return FrameRect(false); }))
		[
			SNew(SOverlay)
			+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Fill)
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(FLinearColor(1.f, 0.8f, 0.35f, 0.07f))
			]
			+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Top)[Bar(0, 4)]
			+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Bottom)[Bar(0, 4)]
			+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill)[Bar(4, 0)]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Fill)[Bar(4, 0)]
			+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0, -30, 0, 0)
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Gold).Padding(FMargin(10, 2))
				[
					SNew(STextBlock).Text(LOCTEXT("Selected", "\u25BC  SELECTED  \u25BC")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
					.ColorAndOpacity(FSlateColor(FLinearColor(0.08f, 0.06f, 0.03f)))
				]
			]
		];

	for (int32 I = 0; I < 3; ++I)
	{
		Canvas->AddSlot()
			.Position(TAttribute<FVector2D>::CreateLambda([Self, I]() { return Self.IsValid() ? Self->NameplatePosition(I) : FVector2D::ZeroVector; }))
			.Size(FVector2D(PlateW, PlateH))
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0, 0, 0, 0))
				.ContentPadding(0)
				.OnHovered_Lambda([Self, I]() { if (Self.IsValid()) if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(Self.Get())) S->SetFocus(I); })
				.OnClicked_Lambda([Self, I]()
				{
					if (Self.IsValid())
					{
						if (UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(Self.Get()))
						{
							S->Confirm(Self->GetOwningPlayer(), I);
						}
					}
					return FReply::Handled();
				})
				[
					SNew(SBorder)
					.HAlign(HAlign_Center)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor_Lambda([IsFocus, I]() { return FSlateColor(IsFocus(I) ? FLinearColor(0.f, 0.f, 0.f, 0.62f) : FLinearColor(0.f, 0.f, 0.f, 0.34f)); })
					.Padding(FMargin(14, 6))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Names[I]))
							.Font(FCoreStyle::GetDefaultFontStyle("Bold", 22))
							.ShadowOffset(FVector2D(1.5f, 1.5f))
							.ColorAndOpacity_Lambda([IsFocus, I]() { return FSlateColor(IsFocus(I) ? Gold : FLinearColor(0.95f, 0.95f, 0.95f, 0.8f)); })
						]
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Taglines[I]))
							.Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
							.ShadowOffset(FVector2D(1.f, 1.f))
							.ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1, 0.85f)))
						]
					]
				]
			];
	}

	return SNew(SOverlay)
		.Visibility(TAttribute<EVisibility>::CreateLambda([Self]() { return Self.IsValid() ? Self->OverlayVisibility() : EVisibility::Collapsed; }))
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0, 40, 0, 0)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0, 0, 0, 0.38f))
			.Padding(FMargin(26, 10))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("Header", "CHOOSE YOUR CAT"))
					.Font(FCoreStyle::GetDefaultFontStyle("Bold", 34))
					.ShadowOffset(FVector2D(2.f, 2.f))
					.ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1)))
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 4, 0, 0)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("Sub", "Cat Simulator \u2014 House 7931, three resident cats"))
					.Font(FCoreStyle::GetDefaultFontStyle("Italic", 13))
					.ShadowOffset(FVector2D(1.f, 1.f))
					.ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1, 0.8f)))
				]
			]
		]
		+ SOverlay::Slot()[Canvas]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0, 0, 0, 32)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0, 0, 0, 0.55f))
			.Padding(FMargin(22, 10))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("HintMove", "\u2190 / \u2192  or  A / D  or  mouse:  preview a cat"))
					.Font(FCoreStyle::GetDefaultFontStyle("Regular", 14))
					.ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1, 0.92f)))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(28, 0, 0, 0)
				[
					SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Gold).Padding(FMargin(10, 3))
					[
						SNew(STextBlock)
						.Text(LOCTEXT("HintPick", "ENTER / CLICK  to play as the selected cat"))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
						.ColorAndOpacity(FSlateColor(FLinearColor(0.08f, 0.06f, 0.03f)))
					]
				]
			]
		];
}

#undef LOCTEXT_NAMESPACE
