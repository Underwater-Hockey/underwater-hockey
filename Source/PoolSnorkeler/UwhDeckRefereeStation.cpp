#include "UwhDeckRefereeStation.h"
#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerSettings.h"
#include "UwhSignalSynth.h"

#include "Components/AudioComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWaveProcedural.h"
#include "UObject/ConstructorHelpers.h"

// Layout, in the station's own space (the game mode puts the actor on the pool's south wall at the
// middle of the pitch): +Y points into the pool and the wall face is Y 0, the deck top is Z 0, the
// water surface is WaterSurfaceLocalZ (-10). The chair faces +Y, so the referee's RIGHT is -X; the
// table is on their left (+X). All cm. Distinctive names: UBT unity-builds the module into one
// translation unit (see the note in SnorkelerHUD.cpp).
namespace
{
	constexpr float StationSeatY = -55.f;
	const FVector StationShoulderR(-19.f, StationSeatY + 4.f, 106.f);
	const FVector StationShoulderL(19.f, StationSeatY + 4.f, 106.f);
	const FVector StationHeadPivot(0.f, StationSeatY + 6.f, 120.f);
	constexpr float StationUpperArm = 29.f;
	constexpr float StationForearm = 26.f;
	/** Hand box runs from 1.5 cm behind the wrist to StationHandLength in front of it. */
	constexpr float StationHandLength = 8.5f;

	constexpr float StationPipeX = -28.f;
	constexpr float StationPipeY = 8.f;
	constexpr float StationPipeLength = 152.4f;    // 5 ft, half of it under water
	constexpr float StationPipeDiameter = 4.8f;    // 1.5 in pipe
	/** The striker hits this far below the pipe top. */
	constexpr float StationContactBelowTop = 11.f;
	constexpr float StationStrikerLength = 30.5f;  // 12 in
	constexpr float StationStrikerDiameter = 3.4f; // 1 in pipe
	constexpr float StationStrikerGrip = 5.f;      // held this far from its butt end

	const FVector StationButtonTop(42.f, StationSeatY + 2.f, 84.f);
	constexpr float StationSpeakerX = 38.f;
	constexpr float StationSpeakerDepth = 110.f;   // below the water surface

	/** Smoothstep, for the raise / lower blend. */
	float StationEase(float T)
	{
		const float C = FMath::Clamp(T, 0.f, 1.f);
		return C * C * (3.f - 2.f * C);
	}

	FVector StationHorizontal(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0).GetSafeNormal();
	}
}

AUwhDeckRefereeStation::AUwhDeckRefereeStation()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	// The settings menu pauses the game and its test rows still have to sound and animate.
	PrimaryActorTick.bTickEvenWhenPaused = true;
	SetCanBeDamaged(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	CubeMesh = CubeFinder.Object;
	CylinderMesh = CylFinder.Object;
	SphereMesh = SphereFinder.Object;
	UStaticMesh* Cube = CubeMesh;
	UStaticMesh* Cyl = CylinderMesh;
	UStaticMesh* Ball = SphereMesh;

	const float SY = StationSeatY;
	const FRotator NoRot = FRotator::ZeroRotator;

	auto Segment = [this](const TCHAR* Name, UStaticMesh* Mesh, EPartColor Color, const FVector& A, const FVector& B,
		float Width, float Depth, bool bBox) -> UStaticMeshComponent*
	{
		UStaticMeshComponent* C = MakePart(Name, Mesh, Color, nullptr, FVector::ZeroVector, FRotator::ZeroRotator, FVector(1.f));
		PlaceSegment(C, A, B, Width, Depth, bBox);
		return C;
	};

	// ---- folding chair ------------------------------------------------------------------
	MakePart(TEXT("ChairSeat"), Cube, EPartColor::ChairSeat, nullptr, FVector(0.f, SY - 8.f, 45.f), NoRot, FVector(44.f, 42.f, 4.f));
	MakePart(TEXT("ChairBack"), Cube, EPartColor::ChairSeat, nullptr, FVector(0.f, SY - 30.f, 74.f), NoRot, FVector(44.f, 2.5f, 28.f));
	for (int32 Leg = 0; Leg < 4; ++Leg)
	{
		const float LegX = (Leg % 2 == 0) ? -20.f : 20.f;
		const float LegY = SY - 8.f + ((Leg < 2) ? -19.f : 19.f);
		Segment(*FString::Printf(TEXT("ChairLeg%d"), Leg), Cyl, EPartColor::ChairFrame,
			FVector(LegX, LegY, 0.f), FVector(LegX, LegY, 43.f), 2.5f, 2.5f, false);
	}
	Segment(TEXT("ChairUprightR"), Cyl, EPartColor::ChairFrame, FVector(-20.f, SY - 27.f, 43.f), FVector(-20.f, SY - 31.f, 88.f), 2.5f, 2.5f, false);
	Segment(TEXT("ChairUprightL"), Cyl, EPartColor::ChairFrame, FVector(20.f, SY - 27.f, 43.f), FVector(20.f, SY - 31.f, 88.f), 2.5f, 2.5f, false);

	// ---- referees' table, on the referee's left ------------------------------------------------
	MakePart(TEXT("TableTop"), Cube, EPartColor::TableTop, nullptr, FVector(100.f, SY - 25.f, 73.5f), NoRot, FVector(140.f, 70.f, 3.f));
	for (int32 Leg = 0; Leg < 4; ++Leg)
	{
		const float LegX = 100.f + ((Leg % 2 == 0) ? -64.f : 64.f);
		const float LegY = SY - 25.f + ((Leg < 2) ? -29.f : 29.f);
		Segment(*FString::Printf(TEXT("TableLeg%d"), Leg), Cyl, EPartColor::ChairFrame,
			FVector(LegX, LegY, 0.f), FVector(LegX, LegY, 72.f), 3.f, 3.f, false);
	}
	MakePart(TEXT("Clipboard"), Cube, EPartColor::Board, nullptr, FVector(80.f, SY - 38.f, 75.75f), NoRot, FVector(22.f, 30.f, 1.5f));
	MakePart(TEXT("ScoreSheet"), Cube, EPartColor::Paper, nullptr, FVector(80.f, SY - 39.f, 76.7f), NoRot, FVector(19.f, 26.f, 0.4f));
	MakePart(TEXT("GameClock"), Cube, EPartColor::Dark, nullptr, FVector(132.f, SY - 22.f, 79.f), NoRot, FVector(15.f, 8.f, 8.f));
	MakePart(TEXT("GameClockFace"), Cube, EPartColor::Display, nullptr, FVector(132.f, SY - 17.8f, 80.f), NoRot, FVector(11.f, 0.5f, 4.f));

	// ---- the seated deck referee: white polo, navy shorts and cap, sunglasses -------------------------
	MakePart(TEXT("RefHips"), Cube, EPartColor::Shorts, nullptr, FVector(0.f, SY - 6.f, 55.f), NoRot, FVector(36.f, 28.f, 18.f));
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const float S = (Side == 0) ? -1.f : 1.f;   // -1 = right (-X), +1 = left
		const TCHAR* Tag = (Side == 0) ? TEXT("R") : TEXT("L");
		const FVector Hip(S * 10.f, SY - 2.f, 54.f);
		const FVector Knee(S * 11.f, SY + 38.f, 51.f);
		const FVector Ankle(S * 11.f, SY + 33.f, 9.f);
		Segment(*FString::Printf(TEXT("RefThigh%s"), Tag), Cyl, EPartColor::Shorts, Hip, Knee, 15.f, 15.f, false);
		Segment(*FString::Printf(TEXT("RefShin%s"), Tag), Cyl, EPartColor::Skin, Knee, Ankle, 11.f, 11.f, false);
		MakePart(*FString::Printf(TEXT("RefShoe%s"), Tag), Cube, EPartColor::Shoe, nullptr, FVector(S * 11.f, SY + 40.f, 5.f), NoRot, FVector(10.f, 24.f, 8.f));
	}
	Segment(TEXT("RefTorso"), Cube, EPartColor::Shirt, FVector(0.f, SY - 6.f, 62.f), FVector(0.f, SY + 4.f, 110.f), 36.f, 22.f, true);
	MakePart(TEXT("RefShoulderR"), Ball, EPartColor::Shirt, nullptr, StationShoulderR, NoRot, FVector(13.f));
	MakePart(TEXT("RefShoulderL"), Ball, EPartColor::Shirt, nullptr, StationShoulderL, NoRot, FVector(13.f));
	Segment(TEXT("RefNeck"), Cyl, EPartColor::Skin, FVector(0.f, SY + 5.f, 108.f), StationHeadPivot, 11.f, 11.f, false);

	HeadPivot = CreateDefaultSubobject<USceneComponent>(TEXT("RefHeadPivot"));
	HeadPivot->SetupAttachment(Root);
	HeadPivot->SetRelativeLocation(StationHeadPivot);
	MakePart(TEXT("RefHead"), Ball, EPartColor::Skin, HeadPivot, FVector(0.f, 1.f, 12.f), NoRot, FVector(19.f, 21.f, 23.f));
	MakePart(TEXT("RefCapCrown"), Cyl, EPartColor::Cap, HeadPivot, FVector(0.f, 1.f, 21.f), NoRot, FVector(21.f, 21.f, 7.f));
	MakePart(TEXT("RefCapVisor"), Cube, EPartColor::Cap, HeadPivot, FVector(0.f, 13.f, 18.5f), NoRot, FVector(17.f, 12.f, 1.2f));
	MakePart(TEXT("RefGlasses"), Cube, EPartColor::Dark, HeadPivot, FVector(0.f, 11.f, 13.f), NoRot, FVector(14.f, 1.5f, 4.f));

	// Arms: posed every tick by UpdateReferee (short sleeves: white upper arm, bare forearm).
	RightUpper = MakePart(TEXT("RefUpperArmR"), Cyl, EPartColor::Shirt, nullptr, FVector::ZeroVector, NoRot, FVector(9.f));
	RightFore  = MakePart(TEXT("RefForearmR"),  Cyl, EPartColor::Skin,  nullptr, FVector::ZeroVector, NoRot, FVector(7.5f));
	RightHand  = MakePart(TEXT("RefHandR"),     Cube, EPartColor::Skin, nullptr, FVector::ZeroVector, NoRot, FVector(8.f));
	LeftUpper  = MakePart(TEXT("RefUpperArmL"), Cyl, EPartColor::Shirt, nullptr, FVector::ZeroVector, NoRot, FVector(9.f));
	LeftFore   = MakePart(TEXT("RefForearmL"),  Cyl, EPartColor::Skin,  nullptr, FVector::ZeroVector, NoRot, FVector(7.5f));
	LeftHand   = MakePart(TEXT("RefHandL"),     Cube, EPartColor::Skin, nullptr, FVector::ZeroVector, NoRot, FVector(8.f));

	// ---- pipe mode: the 5 ft pipe clamped to the coping, and the 12 in striker ----------------------
	PipeTube = MakePart(TEXT("SignalPipe"), Cyl, EPartColor::PipeSteel, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	PipeParts.Add(PipeTube);
	PipeParts.Add(MakePart(TEXT("SignalPipeClamp"), Cube, EPartColor::PipeSteel, nullptr,
		FVector(StationPipeX, -10.f, 5.5f), NoRot, FVector(6.f, 30.f, 3.f)));
	PipeParts.Add(MakePart(TEXT("SignalPipeCollar"), Cyl, EPartColor::PipeSteel, nullptr,
		FVector(StationPipeX, StationPipeY, 5.5f), NoRot, FVector(7.5f, 7.5f, 4.f)));
	Striker = MakePart(TEXT("SignalStriker"), Cyl, EPartColor::StrikerSteel, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	PipeParts.Add(Striker);

	// ---- buzzer mode: control box on the table, cable down the wall, underwater speaker ---------------
	BuzzerParts.Add(MakePart(TEXT("BuzzerBox"), Cube, EPartColor::BuzzerBox, nullptr,
		FVector(StationButtonTop.X, StationButtonTop.Y, 78.5f), NoRot, FVector(12.f, 9.f, 7.f)));
	BuzzerParts.Add(MakePart(TEXT("BuzzerButton"), Cyl, EPartColor::Button, nullptr,
		FVector(StationButtonTop.X, StationButtonTop.Y, StationButtonTop.Z - 1.f), NoRot, FVector(4.5f, 4.5f, 2.f)));
	BuzzerParts.Add(Segment(TEXT("BuzzerCableDesk"), Cyl, EPartColor::Cable,
		FVector(StationButtonTop.X, SY + 6.5f, 76.f), FVector(StationButtonTop.X, SY + 11.f, 75.f), 1.2f, 1.2f, false));
	BuzzerParts.Add(Segment(TEXT("BuzzerCableDeck"), Cyl, EPartColor::Cable,
		FVector(StationButtonTop.X, SY + 11.f, 75.f), FVector(StationSpeakerX + 2.f, -36.f, 1.f), 1.2f, 1.2f, false));
	CableCoping = MakePart(TEXT("BuzzerCableCoping"), Cyl, EPartColor::Cable, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	CableDrop = MakePart(TEXT("BuzzerCableDrop"), Cyl, EPartColor::Cable, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	SpeakerBody = MakePart(TEXT("UnderwaterSpeaker"), Cyl, EPartColor::Speaker, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	SpeakerGrille = MakePart(TEXT("UnderwaterSpeakerGrille"), Cyl, EPartColor::Grille, nullptr, FVector::ZeroVector, NoRot, FVector(1.f));
	BuzzerParts.Add(CableCoping);
	BuzzerParts.Add(CableDrop);
	BuzzerParts.Add(SpeakerBody);
	BuzzerParts.Add(SpeakerGrille);

	// ---- audio -------------------------------------------------------------------------------
	WaterAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("WaterAudio"));
	WaterAudio->SetupAttachment(Root);
	WaterAudio->bAutoActivate = false;
	// Humans cannot place a sound under water, so the swimmer's mix is non-directional.
	WaterAudio->bAllowSpatialization = false;

	AirAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("AirAudio"));
	AirAudio->SetupAttachment(Root);
	AirAudio->bAutoActivate = false;
	AirAudio->bAllowSpatialization = true;
	AirAudio->bOverrideAttenuation = true;
	AirAudio->AttenuationOverrides.bAttenuate = true;
	AirAudio->AttenuationOverrides.bSpatialize = true;
	AirAudio->AttenuationOverrides.AttenuationShapeExtents = FVector(500.f, 0.f, 0.f);
	AirAudio->AttenuationOverrides.FalloffDistance = PipeAirFalloff;

	LayoutWaterParts();
}

UStaticMeshComponent* AUwhDeckRefereeStation::MakePart(const TCHAR* Name, UStaticMesh* Mesh, EPartColor Color,
	USceneComponent* Parent, const FVector& Loc, const FRotator& Rot, const FVector& Size)
{
	UStaticMeshComponent* C = CreateDefaultSubobject<UStaticMeshComponent>(FName(Name));
	C->SetupAttachment(Parent ? Parent : Root.Get());
	if (Mesh) { C->SetStaticMesh(Mesh); }
	// Decoration: nothing collides with it (a swimmer climbing out here walks through the table, as
	// it walks through the lane-rope floats), and it never touches navigation or decals.
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->bReceivesDecals = false;
	C->SetRelativeLocation(Loc);
	C->SetRelativeRotation(Rot);
	C->SetRelativeScale3D(Size / 100.f);
	Parts.Add(C);
	PartColors.Add(Color);
	return C;
}

void AUwhDeckRefereeStation::PlaceSegment(UStaticMeshComponent* Part, const FVector& A, const FVector& B, float Width, float Depth, bool bBox)
{
	if (!Part) { return; }
	const FVector Delta = B - A;
	const double Len = Delta.Size();
	if (Len < UE_KINDA_SMALL_NUMBER) { return; }
	const FVector Dir = Delta / Len;
	// The engine shapes are 100 cm along local Z; a box also needs its width axis kept sensible.
	FRotator SegRot;
	if (bBox)
	{
		const FVector Side = (FMath::Abs(Dir.X) > 0.9) ? FVector::RightVector : FVector::ForwardVector;
		SegRot = FRotationMatrix::MakeFromZX(Dir, Side).Rotator();
	}
	else
	{
		SegRot = FRotationMatrix::MakeFromZ(Dir).Rotator();
	}
	Part->SetRelativeLocationAndRotation((A + B) * 0.5, SegRot);
	Part->SetRelativeScale3D(FVector(Width / 100.0, Depth / 100.0, Len / 100.0));
}

void AUwhDeckRefereeStation::SetWaterSurfaceZ(float LocalZ)
{
	WaterSurfaceLocalZ = LocalZ;
	LayoutWaterParts();
}

void AUwhDeckRefereeStation::LayoutWaterParts()
{
	const float WaterZ = WaterSurfaceLocalZ;
	const float Half = StationPipeLength * 0.5f;
	PlaceSegment(PipeTube, FVector(StationPipeX, StationPipeY, WaterZ - Half), FVector(StationPipeX, StationPipeY, WaterZ + Half),
		StationPipeDiameter, StationPipeDiameter, false);

	const float SpeakerZ = WaterZ - StationSpeakerDepth;
	PlaceSegment(CableCoping, FVector(StationSpeakerX + 2.f, -36.f, 1.f), FVector(StationSpeakerX, 5.f, 5.f), 1.2f, 1.2f, false);
	PlaceSegment(CableDrop, FVector(StationSpeakerX, 6.f, 5.f), FVector(StationSpeakerX, 9.f, SpeakerZ + 13.f), 1.2f, 1.2f, false);
	PlaceSegment(SpeakerBody, FVector(StationSpeakerX, 5.f, SpeakerZ), FVector(StationSpeakerX, 17.f, SpeakerZ), 26.f, 26.f, false);
	PlaceSegment(SpeakerGrille, FVector(StationSpeakerX, 17.f, SpeakerZ), FVector(StationSpeakerX, 17.8f, SpeakerZ), 20.f, 20.f, false);

	if (AirAudio)
	{
		AirAudio->SetRelativeLocation(FVector(StationPipeX, StationPipeY, WaterZ + Half));
	}
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void AUwhDeckRefereeStation::BeginPlay()
{
	Super::BeginPlay();

	ApplyMaterials();
	LayoutWaterParts();
	if (AirAudio)
	{
		AirAudio->AttenuationOverrides.FalloffDistance = FMath::Max(100.f, PipeAirFalloff);
	}

	ShownMode = USnorkelerSettings::GetSignalMode();
	ApplyModeVisibility(ShownMode);
	bModeApplied = true;

	RebuildSignalSounds();
	UpdateReferee(0.f);

	UE_LOG(LogSnorkeler, Log, TEXT("[Signal] deck referee station at %s, water Z %.0f, mode %s"),
		*GetActorLocation().ToCompactString(), WaterSurfaceLocalZ, UwhSignalModeName(ShownMode));
}

void AUwhDeckRefereeStation::ApplyMaterials()
{
	// Same material path as the swimmers' gear: M_Plastic's Color / Roughness through dynamic
	// instances, M_Metal for the steel, the engine's basic-shape material when either is missing.
	UMaterialInterface* Plastic = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Plastic)
	{
		Plastic = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	UMaterialInterface* Metal = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Metal.M_Metal"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Metal) { Metal = Plastic; }
	if (!Plastic) { return; }

	struct FStationSwatch { FLinearColor Color; float Roughness; bool bMetal; };
	const FStationSwatch Swatches[static_cast<int32>(EPartColor::Count)] =
	{
		{ FLinearColor(0.62f, 0.42f, 0.30f), 0.60f, false },   // Skin
		{ FLinearColor(0.92f, 0.92f, 0.95f), 0.80f, false },   // Shirt
		{ FLinearColor(0.03f, 0.05f, 0.16f), 0.80f, false },   // Shorts
		{ FLinearColor(0.02f, 0.02f, 0.02f), 0.60f, false },   // Shoe
		{ FLinearColor(0.02f, 0.08f, 0.30f), 0.70f, false },   // Cap
		{ FLinearColor(0.01f, 0.01f, 0.01f), 0.25f, false },   // Dark
		{ FLinearColor(0.05f, 0.22f, 0.55f), 0.50f, false },   // ChairSeat
		{ FLinearColor(0.35f, 0.36f, 0.38f), 0.40f, true  },   // ChairFrame
		{ FLinearColor(0.88f, 0.88f, 0.85f), 0.60f, false },   // TableTop
		{ FLinearColor(0.95f, 0.95f, 0.95f), 0.90f, false },   // Paper
		{ FLinearColor(0.35f, 0.22f, 0.10f), 0.70f, false },   // Board
		{ FLinearColor(0.20f, 0.90f, 0.40f), 0.30f, false },   // Display
		{ FLinearColor(0.62f, 0.63f, 0.62f), 0.35f, true  },   // PipeSteel
		{ FLinearColor(0.50f, 0.50f, 0.52f), 0.30f, true  },   // StrikerSteel
		{ FLinearColor(0.95f, 0.72f, 0.04f), 0.50f, false },   // BuzzerBox
		{ FLinearColor(0.85f, 0.03f, 0.02f), 0.40f, false },   // Button
		{ FLinearColor(0.02f, 0.02f, 0.02f), 0.60f, false },   // Cable
		{ FLinearColor(0.06f, 0.06f, 0.06f), 0.50f, false },   // Speaker
		{ FLinearColor(0.35f, 0.35f, 0.35f), 0.40f, true  },   // Grille
	};

	ColorMaterials.Reset();
	for (const FStationSwatch& Swatch : Swatches)
	{
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Swatch.bMetal ? Metal : Plastic, this);
		if (MID)
		{
			MID->SetVectorParameterValue(TEXT("Color"), Swatch.Color);
			MID->SetScalarParameterValue(TEXT("Roughness"), Swatch.Roughness);
		}
		ColorMaterials.Add(MID);
	}
	for (int32 Index = 0; Index < Parts.Num() && Index < PartColors.Num(); ++Index)
	{
		const int32 Slot = static_cast<int32>(PartColors[Index]);
		if (Parts[Index] && ColorMaterials.IsValidIndex(Slot) && ColorMaterials[Slot])
		{
			Parts[Index]->SetMaterial(0, ColorMaterials[Slot]);
		}
	}
}

void AUwhDeckRefereeStation::ApplyModeVisibility(EUwhSignalMode InMode)
{
	for (UStaticMeshComponent* C : PipeParts)   { if (C) { C->SetVisibility(InMode == EUwhSignalMode::Pipe); } }
	for (UStaticMeshComponent* C : BuzzerParts) { if (C) { C->SetVisibility(InMode == EUwhSignalMode::Buzzer); } }
}

void AUwhDeckRefereeStation::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Game time: frozen while the settings menu has the game paused, unless the menu is previewing.
	const UWorld* World = GetWorld();
	const bool bPaused = World && World->IsPaused();
	if (!bPaused || (bHasSignal && bPreview))
	{
		StationClock += DeltaSeconds;
	}

	// The settings menu can change the mode at any moment; re-dress the station straight away, and a
	// signal that is still only scheduled is re-planned for the new mode.
	const EUwhSignalMode Wanted = USnorkelerSettings::GetSignalMode();
	if (!bModeApplied || Wanted != ShownMode)
	{
		ShownMode = Wanted;
		ApplyModeVisibility(ShownMode);
		bModeApplied = true;
		if (bHasSignal && !bStarted)
		{
			ActiveMode = ShownMode;
			BuildPlan(ActiveKind, ActiveMode, HitOffsets, HitLengths, ActiveDuration);
		}
	}

	if (bHasSignal)
	{
		if (!bStarted && StationClock >= ActiveStartTime)
		{
			StartPlayback();
		}
		if (bStarted && StationClock > ActiveStartTime + ActiveDuration + 0.25)
		{
			StopPlayback();
			bHasSignal = false;
			bStarted = false;
			bPreview = false;
		}
	}

	UpdateMix(DeltaSeconds);
	UpdateReferee(DeltaSeconds);
}

// ---------------------------------------------------------------------------
// Signals
// ---------------------------------------------------------------------------
void AUwhDeckRefereeStation::BuildPlan(EUwhSignalKind InKind, EUwhSignalMode InMode, TArray<float>& OutOffsets,
	TArray<float>& OutLengths, float& OutDuration) const
{
	OutOffsets.Reset();
	OutLengths.Reset();
	if (InMode == EUwhSignalMode::Buzzer)
	{
		if (InKind == EUwhSignalKind::Start)
		{
			OutOffsets.Add(0.f);
			OutLengths.Add(FMath::Max(0.1f, BuzzerStartBlastSeconds));
		}
		else
		{
			const float Blast = FMath::Max(0.05f, BuzzerStopBlastSeconds);
			const float Gap = FMath::Max(0.03f, BuzzerStopGapSeconds);
			for (int32 Index = 0; Index < FMath::Max(1, BuzzerStopBlasts); ++Index)
			{
				OutOffsets.Add(Index * (Blast + Gap));
				OutLengths.Add(Blast);
			}
		}
		OutDuration = OutOffsets.Last() + OutLengths.Last();
		return;
	}

	const int32 Strikes = FMath::Max(1, (InKind == EUwhSignalKind::Start) ? PipeStartStrikes : PipeStopStrikes);
	const float Interval = FMath::Max(0.08f, PipeStrikeInterval);
	for (int32 Index = 0; Index < Strikes; ++Index)
	{
		OutOffsets.Add(Index * Interval);
		OutLengths.Add(0.f);
	}
	// The pipe keeps ringing after the last strike (UwhSignalSynth::AddPipeStrike renders 1.3 s).
	OutDuration = OutOffsets.Last() + 1.3f;
}

void AUwhDeckRefereeStation::RebuildSignalSounds()
{
	for (int32 Index = 0; Index < 4; ++Index)
	{
		PcmCache[Index].Reset();
		PcmSeconds[Index] = 0.f;
	}
	// -nosound / a server: nothing to hear, nothing to render.
	if (!FApp::CanEverRenderAudio()) { return; }

	for (int32 ModeIndex = 0; ModeIndex < 2; ++ModeIndex)
	{
		for (int32 KindIndex = 0; KindIndex < 2; ++KindIndex)
		{
			const EUwhSignalMode PlanMode = static_cast<EUwhSignalMode>(ModeIndex);
			const EUwhSignalKind PlanKind = static_cast<EUwhSignalKind>(KindIndex);
			TArray<float> Offsets;
			TArray<float> Lengths;
			float PlanDuration = 0.f;
			BuildPlan(PlanKind, PlanMode, Offsets, Lengths, PlanDuration);

			TArray<float> Buffer;
			for (int32 Hit = 0; Hit < Offsets.Num(); ++Hit)
			{
				if (PlanMode == EUwhSignalMode::Buzzer)
				{
					UwhSignalSynth::AddBuzzerBlast(Buffer, Offsets[Hit], Lengths[Hit]);
				}
				else
				{
					// A hammered series is not a metronome: every other strike lands a little softer.
					const float Velocity = (Hit % 2 == 0) ? 1.f : 0.82f;
					UwhSignalSynth::AddPipeStrike(Buffer, Offsets[Hit], Velocity, 7919 * (Hit + 1));
				}
			}
			const int32 Slot = ModeIndex * 2 + KindIndex;
			UwhSignalSynth::ToPcm16(Buffer, 0.85f, PcmCache[Slot]);
			PcmSeconds[Slot] = static_cast<float>(Buffer.Num()) / UwhSignalSynth::SampleRate;
		}
	}
}

void AUwhDeckRefereeStation::RequestSignal(EUwhSignalKind InKind, float DelaySeconds, bool bInPreview)
{
	const double Target = StationClock + FMath::Max(0.f, DelaySeconds);
	if (bHasSignal && ActiveKind == InKind)
	{
		const bool bNear = FMath::Abs(ActiveStartTime - Target) <= DedupeWindow;
		const bool bStillSounding = bStarted && Target <= ActiveStartTime + ActiveDuration;
		if (bNear || bStillSounding) { return; }
	}

	if (bStarted) { StopPlayback(); }
	bHasSignal = true;
	bStarted = false;
	bPreview = bInPreview;
	ActiveKind = InKind;
	ActiveMode = ShownMode;
	ActiveStartTime = Target;
	BuildPlan(ActiveKind, ActiveMode, HitOffsets, HitLengths, ActiveDuration);
}

void AUwhDeckRefereeStation::StartPlayback()
{
	bStarted = true;
	// Read the mode at the moment the signal sounds, so the menu's choice applies at once.
	ActiveMode = ShownMode;
	BuildPlan(ActiveKind, ActiveMode, HitOffsets, HitLengths, ActiveDuration);

	UE_LOG(LogSnorkeler, Log, TEXT("[Signal] %s: %s (%d %s)%s"),
		UwhSignalModeName(ActiveMode), (ActiveKind == EUwhSignalKind::Start) ? TEXT("START play") : TEXT("STOP play"),
		HitOffsets.Num(), (ActiveMode == EUwhSignalMode::Buzzer) ? TEXT("blast(s)") : TEXT("strike(s)"),
		bPreview ? TEXT(" [test]") : TEXT(""));

	const int32 Slot = static_cast<int32>(ActiveMode) * 2 + static_cast<int32>(ActiveKind);
	if (PcmCache[Slot].Num() == 0) { return; }

	// A procedural wave drains its queue as it plays, so every playback (and each of the two mixes)
	// gets its own wave over the same cached samples.
	auto MakeWave = [this, Slot]() -> USoundWaveProcedural*
	{
		USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
		Wave->SetSampleRate(static_cast<uint32>(UwhSignalSynth::SampleRate));
		Wave->NumChannels = 1;
		Wave->Duration = PcmSeconds[Slot];
		Wave->bLooping = false;
		Wave->QueueAudio(PcmCache[Slot].GetData(), PcmCache[Slot].Num());
		return Wave;
	};

	if (WaterAudio)
	{
		WaterAudio->bIsUISound = bPreview;   // a test from the paused settings menu must still be heard
		WaterAudio->SetSound(MakeWave());
		WaterAudio->Play();
	}
	if (AirAudio && ActiveMode == EUwhSignalMode::Pipe)
	{
		AirAudio->bIsUISound = bPreview;
		AirAudio->SetSound(MakeWave());
		AirAudio->Play();
	}
	UpdateMix(0.f);
}

void AUwhDeckRefereeStation::StopPlayback()
{
	if (WaterAudio) { WaterAudio->Stop(); }
	if (AirAudio)   { AirAudio->Stop(); }
}

void AUwhDeckRefereeStation::UpdateMix(float DeltaSeconds)
{
	// Where the LOCAL player's camera is decides what they hear, exactly as it decides the underwater
	// post-process (ASnorkelerCharacter::IsCameraUnderwater).
	bool bUnder = false;
	if (const UWorld* World = GetWorld())
	{
		if (const APlayerController* PC = World->GetFirstPlayerController())
		{
			if (const ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(PC->GetPawn()))
			{
				bUnder = Swimmer->IsCameraUnderwater();
			}
		}
	}
	const float Target = bUnder ? 1.f : 0.f;
	UnderwaterMix = (DeltaSeconds > 0.f) ? FMath::FInterpTo(UnderwaterMix, Target, DeltaSeconds, 8.f) : Target;

	if (!bStarted) { return; }
	// Never exactly zero: a silent source may be virtualised, and a procedural one would not resume.
	const float Floor = 0.001f;
	if (ActiveMode == EUwhSignalMode::Buzzer)
	{
		if (WaterAudio)
		{
			WaterAudio->SetVolumeMultiplier(FMath::Max(Floor, BuzzerVolume * FMath::Lerp(BuzzerAirFraction, 1.f, UnderwaterMix)));
			WaterAudio->SetLowPassFilterEnabled(UnderwaterMix < 0.99f);
			WaterAudio->SetLowPassFilterFrequency(FMath::Lerp(BuzzerAirLowPassHz, 20000.f, UnderwaterMix));
		}
	}
	else
	{
		if (WaterAudio)
		{
			WaterAudio->SetLowPassFilterEnabled(false);
			WaterAudio->SetVolumeMultiplier(FMath::Max(Floor, PipeVolume * UnderwaterMix));
		}
		if (AirAudio)
		{
			AirAudio->SetVolumeMultiplier(FMath::Max(Floor, PipeVolume * (1.f - UnderwaterMix)));
		}
	}
}

bool AUwhDeckRefereeStation::GetCaption(FString& OutText, float& OutPulse) const
{
	OutPulse = 0.f;
	if (!bHasSignal || !bStarted || HitOffsets.Num() == 0) { return false; }

	const float Since = static_cast<float>(StationClock - ActiveStartTime);
	const float LastEnd = HitOffsets.Last() + HitLengths.Last();
	if (Since > LastEnd + 0.6f) { return false; }

	const TCHAR* What = (ActiveKind == EUwhSignalKind::Start) ? TEXT("START PLAY") : TEXT("STOP PLAY");
	if (ActiveMode == EUwhSignalMode::Buzzer)
	{
		OutText = FString::Printf(TEXT("UNDERWATER BUZZER  -  %s"), What);
	}
	else
	{
		OutText = (HitOffsets.Num() > 1)
			? FString::Printf(TEXT("PIPE  x%d  -  %s"), HitOffsets.Num(), What)
			: FString::Printf(TEXT("PIPE  -  %s"), What);
	}

	for (int32 Hit = 0; Hit < HitOffsets.Num(); ++Hit)
	{
		const float U = Since - HitOffsets[Hit];
		if (U < 0.f) { continue; }
		if (ActiveMode == EUwhSignalMode::Buzzer)
		{
			if (U <= HitLengths[Hit]) { OutPulse = 1.f; }
		}
		else
		{
			OutPulse = FMath::Max(OutPulse, FMath::Exp(-U / 0.12f));
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// The deck referee's pose
// ---------------------------------------------------------------------------
FVector AUwhDeckRefereeStation::PoseArm(const FVector& Shoulder, const FVector& Wrist, const FVector& Pole,
	UStaticMeshComponent* Upper, UStaticMeshComponent* Fore, UStaticMeshComponent* Hand, const FVector& HandDir)
{
	const double A = StationUpperArm;
	const double B = StationForearm;
	const FVector ToWrist = Wrist - Shoulder;
	double Dist = ToWrist.Size();
	const FVector Dir = (Dist > 1e-3) ? ToWrist / Dist : FVector(0.0, 0.0, -1.0);
	Dist = FMath::Clamp(Dist, FMath::Abs(A - B) + 1.0, A + B - 0.1);

	// Law of cosines for the shoulder angle, bent in the plane that contains the pole vector.
	const double CosA = FMath::Clamp((A * A + Dist * Dist - B * B) / (2.0 * A * Dist), -1.0, 1.0);
	const double SinA = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosA * CosA));
	FVector Perp = Pole - Dir * FVector::DotProduct(Pole, Dir);
	if (!Perp.Normalize())
	{
		Perp = FVector::CrossProduct(Dir, FVector::RightVector).GetSafeNormal();
	}
	const FVector Elbow = Shoulder + (Dir * CosA + Perp * SinA) * A;
	const FVector Reached = Shoulder + Dir * Dist;

	PlaceSegment(Upper, Shoulder, Elbow, 9.f, 9.f, false);
	PlaceSegment(Fore, Elbow, Reached, 7.5f, 7.5f, false);
	FVector PalmDir = HandDir.GetSafeNormal();
	if (PalmDir.IsNearlyZero()) { PalmDir = (Reached - Elbow).GetSafeNormal(); }
	PlaceSegment(Hand, Reached - PalmDir * 1.5, Reached + PalmDir * StationHandLength, 8.f, 4.f, true);
	return Reached;
}

void AUwhDeckRefereeStation::UpdateReferee(float DeltaSeconds)
{
	const bool bPipeMode = (ShownMode == EUwhSignalMode::Pipe);
	const bool bSignalIsPipe = bHasSignal && (ActiveMode == EUwhSignalMode::Pipe);

	// ---- readiness: the striker comes up (or the hand goes over the button) RaiseLeadSeconds before
	// the first hit and goes back down half a second after the last.
	bool bArmed = false;
	if (bHasSignal && HitOffsets.Num() > 0)
	{
		const double First = ActiveStartTime + HitOffsets[0];
		const double Last = ActiveStartTime + HitOffsets.Last() + HitLengths.Last();
		bArmed = (StationClock >= First - RaiseLeadSeconds) && (StationClock <= Last + 0.45);
	}
	Readiness = (DeltaSeconds > 0.f)
		? FMath::FInterpConstantTo(Readiness, bArmed ? 1.f : 0.f, DeltaSeconds, 3.5f)
		: (bArmed ? 1.f : 0.f);
	const float Ready = StationEase(Readiness);

	// ---- per-hit timing: a fast accelerating swing into each strike, a slower recoil after it; for
	// the buzzer, the press ramps in just before each blast and holds for its length.
	float Strike = 0.f;
	float Press = 0.f;
	if (bHasSignal)
	{
		const float Interval = (HitOffsets.Num() > 1) ? (HitOffsets[1] - HitOffsets[0]) : 1.f;
		const float WindUp = FMath::Min(0.11f, Interval * 0.45f);
		const float Recoil = FMath::Min(0.24f, Interval * 0.5f);
		const float Ramp = 0.07f;
		for (int32 Hit = 0; Hit < HitOffsets.Num(); ++Hit)
		{
			const float U = static_cast<float>(StationClock - (ActiveStartTime + HitOffsets[Hit]));
			if (bSignalIsPipe)
			{
				if (U >= -WindUp && U <= 0.f)       { Strike = FMath::Max(Strike, FMath::Square(1.f + U / WindUp)); }
				else if (U > 0.f && U < Recoil)     { Strike = FMath::Max(Strike, FMath::Square(1.f - U / Recoil)); }
			}
			else
			{
				const float Len = HitLengths[Hit];
				if (U >= -Ramp && U < 0.f)                  { Press = FMath::Max(Press, 1.f + U / Ramp); }
				else if (U >= 0.f && U <= Len)              { Press = 1.f; }
				else if (U > Len && U < Len + Ramp)         { Press = FMath::Max(Press, 1.f - (U - Len) / Ramp); }
			}
		}
	}

	// ---- right arm: the striker, resting along the thigh until it is needed -----------------------------
	{
		const float Reach = StationStrikerLength - StationStrikerGrip;
		const FVector Away = StationHorizontal(StationShoulderR - FVector(StationPipeX, StationPipeY, 0.f));
		const FVector Contact = FVector(StationPipeX, StationPipeY, WaterSurfaceLocalZ + StationPipeLength * 0.5f - StationContactBelowTop)
			+ Away * (StationPipeDiameter + StationStrikerDiameter) * 0.5f;
		const FVector ToPipe = StationHorizontal(Contact - StationShoulderR);
		const FVector ContactDir = (ToPipe + FVector(0.0, 0.0, -0.25)).GetSafeNormal();
		const FVector RaisedTip = Contact + FVector(0.0, -16.0, 40.0);
		const FVector RaisedDir = (ToPipe * 0.35 + FVector(0.0, 0.0, 1.0)).GetSafeNormal();
		const FVector RestWrist(-15.0, StationSeatY + 22.0, 62.0);
		const FVector RestDir = FVector(0.15, 1.0, -0.15).GetSafeNormal();
		const FVector RestTip = RestWrist + RestDir * Reach;

		const float Hold = bPipeMode ? Ready : 0.f;
		const float Hit = bPipeMode ? Strike : 0.f;
		FVector Tip = FMath::Lerp(RestTip, RaisedTip, Hold);
		FVector Dir = FMath::Lerp(RestDir, RaisedDir, Hold).GetSafeNormal();
		Tip = FMath::Lerp(Tip, Contact, Hit);
		Dir = FMath::Lerp(Dir, ContactDir, Hit).GetSafeNormal();

		// Keep the tip on target: if the wrist would be out of reach, swing the striker toward the
		// shoulder-to-tip line until it is not (the arm straightens into the blow).
		const double ArmMax = (StationUpperArm + StationForearm) * 0.985;
		FVector Wrist = Tip - Dir * Reach;
		for (int32 Step = 0; Step < 12 && FVector::Dist(Wrist, StationShoulderR) > ArmMax; ++Step)
		{
			Dir = FMath::Lerp(Dir, (Tip - StationShoulderR).GetSafeNormal(), 0.3).GetSafeNormal();
			Wrist = Tip - Dir * Reach;
		}
		const FVector Reached = PoseArm(StationShoulderR, Wrist, FVector(-1.0, -0.2, -0.8),
			RightUpper, RightFore, RightHand, Dir);
		PlaceSegment(Striker, Reached - Dir * StationStrikerGrip, Reached + Dir * Reach,
			StationStrikerDiameter, StationStrikerDiameter, false);
	}

	// ---- left arm: forearm on the table edge, over to the buzzer button when a blast is due ------------
	{
		const FVector RestWrist(30.0, StationSeatY - 6.0, 78.0);
		const FVector RestDir = FVector(0.4, 0.9, -0.1).GetSafeNormal();
		const FVector PressDir = (StationHorizontal(StationButtonTop - StationShoulderL) * 0.6 + FVector(0.0, 0.0, -0.8)).GetSafeNormal();
		const FVector Fingertip = FMath::Lerp(StationButtonTop + FVector(0.0, 0.0, 6.0), StationButtonTop + FVector(0.0, 0.0, 0.5),
			bPipeMode ? 0.f : Press);
		const float Hold = bPipeMode ? 0.f : Ready;
		const FVector Wrist = FMath::Lerp(RestWrist, Fingertip - PressDir * StationHandLength, Hold);
		const FVector HandDir = FMath::Lerp(RestDir, PressDir, Hold).GetSafeNormal();
		PoseArm(StationShoulderL, Wrist, FVector(1.0, -0.3, -1.0), LeftUpper, LeftFore, LeftHand, HandDir);
	}

	// ---- head: follows the puck, glances at the pipe while striking ---------------------------------
	if (HeadPivot)
	{
		FVector LookLocal = FVector(0.0, 1000.0, 0.0);   // straight out over the pool
		if (bPipeMode && Ready > 0.5f)
		{
			LookLocal = FVector(StationPipeX, StationPipeY, 0.0);
		}
		else
		{
			if (!WatchedPuck.IsValid())
			{
				if (TActorIterator<APuckActor> It(GetWorld()); It) { WatchedPuck = *It; }
			}
			if (const AActor* Puck = WatchedPuck.Get())
			{
				LookLocal = GetActorTransform().InverseTransformPosition(Puck->GetActorLocation());
			}
		}
		const FVector FromHead = LookLocal - StationHeadPivot;
		// The head's rest pose faces +Y, i.e. yaw 90 in this space.
		const float Wanted = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(FromHead.Y, FromHead.X)) - 90.f, -70.f, 70.f);
		HeadYaw = (DeltaSeconds > 0.f) ? FMath::FInterpTo(HeadYaw, Wanted, DeltaSeconds, 4.f) : Wanted;
		HeadPivot->SetRelativeRotation(FRotator(0.f, HeadYaw, 0.f));
	}
}
