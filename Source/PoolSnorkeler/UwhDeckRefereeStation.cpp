#include "UwhDeckRefereeStation.h"
#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerBodyMesh.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerSettings.h"
#include "UwhSignalSynth.h"

#include "ProceduralMeshComponent.h"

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

	// Control stand & buzzer positioned forward toward the pool, just outside the referee's left knee
	// (left knee is at X=11, Y=SY+38=-17, outer thigh ~X=18.5; pipe is on the opposite side at X=-28).
	constexpr float StationStandX = 36.f;
	constexpr float StationStandY = StationSeatY + 39.f;   // -16 cm (just outside left knee)
	constexpr float StationStandTopZ = 71.f;
	const FVector StationButtonTop(32.f, StationSeatY + 45.f, StationStandTopZ + 9.f); // (32, -10, 80)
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

	// ---- control stand, forward on the referee's left just outside the left knee ----------------
	// Deliberately NOT a table: the officials' table proper is ASnorkelerRefTable (docs/ref_table.md)
	// with its own scoreboard and its two officials, and its reserved deck box is left alone. This is
	// the small stand beside the chair that the buzzer's control box sits on, within natural forward
	// forearm reach of the seated chief referee (elbow down & back by the ribs, 90-120 deg bend).
	MakePart(TEXT("StandTop"), Cube, EPartColor::TableTop, nullptr, FVector(StationStandX, StationStandY, StationStandTopZ - 1.5f), NoRot, FVector(30.f, 30.f, 3.f));
	Segment(TEXT("StandPost"), Cyl, EPartColor::ChairFrame, FVector(StationStandX, StationStandY, 2.f), FVector(StationStandX, StationStandY, StationStandTopZ - 3.f), 5.f, 5.f, false);
	MakePart(TEXT("StandFoot"), Cube, EPartColor::ChairFrame, nullptr, FVector(StationStandX, StationStandY, 1.5f), NoRot, FVector(26.f, 26.f, 3.f));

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
	MakePart(TEXT("RefGlassL"),      Ball, EPartColor::Dark, HeadPivot, FVector( 3.6f, 10.6f, 13.0f), FRotator(0.f, -14.f, 0.f), FVector(5.6f, 1.2f, 3.8f));
	MakePart(TEXT("RefGlassR"),      Ball, EPartColor::Dark, HeadPivot, FVector(-3.6f, 10.6f, 13.0f), FRotator(0.f,  14.f, 0.f), FVector(5.6f, 1.2f, 3.8f));
	MakePart(TEXT("RefGlassBridge"), Cube, EPartColor::Dark, HeadPivot, FVector( 0.0f, 11.1f, 13.5f), NoRot,                     FVector(2.8f, 1.0f, 0.9f));
	MakePart(TEXT("RefGlassArmL"),   Cube, EPartColor::Dark, HeadPivot, FVector( 7.3f,  5.5f, 13.5f), FRotator(0.f,  -8.f, 0.f), FVector(0.9f, 10.5f, 0.9f));
	MakePart(TEXT("RefGlassArmR"),   Cube, EPartColor::Dark, HeadPivot, FVector(-7.3f,  5.5f, 13.5f), FRotator(0.f,   8.f, 0.f), FVector(0.9f, 10.5f, 0.9f));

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

	// ---- buzzer mode: control box on the stand, cable down the post & wall, underwater speaker ----
	BuzzerParts.Add(MakePart(TEXT("BuzzerBox"), Cube, EPartColor::BuzzerBox, nullptr,
		FVector(StationButtonTop.X, StationButtonTop.Y, StationStandTopZ + 3.5f), NoRot, FVector(11.f, 9.f, 7.f)));
	BuzzerParts.Add(MakePart(TEXT("BuzzerButton"), Cyl, EPartColor::Button, nullptr,
		FVector(StationButtonTop.X, StationButtonTop.Y, StationButtonTop.Z - 1.f), NoRot, FVector(4.5f, 4.5f, 2.f)));
	// Down the stand's post, then across the deck to the coping and down the wall.
	BuzzerParts.Add(Segment(TEXT("BuzzerCableDesk"), Cyl, EPartColor::Cable,
		FVector(StationButtonTop.X + 4.f, StationButtonTop.Y - 4.f, StationStandTopZ), FVector(StationStandX + 2.f, StationStandY - 2.f, 3.f), 1.2f, 1.2f, false));
	BuzzerParts.Add(Segment(TEXT("BuzzerCableDeck"), Cyl, EPartColor::Cable,
		FVector(StationStandX + 2.f, StationStandY - 2.f, 3.f), FVector(StationSpeakerX + 1.f, -8.f, 1.5f), 1.2f, 1.2f, false));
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
	PlaceSegment(CableCoping, FVector(StationSpeakerX + 1.f, -8.f, 1.5f), FVector(StationSpeakerX, 5.f, 5.f), 1.2f, 1.2f, false);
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
	BuildGeneratedReferee();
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
		// Swap right-hand mesh between open relaxed hand (Buzzer) and closed striker grip (Pipe).
		if (RefBodyMesh)
		{
			FSnkBodyBuildOptions BodyOpts;
			BodyOpts.Tier = 0;
			BodyOpts.bFine = false;
			BodyOpts.bReferee = true;
			BodyOpts.bFemale = false;
			BodyOpts.bBareHands = true;
			BodyOpts.bCloseRightHand = (ShownMode == EUwhSignalMode::Pipe);
			if (TSharedPtr<const FSnkBodyMesh> NewData = FSnorkelerBodyMeshBuilder::GetBody(BodyOpts))
			{
				RefBodyData = NewData;
				for (int32 SecIdx = 0; SecIdx < RefBodyData->Sections.Num(); ++SecIdx)
				{
					const FSnkMeshSection& Sec = RefBodyData->Sections[SecIdx];
					if (Sec.Positions.IsEmpty()) { RefBodyMesh->ClearMeshSection(SecIdx); continue; }
					TArray<FVector> Verts; Verts.SetNum(Sec.Positions.Num());
					TArray<FVector> Norms; Norms.SetNum(Sec.Normals.Num());
					for (int32 i = 0; i < Sec.Positions.Num(); ++i)
					{
						Verts[i] = FVector(Sec.Positions[i]);
						Norms[i] = FVector(Sec.Normals[i]);
					}
					TArray<FVector2D> EmptyUV;
					TArray<FProcMeshTangent> EmptyTan;
					RefBodyMesh->CreateMeshSection(SecIdx, Verts, Sec.Indices, Norms, EmptyUV, Sec.Colors, EmptyTan, false);
				}
				bRefSkinInitialized = false;
			}
		}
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

	// In the language the rest of the HUD is in (docs/localization.md): the rig's own name, then
	// START / STOP, and for a hammered series how many strikes it is.
	const TCHAR* const What = SnkText((ActiveKind == EUwhSignalKind::Start)
		? ESnorkelerText::HudSignalStart : ESnorkelerText::HudSignalStop);
	const TCHAR* const Rig = USnorkelerSettings::GetSignalModeLabel(ActiveMode);
	OutText = (ActiveMode == EUwhSignalMode::Pipe && HitOffsets.Num() > 1)
		? FString::Printf(TEXT("%s  x%d   %s"), Rig, HitOffsets.Num(), What)
		: FString::Printf(TEXT("%s   %s"), Rig, What);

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

	// Exact generated-body shoulder positions in station space (RefBodyRoot + Spine pitched -6 deg).
	FVector ShR = StationShoulderR;
	FVector ShL = StationShoulderL;
	if (RefBodyRoot)
	{
		const FQuat SpineQ = FRotator(-6.f, 0.f, 0.f).Quaternion();
		const FVector3f PelvisB = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::Pelvis));
		const FVector3f ShRB    = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::ShoulderR));
		const FVector3f ShLB    = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::ShoulderL));
		const FTransform RootXf(RefBodyRoot->GetRelativeRotation(), RefBodyRoot->GetRelativeLocation());
		ShR = RootXf.TransformPosition(FVector(PelvisB) + SpineQ.RotateVector(FVector(ShRB - PelvisB)));
		ShL = RootXf.TransformPosition(FVector(PelvisB) + SpineQ.RotateVector(FVector(ShLB - PelvisB)));
	}

	// ---- right arm: striker in pipe mode, open hand relaxed on the right thigh in buzzer mode ----------
	{
		constexpr double FistAlongFore = 11.2; // wrist-to-grip-pocket distance along hand -Z
		constexpr double FistPalmShift = 3.1;  // palm offset into the wrapped fingers/thumb pocket
		const float Reach = StationStrikerLength - StationStrikerGrip;
		const FVector Away = StationHorizontal(ShR - FVector(StationPipeX, StationPipeY, 0.f));
		// Striker arrives end-on: pipe radius + 0.1 cm clearance (no striker radius) so the flat end visibly meets the pipe.
		const FVector Contact = FVector(StationPipeX, StationPipeY, WaterSurfaceLocalZ + StationPipeLength * 0.5f - StationContactBelowTop)
			+ Away * (StationPipeDiameter * 0.5f + 0.1f);
		const FVector ToPipe = StationHorizontal(Contact - ShR);
		const FVector ContactDir = (ToPipe + FVector(0.0, 0.0, -0.22)).GetSafeNormal();
		const FVector RaisedTip = Contact + FVector(0.0, -16.0, 38.0);
		const FVector RaisedDir = (ToPipe * 0.35 + FVector(0.0, 0.0, 1.0)).GetSafeNormal();
		const FVector RestFist(-15.0, StationSeatY + 30.0, 62.0);
		const FVector RestDir = FVector(0.10, 1.0, -0.10).GetSafeNormal();
		const FVector RestTip = RestFist + RestDir * Reach;

		const FVector ArmPole(-0.85, -0.35, -0.85);
		if (!bPipeMode)
		{
			// Buzzer mode: right hand holds nothing, so relax it naturally on the right thigh.
			const FVector ThighDir = FVector(0.08, 0.96, -0.26).GetSafeNormal();
			const FVector ThighWrist(-14.5, StationSeatY + 25.0, 62.0);
			PoseArm(ShR, ThighWrist, ArmPole, RightUpper, RightFore, RightHand, ThighDir);
		}
		else
		{
			const float Hold = Ready;
			const float Hit = Strike;
			FVector Tip = FMath::Lerp(RestTip, RaisedTip, Hold);
			FVector Dir = FMath::Lerp(RestDir, RaisedDir, Hold).GetSafeNormal();
			Tip = FMath::Lerp(Tip, Contact, Hit);
			Dir = FMath::Lerp(Dir, ContactDir, Hit).GetSafeNormal();

			// Helper matching SkinSeatedReferee's HandR palm (-Y) direction in station space so the
			// striker shaft sits dead-center inside the wrapped fingers & thumb (0, -3.1, -11.2).
			auto CalcFist = [&](const FVector& W, const FVector& ForeD, const FVector& StickD) -> FVector
			{
				const FVector HandZ = -ForeD;
				const FVector HandX = (StickD - HandZ * FVector::DotProduct(StickD, HandZ)).GetSafeNormal();
				const FVector HandY = FVector::CrossProduct(HandZ, HandX).GetSafeNormal(); // +Y = back of hand, -Y = palm
				return W + ForeD * FistAlongFore - HandY * FistPalmShift;
			};

			const double ArmMax = (StationUpperArm + StationForearm) * 0.985;
			FVector TargetFist = Tip - Dir * Reach;
			FVector ForeGuess = (TargetFist - ShR).GetSafeNormal();
			FVector Wrist = TargetFist - ForeGuess * FistAlongFore;
			for (int32 Step = 0; Step < 14 && FVector::Dist(Wrist, ShR) > ArmMax; ++Step)
			{
				Dir = FMath::Lerp(Dir, (Tip - ShR).GetSafeNormal(), 0.25).GetSafeNormal();
				TargetFist = Tip - Dir * Reach;
				ForeGuess = (TargetFist - ShR).GetSafeNormal();
				Wrist = TargetFist - ForeGuess * FistAlongFore;
			}
			FVector Reached = Wrist;
			FVector RightForeDir = ForeGuess;
			for (int32 Iter = 0; Iter < 4; ++Iter)
			{
				Reached = PoseArm(ShR, Wrist, ArmPole, RightUpper, RightFore, RightHand, Dir);
				const FVector Elbow = RightUpper ? (RightUpper->GetRelativeLocation() * 2.0 - ShR) : (ShR + FVector(0.0, 0.0, -29.0));
				RightForeDir = (Reached - Elbow).GetSafeNormal();
				const FVector ActualFist = CalcFist(Reached, RightForeDir, Dir);
				const FVector Err = TargetFist - ActualFist;
				if (Err.SizeSquared() < 1e-4) { break; }
				Wrist += Err;
				if (FVector::Dist(Wrist, ShR) > ArmMax)
				{
					Wrist = ShR + (Wrist - ShR).GetSafeNormal() * ArmMax;
				}
			}
			Reached = PoseArm(ShR, Wrist, ArmPole, RightUpper, RightFore, RightHand, Dir);
			const FVector Elbow = RightUpper ? (RightUpper->GetRelativeLocation() * 2.0 - ShR) : (ShR + FVector(0.0, 0.0, -29.0));
			RightForeDir = (Reached - Elbow).GetSafeNormal();
			const FVector FistCentre = CalcFist(Reached, RightForeDir, Dir);
			const FVector StrikerDir = (Hit > 0.01f || Hold > 0.01f) ? (Tip - FistCentre).GetSafeNormal() : Dir;
			PlaceSegment(Striker, FistCentre - StrikerDir * StationStrikerGrip, FistCentre + StrikerDir * Reach,
				StationStrikerDiameter, StationStrikerDiameter, false);
		}
	}

	// ---- left arm: upper arm close to ribs, elbow down & back, forearm reaching forward --------
	{
		constexpr double GenHandTipLen = 15.0; // wrist to fingertip on generated Tier 0 hand
		const FVector LeftPole(0.18, -0.78, -0.85); // elbow down and back close to ribs
		if (bPipeMode)
		{
			// In pipe mode the left hand rests naturally on the left thigh.
			const FVector ThighDir = FVector(-0.08, 0.96, -0.26).GetSafeNormal();
			const FVector ThighWrist(14.5, StationSeatY + 25.0, 62.0);
			PoseArm(ShL, ThighWrist, LeftPole, LeftUpper, LeftFore, LeftHand, ThighDir);
		}
		else
		{
			// Rest: hand resting on the stand beside the yellow box; Raised: poised above red button
			// with minimal wrist bend; Pressed: fingertips resting on top of the red button cap.
			const FVector RestTip(StationStandX + 7.5, StationStandY - 1.0, StationStandTopZ + 2.2);
			const FVector RaisedTip = StationButtonTop + FVector(0.0, 2.2, 4.5);
			const FVector PressTip  = StationButtonTop + FVector(0.0, 2.2, 1.9);

			const FVector RestDir   = FVector(0.28, 0.94, -0.18).GetSafeNormal();
			const FVector RaisedDir = FVector(0.16, 0.97, -0.18).GetSafeNormal();
			const FVector PressDir  = FVector(0.14, 0.95, -0.28).GetSafeNormal();

			FVector Tip = FMath::Lerp(RestTip, RaisedTip, Ready);
			Tip = FMath::Lerp(Tip, PressTip, Press);
			FVector HandDir = FMath::Lerp(RestDir, RaisedDir, Ready);
			HandDir = FMath::Lerp(HandDir, PressDir, Press).GetSafeNormal();
			const FVector Wrist = Tip - HandDir * GenHandTipLen;
			PoseArm(ShL, Wrist, LeftPole, LeftUpper, LeftFore, LeftHand, HandDir);
		}
	}

	if (RefBodyMesh && RefBodyData.IsValid())
	{
		const FVector RElbow = RightUpper ? (RightUpper->GetRelativeLocation() * 2.0 - ShR) : (ShR + FVector(0.0, 0.0, -29.0));
		const FVector RWrist = RightFore ? (RightFore->GetRelativeLocation() * 2.0 - RElbow) : (RElbow + FVector(0.0, 20.0, 0.0));
		const FVector LElbow = LeftUpper ? (LeftUpper->GetRelativeLocation() * 2.0 - ShL) : (ShL + FVector(0.0, 0.0, -29.0));
		const FVector LWrist = LeftFore ? (LeftFore->GetRelativeLocation() * 2.0 - LElbow) : (LElbow + FVector(0.0, 20.0, 0.0));
		SkinSeatedReferee(RElbow, RWrist, LElbow, LWrist);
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

void AUwhDeckRefereeStation::BuildGeneratedReferee()
{
	if (!FApp::CanEverRender()) { return; }

	FSnkBodyBuildOptions BodyOpts;
	BodyOpts.Tier = 0;
	BodyOpts.bReferee = true;
	BodyOpts.bFine = false;
	BodyOpts.Build = static_cast<int32>(ESnkBuild::Athletic);
	BodyOpts.bBareHands = true;
	BodyOpts.bCloseRightHand = (USnorkelerSettings::GetSignalMode() == EUwhSignalMode::Pipe);
	RefBodyData = FSnorkelerBodyMeshBuilder::GetBody(BodyOpts);
	if (!RefBodyData.IsValid()) { return; }

	const FVector3f PelvisBind = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::Pelvis));
	const FVector3f HeadBind   = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::Head));
	// With Spine pitched +6 deg forward (+Y in station space), place RefBodyRoot so the skinned Head
	// bone lands directly at HeadPivot + (0, 1, 12) = (0, StationSeatY + 7, 132), seating the head flush on the neck.
	const float SpineRad = FMath::DegreesToRadians(6.f);
	const float TorsoLen = HeadBind.Z - PelvisBind.Z;
	const float HeadFwd  = TorsoLen * FMath::Sin(SpineRad);
	const float HeadUp   = PelvisBind.Z + TorsoLen * FMath::Cos(SpineRad);
	RefBodyRoot = NewObject<USceneComponent>(this, TEXT("RefGenBodyRoot"));
	RefBodyRoot->SetupAttachment(Root);
	RefBodyRoot->SetRelativeLocation(FVector(0.0, (StationSeatY + 7.0) - HeadFwd, 132.0 - HeadUp));
	RefBodyRoot->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
	RefBodyRoot->RegisterComponent();

	RefBodyMesh = NewObject<UProceduralMeshComponent>(this, TEXT("RefGenBody"));
	RefBodyMesh->SetupAttachment(RefBodyRoot);
	RefBodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
#if PLATFORM_IOS || PLATFORM_ANDROID
	const bool bShadow = false;
#else
	const bool bShadow = (!GetWorld() || GetWorld()->GetFeatureLevel() > ERHIFeatureLevel::ES3_1);
#endif
	RefBodyMesh->SetCastShadow(bShadow);
	RefBodyMesh->RegisterComponent();

	UMaterialInterface* SkinMatBase = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Skin.M_Skin"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	UMaterialInstanceDynamic* SkinMid = SkinMatBase ? UMaterialInstanceDynamic::Create(SkinMatBase, this) : nullptr;
	if (SkinMid)
	{
		SkinMid->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.62f, 0.42f, 0.30f));
		SkinMid->SetScalarParameterValue(TEXT("Roughness"), 0.50f);
		SkinMid->SetScalarParameterValue(TEXT("Wetness"), 0.0f);
	}
	UMaterialInterface* SkinMat = SkinMid ? static_cast<UMaterialInterface*>(SkinMid) : ColorMaterials[static_cast<int32>(EPartColor::Skin)].Get();
	UMaterialInterface* ShortsMat = ColorMaterials[static_cast<int32>(EPartColor::Shorts)];
	UMaterialInterface* ShirtMat = ColorMaterials[static_cast<int32>(EPartColor::Shirt)];

	for (int32 SecIdx = 0; SecIdx < RefBodyData->Sections.Num(); ++SecIdx)
	{
		const FSnkMeshSection& Sec = RefBodyData->Sections[SecIdx];
		if (Sec.Positions.IsEmpty()) { continue; }
		TArray<FVector> Verts; Verts.SetNum(Sec.Positions.Num());
		TArray<FVector> Norms; Norms.SetNum(Sec.Normals.Num());
		for (int32 i = 0; i < Sec.Positions.Num(); ++i)
		{
			Verts[i] = FVector(Sec.Positions[i]);
			Norms[i] = FVector(Sec.Normals[i]);
		}
		TArray<FVector2D> EmptyUV;
		TArray<FProcMeshTangent> EmptyTan;
		RefBodyMesh->CreateMeshSection(SecIdx, Verts, Sec.Indices, Norms, EmptyUV, Sec.Colors, EmptyTan, false);
		UMaterialInterface* Mat = SkinMat;
		if (SecIdx == static_cast<int32>(ESnkBodySection::Suit)) { Mat = ShortsMat; }
		else if (SecIdx == static_cast<int32>(ESnkBodySection::Top)) { Mat = ShirtMat; }
		RefBodyMesh->SetMaterial(SecIdx, Mat);
	}

	FSnkHeadOptions HeadOpts;
	HeadOpts.Tier = 0;
	HeadOpts.bFine = false;
	HeadOpts.bFemale = false;
	HeadOpts.bBare = true;
	HeadOpts.Face = 1;
	if (TSharedPtr<const FSnkBodyMesh> HeadData = FSnorkelerBodyMeshBuilder::GetHead(HeadOpts))
	{
		if (HeadData->Sections.Num() > 0 && !HeadData->Sections[0].Positions.IsEmpty())
		{
			const FSnkMeshSection& Sec = HeadData->Sections[0];
			RefHeadMesh = NewObject<UProceduralMeshComponent>(this, TEXT("RefGenHead"));
			RefHeadMesh->SetupAttachment(HeadPivot);
			RefHeadMesh->SetRelativeLocation(FVector(0.0, 1.0, 12.0));
			RefHeadMesh->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
			RefHeadMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			RefHeadMesh->SetCastShadow(bShadow);
			RefHeadMesh->RegisterComponent();

			TArray<FVector> Verts; Verts.SetNum(Sec.Positions.Num());
			TArray<FVector> Norms; Norms.SetNum(Sec.Normals.Num());
			for (int32 i = 0; i < Sec.Positions.Num(); ++i)
			{
				Verts[i] = FVector(Sec.Positions[i]);
				Norms[i] = FVector(Sec.Normals[i]);
			}
			TArray<FProcMeshTangent> EmptyTan;
			RefHeadMesh->CreateMeshSection(0, Verts, Sec.Indices, Norms, Sec.Paint, Sec.Colors, EmptyTan, false);
			RefHeadMesh->SetMaterial(0, SkinMat);
		}
	}

	for (UStaticMeshComponent* Part : Parts)
	{
		if (!Part) { continue; }
		const FString N = Part->GetName();
		if (N == TEXT("RefHips") || N.StartsWith(TEXT("RefThigh")) || N.StartsWith(TEXT("RefShin"))
			|| N == TEXT("RefTorso") || N.StartsWith(TEXT("RefShoulder")) || N == TEXT("RefNeck")
			|| N == TEXT("RefHead") || N.StartsWith(TEXT("RefUpperArm")) || N.StartsWith(TEXT("RefForearm"))
			|| N.StartsWith(TEXT("RefHand")))
		{
			Part->SetVisibility(false, false);
		}
	}
}

void AUwhDeckRefereeStation::SkinSeatedReferee(const FVector& RightElbow, const FVector& RightWrist,
	const FVector& LeftElbow, const FVector& LeftWrist)
{
	if (!RefBodyMesh || !RefBodyData.IsValid() || !RefBodyRoot) { return; }

	// Re-skin only when the referee's pose actually changed.
	if (bRefSkinInitialized
		&& FVector::DistSquared(RightElbow, LastSkinRightElbow) < 1e-4
		&& FVector::DistSquared(RightWrist, LastSkinRightWrist) < 1e-4
		&& FVector::DistSquared(LeftElbow,  LastSkinLeftElbow)  < 1e-4
		&& FVector::DistSquared(LeftWrist,  LastSkinLeftWrist)  < 1e-4
		&& FMath::Abs(HeadYaw - LastSkinHeadYaw) < 1e-2f)
	{
		return;
	}
	bRefSkinInitialized = true;
	LastSkinRightElbow = RightElbow;
	LastSkinRightWrist = RightWrist;
	LastSkinLeftElbow  = LeftElbow;
	LastSkinLeftWrist  = LeftWrist;
	LastSkinHeadYaw    = HeadYaw;

	constexpr int32 NumBones = static_cast<int32>(ESnkBodyBone::Count);
	FQuat LocalRot[NumBones];
	for (int32 b = 0; b < NumBones; ++b) { LocalRot[b] = FQuat::Identity; }

	auto PitchQ = [](float Deg) { return FRotator(Deg, 0.f, 0.f).Quaternion(); };
	LocalRot[static_cast<int32>(ESnkBodyBone::Spine)]  = PitchQ(-6.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::HipL)]   = PitchQ(84.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::HipR)]   = PitchQ(84.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::KneeL)]  = PitchQ(-82.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::KneeR)]  = PitchQ(-82.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::AnkleL)] = PitchQ(-2.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::AnkleR)] = PitchQ(-2.f);
	LocalRot[static_cast<int32>(ESnkBodyBone::Head)]   = FRotator(0.f, HeadYaw, 0.f).Quaternion();

	auto ToBodyDir = [](const FVector& D) -> FVector { return FVector(D.Y, -D.X, D.Z).GetSafeNormal(); };
	const FQuat SpineQ = LocalRot[static_cast<int32>(ESnkBodyBone::Spine)];

	const FVector3f PelvisB = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::Pelvis));
	const FVector3f ShRB    = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::ShoulderR));
	const FVector3f ShLB    = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(ESnkBodyBone::ShoulderL));
	const FTransform RootXf(RefBodyRoot->GetRelativeRotation(), RefBodyRoot->GetRelativeLocation());
	const FVector GenShR = RootXf.TransformPosition(FVector(PelvisB) + SpineQ.RotateVector(FVector(ShRB - PelvisB)));
	const FVector GenShL = RootXf.TransformPosition(FVector(PelvisB) + SpineQ.RotateVector(FVector(ShLB - PelvisB)));

	{
		const FVector UpperDir = ToBodyDir(RightElbow - GenShR);
		const FVector ForeDir  = ToBodyDir(RightWrist - RightElbow);
		const FQuat ShWorld = FQuat::FindBetweenNormals(FVector(0.0, 0.0, -1.0), UpperDir);
		LocalRot[static_cast<int32>(ESnkBodyBone::ShoulderR)] = SpineQ.Inverse() * ShWorld;
		// Orient the forearm itself to the hand's roll (palm down in buzzer mode, grip-aligned in pipe mode)
		// so LocalRot[HandR] stays near identity with zero 180-deg forearm twist pinch.
		FQuat ForeWorld;
		if (Striker && ShownMode == EUwhSignalMode::Pipe)
		{
			const FVector StrikerAxisBody = ToBodyDir(Striker->GetRelativeRotation().RotateVector(FVector::UpVector));
			ForeWorld = FRotationMatrix::MakeFromZX(-ForeDir, StrikerAxisBody).ToQuat();
		}
		else
		{
			ForeWorld = FRotationMatrix::MakeFromZY(-ForeDir, FVector(0.0, 0.0, 1.0)).ToQuat();
		}
		LocalRot[static_cast<int32>(ESnkBodyBone::ElbowR)] = ShWorld.Inverse() * ForeWorld;
		LocalRot[static_cast<int32>(ESnkBodyBone::HandR)]  = FQuat::Identity;
	}
	{
		const FVector UpperDir = ToBodyDir(LeftElbow - GenShL);
		const FVector ForeDir  = ToBodyDir(LeftWrist - LeftElbow);
		const FQuat ShWorld = FQuat::FindBetweenNormals(FVector(0.0, 0.0, -1.0), UpperDir);
		LocalRot[static_cast<int32>(ESnkBodyBone::ShoulderL)] = SpineQ.Inverse() * ShWorld;
		// Orient the forearm itself palm-down (+Y -> -Z) so LocalRot[HandL] only carries the small
		// wrist pitch (0..15 deg), never a 180-deg twist pinch across the forearm rings.
		const FQuat ForeWorld = FRotationMatrix::MakeFromZY(-ForeDir, FVector(0.0, 0.0, -1.0)).ToQuat();
		LocalRot[static_cast<int32>(ESnkBodyBone::ElbowL)] = ShWorld.Inverse() * ForeWorld;
		FVector TargetHandDir = ForeDir;
		if (ShownMode == EUwhSignalMode::Buzzer)
		{
			const FVector ToBtn = StationButtonTop - LeftWrist;
			if (ToBtn.Size() < 22.0)
			{
				const double BtnBlend = (LeftWrist.Z < StationButtonTop.Z + 3.0) ? 0.50 : 0.20;
				TargetHandDir = FMath::Lerp(ForeDir, ToBodyDir(ToBtn), BtnBlend).GetSafeNormal();
			}
			else
			{
				TargetHandDir = FMath::Lerp(ForeDir, ToBodyDir(FVector(0.28, 0.94, -0.18)), 0.35).GetSafeNormal();
			}
		}
		const FQuat HandWorld = FRotationMatrix::MakeFromZY(-TargetHandDir, FVector(0.0, 0.0, -1.0)).ToQuat();
		LocalRot[static_cast<int32>(ESnkBodyBone::HandL)] = ForeWorld.Inverse() * HandWorld;
	}

	FTransform BoneBody[NumBones];
	BoneBody[0] = FTransform::Identity;
	for (int32 b = 1; b < NumBones; ++b)
	{
		const int32 Parent = FSnorkelerBodyMeshBuilder::GetParent(b);
		const FTransform Local(LocalRot[b], FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(b)));
		BoneBody[b] = Local * BoneBody[Parent];
	}

	const int32 NumKeys = RefBodyData->Keys.Num();
	TArray<FTransform> Palette;
	Palette.SetNum(NumKeys);
	for (int32 k = 0; k < NumKeys; ++k)
	{
		const FSnkSkinKey Key = RefBodyData->Keys[k];
		const int32 Bone = Key.Bone;
		const int32 Parent = FSnorkelerBodyMeshBuilder::GetParent(Bone);
		const FVector BindPos(FSnorkelerBodyMeshBuilder::GetBindPosition(Bone));
		const FQuat PartRot = (Bone > 0) ? FSnorkelerBodyMeshBuilder::PartialRotation(Bone, LocalRot[Bone], Key.Blend) : FQuat::Identity;
		const FTransform ParentT = (Parent >= 0) ? BoneBody[Parent] : FTransform::Identity;
		const FTransform JointT(PartRot, FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(Bone)));
		const FTransform WorldJ = JointT * ParentT;
		Palette[k] = FTransform(FQuat::Identity, -BindPos) * WorldJ;
	}

	for (int32 SecIdx = 0; SecIdx < RefBodyData->Sections.Num(); ++SecIdx)
	{
		const FSnkMeshSection& Sec = RefBodyData->Sections[SecIdx];
		if (Sec.Positions.IsEmpty()) { continue; }
		TArray<FVector> Verts; Verts.SetNum(Sec.Positions.Num());
		TArray<FVector> Norms; Norms.SetNum(Sec.Normals.Num());
		for (int32 i = 0; i < Sec.Positions.Num(); ++i)
		{
			const FTransform& T = Palette[Sec.KeyIndex[i]];
			Verts[i] = T.TransformPosition(FVector(Sec.Positions[i]));
			Norms[i] = T.TransformVectorNoScale(FVector(Sec.Normals[i]));
		}
		TArray<FVector2D> EmptyUV;
		TArray<FProcMeshTangent> EmptyTan;
		RefBodyMesh->UpdateMeshSection(SecIdx, Verts, Norms, EmptyUV, Sec.Colors, EmptyTan);
	}
}
