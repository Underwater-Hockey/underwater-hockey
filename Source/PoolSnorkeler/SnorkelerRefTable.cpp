// Underwater Hockey - the referees' table, its scoreboard and the two table officials.
// See SnorkelerRefTable.h and docs/ref_table.md.
//
// NOTE on unity builds: every file-local helper here carries a "SnkRefTable" prefix, because UBT
// merges the module's anonymous namespaces into one translation unit.

#include "SnorkelerRefTable.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGraphicsSettings.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerMovementComponent.h"
#include "PuckActor.h"

#include "Components/CapsuleComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

namespace
{
	// ---- layout (cm, actor-local; origin on the deck surface under the table centre, +Y toward the pool) ----
	/** Table top: 320 x 80, 4 thick, upper face at 76 (a standard table height). */
	constexpr float SnkRefTableTopZ = 76.f;
	/** Board housing: 188 wide, 14 deep, Z 80..191, front face at local Y +15. */
	constexpr float SnkRefTableBoardFrontY = 15.f;
	/** Text sits 2.5 cm proud of the housing (the light panel is 1.2 cm proud). */
	constexpr float SnkRefTableTextY = 17.5f;
	/** Centre X of the White (left, seen from the pool) and Black (right) score panels. */
	constexpr float SnkRefTablePanelX = 46.f;
	constexpr float SnkRefTableLabelZ = 178.f;
	constexpr float SnkRefTableScoreZ = 138.f;
	constexpr float SnkRefTableStatusZ = 94.f;
	/** TextRender world sizes: digits ~45 cm tall at 64 -> ~20 px at 20 m on a phone. */
	constexpr float SnkRefTableScoreSize = 64.f;
	constexpr float SnkRefTableLabelSize = 18.f;
	constexpr float SnkRefTableStatusSize = 20.f;
	/** Officials: how many deferred attempts to find the deck before standing them there anyway. */
	constexpr int32 SnkRefTableMaxSpawnAttempts = 10;
	constexpr float SnkRefTableSpawnRetrySeconds = 0.5f;

	/** A text line on the board. TextRender meshes face their local +X and run along local -Y, so a
	    yaw of 90 turns them toward the pool (+Y) and reads left-to-right along world +X, i.e. White on
	    the left for a viewer in the water. */
	UTextRenderComponent* SnkRefTableMakeText(AActor* Owner, USceneComponent* Parent, const TCHAR* Name,
		const FVector& RelLoc, float WorldSize, const FColor& Color, const TCHAR* Initial)
	{
		UTextRenderComponent* T = Owner->CreateDefaultSubobject<UTextRenderComponent>(Name);
		T->SetupAttachment(Parent);
		T->SetRelativeLocation(RelLoc);
		T->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
		T->SetHorizontalAlignment(EHTA_Center);
		T->SetVerticalAlignment(EVRTA_TextCenter);
		T->SetWorldSize(WorldSize);
		T->SetTextRenderColor(Color);
		T->SetText(FText::FromString(Initial));
		T->SetCastShadow(false);
		T->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		T->SetCanEverAffectNavigation(false);
		return T;
	}

	UInstancedStaticMeshComponent* SnkRefTableMakeParts(AActor* Owner, USceneComponent* Parent, const TCHAR* Name, UStaticMesh* Mesh)
	{
		UInstancedStaticMeshComponent* C = Owner->CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
		C->SetupAttachment(Parent);
		if (Mesh) { C->SetStaticMesh(Mesh); }
		// Solid to a swimmer walking the deck, but invisible to the camera probe, so a player climbing
		// out beside it or swimming along the south wall never has the boom collapse onto the table.
		C->SetCollisionProfileName(TEXT("BlockAll"));
		C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		C->SetCanEverAffectNavigation(false);
		return C;
	}

	/** A box instance by centre and full size (the engine cube is 100 cm). */
	void SnkRefTableAddBox(UInstancedStaticMeshComponent* ISM, const FVector& Centre, const FVector& Size)
	{
		if (ISM) { ISM->AddInstance(FTransform(FQuat::Identity, Centre, Size / 100.0)); }
	}
}

// ===========================================================================
// ASnorkelerTableOfficialController
// ===========================================================================
ASnorkelerTableOfficialController::ASnorkelerTableOfficialController()
{
	PrimaryActorTick.bCanEverTick = true;
	// The look is aimed by UpdateControlRotation below, never read back off the pawn.
	bSetControlRotationFromPawnOrientation = false;
	bWantsPlayerState = false;
}

void ASnorkelerTableOfficialController::UpdateControlRotation(float DeltaTime, bool /*bUpdatePawn*/)
{
	// Deliberately no Super: AAIController's version would FaceRotation the pawn toward the focus.
	APawn* const MyPawn = GetPawn();
	UWorld* const World = GetWorld();
	if (!MyPawn || !World) { return; }

	if (!WatchedPuck.IsValid() && World->GetTimeSeconds() >= NextPuckSearchTime)
	{
		NextPuckSearchTime = World->GetTimeSeconds() + 2.0;
		// A bare iterator test, not a for-with-break: Apple clang rejects a loop whose increment can
		// never run (-Wunreachable-code-loop-increment under -Werror).
		TActorIterator<APuckActor> It(World);
		if (It) { WatchedPuck = *It; }
	}

	const FVector Eye = MyPawn->GetPawnViewLocation();
	FVector Target;
	if (const APuckActor* Puck = WatchedPuck.Get())
	{
		Target = Puck->GetActorLocation();
	}
	else
	{
		// No puck: look out over the middle of the pool.
		Target = Eye + MyPawn->GetActorForwardVector() * 1500.0 - FVector(0.0, 0.0, 300.0);
	}

	FRotator Want = (Target - Eye).Rotation();
	Want.Roll = 0.f;
	SetControlRotation(FMath::RInterpTo(GetControlRotation(), Want, DeltaTime, LookInterpSpeed));
}

// ===========================================================================
// ASnorkelerRefTable
// ===========================================================================
ASnorkelerRefTable::ASnorkelerRefTable()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> SnkRefTableCube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	CubeMesh = SnkRefTableCube.Object;

	TableRoot = CreateDefaultSubobject<USceneComponent>(TEXT("TableRoot"));
	TableRoot->SetMobility(EComponentMobility::Movable);
	SetRootComponent(TableRoot);

	LightParts = SnkRefTableMakeParts(this, TableRoot, TEXT("LightParts"), CubeMesh);
	DarkParts  = SnkRefTableMakeParts(this, TableRoot, TEXT("DarkParts"), CubeMesh);

	WhiteLabelText = SnkRefTableMakeText(this, TableRoot, TEXT("WhiteLabelText"),
		FVector(-SnkRefTablePanelX, SnkRefTableTextY, SnkRefTableLabelZ), SnkRefTableLabelSize, WhiteTeamTextColor, TEXT("WHITE"));
	WhiteScoreText = SnkRefTableMakeText(this, TableRoot, TEXT("WhiteScoreText"),
		FVector(-SnkRefTablePanelX, SnkRefTableTextY, SnkRefTableScoreZ), SnkRefTableScoreSize, WhiteTeamTextColor, TEXT("0"));
	BlackLabelText = SnkRefTableMakeText(this, TableRoot, TEXT("BlackLabelText"),
		FVector(SnkRefTablePanelX, SnkRefTableTextY, SnkRefTableLabelZ), SnkRefTableLabelSize, BlackTeamTextColor, TEXT("BLACK"));
	BlackScoreText = SnkRefTableMakeText(this, TableRoot, TEXT("BlackScoreText"),
		FVector(SnkRefTablePanelX, SnkRefTableTextY, SnkRefTableScoreZ), SnkRefTableScoreSize, BlackTeamTextColor, TEXT("0"));
	StatusText = SnkRefTableMakeText(this, TableRoot, TEXT("StatusText"),
		FVector(0.f, SnkRefTableTextY, SnkRefTableStatusZ), SnkRefTableStatusSize, StatusTextColor, TEXT(""));
}

void ASnorkelerRefTable::BeginPlay()
{
	Super::BeginPlay();

	if (bPlaceAtDeckSpot) { PlaceOnDeck(); }
	BuildTable();

	// Colours may have been edited on the instance after construction.
	if (WhiteLabelText) { WhiteLabelText->SetTextRenderColor(WhiteTeamTextColor); }
	if (WhiteScoreText) { WhiteScoreText->SetTextRenderColor(WhiteTeamTextColor); }
	if (BlackLabelText) { BlackLabelText->SetTextRenderColor(BlackTeamTextColor); }
	if (BlackScoreText) { BlackScoreText->SetTextRenderColor(BlackTeamTextColor); }
	if (StatusText)     { StatusText->SetTextRenderColor(StatusTextColor); }

	SetActorTickInterval(FMath::Max(RefreshInterval, 0.05f));
	RefreshScoreboard();

	// The officials a moment later: a venue may still be putting its deck into the world this frame,
	// and they need a floor under them to stand on.
	if (bSpawnOfficials)
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(OfficialSpawnTimer, this, &ASnorkelerRefTable::SpawnOfficials,
				SnkRefTableSpawnRetrySeconds, false);
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[RefTable] officials' table at %s"), *GetActorLocation().ToCompactString());
}

void ASnorkelerRefTable::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(OfficialSpawnTimer);
	}
	// The table owns its officials: removing the table removes them (a level teardown takes them anyway).
	if (EndPlayReason == EEndPlayReason::Destroyed)
	{
		for (const TWeakObjectPtr<ASnorkelerCharacter>& Weak : Officials)
		{
			if (ASnorkelerCharacter* Official = Weak.Get())
			{
				if (AController* Brain = Official->GetController()) { Brain->Destroy(); }
				Official->Destroy();
			}
		}
		Officials.Reset();
	}
	Super::EndPlay(EndPlayReason);
}

void ASnorkelerRefTable::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	RefreshScoreboard();
}

TArray<ASnorkelerCharacter*> ASnorkelerRefTable::GetOfficials() const
{
	TArray<ASnorkelerCharacter*> Out;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& Weak : Officials)
	{
		if (ASnorkelerCharacter* Official = Weak.Get()) { Out.Add(Official); }
	}
	return Out;
}

// ---------------------------------------------------------------------------
// Placement and geometry
// ---------------------------------------------------------------------------
bool ASnorkelerRefTable::TraceDeckZ(const FVector& At, double& OutZ) const
{
	const UWorld* World = GetWorld();
	if (!World) { return false; }
	// From just under the top of the clear box (Z 300) down past the deck: an indoor roof is never hit,
	// and the table's own parts are ignored so an official's probe finds the deck behind it.
	const FVector Start(At.X, At.Y, 250.0);
	const FVector End(At.X, At.Y, -250.0);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SnkRefTableDeck), false, this);
	FHitResult Hit;
	if (World->LineTraceSingleByObjectType(Hit, Start, End, Objects, Params) && Hit.ImpactNormal.Z > 0.7)
	{
		OutZ = Hit.ImpactPoint.Z;
		return true;
	}
	return false;
}

void ASnorkelerRefTable::PlaceOnDeck()
{
	FVector Spot = DeckSpot;
	double DeckZ = 0.0;
	if (TraceDeckZ(Spot, DeckZ)) { Spot.Z = DeckZ; }
	SetActorLocationAndRotation(Spot, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
}

void ASnorkelerRefTable::RepositionForPool(const FVector& NewDeckSpot)
{
	DeckSpot = NewDeckSpot;
	PlaceOnDeck();
	const FTransform TableXform = GetActorTransform();
	const float Offsets[2] = { -OfficialSpacingX, OfficialSpacingX };
	for (int32 i = 0; i < Officials.Num() && i < 2; ++i)
	{
		if (ASnorkelerCharacter* Official = Officials[i].Get())
		{
			FVector Spot = TableXform.TransformPosition(FVector(Offsets[i], OfficialStandOffsetY, 0.0));
			double DeckZ = GetActorLocation().Z;
			TraceDeckZ(Spot, DeckZ);
			const float HalfH = Official->GetCapsuleComponent() ? Official->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 90.f;
			Spot.Z = DeckZ + HalfH + 2.0;
			Official->SetActorLocationAndRotation(Spot, FRotator(0.f, 90.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
}

UMaterialInterface* ASnorkelerRefTable::MakeTint(const FLinearColor& Color, float Roughness)
{
	// Same path as the pool and the swimmers: M_Plastic's Color / Roughness through a dynamic instance,
	// the engine basic-shape material if the project one is missing.
	static const TCHAR* const PlasticPath = TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic");
	UMaterialInterface* Base = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(PlasticPath)).LoadSynchronous();
	if (!Base)
	{
		Base = Cast<UMaterialInterface>(StaticLoadObject(UMaterialInterface::StaticClass(), nullptr,
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	if (!Base) { return nullptr; }
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, this);
	M->SetVectorParameterValue(TEXT("Color"), Color);
	M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
	return M;
}

void ASnorkelerRefTable::BuildTable()
{
	if (!LightParts || !DarkParts) { return; }

	if (LightParts->GetInstanceCount() == 0)
	{
		// Table top, Z 72..76.
		SnkRefTableAddBox(LightParts, FVector(0.0, 0.0, SnkRefTableTopZ - 2.0), FVector(320.0, 80.0, 4.0));
		// The Black team's light panel on the right half of the board face, Z 108..188.
		SnkRefTableAddBox(LightParts, FVector(SnkRefTablePanelX, SnkRefTableBoardFrontY + 0.6, 148.0), FVector(84.0, 1.2, 80.0));
	}
	if (DarkParts->GetInstanceCount() == 0)
	{
		// Four legs.
		for (int32 Corner = 0; Corner < 4; ++Corner)
		{
			const double LegX = (Corner & 1) ? 154.0 : -154.0;
			const double LegY = (Corner & 2) ? 36.0 : -36.0;
			SnkRefTableAddBox(DarkParts, FVector(LegX, LegY, 36.0), FVector(6.0, 6.0, 72.0));
		}
		// Front skirt facing the pool, Z 23..69.
		SnkRefTableAddBox(DarkParts, FVector(0.0, 37.0, 46.0), FVector(314.0, 3.0, 46.0));
		// Scoreboard base on the table top, Z 76..80.
		SnkRefTableAddBox(DarkParts, FVector(0.0, 8.0, SnkRefTableTopZ + 2.0), FVector(196.0, 34.0, 4.0));
		// Board housing, Z 80..191, front face at +15: the White panel (left) and the status strip.
		SnkRefTableAddBox(DarkParts, FVector(0.0, SnkRefTableBoardFrontY - 7.0, 135.5), FVector(188.0, 14.0, 111.0));
	}

	if (UMaterialInterface* Light = MakeTint(LightColor, 0.55f)) { LightParts->SetMaterial(0, Light); }
	if (UMaterialInterface* Dark = MakeTint(DarkColor, 0.6f))    { DarkParts->SetMaterial(0, Dark); }
}

// ---------------------------------------------------------------------------
// Scoreboard
// ---------------------------------------------------------------------------
FString ASnorkelerRefTable::MakeStatusLine(const ASnorkelerGameMode* GM) const
{
	if (!GM) { return TEXT("UNDERWATER HOCKEY"); }
	if (GM->IsAwaitingSetup()) { return TEXT("CHOOSE A GAME"); }
	if (GM->IsFreeSwim()) { return TEXT("FREE SWIM"); }

	switch (GM->GetMatchPhase())
	{
	case EUwhMatchPhase::GoalSignal:
	case EUwhMatchPhase::PuckReturn:
		return GM->LastGoalText.IsEmpty() ? FString(TEXT("GOAL")) : (TEXT("GOAL ") + GM->LastGoalText.ToUpper());
	case EUwhMatchPhase::Ready:
		return TEXT("READY");
	case EUwhMatchPhase::Playing:
	default:
		break;
	}

	const UWorld* World = GetWorld();
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	if (Now - static_cast<double>(GM->LastBuzzerTime) < static_cast<double>(BuzzerFlashSeconds))
	{
		return TEXT("PLAY!");
	}
	const TCHAR* SetupWord = TEXT("");
	switch (GM->GetSetup())
	{
	case EUwhGameSetup::OneVOne:     SetupWord = TEXT("1v1"); break;
	case EUwhGameSetup::ThreeVThree: SetupWord = TEXT("3v3"); break;
	case EUwhGameSetup::SixVSix:     SetupWord = TEXT("6v6"); break;
	// The scoreboard's distance-field font is ASCII only (docs/ref_table.md), so the rig is just "CAM".
	case EUwhGameSetup::CameraRig:   SetupWord = TEXT("CAM"); break;
	case EUwhGameSetup::Coach:       SetupWord = TEXT("COACH"); break;
	case EUwhGameSetup::FreeSwim:
	default:                         break;
	}
	return (GM->HasChosenSetup() && *SetupWord) ? FString::Printf(TEXT("PLAY  %s"), SetupWord) : FString(TEXT("PLAY"));
}

void ASnorkelerRefTable::RefreshScoreboard()
{
	const UWorld* World = GetWorld();
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;

	const FString WhiteNow = FString::FromInt(GM ? GM->ScoreWhite : 0);
	const FString BlackNow = FString::FromInt(GM ? GM->ScoreBlack : 0);
	const FString StatusNow = MakeStatusLine(GM);

	// SetText rebuilds the text mesh (a render-state recreate), so only on a change.
	if (WhiteScoreText && WhiteNow != ShownWhiteScore)
	{
		WhiteScoreText->SetText(FText::FromString(WhiteNow));
		ShownWhiteScore = WhiteNow;
	}
	if (BlackScoreText && BlackNow != ShownBlackScore)
	{
		BlackScoreText->SetText(FText::FromString(BlackNow));
		ShownBlackScore = BlackNow;
	}
	if (StatusText && StatusNow != ShownStatus)
	{
		StatusText->SetText(FText::FromString(StatusNow));
		ShownStatus = StatusNow;
	}
}

// ---------------------------------------------------------------------------
// Officials
// ---------------------------------------------------------------------------
void ASnorkelerRefTable::SpawnOfficials()
{
	Officials.RemoveAll([](const TWeakObjectPtr<ASnorkelerCharacter>& Weak) { return !Weak.IsValid(); });
	if (!bSpawnOfficials || Officials.Num() >= 2) { return; }

	++OfficialSpawnAttempts;
	const bool bLastAttempt = OfficialSpawnAttempts >= SnkRefTableMaxSpawnAttempts;
	bool bAllStanding = true;
	for (int32 Seat = Officials.Num(); Seat < 2; ++Seat)
	{
		const float LocalX = (Seat == 0) ? -OfficialSpacingX : OfficialSpacingX;
		if (!SpawnOfficial(Seat, LocalX, bLastAttempt))
		{
			bAllStanding = false;
			break;   // keep the seat order: seat 1 waits for seat 0
		}
	}

	USnorkelerGraphicsSettings::ApplySceneryToWorld(GetWorld(), false);

	if (!bAllStanding)
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(OfficialSpawnTimer, this, &ASnorkelerRefTable::SpawnOfficials,
				SnkRefTableSpawnRetrySeconds, false);
		}
	}
}

bool ASnorkelerRefTable::SpawnOfficial(int32 Seat, float LocalX, bool bAllowNoFloor)
{
	UWorld* World = GetWorld();
	if (!World) { return false; }

	const FVector Spot = GetActorTransform().TransformPosition(FVector(LocalX, OfficialStandOffsetY, 0.f));
	double FloorZ = GetActorLocation().Z;
	const bool bHasFloor = TraceDeckZ(Spot, FloorZ);
	if (!bHasFloor && !bAllowNoFloor) { return false; }

	// Facing the pool: the table's +Y.
	const FRotator Facing(0.f, static_cast<float>(GetActorRotation().Yaw) + 90.f, 0.f);
	const ASnorkelerCharacter* const PawnCDO = GetDefault<ASnorkelerCharacter>();
	const double HalfHeight = (PawnCDO && PawnCDO->GetCapsuleComponent())
		? PawnCDO->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() : 90.0;
	const FVector StandAt(Spot.X, Spot.Y, FloorZ + HalfHeight + 2.0);
	const FTransform SpawnTM(Facing, StandAt);

	// Deferred like the bots and referees so the flags are in before BeginPlay reads them. bAiPawn skips
	// the human presentation layer (ambience, post-process, boom, FPV) and turns the body shadows off;
	// bSpectator keeps the pawn off every roster, formation, threat scan and the sim sampler. NOT
	// bReferee: that would put it in the referee kit logic and the goal-referee selection.
	ASnorkelerCharacter* Official = World->SpawnActorDeferred<ASnorkelerCharacter>(
		ASnorkelerCharacter::StaticClass(), SpawnTM, this, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Official)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[RefTable] could not spawn table official %d"), Seat + 1);
		return true;   // nothing a retry would fix
	}
	Official->bAiPawn = true;
	Official->bSpectator = true;
	Official->bReferee = false;
	Official->Skills.Name = FString::Printf(TEXT("Table-%d"), Seat + 1);

	// Set through reflection: both are EditAnywhere tunables the details panel writes the same way,
	// and neither has a public setter. bSuitCoversTorso is read when the skinned body is built in
	// BeginPlay (it moves the torso into the Suit section, which DressOfficial tints as the shirt);
	// DetailTier1Distance 0 pins the pawn at detail tier 1 or coarser from its first LOD update.
	const UClass* const PawnClass = ASnorkelerCharacter::StaticClass();
	if (const FBoolProperty* SuitProp = CastField<FBoolProperty>(PawnClass->FindPropertyByName(TEXT("bSuitCoversTorso"))))
	{
		SuitProp->SetPropertyValue_InContainer(Official, true);
	}
	if (const FFloatProperty* TierProp = CastField<FFloatProperty>(PawnClass->FindPropertyByName(TEXT("DetailTier1Distance"))))
	{
		TierProp->SetPropertyValue_InContainer(Official, 0.f);
	}
	Official->FinishSpawning(SpawnTM);

	ASnorkelerTableOfficialController* Brain = World->SpawnActor<ASnorkelerTableOfficialController>(
		ASnorkelerTableOfficialController::StaticClass(), StandAt, Facing);
	if (Brain)
	{
		Brain->LookInterpSpeed = (Seat == 0) ? 2.6f : 3.4f;
		Brain->Possess(Official);
		Brain->SetControlRotation(Facing);
	}

	// Standing on the deck. Walking with no input keeps them put; with no deck under them (a venue
	// without one at this spot) movement is switched off instead of letting them fall forever.
	if (USnorkelerMovementComponent* MC = Official->GetSnorkelerMovement())
	{
		if (bHasFloor)
		{
			MC->SetMovementMode(MOVE_Walking);
		}
		else
		{
			MC->DisableMovement();
		}
	}

	DressOfficial(Official);
	Officials.Add(Official);
	UE_LOG(LogSnorkeler, Log, TEXT("[RefTable] table official %s standing at %s%s"),
		*Official->Skills.Name, *StandAt.ToCompactString(), bHasFloor ? TEXT("") : TEXT(" (no deck found: movement off)"));
	return true;
}

void ASnorkelerRefTable::DressOfficial(ASnorkelerCharacter* Official) const
{
	if (!Official) { return; }

	// The shirt material is outered to the official (this function is const, so not MakeTint).
	UMaterialInterface* Base = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"))).LoadSynchronous();
	if (!Base)
	{
		Base = Cast<UMaterialInterface>(StaticLoadObject(UMaterialInterface::StaticClass(), nullptr,
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	UMaterialInstanceDynamic* Shirt = Base ? UMaterialInstanceDynamic::Create(Base, Official) : nullptr;
	if (Shirt)
	{
		Shirt->SetVectorParameterValue(TEXT("Color"), OfficialShirtColor);
		Shirt->SetScalarParameterValue(TEXT("Roughness"), 0.9f);
	}

	// The skinned body: Suit (torso + shorts, since bSuitCoversTorso) and Glove in the officials'
	// orange. Found by name because the component pointers are protected on the character.
	TInlineComponentArray<UProceduralMeshComponent*> Meshes(Official);
	for (UProceduralMeshComponent* Pmc : Meshes)
	{
		if (Pmc && Shirt && Pmc->GetFName() == TEXT("SkinnedBody"))
		{
			Pmc->SetMaterial(static_cast<int32>(ESnkBodySection::Suit), Shirt);
			Pmc->SetMaterial(static_cast<int32>(ESnkBodySection::Glove), Shirt);
		}
	}

	// No swim kit on the deck: mask, lens, strap, the snorkel pieces and the cap with its ear guards.
	// bHiddenInGame is what sticks (the LOD tier and UpdateGear only ever touch SetVisibility). The
	// pusher and the fins are already stowed out of the water. SnorkelTop keeps its transform, so the
	// breath component still reads it.
	TInlineComponentArray<UStaticMeshComponent*> Parts(Official);
	for (UStaticMeshComponent* Part : Parts)
	{
		if (!Part) { continue; }
		const FString PartName = Part->GetName();
		if (PartName.StartsWith(TEXT("Mask")) || PartName.StartsWith(TEXT("Snorkel")) || PartName.StartsWith(TEXT("Cap")))
		{
			Part->SetVisibility(false);
			Part->SetHiddenInGame(true);
		}
	}
}
