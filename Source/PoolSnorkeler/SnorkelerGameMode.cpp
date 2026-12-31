#include "SnorkelerGameMode.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Materials/MaterialParameterCollection.h"
#include "SnorkelerWaterVfx.h"
#include "SnorkelerRefTable.h"
#include "SnorkelerVenue.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerAIController.h"
#include "SnorkelerRefereeController.h"
#include "SnorkelerHUD.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "UwhReplaySubsystem.h"
#include "SnorkelerMovementComponent.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"
#include "SnorkelerSubBox.h"
#include "SnorkelerCameraRig.h"
#include "SnorkelerSettings.h"
#include "UwhDeckRefereeStation.h"
#include "UwhGoalActor.h"
#include "UwhRefDeskGameMode.h"

#include "Components/BoxComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"
#include "Math/RandomStream.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/DateTime.h"
#include "TimerManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	const TCHAR* const SnorkelerCourtConfigSection = TEXT("/Script/PoolSnorkeler.SnorkelerGameMode");
	const TCHAR* const SnorkelerCourtConfigKey     = TEXT("CourtSize");
	const TCHAR* const SnorkelerPoolConfigKey      = TEXT("PoolSize");
	const TCHAR* const SnorkelerPoolBoundsMpcPath  = TEXT("/Game/Pool/Materials/MPC_PoolBounds.MPC_PoolBounds");
	bool GPoolBoundsMpcMissingWarned = false;

	UwhCourt::EPoolSize ToEngineFreePool(EUwhPoolSize Size)
	{
		return (Size == EUwhPoolSize::Pool25m) ? UwhCourt::EPoolSize::Pool25m : UwhCourt::EPoolSize::Pool50m;
	}

	void PushPoolBoundsMpc(UWorld* World, const UwhCourt::CourtGeometry& Geom)
	{
		if (!World || !FApp::CanEverRender()) { return; }
		UMaterialParameterCollection* Mpc = Cast<UMaterialParameterCollection>(FSoftObjectPath(SnorkelerPoolBoundsMpcPath).TryLoad());
		if (!Mpc)
		{
			if (!GPoolBoundsMpcMissingWarned)
			{
				GPoolBoundsMpcMissingWarned = true;
				UE_LOG(LogSnorkeler, Warning,
					TEXT("[Pool] MPC_PoolBounds not found at %s; water/caustic/deck shaders keep 50 m defaults"),
					SnorkelerPoolBoundsMpcPath);
			}
			return;
		}
		if (UMaterialParameterCollectionInstance* Inst = World->GetParameterCollectionInstance(Mpc))
		{
			Inst->SetVectorParameterValue(FName(TEXT("PoolBounds")),
				FLinearColor(static_cast<float>(Geom.pool.min.x), static_cast<float>(Geom.pool.min.y),
				             static_cast<float>(Geom.pool.max.x), static_cast<float>(Geom.pool.max.y)));
			Inst->SetVectorParameterValue(FName(TEXT("CourtBounds")),
				FLinearColor(static_cast<float>(Geom.court.min.x), static_cast<float>(Geom.court.min.y),
				             static_cast<float>(Geom.court.max.x), static_cast<float>(Geom.court.max.y)));
			Inst->SetVectorParameterValue(FName(TEXT("LaneParams")),
				FLinearColor(static_cast<float>(Geom.lane_width), static_cast<float>(Geom.lane_side_margin),
				             static_cast<float>(Geom.lane_count), 0.f));
		}
	}

	UwhCourt::ECourtSize ToEngineFreeCourt(EUwhCourtSize Size)
	{
		return (Size == EUwhCourtSize::Club) ? UwhCourt::ECourtSize::Club : UwhCourt::ECourtSize::Standard;
	}

	FBox Box3ToFBox(const UwhCourt::Box3& B)
	{
		return FBox(FVector(B.min.x, B.min.y, B.min.z), FVector(B.max.x, B.max.y, B.max.z));
	}
}

namespace
{
	/** "White" / "Black" in title case, for profile names. UwhTeamName() is the shouty scoreboard
	    spelling. Named distinctively because UBT unity-builds the module into one translation unit,
	    which merges every file's anonymous namespace (see the note in SnorkelerHUD.cpp). */
	const TCHAR* SnorkelerGameModeTeamWord(EUwhTeam Team)
	{
		return (Team == EUwhTeam::White) ? TEXT("White") : TEXT("Black");
	}

	/** A clock-derived, always-positive seed. */
	int32 SnorkelerGameModeClockSeed()
	{
		return static_cast<int32>(FDateTime::Now().GetTicks() & 0x7FFFFFFF);
	}
}

ASnorkelerGameMode::ASnorkelerGameMode()
{
	DefaultPawnClass = ASnorkelerCharacter::StaticClass();
	HUDClass = ASnorkelerHUD::StaticClass();
	// Owns the on-screen touch controls (docs/touch_controls.md). Inert on desktop unless
	// `snorkeler.TouchControls 1`, so the keyboard / mouse / gamepad build is unchanged.
	PlayerControllerClass = ASnorkelerPlayerController::StaticClass();
	OpponentClass = ASnorkelerCharacter::StaticClass();
	CameraRigClass = ASnorkelerCameraRigPawn::StaticClass();

	// The match phases are advanced from Tick (a goal -> the referee's signal -> the puck back on
	// the spot -> READY -> the buzzer); a per-frame poll is simpler and more robust than a chain of
	// timers that a teleport, a removed referee or a console ResetMatch would have to cancel.
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
}

void ASnorkelerGameMode::BeginPlay()
{
	Super::BeginPlay();

	// ==== referees' table (docs/ref_table.md) =========================================================
	// The officials' table on the south deck at the centre line, with the live scoreboard and its two
	// table officials: one per level, every venue and every setup (so it comes before the setup-menu
	// return below). Presentation only, so never in a render-less process (the headless sim batches).
	// The class is looked up by name so that this block is the game mode's whole side of it; the actor
	// places itself on the deck.
	if (FApp::CanEverRender())
	{
		UWorld* const TableWorld = GetWorld();
		UClass* const TableClass = FindObject<UClass>(nullptr, TEXT("/Script/PoolSnorkeler.SnorkelerRefTable"));
		if (TableWorld && TableClass && !TActorIterator<AActor>(TableWorld, TableClass))
		{
			FActorSpawnParameters TableParams;
			TableParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			TableWorld->SpawnActor<AActor>(TableClass, FTransform::Identity, TableParams);
		}
	}
	// ==== end referees' table =========================================================================

	if (FApp::CanEverRender())
	{
		UWorld* const VfxWorld = GetWorld();
		UClass* const VfxClass = FindObject<UClass>(nullptr, TEXT("/Script/PoolSnorkeler.SnorkelerWaterVfx"));
		if (VfxWorld && VfxClass && !TActorIterator<AActor>(VfxWorld, VfxClass))
		{
			FActorSpawnParameters VfxParams;
			VfxParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			VfxWorld->SpawnActor<AActor>(VfxClass, FTransform::Identity, VfxParams);
		}
	}

	// The chief (deck) referee and whichever signalling rig the settings ask for (docs/signals.md).
	// Before the setup-menu return below, so he is on the deck behind the menu, and before the first
	// Ready phase, so the kickoff's start signal can be scheduled for the buzzer moment.
	SpawnSignalStation();

	// Apply saved court size for interactive sessions; headless -SimSpec runs always start on Standard
	// unless the spec explicitly sets "court": "club", keeping headless batches deterministic.
	FString SimSpecArg;
	const bool bHeadlessSim = FParse::Value(FCommandLine::Get(), TEXT("-SimSpec="), SimSpecArg);
	if (FApp::CanEverRender() && !bHeadlessSim)
	{
		const EUwhPoolSize SavedPool = LoadSavedPoolSize();
		const EUwhCourtSize SavedCourt = UwhEffectiveCourtSize(SavedPool, LoadSavedCourtSize());
		PendingPoolSize = SavedPool;
		PendingCourtSize = SavedCourt;
		ApplyPoolAndCourtSize(SavedPool, SavedCourt);
	}

	// The two substitution box markers (docs/substitutions.md): presentation only, hidden until a game with
	// benches is chosen. The boxes themselves are GetSubBox, so a render-less process needs none.
	if (FApp::CanEverRender())
	{
		SpawnSubBoxMarkers();
	}

	// The human's own profile does not depend on there being any bots, so it is dealt here rather
	// than inside the line-up spawn. ApplyHumanSkills resolves the match seed if nothing has yet.
	if (bRandomizeSkills && !ApplyHumanSkills())
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimerForNextTick(this, &ASnorkelerGameMode::ApplyHumanSkillsDeferred);
		}
	}

	// The setup menu: nothing is spawned until the player picks a game. The human floats on its own
	// spot (auto-pilot hold) and UpdateMatchPhase stands still, so the pool just sits there behind the
	// menu. Skipped for a render-less process and for the headless sim harness (-SimSpec=), which
	// configure their own line-ups.
	if (bShowSetupMenuAtStart && FApp::CanEverRender() && !bHeadlessSim)
	{
		bAwaitingSetup = true;
		bPuckPlaced = true;
		HoldHumanForKickoff();
		EnterPhase(EUwhMatchPhase::Ready);
		UE_LOG(LogSnorkeler, Log, TEXT("[Setup] waiting for the player to choose a game"));
		return;
	}

	if (bSpawnOpponent && !SpawnOpponent())
	{
		// The pool (and with it the water bounds the swimmer registers) may not be in the world yet
		// on the very first frame; try once more on the next tick.
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimerForNextTick(this, &ASnorkelerGameMode::SpawnOpponentDeferred);
		}
	}

	// A match start: the puck is on the spot in the level and everybody spawned at a wall, so no
	// teleport - straight to Ready with the kickoff timer. Referees that spawn a tick late (the
	// deferred line-up) pick the Ready phase up from their own controller's tick.
	bPuckPlaced = true;
	HoldHumanForKickoff();
	EnterReady(KickoffReadySeconds);
}

void ASnorkelerGameMode::SetReplayPlayback(bool bOn)
{
	bReplayPlayback = bOn;
	if (bOn)
	{
		GoalReferee = nullptr;
	}
}

void ASnorkelerGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bReplayPlayback) { return; }
	UpdateMatchPhase(DeltaSeconds);
	UpdateSubstitutions();
}

// ---------------------------------------------------------------------------
// AI opponent
// ---------------------------------------------------------------------------
ASnorkelerCharacter* ASnorkelerGameMode::GetOpponent(const UObject* WorldContextObject)
{
	const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World) { return nullptr; }
	const ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(World->GetAuthGameMode());
	return GM ? GM->Opponent.Get() : nullptr;
}

void ASnorkelerGameMode::SpawnOpponentDeferred()
{
	SpawnOpponent();
}

bool ASnorkelerGameMode::SpawnOpponent()
{
	UWorld* World = GetWorld();
	if (!World) { return false; }
	// The opening line-up is spawned once. `Bots` empty is the "nothing yet" test rather than a
	// separate flag, so `RemoveBots` followed by `ResetMatch` puts a fresh line-up back in the water
	// exactly as the old !Opponent.IsValid() guard did for the single opponent.
	PruneBots();
	if (Bots.Num() > 0) { return true; }

	// "Level ready" = the pool exists, because the pawn registers its water bounds off it in
	// BeginPlay and without them it would spawn into a fall instead of a float.
	// A bare iterator test, not a for-with-break: clang (Android and Apple) errors on a loop whose
	// increment can never run (-Werror,-Wunreachable-code-loop-increment), which breaks the
	// Android and iOS builds.
	const bool bHasPool = static_cast<bool>(TActorIterator<AOlympicPoolActor>(World));
	if (!bHasPool) { return false; }

	// Resolve the match seed once, whoever gets here first (BeginPlay deals the human before this
	// runs), so the seed printed below really does reproduce every profile in the match.
	if (ResolvedSkillSeed == 0)
	{
		ResolvedSkillSeed = (SkillSeed != 0) ? SkillSeed : SnorkelerGameModeClockSeed();
	}
	FRandomStream Rng(ResolvedSkillSeed);
	UE_LOG(LogSnorkeler, Log, TEXT("Line-up: %d %s bot(s), %d %s bot(s); skills %s (seed %d)"),
		OpponentBotCount, SnorkelerGameModeTeamWord(UwhOtherTeam(PlayerTeam)),
		TeammateBotCount, SnorkelerGameModeTeamWord(PlayerTeam),
		bRandomizeSkills ? TEXT("randomised") : TEXT("default"), ResolvedSkillSeed);

	const EUwhTeam AiTeam = UwhOtherTeam(PlayerTeam);
	for (int32 Index = 0; Index < OpponentBotCount; ++Index)
	{
		const FString BotName = FString::Printf(TEXT("Bot-%s-%d"), SnorkelerGameModeTeamWord(AiTeam), Index + 1);
		FSnorkelerSkills BotSkills;
		if (bRandomizeSkills) { BotSkills = FSnorkelerSkills::MakeRandom(Rng, BotName); }
		else                  { BotSkills.Name = BotName; }
		SpawnBot(AiTeam, BotWallY(AiTeam, Index, OpponentBotCount), BotSkills);
	}
	for (int32 Index = 0; Index < TeammateBotCount; ++Index)
	{
		const FString BotName = FString::Printf(TEXT("Bot-%s-%d"), SnorkelerGameModeTeamWord(PlayerTeam), Index + 1);
		FSnorkelerSkills BotSkills;
		if (bRandomizeSkills) { BotSkills = FSnorkelerSkills::MakeRandom(Rng, BotName); }
		else                  { BotSkills.Name = BotName; }
		SpawnBot(PlayerTeam, BotWallY(PlayerTeam, Index, TeammateBotCount), BotSkills);
	}

	// The benches (docs/substitutions.md): SubstitutesPerTeam bots per side waiting in their team's
	// substitution box. After the line-up, so the field bots' profiles for a given seed are unchanged.
	for (const EUwhTeam Team : { AiTeam, PlayerTeam })
	{
		for (int32 Index = 0; Index < SubstitutesPerTeam; ++Index)
		{
			const FString BotName = FString::Printf(TEXT("Bot-%s-Sub-%d"), SnorkelerGameModeTeamWord(Team), Index + 1);
			FSnorkelerSkills BotSkills;
			if (bRandomizeSkills) { BotSkills = FSnorkelerSkills::MakeRandom(Rng, BotName); }
			else                  { BotSkills.Name = BotName; }
			SpawnBotInternal(Team, DefaultWallY(), BotSkills, /*bBench=*/true);
		}
	}

	// The human is dealt a profile too - otherwise they would be the only swimmer left on the
	// shipped numbers. Normally BeginPlay has already done it; this catches the case where their
	// pawn did not exist then (it is a no-op once bHumanSkillsApplied is set).
	if (bRandomizeSkills) { ApplyHumanSkills(); }

	// The water referees come in after the line-up (their controllers deal no positions, so the
	// order is only for the log). SpawnReferees is a no-op once any referee is alive.
	SpawnReferees();
	return true;
}

void ASnorkelerGameMode::ApplyHumanSkillsDeferred()
{
	ApplyHumanSkills();
}

bool ASnorkelerGameMode::ApplyHumanSkills()
{
	if (bHumanSkillsApplied) { return true; }

	UWorld* World = GetWorld();
	if (!World) { return false; }
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC) { return false; }
	ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
	if (!Human) { return false; }

	// Resolve the match seed if the line-up spawn has not got to it yet (it is skipped entirely when
	// bSpawnOpponent is off).
	if (ResolvedSkillSeed == 0)
	{
		ResolvedSkillSeed = (SkillSeed != 0) ? SkillSeed : SnorkelerGameModeClockSeed();
	}
	// Its own stream, derived from the match seed, so that adding or removing bots cannot change
	// what the human is dealt for a given SkillSeed.
	FRandomStream HumanRng(ResolvedSkillSeed ^ 0x2545F491);
	// SetSkills applies and logs the profile (ApplySkills does both).
	Human->SetSkills(FSnorkelerSkills::MakeRandom(HumanRng, TEXT("You")));
	bHumanSkillsApplied = true;
	return true;
}

// ---------------------------------------------------------------------------
// Bots
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::PruneBots()
{
	Bots.RemoveAll([](const TWeakObjectPtr<ASnorkelerCharacter>& B) { return !B.IsValid(); });
}

int32 ASnorkelerGameMode::CountBotsOnTeam(EUwhTeam Team) const
{
	int32 Count = 0;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		if (B.IsValid() && B->GetTeam() == Team) { ++Count; }
	}
	return Count;
}

float ASnorkelerGameMode::BotWallY(EUwhTeam Team, int32 Index, int32 Count) const
{
	// One bot on a side keeps the shipped spot exactly (1375, the centre of lane 5), so the
	// single-opponent behaviour and every measurement taken against it are unchanged.
	if (Count <= 1) { return DefaultWallY(); }

	float MinY = static_cast<float>(CourtGeom.pool.min.y);
	float MaxY = static_cast<float>(CourtGeom.pool.max.y);
	if (bUseArena && ArenaBounds.IsValid)
	{
		MinY = static_cast<float>(ArenaBounds.Min.Y);
		MaxY = static_cast<float>(ArenaBounds.Max.Y);
	}
	float Y = MinY + (MaxY - MinY) * (static_cast<float>(Index) + 1.f) / (static_cast<float>(Count) + 1.f);

	// On the human's own wall, keep clear of their restart spot: an even spread puts a bot on
	// Y 1250 at N = 3 or 5, which is 125 cm from the human and close enough to tangle at kickoff.
	if (Team == PlayerTeam)
	{
		const float MinGap = 180.f;
		const float HumanY = DefaultWallY();
		if (FMath::Abs(Y - HumanY) < MinGap)
		{
			Y = (Y <= HumanY) ? (HumanY - MinGap) : (HumanY + MinGap);
		}
	}
	return Y;
}

FLinearColor ASnorkelerGameMode::BotCapTint(EUwhTeam Team, int32 IndexOnTeam) const
{
	// The first bot on a side wears the plain team cap; later ones step toward grey so several
	// swimmers in the same kit are tellable apart on the bottom. The tint is a MULTIPLIER, and the
	// two team caps sit at opposite ends of the range - Black is 0.03, so it has to multiply UP to
	// reach grey, White is 0.88 and has to multiply DOWN.
	if (IndexOnTeam <= 0) { return FLinearColor::White; }

	const int32 Step = FMath::Clamp(IndexOnTeam, 1, 4);
	if (Team == EUwhTeam::Black)
	{
		// 0.03 x these = 0.15 / 0.27 / 0.09 / 0.21 : dark grey, mid grey, near black, charcoal.
		const float BlackSteps[4] = { 5.f, 9.f, 3.f, 7.f };
		const float Mul = BlackSteps[Step - 1];
		return FLinearColor(Mul, Mul, Mul, 1.f);
	}
	// 0.88 x these = 0.55 / 0.37 / 0.69 / 0.26 : light grey, mid grey, off-white, dark grey.
	const float WhiteSteps[4] = { 0.62f, 0.42f, 0.78f, 0.30f };
	const float Mul = WhiteSteps[Step - 1];
	return FLinearColor(Mul, Mul, Mul, 1.f);
}

ASnorkelerCharacter* ASnorkelerGameMode::SpawnBot(EUwhTeam Team, float WallY, const FSnorkelerSkills& BotSkills)
{
	return SpawnBotInternal(Team, WallY, BotSkills, /*bBench=*/false);
}

ASnorkelerCharacter* ASnorkelerGameMode::SpawnBotInternal(EUwhTeam Team, float WallY, const FSnorkelerSkills& BotSkills, bool bBench)
{
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }

	PruneBots();
	const int32 IndexOnTeam = CountBotsOnTeam(Team);

	FVector Loc = TeamStartLocationAt(Team, WallY);
	const FRotator Facing(0.f, GetTeamStartYaw(Team), 0.f);

	UClass* PawnClass = OpponentClass.Get();
	if (!PawnClass) { PawnClass = ASnorkelerCharacter::StaticClass(); }
	const FTransform SpawnTM(Facing, Loc);

	// Deferred, so the team, the AI flag, the restart spot and the skills are all in place before
	// BeginPlay runs: the flag is what makes BeginPlay skip the ambience beds, the post-process and
	// the camera boom, and the last thing BeginPlay does is ApplySkills().
	ASnorkelerCharacter* Bot = World->SpawnActorDeferred<ASnorkelerCharacter>(
		PawnClass, SpawnTM, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Bot)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Could not spawn a %s bot pawn."), UwhTeamName(Team));
		return nullptr;
	}
	Bot->bAiPawn = true;
	Bot->CapTint = BotCapTint(Team, IndexOnTeam);   // before SetTeam: ApplyGearMaterials reads it
	Bot->SetTeam(Team);
	Bot->RestartWallY = static_cast<float>(Loc.Y);  // the CLAMPED Y, so it restarts where it started
	Bot->Skills = BotSkills;
	// Stick hand from the name, before BeginPlay rigs it: right-handed unless BotLeftHandedFraction > 0.
	// (Its body type is picked from the same name by the pawn itself, see bPickBodyTypeByName.)
	Bot->Handedness = ASnorkelerCharacter::PickHandednessForName(BotSkills.Name, BotLeftHandedFraction);
	Bot->AIControllerClass = ASnorkelerAIController::StaticClass();
	// A substitute is off every roster before its (and its team's) first position deal.
	if (bBench) { Bot->SubStatus = EUwhSubStatus::Bench; }
	Bot->FinishSpawning(SpawnTM);

	// APawn::AutoPossessAI can already have spawned one during FinishSpawning (it would use the
	// AIControllerClass set just above), so only make one if the pawn is still unpossessed.
	ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Bot->GetController());
	if (!Brain)
	{
		Brain = World->SpawnActor<ASnorkelerAIController>(ASnorkelerAIController::StaticClass(), Loc, Facing);
		if (Brain)
		{
			Brain->Possess(Bot);
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("Could not spawn the AI controller; %s will not move."),
				*BotSkills.Name);
		}
	}

	if (bBench)
	{
		// A substitute waits on its slot in the team's box instead of on the wall.
		ResetBotToBench(Bot);
		Loc = Bot->GetActorLocation();
	}
	else
	{
		// Start it floating at the wall exactly as the post-goal restart does.
		Loc.Z = GetSurfaceCapsuleZ(Bot);
		if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
		{
			MC->ResetToSurfaceAt(Loc);
		}
	}

	Bots.Add(Bot);
	// `Opponent` keeps meaning "the first bot on the side the human is playing against", for
	// GetOpponent() and everything already written against it. Never a substitute.
	if (!bBench && Team == UwhOtherTeam(PlayerTeam) && !Opponent.IsValid())
	{
		Opponent = Bot;
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Bot %s (%s, #%d on the side%s) spawned at %s facing yaw %.0f"),
		*BotSkills.Name, UwhTeamName(Team), IndexOnTeam + 1, bBench ? TEXT(", bench") : TEXT(""),
		*Loc.ToCompactString(), Facing.Yaw);
	return Bot;
}

bool ASnorkelerGameMode::RemoveBot(ASnorkelerCharacter* Bot)
{
	if (!IsValid(Bot)) { return false; }

	// Everything that has to be read off the pawn is read BEFORE it is destroyed: a destroyed actor
	// makes every TWeakObjectPtr to it report null, and its name and team are gone with it.
	const bool bWasOurs = Bots.ContainsByPredicate(
		[Bot](const TWeakObjectPtr<ASnorkelerCharacter>& B) { return B.Get() == Bot; });
	const bool bWasOpponent = (Opponent.Get() == Bot);
	const FString BotName = Bot->GetSkills().Name;
	const EUwhTeam BotTeam = Bot->GetTeam();

	ReleaseBenchSlot(Bot);

	// The controller first: destroying a possessed pawn on its own leaves an AI controller alive
	// with nothing to drive.
	if (AController* Brain = Bot->GetController())
	{
		Brain->UnPossess();
		Brain->Destroy();
	}
	Bot->Destroy();

	// One pass after the destroy. A destroyed actor's weak pointer goes null by itself, but the raw
	// pointer is matched as well so this does not depend on exactly when that happens - and an index
	// taken before Destroy() could not be trusted across it anyway.
	Bots.RemoveAll([Bot](const TWeakObjectPtr<ASnorkelerCharacter>& B)
		{ return !B.IsValid() || B.Get() == Bot; });

	if (bWasOpponent || !Opponent.IsValid())
	{
		Opponent = nullptr;
		const EUwhTeam AiTeam = UwhOtherTeam(PlayerTeam);
		for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
		{
			if (B.IsValid() && B->GetTeam() == AiTeam) { Opponent = B; break; }
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Bot removed: %s (%s); %d left"), *BotName, UwhTeamName(BotTeam), Bots.Num());
	return bWasOurs;
}

void ASnorkelerGameMode::RemoveAllBots()
{
	// Copy first: RemoveBot edits Bots as it goes.
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> Doomed = Bots;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Doomed)
	{
		if (ASnorkelerCharacter* Bot = B.Get()) { RemoveBot(Bot); }
	}
	Bots.Reset();
	Opponent = nullptr;
	WhiteBenchSlots.Reset();
	BlackBenchSlots.Reset();
	HumanStandIn = nullptr;
	UE_LOG(LogSnorkeler, Log, TEXT("All bots removed."));
}

TArray<ASnorkelerCharacter*> ASnorkelerGameMode::GetTeamPlayers(EUwhTeam Team) const
{
	TArray<ASnorkelerCharacter*> Players;
	UWorld* World = GetWorld();
	if (!World) { return Players; }

	// Every live swimmer on that side, human included - not just the ones in `Bots`, so a pawn
	// placed in the level by hand counts too. A spectator (the human pawn the headless sim harness
	// parks outside the arena) is in the world but not in the match, so it is left out of every
	// roster, formation and threat scan built from this. A water referee is in the water but never
	// on a roster either (its Team stays White by default).
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* Swimmer = *It;
		if (!IsValid(Swimmer)) { continue; }
		// Substitutes on the bench (or swimming to it) are not in the game either (docs/substitutions.md).
		if (Swimmer->bSpectator || Swimmer->bReferee || !Swimmer->IsActivePlayer()) { continue; }
		if (Swimmer->GetTeam() == Team) { Players.Add(Swimmer); }
	}
	return Players;
}

// ---------------------------------------------------------------------------
// Water referees
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::PruneReferees()
{
	Referees.RemoveAll([](const TWeakObjectPtr<ASnorkelerCharacter>& R) { return !R.IsValid(); });
}

ASnorkelerRefereeController* ASnorkelerGameMode::RefereeBrainOf(const ASnorkelerCharacter* Ref)
{
	return IsValid(Ref) ? Cast<ASnorkelerRefereeController>(Ref->GetController()) : nullptr;
}

FVector ASnorkelerGameMode::GetRefereeSpot(int32 Index) const
{
	// The restart spot is the referee's own vertex of the cover triangle around the centre spot
	// (ASnorkelerRefereeController::KickoffVertex): on the shipped court West (1937, 925), East
	// (3063, 925), Side (2500, 1880). It used to be the rule 15.1.4 layout - (1750, 700), (3250, 700),
	// (2500, 1940) - which is a different shape from the triangle TickCover builds, so at every buzzer
	// the goal referees swam ~3 m to a new formation before anyone had touched the puck. Now they
	// wait in the formation they cover from, and TickCover holds it until the puck is played.
	FVector Spot = ASnorkelerRefereeController::KickoffVertex(Index, GetCentreSpot(), GetArena(), /*bNorthTable=*/false);
	Spot.Z = FallbackSurfaceZ;
	return Spot;
}

ASnorkelerCharacter* ASnorkelerGameMode::SpawnReferee(int32 Index)
{
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }

	FVector Loc = GetRefereeSpot(Index);
	const FVector Centre = GetCentreSpot();
	FVector ToCentre = Centre - Loc;
	ToCentre.Z = 0.0;
	const float Yaw = ToCentre.IsNearlyZero() ? 0.f : static_cast<float>(ToCentre.Rotation().Yaw);
	const FRotator Facing(0.f, Yaw, 0.f);

	UClass* PawnClass = OpponentClass.Get();
	if (!PawnClass) { PawnClass = ASnorkelerCharacter::StaticClass(); }
	const FTransform SpawnTM(Facing, Loc);

	// Deferred, exactly as SpawnBot: bAiPawn skips the presentation layer, bReferee makes BeginPlay
	// put the referee kit on (ApplyRefereeKit) and the skills are applied at the end of BeginPlay.
	ASnorkelerCharacter* Ref = World->SpawnActorDeferred<ASnorkelerCharacter>(
		PawnClass, SpawnTM, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Ref)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Could not spawn referee %d."), Index + 1);
		return nullptr;
	}
	Ref->bAiPawn = true;
	Ref->bReferee = true;
	Ref->CapTint = FLinearColor::White;   // the plain cap; ApplyRefereeKit turns it red
	Ref->SetTeam(EUwhTeam::White);        // never on a roster (GetTeamPlayers skips referees)
	Ref->RestartWallY = static_cast<float>(Loc.Y);

	// Fixed profile per the contract: a strong swimmer with big lungs and a fast recovery, no
	// random draw, so every referee behaves the same from one match to the next.
	FSnorkelerSkills RefSkills;
	RefSkills.Name = RefereeName(Index);
	RefSkills.SwimSpeed = 115.5f;   // 165 cm/s -30%, in step with the players' slower swim
	RefSkills.SprintMultiplier = 1.6f;
	RefSkills.LungCapacitySeconds = 46.8f;   // 30 s, +20%, +30%
	RefSkills.AirRecoverySeconds = 3.9f;     // 3 s +30%
	RefSkills.Reach = 150.f;
	Ref->Skills = RefSkills;
	Ref->AIControllerClass = ASnorkelerRefereeController::StaticClass();
	Ref->FinishSpawning(SpawnTM);

	// APawn::AutoPossessAI may already have made one during FinishSpawning.
	ASnorkelerRefereeController* Brain = Cast<ASnorkelerRefereeController>(Ref->GetController());
	if (!Brain)
	{
		Brain = World->SpawnActor<ASnorkelerRefereeController>(ASnorkelerRefereeController::StaticClass(), Loc, Facing);
		if (Brain)
		{
			Brain->Possess(Ref);
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("Could not spawn the referee controller; %s will not move."), *RefSkills.Name);
		}
	}
	if (Brain)
	{
		Brain->RoleIndex = FMath::Abs(Index) % 3;
		Brain->SetControlRotation(Facing);
	}

	// Floating at the spot, the way every restart puts it there.
	Loc.Z = GetSurfaceCapsuleZ(Ref);
	if (USnorkelerMovementComponent* MC = Ref->GetSnorkelerMovement())
	{
		MC->ResetToSurfaceAt(Loc);
	}

	PruneReferees();
	Referees.Add(Ref);
	UE_LOG(LogSnorkeler, Log, TEXT("Referee %s (%s) spawned at %s facing yaw %.0f"),
		*RefSkills.Name, Brain ? *Brain->GetRoleName() : TEXT("?"), *Loc.ToCompactString(), Facing.Yaw);
	return Ref;
}

void ASnorkelerGameMode::SpawnReferees()
{
	PruneReferees();
	if (Referees.Num() > 0 || RefereeCount <= 0) { return; }
	for (int32 Index = 0; Index < RefereeCount; ++Index)
	{
		SpawnReferee(Index);
	}
}

TArray<ASnorkelerCharacter*> ASnorkelerGameMode::GetReferees() const
{
	TArray<ASnorkelerCharacter*> Out;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& R : Referees)
	{
		if (ASnorkelerCharacter* Ref = R.Get()) { Out.Add(Ref); }
	}
	return Out;
}

void ASnorkelerGameMode::RemoveAllReferees()
{
	for (const TWeakObjectPtr<ASnorkelerCharacter>& R : Referees)
	{
		ASnorkelerCharacter* Ref = R.Get();
		if (!IsValid(Ref)) { continue; }
		// Drop the puck first: a destroyed carrier would leave the puck's own Carrier dangling
		// (a weak pointer, so harmless, but the puck would then sit wherever the referee was).
		if (APuckActor* Held = Ref->CarriedPuck.Get()) { Held->ClearCarrier(); }
		Ref->CarriedPuck = nullptr;
		if (AController* Brain = Ref->GetController())
		{
			Brain->UnPossess();
			Brain->Destroy();
		}
		Ref->Destroy();
	}
	Referees.Reset();
	GoalReferee = nullptr;
	UE_LOG(LogSnorkeler, Log, TEXT("All referees removed."));
}

void ASnorkelerGameMode::ResetRefereeToSpot(ASnorkelerCharacter* Ref, int32 Index)
{
	if (!IsValid(Ref)) { return; }

	FVector Loc = GetRefereeSpot(Index);
	Loc.Z = GetSurfaceCapsuleZ(Ref);
	FVector ToCentre = GetCentreSpot() - Loc;
	ToCentre.Z = 0.0;
	const float Yaw = ToCentre.IsNearlyZero() ? 0.f : static_cast<float>(ToCentre.Rotation().Yaw);
	const FRotator Facing(0.f, Yaw, 0.f);

	if (APuckActor* Held = Ref->CarriedPuck.Get()) { Held->ClearCarrier(); }
	Ref->CarriedPuck = nullptr;

	Ref->SetActorRotation(Facing);
	if (USnorkelerMovementComponent* MC = Ref->GetSnorkelerMovement())
	{
		MC->ResetToSurfaceAt(Loc);   // also clears the held descend / ascend and the sprint
	}
	else
	{
		Ref->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
	}
	if (ASnorkelerRefereeController* Brain = RefereeBrainOf(Ref))
	{
		Brain->RoleIndex = FMath::Abs(Index) % 3;
		Brain->SetControlRotation(Facing);
		Brain->ResetRefState();
	}
	UE_LOG(LogSnorkeler, Log, TEXT("Restart: referee %s at %s facing yaw %.0f"),
		*Ref->GetSkills().Name, *Loc.ToCompactString(), Facing.Yaw);
}

void ASnorkelerGameMode::ResetRefereesToSpots()
{
	PruneReferees();
	for (int32 Index = 0; Index < Referees.Num(); ++Index)
	{
		ResetRefereeToSpot(Referees[Index].Get(), Index);
	}
	GoalReferee = nullptr;
}

void ASnorkelerGameMode::AddReferee()
{
	PruneReferees();
	SpawnReferee(Referees.Num());
}

void ASnorkelerGameMode::RemoveReferees()
{
	RemoveAllReferees();
}

// ---------------------------------------------------------------------------
// Console
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::AddBot(const FString& TeamName, float WallY)
{
	// "AddBot Black 700" / "AddBot White" / "AddBot b". An empty team defaults to the side the human
	// is playing against, which is what "give me another opponent" means.
	const FString Wanted = TeamName.TrimStartAndEnd();
	EUwhTeam Team = UwhOtherTeam(PlayerTeam);
	if (!Wanted.IsEmpty())
	{
		if (Wanted.StartsWith(TEXT("W"), ESearchCase::IgnoreCase))      { Team = EUwhTeam::White; }
		else if (Wanted.StartsWith(TEXT("B"), ESearchCase::IgnoreCase)) { Team = EUwhTeam::Black; }
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("AddBot: '%s' is not a team - use White or Black (W / B)."), *Wanted);
			return;
		}
	}

	// A negative Y (the default) means "the team's own restart spot".
	const float Y = (WallY < 0.f) ? DefaultWallY() : WallY;

	PruneBots();
	const FString BotName = FString::Printf(TEXT("Bot-%s-%d"),
		SnorkelerGameModeTeamWord(Team), CountBotsOnTeam(Team) + 1);

	// Console adds are always random, and always differently random: they are a live experiment,
	// not part of the seeded opening line-up.
	FRandomStream Rng(SnorkelerGameModeClockSeed());
	SpawnBot(Team, Y, FSnorkelerSkills::MakeRandom(Rng, BotName));
}

void ASnorkelerGameMode::RemoveBots()
{
	RemoveAllBots();
}

void ASnorkelerGameMode::SetFormation(const FString& TeamName, const FString& FormationName)
{
	// "SetFormation Black 2-3-1" / "SetFormation W 3-3" / "SetFormation both 2-2-2". An empty team
	// (or "both" / "all") sets the shape on BOTH sides, which is what you want for an experiment.
	const FString Wanted = TeamName.TrimStartAndEnd();
	bool bWhite = false;
	bool bBlack = false;
	if (Wanted.IsEmpty()
		|| Wanted.Equals(TEXT("both"), ESearchCase::IgnoreCase)
		|| Wanted.Equals(TEXT("all"), ESearchCase::IgnoreCase))
	{
		bWhite = true;
		bBlack = true;
	}
	else if (Wanted.StartsWith(TEXT("W"), ESearchCase::IgnoreCase)) { bWhite = true; }
	else if (Wanted.StartsWith(TEXT("B"), ESearchCase::IgnoreCase)) { bBlack = true; }
	else
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("SetFormation: '%s' is not a team - use White, Black or both."), *Wanted);
		return;
	}

	EUwhFormation Formation = EUwhFormation::F_3_3;
	if (!UwhFormationFromString(FormationName, Formation))
	{
		UE_LOG(LogSnorkeler, Warning,
			TEXT("SetFormation: '%s' is not a formation - use 3-3, 2-3-1, 3-2-1, 3-1-2 or 2-2-2."),
			*FormationName);
		return;
	}

	if (bWhite) { WhiteFormation = Formation; }
	if (bBlack) { BlackFormation = Formation; }

	// Re-deal the positions right away rather than waiting for the roster size to change.
	int32 Redealt = 0;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		if ((Team == EUwhTeam::White && !bWhite) || (Team == EUwhTeam::Black && !bBlack)) { continue; }
		for (ASnorkelerCharacter* Swimmer : GetTeamPlayers(Team))
		{
			if (!IsValid(Swimmer)) { continue; }
			if (ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Swimmer->GetController()))
			{
				AI->RefreshAssignedPosition();
				++Redealt;
			}
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Formation: White %s, Black %s (%d bot%s re-dealt)."),
		UwhFormationName(WhiteFormation), UwhFormationName(BlackFormation),
		Redealt, (Redealt == 1) ? TEXT("") : TEXT("s"));
}

bool ASnorkelerGameMode::ApplyPreferredFormation(bool bRedeal)
{
	if (!FApp::CanEverRender() || !bSetupChosen || bAwaitingSetup) { return false; }
	if (CurrentSetup != EUwhGameSetup::ThreeVThree && CurrentSetup != EUwhGameSetup::SixVSix) { return false; }
	if (!GetHumanPawn()) { return false; }

	const EUwhFormation Wanted = USnorkelerPlayerProfile::GetPreferredFormation();
	EUwhFormation& TeamFormation = (PlayerTeam == EUwhTeam::White) ? WhiteFormation : BlackFormation;
	if (TeamFormation == Wanted) { return false; }
	TeamFormation = Wanted;
	const int32 Redealt = bRedeal ? RedealPositions() : 0;
	UE_LOG(LogSnorkeler, Log, TEXT("Formation: %s plays %s (player's preference; %d bot(s) re-dealt)."),
		UwhTeamName(PlayerTeam), UwhFormationName(Wanted), Redealt);
	return true;
}

void ASnorkelerGameMode::ReturnToSetupMenu()
{
	// Exactly what BeginPlay leaves behind when it waits for the setup menu, from any point in a match.
	// The pause goes first so the teardown below runs in a ticking world.
	UGameplayStatics::SetGamePaused(this, false);

	// The swimmer back in the player's hands before anything below looks for it (ResetPlayerToOwnWall,
	// HoldHumanForKickoff and the breath refill all go through the controller's pawn).
	LeaveCameraRig();

	// The line-up and the referees (both drop any puck they carry on the way out).
	RemoveAllBots();
	RemoveAllReferees();
	// Nobody left subbed off, held in a box or carrying a sub boost into the next game.
	ResetSubstitutions();

	// Score, banners and the goal bookkeeping, as ResetMatch clears them.
	ScoreWhite = 0;
	ScoreBlack = 0;
	LastGoalText.Reset();
	LastGoalTime = -1000.f;
	LastBuzzerTime = -1000.f;
	GoalReferee = nullptr;

	// The formations back to this game mode's defaults: the next StartSetup re-applies the player's
	// preference for a 3 v 3 / 6 v 6 anyway.
	if (const ASnorkelerGameMode* const Defaults = GetClass()->GetDefaultObject<ASnorkelerGameMode>())
	{
		WhiteFormation = Defaults->WhiteFormation;
		BlackFormation = Defaults->BlackFormation;
	}

	// No game chosen, waiting for one: RESUME disappears and UpdateMatchPhase stands still.
	bSetupChosen = false;
	bAwaitingSetup = true;
	ApplyPendingCourtSizeIfNeeded();

	// Puck on the spot, the human back on its own spot (a teleport that also drops a carry and ends any
	// auto-pilot), full lungs, then held there behind the menu like at level start.
	ResetPuckToCentre();
	bPuckPlaced = true;
	ResetPlayerToOwnWall();
	if (ASnorkelerCharacter* const Human = GetHumanPawn())
	{
		if (UBreathComponent* const HumanBreath = Human->GetBreath())
		{
			HumanBreath->SetBreathFraction(1.f);
		}
	}
	HoldHumanForKickoff();
	EnterPhase(EUwhMatchPhase::Ready);
	UE_LOG(LogSnorkeler, Log, TEXT("[Setup] game ended - back to the setup menu"));
}

int32 ASnorkelerGameMode::RedealPositions()
{
	// Both sides: the human's preference only moves positions on their own team, but a re-deal is
	// cheap and this keeps the function free of any notion of which side the human is on.
	int32 Redealt = 0;
	for (const EUwhTeam Team : { EUwhTeam::White, EUwhTeam::Black })
	{
		for (ASnorkelerCharacter* Swimmer : GetTeamPlayers(Team))
		{
			if (!IsValid(Swimmer)) { continue; }
			if (ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Swimmer->GetController()))
			{
				AI->RefreshAssignedPosition();
				++Redealt;
			}
		}
	}
	return Redealt;
}

// ---------------------------------------------------------------------------
// Restart geometry
// ---------------------------------------------------------------------------
FBox ASnorkelerGameMode::GetArena() const
{
	if (bUseArena && ArenaBounds.IsValid)
	{
		return ArenaBounds;
	}
	return GetPoolBounds();
}

FVector ASnorkelerGameMode::TeamStartLocationAt(EUwhTeam Team, float WallY) const
{
	if (bUseArena && ArenaBounds.IsValid)
	{
		// Against the arena end wall (behind our own goal), facing the centre.
		const float Inset = FMath::Max(60.f, ArenaWallInset);
		const float X = (Team == EUwhTeam::White)
			? static_cast<float>(ArenaBounds.Min.X) + Inset
			: static_cast<float>(ArenaBounds.Max.X) - Inset;
		const float MinY = static_cast<float>(ArenaBounds.Min.Y) + Inset;
		const float MaxY = static_cast<float>(ArenaBounds.Max.Y) - Inset;
		const float Y = FMath::Clamp(WallY, MinY, FMath::Max(MinY, MaxY));
		return FVector(X, Y, FallbackSurfaceZ);
	}
	// "Against the wall facing the centre": White on the west end wall (X=0), Black on the east.
	// WallInset is 140, not the old 60: at 60 the camera boom collapsed against the end wall and
	// ended up inside the swimmer's own torso. 140 is still "at the wall" and leaves the boom room.
	const float X = (Team == EUwhTeam::White) ? static_cast<float>(CourtGeom.pool.min.x) + WallInset : (static_cast<float>(CourtGeom.pool.max.x) - WallInset);
	// The same inset keeps a bot off the side walls. FMath::Max guards a pathological PoolWidthY
	// smaller than two insets, where Clamp would be handed Min > Max.
	const float Y = FMath::Clamp(WallY, static_cast<float>(CourtGeom.pool.min.y) + WallInset, FMath::Max(static_cast<float>(CourtGeom.pool.min.y) + WallInset, static_cast<float>(CourtGeom.pool.max.y) - WallInset));
	// All three components are floats: FVector's (FArg, FArg, FArg) constructor takes one
	// arithmetic type, so they must not be mixed.
	return FVector(X, Y, FallbackSurfaceZ);
}

FVector ASnorkelerGameMode::GetTeamStartLocationAt(EUwhTeam Team, float WallY) const
{
	return TeamStartLocationAt(Team, WallY);
}

FVector ASnorkelerGameMode::GetCentreSpot() const
{
	// The puck's re-spot point on the floor of the arena (or the basin).
	const FBox Arena = GetArena();
	// All three components double: FVector's (FArg, FArg, FArg) ctor takes one arithmetic type.
	return FVector(static_cast<double>(PuckResetXY.X), static_cast<double>(PuckResetXY.Y), Arena.Min.Z);
}

float ASnorkelerGameMode::GetGoalX(EUwhTeam DefendingTeam) const
{
	return (DefendingTeam == EUwhTeam::White) ? WestGoalX : EastGoalX;
}

FVector ASnorkelerGameMode::GetTeamStartLocation(EUwhTeam Team) const
{
	// Half a lane off the pool centre line: at Y = PoolWidthY * 0.5 (1250) the start spot sits
	// exactly under lane rope 5, which runs through the swimmer in the start shot. The ropes are
	// pulled over the court now, but X = WallInset (140) is outside it (the court starts at 1250),
	// so the rope is still there at the wall. 1375 is the centre of lane 5 (lane width 250).
	return TeamStartLocationAt(Team, DefaultWallY());
}

float ASnorkelerGameMode::GetTeamStartYaw(EUwhTeam Team) const
{
	return (Team == EUwhTeam::White) ? 0.f : 180.f;
}

float ASnorkelerGameMode::GetSurfaceCapsuleZ(const ASnorkelerCharacter* Who) const
{
	if (Who)
	{
		if (const USnorkelerMovementComponent* MC = Who->GetSnorkelerMovement())
		{
			if (MC->bHasWater)
			{
				return MC->GetWaterSurfaceZ() - MC->SurfaceFloatDepth;
			}
		}
	}
	return FallbackSurfaceZ;
}

// ---------------------------------------------------------------------------
// Scoring
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::ScoreGoal(EUwhTeam ScoringTeam)
{
	if (bReplayPlayback) { return; }
	UWorld* World = GetWorld();

	// Dead ball: between a goal and the buzzer nothing else can score. Without this a carrier
	// bumping the puck along the trough, or the referee lifting it back out through the trigger,
	// would score again every ReArmSeconds (seen as 0-1 -> 0-4 in the headless 'game to 5' runs
	// before the phase guard existed).
	if (MatchPhase != EUwhMatchPhase::Playing)
	{
		UE_LOG(LogSnorkeler, Verbose, TEXT("Goal for %s ignored: play is not live (%s)."),
			UwhTeamName(ScoringTeam), UwhMatchPhaseName(MatchPhase));
		return;
	}

	if (ScoringTeam == EUwhTeam::White) { ++ScoreWhite; }
	else                                { ++ScoreBlack; }

	LastGoalText = UwhTeamName(ScoringTeam);
	LastGoalTime = World ? static_cast<float>(World->GetTimeSeconds()) : 0.f;
	// The puck went into the goal the OTHER side defends; that is where the goal referee is found.
	LastGoalDefendingTeam = UwhOtherTeam(ScoringTeam);

	if (IsFreeSwim())
	{
		// Free swim: no referees and nobody to send back to a wall. The goal counts, the HUD flashes
		// its banner, and the puck simply goes back on the centre spot - play never stops. (Taking it
		// straight out of the trough also means the goal's re-arm poll cannot count it twice.)
		ResetPuckToCentre();
		bPuckPlaced = true;
		UE_LOG(LogSnorkeler, Log, TEXT("GOAL for %s (%d-%d) - free swim, puck back on the spot"),
			*LastGoalText, ScoreWhite, ScoreBlack);
		return;
	}
	bPuckPlaced = false;

	UE_LOG(LogSnorkeler, Log, TEXT("GOAL for %s (%d-%d)"), *LastGoalText, ScoreWhite, ScoreBlack);

	// The water referee's STOP is a hand signal to the chief referee on the deck; the chief referee is
	// the one who makes it audible under water, a moment later.
	SoundSignal(EUwhSignalKind::Stop, StopSignalDelay);
	// Before the restart: a coach-mode play watching for event.goal has to see it while the match is
	// still in Playing, which is also when its own clock is still running.
	OnGoal.Broadcast(ScoringTeam);

	EnterPhase(EUwhMatchPhase::GoalSignal);
	BeginRestart();
}

void ASnorkelerGameMode::ResetAfterGoal()
{
	// The puck first: ResetTo drops both sides of whatever carry it was in, so neither swimmer is
	// dragging it when they are teleported back to their wall.
	ResetPuckToCentre();
	ResetPlayerToOwnWall();
	ResetOpponentToOwnWall();
}

void ASnorkelerGameMode::RefDesk()
{
	AUwhRefDeskGameMode::OpenRefDesk(this);
}

void ASnorkelerGameMode::ResetMatch()
{
	ApplyPendingCourtSizeIfNeeded();
	// Any explicit reset (the menu, the console, the experiment scripts) ends the wait for a setup.
	bAwaitingSetup = false;
	ScoreWhite = 0;
	ScoreBlack = 0;
	LastGoalText.Reset();
	LastGoalTime = -1000.f;
	LastBuzzerTime = -1000.f;
	GoalReferee = nullptr;

	// A console reset is also the second chance for a line-up that never got spawned (no pool in the
	// level when BeginPlay ran, say). SpawnOpponent() no-ops as soon as any bot is alive, so this is
	// safe to call unconditionally.
	if (bSpawnOpponent)
	{
		SpawnOpponent();
	}
	// Referees likewise (the sim harness spawns its own before this and sets RefereeCount to match).
	SpawnReferees();

	// Every match start re-reads the human's player profile (body, stick hand, preferred position) and
	// re-deals the positions with it. Only for a human who is in the match and only where something can
	// render, so the headless sim (spectator human, -nullrhi) is untouched; the setters no-op on no change.
	if (FApp::CanEverRender())
	{
		if (ASnorkelerCharacter* const Human = GetHumanPawn())
		{
			USnorkelerPlayerProfile::ApplyToPawn(Human);
			ApplyPreferredFormation(false);   // 3 v 3 / 6 v 6 only; the re-deal below covers it
			RedealPositions();
		}
	}

	// A match start is a teleport, not a swim back: puck on the spot, players on their walls,
	// referees on their spots, and then the READY signal with the kickoff timer. Substitutions first: the
	// human back in the game and every sub on its bench, so the teleports below put each where it belongs.
	ResetSubstitutions();
	ResetAfterGoal();
	ResetRefereesToSpots();
	// The camera rig (when the player is operating one) back to the centre line, aimed straight across,
	// 1x, AUTO off: the operator's kickoff position.
	if (ASnorkelerCameraRigPawn* const Rig = CameraRig.Get())
	{
		Rig->ResetRig(static_cast<float>(CourtGeom.centre_spot.x));
	}
	bPuckPlaced = true;
	if (IsFreeSwim())
	{
		// No referees to give a READY signal and nobody to wait for: straight into play.
		OnBuzzer();
		UE_LOG(LogSnorkeler, Log, TEXT("Match reset (0-0) - free swim."));
		return;
	}
	HoldHumanForKickoff();
	EnterReady(KickoffReadySeconds);
	UE_LOG(LogSnorkeler, Log, TEXT("Match reset (0-0)."));
}

// ---------------------------------------------------------------------------
// Game setup menu
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::StartSetup(EUwhGameSetup Setup)
{
	ApplyPendingCourtSizeIfNeeded();
	int32 Opponents = 0;
	int32 Teammates = 0;
	int32 Refs = 0;
	// Substitutes per side (docs/substitutions.md): 3 in a 3 v 3, 4 in a 6 v 6 (a CMAS match roster of 10).
	int32 Subs = 0;
	switch (Setup)
	{
	case EUwhGameSetup::FreeSwim:    Opponents = 0; Teammates = 0; Refs = 0; Subs = 0; break;
	case EUwhGameSetup::OneVOne:     Opponents = 1; Teammates = 0; Refs = 3; Subs = 0; break;
	case EUwhGameSetup::ThreeVThree: Opponents = 3; Teammates = 2; Refs = 3; Subs = 3; break;
	case EUwhGameSetup::SixVSix:     Opponents = 6; Teammates = 5; Refs = 3; Subs = 4; break;
	// The player films from the belt camera: a full bots-only line-up on both sides, referees, no benches
	// (only the human subs, and the human is not in the water).
	case EUwhGameSetup::CameraRig:   Opponents = CameraRigTeamSize; Teammates = CameraRigTeamSize; Refs = 3; Subs = 0; break;
	// Nobody: the play's own setup (UUwhPlaybookSubsystem::Restart) spawns the line-up and the referees it asks for.
	case EUwhGameSetup::Coach:       Opponents = 0; Teammates = 0; Refs = 0; Subs = 0; break;
	default: break;
	}
	SubstitutesPerTeam = Subs;

	CurrentSetup = Setup;
	bSetupChosen = true;
	bAwaitingSetup = false;
	OpponentBotCount = Opponents;
	TeammateBotCount = Teammates;
	RefereeCount = Refs;
	bSpawnOpponent = true;

	// A clean slate: ResetMatch only spawns a line-up when nobody is in the water, so the old one goes
	// first (RemoveAllBots / RemoveAllReferees drop any puck a departing swimmer was carrying).
	RemoveAllBots();
	RemoveAllReferees();
	// The camera rig: the swimmer is parked and the rig possessed BEFORE ResetMatch spawns the line-up,
	// because the AI deals positions off the roster as each bot is possessed and GetHumanPawn only
	// drops off the roster once the rig holds the controller. Every other setup hands the swimmer back.
	if (Setup == EUwhGameSetup::CameraRig) { EnterCameraRig(); }
	else                                   { LeaveCameraRig(); }
	UE_LOG(LogSnorkeler, Log, TEXT("[Setup] %s: %d opponent(s), %d teammate(s), %d referee(s)"),
		*UEnum::GetDisplayValueAsText(Setup).ToString(), Opponents, Teammates, Refs);
	ResetMatch();

	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()))
	{
		if (Setup == EUwhGameSetup::Coach)
		{
			Replay->DiscardRecording();
		}
		else
		{
			const FString ModeName = (Setup == EUwhGameSetup::CameraRig) ? TEXT("bot") : TEXT("live");
			FString SetupToken = TEXT("match");
			switch (Setup)
			{
			case EUwhGameSetup::FreeSwim:    SetupToken = TEXT("free"); break;
			case EUwhGameSetup::OneVOne:     SetupToken = TEXT("1v1"); break;
			case EUwhGameSetup::ThreeVThree: SetupToken = TEXT("3v3"); break;
			case EUwhGameSetup::SixVSix:     SetupToken = TEXT("6v6"); break;
			case EUwhGameSetup::CameraRig:   SetupToken = TEXT("camera"); break;
			default: break;
			}
			Replay->StartRecording(ModeName, SetupToken);
		}
	}
}

void ASnorkelerGameMode::PlayMode(const FString& ModeName)
{
	const FString Mode = ModeName.ToLower().Replace(TEXT(" "), TEXT(""));
	if (Mode.StartsWith(TEXT("free")))                  { StartSetup(EUwhGameSetup::FreeSwim); }
	else if (Mode == TEXT("1v1") || Mode == TEXT("1"))  { StartSetup(EUwhGameSetup::OneVOne); }
	else if (Mode == TEXT("3v3") || Mode == TEXT("3"))  { StartSetup(EUwhGameSetup::ThreeVThree); }
	else if (Mode == TEXT("6v6") || Mode == TEXT("6"))  { StartSetup(EUwhGameSetup::SixVSix); }
	else if (Mode.StartsWith(TEXT("cam")) || Mode == TEXT("rig")) { StartSetup(EUwhGameSetup::CameraRig); }
	else if (Mode.StartsWith(TEXT("coach")))            { StartSetup(EUwhGameSetup::Coach); }
	else
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PlayMode: unknown mode '%s' (free, 1v1, 3v3, 6v6, camera, coach)"), *ModeName);
	}
}

// ---------------------------------------------------------------------------
// Camera rig (docs/camera_rig.md)
// ---------------------------------------------------------------------------
ASnorkelerCameraRigPawn* ASnorkelerGameMode::GetCameraRig() const
{
	return CameraRig.Get();
}

bool ASnorkelerGameMode::IsCameraRigActive() const
{
	ASnorkelerCameraRigPawn* const Rig = CameraRig.Get();
	if (!IsValid(Rig)) { return false; }
	const APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0);
	return PC && PC->GetPawn() == Rig;
}

void ASnorkelerGameMode::EnterCameraRig()
{
	UWorld* World = GetWorld();
	if (!World) { return; }
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC) { return; }

	// Already operating: nothing to do (StartSetup(CameraRig) twice, say).
	if (IsCameraRigActive()) { return; }

	// Park the swimmer exactly as SimHarness.cpp step 4 does for a bot-vs-bot run: a hidden spectator
	// (off every roster, never teleported by a restart, never counted at the walls), no puck, no
	// auto-pilot steering it, floating at (600, 1250) inside the pool but outside the arena, and
	// silent (its ambience beds would play over the rig's own).
	if (ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn()))
	{
		CameraRigParkedHuman = Human;
		Human->bSpectator = true;
		Human->SetActorHiddenInGame(true);
		Human->SetAutoPilot(false);
		if (APuckActor* Held = Human->CarriedPuck.Get())
		{
			Held->ClearCarrier();
		}
		Human->CarriedPuck = nullptr;
		const FVector Park(static_cast<float>(CourtGeom.human_park_spot.x), static_cast<float>(CourtGeom.human_park_spot.y), GetSurfaceCapsuleZ(Human));
		if (USnorkelerMovementComponent* MC = Human->GetSnorkelerMovement())
		{
			MC->ResetToSurfaceAt(Park);
		}
		else
		{
			Human->SetActorLocation(Park, false, nullptr, ETeleportType::TeleportPhysics);
		}
		Human->SetAmbienceMuted(true);
	}

	// A rig that survived without possession (nothing should leave one, but be safe) is reused.
	ASnorkelerCameraRigPawn* Rig = CameraRig.Get();
	if (!IsValid(Rig))
	{
		UClass* const RigClass = CameraRigClass ? CameraRigClass.Get() : ASnorkelerCameraRigPawn::StaticClass();
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		// The pawn places itself (ApplyTransforms) from its own belt state; the spawn transform only
		// has to be somewhere sensible.
		const FTransform SpawnAt(FRotator::ZeroRotator, FVector(CourtGeom.centre_spot.x, CourtGeom.belt_y, CourtGeom.belt_z));
		Rig = World->SpawnActor<ASnorkelerCameraRigPawn>(RigClass, SpawnAt, Params);
		if (!Rig)
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[CameraRig] could not spawn %s"), *GetNameSafe(RigClass));
			return;
		}
		CameraRig = Rig;
	}
	PC->Possess(Rig);
	Rig->ResetRig(static_cast<float>(CourtGeom.centre_spot.x));
	UE_LOG(LogSnorkeler, Log, TEXT("[CameraRig] entered: %s possessed, swimmer %s parked as a spectator"),
		*Rig->GetName(), *GetNameSafe(CameraRigParkedHuman.Get()));
}

void ASnorkelerGameMode::LeaveCameraRig()
{
	ASnorkelerCameraRigPawn* const Rig = CameraRig.Get();
	ASnorkelerCharacter* const Human = CameraRigParkedHuman.Get();
	if (!IsValid(Rig) && !IsValid(Human)) { return; }

	UWorld* World = GetWorld();
	APlayerController* PC = World ? UGameplayStatics::GetPlayerController(World, 0) : nullptr;

	// The swimmer back in the game: possessed again (Possess unpossesses the rig first, which drops
	// the rig's mapping context), in the match, visible, audible. The caller's normal path
	// (ResetMatch / ReturnToSetupMenu) then puts it on its wall.
	if (IsValid(Human))
	{
		if (PC && PC->GetPawn() != Human)
		{
			PC->Possess(Human);
		}
		Human->bSpectator = false;
		Human->SetActorHiddenInGame(false);
		Human->SetAmbienceMuted(false);
	}
	// Read before Destroy(): a destroyed actor is no longer IsValid, so the log would always say "gone".
	const bool bHadRig = IsValid(Rig);
	if (bHadRig)
	{
		if (PC && PC->GetPawn() == Rig)
		{
			PC->UnPossess();
		}
		Rig->Destroy();
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[CameraRig] left: swimmer %s repossessed, rig %s"),
		*GetNameSafe(Human), bHadRig ? TEXT("destroyed") : TEXT("already gone"));
	CameraRig = nullptr;
	CameraRigParkedHuman = nullptr;
}

// ---------------------------------------------------------------------------
// Match phases (docs/referees.md)
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::EnterPhase(EUwhMatchPhase NewPhase)
{
	const UWorld* World = GetWorld();
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	if (NewPhase == MatchPhase)
	{
		PhaseStartTime = Now;
		return;
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Match] phase %s -> %s (t=%.2f)"),
		UwhMatchPhaseName(MatchPhase), UwhMatchPhaseName(NewPhase), Now);
	MatchPhase = NewPhase;
	PhaseStartTime = Now;
}

void ASnorkelerGameMode::EnterReady(float Seconds)
{
	ReadyDuration = FMath::Max(0.05f, Seconds);
	EnterPhase(EUwhMatchPhase::Ready);
	// All three referees give the READY signal (one arm up) for as long as the phase lasts. Their
	// controllers also do this on entering SignalReady, but a referee teleported here by ResetMatch
	// is told directly so the arm is up on the very first frame.
	for (ASnorkelerCharacter* Ref : GetReferees())
	{
		Ref->SetSignal(ESnorkelerSignal::Ready, ReadyDuration);
	}
	// The chief referee answers their READY on the buzzer at the end of this phase. Scheduling it here
	// rather than in OnBuzzer is what gives the deck referee time to lift the striker (or bring a hand
	// over the button) BEFORE the sound; OnBuzzer asks again and the station's dedupe swallows it.
	SoundSignal(EUwhSignalKind::Start, ReadyDuration);
}

// ---------------------------------------------------------------------------
// Underwater signals (docs/signals.md)
// ---------------------------------------------------------------------------
void ASnorkelerGameMode::SpawnSignalStation()
{
	if (!bSpawnSignalStation || SignalStation.IsValid()) { return; }

	// Presentation only, exactly like the officials' table: a render-less process (the headless sim
	// batches) neither draws it nor hears it.
	if (!FApp::CanEverRender()) { return; }

	UWorld* World = GetWorld();
	if (!World) { return; }

	// One already in the level (hand-placed) wins. An `if` on the iterator, not a loop that breaks:
	// Clang on Mac rejects the loop form (-Wunreachable-code-loop-increment).
	if (TActorIterator<AUwhDeckRefereeStation> It(World); It)
	{
		SignalStation = *It;
		return;
	}

	// On the south deck at SignalStationX, beside the officials' table and clear of the box it
	// reserves, facing the water. The station places its own parts around that origin.
	FTransform PoolTM = FTransform::Identity;
	float WaterLocalZ = -10.f;
	if (TActorIterator<AOlympicPoolActor> It(World); It)
	{
		PoolTM = It->GetActorTransform();
		WaterLocalZ = It->GetWaterSurfaceZ();
	}
	const FTransform SpawnTM(PoolTM.Rotator(), PoolTM.TransformPosition(FVector(SignalStationX, 0.f, 0.f)));

	AUwhDeckRefereeStation* Station = World->SpawnActorDeferred<AUwhDeckRefereeStation>(
		AUwhDeckRefereeStation::StaticClass(), SpawnTM, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Station)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Could not spawn the deck referee's station; there will be no signal."));
		return;
	}
	// Before FinishSpawning, so BeginPlay lays the pipe and the speaker out at the right depth.
	Station->SetWaterSurfaceZ(WaterLocalZ);
	Station->FinishSpawning(SpawnTM);
	SignalStation = Station;
}

void ASnorkelerGameMode::SoundSignal(EUwhSignalKind Kind, float DelaySeconds, bool bPreview)
{
	if (AUwhDeckRefereeStation* Station = SignalStation.Get())
	{
		Station->RequestSignal(Kind, DelaySeconds, bPreview);
	}
}

EUwhSignalMode ASnorkelerGameMode::GetSignalMode() const
{
	return USnorkelerSettings::GetSignalMode();
}

void ASnorkelerGameMode::SetSignalMode(const FString& ModeName)
{
	EUwhSignalMode Wanted = EUwhSignalMode::Buzzer;
	if (!UwhSignalModeFromString(ModeName, Wanted))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("SetSignalMode: '%s' is not a mode - use buzzer or pipe."), *ModeName);
		return;
	}
	USnorkelerSettings::SetSignalMode(Wanted, true);
	UE_LOG(LogSnorkeler, Log, TEXT("Underwater signal: %s"), UwhSignalModeName(Wanted));
}

void ASnorkelerGameMode::TestSignal(const FString& KindName)
{
	// "stop" is the only thing that is not a start ("start", "" and anything else).
	const EUwhSignalKind Kind = KindName.TrimStartAndEnd().StartsWith(TEXT("sto"), ESearchCase::IgnoreCase)
		? EUwhSignalKind::Stop : EUwhSignalKind::Start;
	if (!SignalStation.IsValid())
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("TestSignal: no deck referee station in this level."));
		return;
	}
	SoundSignal(Kind, 0.f, true);
}

void ASnorkelerGameMode::UpdateMatchPhase(float /*DeltaSeconds*/)
{
	if (bReplayPlayback) { return; }
	const UWorld* World = GetWorld();
	if (!World) { return; }
	// Waiting on the setup menu: nothing to advance, and the kickoff Ready must not buzz by itself.
	if (bAwaitingSetup) { return; }
	const double Now = World->GetTimeSeconds();
	const float InPhase = static_cast<float>(Now - PhaseStartTime);
	const float SinceGoal = static_cast<float>(Now - static_cast<double>(LastGoalTime));

	switch (MatchPhase)
	{
	case EUwhMatchPhase::GoalSignal:
	{
		// The goal referee's STOP + GOAL signal ends the phase. Without a goal referee (no referees
		// in the match) the same two timers run here; and whatever the referee is doing, the phase
		// cannot outlast the two signals by more than a few seconds (a referee wedged under the kerb
		// must not hold the match).
		const float SignalSeconds = FMath::Max(0.f, StopSignalSeconds) + FMath::Max(0.f, GoalSignalSeconds);
		bool bDone = (InPhase >= SignalSeconds);
		if (ASnorkelerRefereeController* Brain = RefereeBrainOf(GoalReferee.Get()))
		{
			bDone = Brain->IsGoalSignalDone() || (InPhase >= SignalSeconds + 5.f);
		}
		if (SinceGoal >= RestartTimeout)
		{
			ForceRestartPositions();
			EnterReady(ReadySignalSeconds);
		}
		else if (bDone)
		{
			EnterPhase(EUwhMatchPhase::PuckReturn);
			// Nobody to carry the puck back: the mode re-spots it, as the old timer reset did.
			if (!GoalReferee.IsValid()) { PlacePuckAtCentre(); }
		}
		break;
	}
	case EUwhMatchPhase::PuckReturn:
	{
		if (SinceGoal >= RestartTimeout)
		{
			ForceRestartPositions();
			EnterReady(ReadySignalSeconds);
		}
		else if (bPuckPlaced && AreRefereesAtSpots() && ArePlayersAtWalls())
		{
			EnterReady(ReadySignalSeconds);
		}
		break;
	}
	case EUwhMatchPhase::Ready:
		if (InPhase >= ReadyDuration)
		{
			OnBuzzer();
		}
		break;
	case EUwhMatchPhase::Playing:
	default:
		break;
	}
}

void ASnorkelerGameMode::OnBuzzer()
{
	if (bReplayPlayback) { return; }
	const UWorld* World = GetWorld();
	LastBuzzerTime = World ? static_cast<float>(World->GetTimeSeconds()) : 0.f;
	GoalReferee = nullptr;
	// A buzzer from outside (the sim harness makes play live with it) also ends any wait for a setup.
	bAwaitingSetup = false;
	EnterPhase(EUwhMatchPhase::Playing);
	UE_LOG(LogSnorkeler, Log, TEXT("[Match] BUZZER - play (%d-%d)"), ScoreWhite, ScoreBlack);

	// Normally EnterReady scheduled this for exactly now and the station ignores the repeat; a caller
	// that makes play live without a Ready phase (the sim harness, the setup menu) gets it here.
	SoundSignal(EUwhSignalKind::Start, 0.f);

	// Every player AI gets its kickoff reaction (the ResetAiState semantics without a teleport),
	// the human gets the controls back, the referees go back to covering the play.
	PruneBots();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		ASnorkelerCharacter* Bot = B.Get();
		if (!IsValid(Bot) || !Bot->IsActivePlayer()) { continue; }
		if (ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Bot->GetController()))
		{
			Brain->OnBuzzer();
		}
	}
	if (ASnorkelerCharacter* Human = GetHumanPawn())
	{
		Human->SetAutoPilot(false);
	}
	for (ASnorkelerCharacter* Ref : GetReferees())
	{
		if (ASnorkelerRefereeController* Brain = RefereeBrainOf(Ref))
		{
			Brain->OnBuzzer();
		}
	}
}

void ASnorkelerGameMode::PlacePuckAtCentre()
{
	// The same re-spot the match start uses; ResetTo clears both sides of whatever carry the puck
	// was in (the goal referee's hand, normally).
	ResetPuckToCentre();
	if (!bPuckPlaced)
	{
		const UWorld* World = GetWorld();
		UE_LOG(LogSnorkeler, Log, TEXT("[Match] puck placed on the centre spot (t=%.2f, %.1f s after the goal)"),
			World ? World->GetTimeSeconds() : 0.0,
			World ? static_cast<float>(World->GetTimeSeconds() - static_cast<double>(LastGoalTime)) : 0.f);
	}
	bPuckPlaced = true;
}

void ASnorkelerGameMode::BeginRestart()
{
	// The puck is dead where it lies: whoever pushed it into the trough lets go of it now (both
	// sides of the carry), so it is at rest and the goal referee can lift it out without waiting for
	// the scorer to leave the bottom.
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
		{
			ASnorkelerCharacter* Swimmer = *It;
			if (!IsValid(Swimmer) || Swimmer->bReferee) { continue; }
			if (APuckActor* Held = Swimmer->CarriedPuck.Get()) { Held->ClearCarrier(); }
			Swimmer->CarriedPuck = nullptr;
		}
	}

	// Players: every bot swims back to its own wall spot (the AI's ReturnToWall state, held for as
	// long as play is not live), the human's pawn drives itself there and ignores the controls.
	PruneBots();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		ASnorkelerCharacter* Bot = B.Get();
		// Substitutes stay in their box; their controller ignores the dead ball anyway.
		if (!IsValid(Bot) || !Bot->IsActivePlayer()) { continue; }
		if (ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Bot->GetController()))
		{
			Brain->BeginReturnToWall();
		}
	}
	// A subbed-off human stays in the box too.
	ASnorkelerCharacter* const Human = GetHumanPawn();
	if (Human && Human->IsActivePlayer())
	{
		FVector Spot = GetTeamStartLocation(PlayerTeam);
		Spot.Z = GetSurfaceCapsuleZ(Human);
		Human->SetAutoPilot(true, Spot);
	}

	// Referees: the one nearest the goal signals and fetches the puck, the other two take their spots.
	GoalReferee = FindGoalReferee();
	for (ASnorkelerCharacter* Ref : GetReferees())
	{
		if (ASnorkelerRefereeController* Brain = RefereeBrainOf(Ref))
		{
			Brain->OnGoalScored(Ref == GoalReferee.Get());
		}
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Match] restart: goal referee %s (goal X %.0f)"),
		GoalReferee.IsValid() ? *GoalReferee->GetSkills().Name : TEXT("none"), GetGoalX(LastGoalDefendingTeam));
}

ASnorkelerCharacter* ASnorkelerGameMode::FindGoalReferee() const
{
	// Nearest to the mouth of the goal the puck went into, in the horizontal plane.
	const FBox Arena = GetArena();
	const FVector GoalMouth(static_cast<double>(GetGoalX(LastGoalDefendingTeam)),
		(Arena.Min.Y + Arena.Max.Y) * 0.5, Arena.Min.Z);
	ASnorkelerCharacter* Best = nullptr;
	double BestD2 = TNumericLimits<double>::Max();
	for (ASnorkelerCharacter* Ref : GetReferees())
	{
		const double D2 = FVector::DistSquared2D(Ref->GetActorLocation(), GoalMouth);
		if (D2 < BestD2) { BestD2 = D2; Best = Ref; }
	}
	return Best;
}

bool ASnorkelerGameMode::AreRefereesAtSpots() const
{
	for (ASnorkelerCharacter* Ref : GetReferees())
	{
		if (const ASnorkelerRefereeController* Brain = RefereeBrainOf(Ref))
		{
			if (!Brain->IsAtSpot()) { return false; }
		}
	}
	return true;
}

bool ASnorkelerGameMode::ArePlayersAtWalls() const
{
	const float Radius = FMath::Max(0.f, PlayerReadyRadius);
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		const ASnorkelerCharacter* Bot = B.Get();
		// Nobody off the court is waited for.
		if (!IsValid(Bot) || !Bot->IsActivePlayer()) { continue; }
		const FVector Spot = TeamStartLocationAt(Bot->GetTeam(), Bot->RestartWallY);
		if (FVector::Dist2D(Bot->GetActorLocation(), Spot) > Radius) { return false; }
	}
	const ASnorkelerCharacter* const Human = GetHumanPawn();
	if (Human && Human->IsActivePlayer())
	{
		if (FVector::Dist2D(Human->GetActorLocation(), GetTeamStartLocation(PlayerTeam)) > Radius) { return false; }
	}
	return true;
}

void ASnorkelerGameMode::ForceRestartPositions()
{
	// Rule 15.1.6: thirty seconds after the goal the restart happens regardless. Whoever has not
	// made it is teleported, exactly as the old timer reset moved everybody.
	UE_LOG(LogSnorkeler, Log, TEXT("[Match] restart timeout (%.0f s): forcing positions"), RestartTimeout);
	if (!bPuckPlaced) { PlacePuckAtCentre(); }

	const float Radius = FMath::Max(0.f, PlayerReadyRadius);
	PruneBots();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		ASnorkelerCharacter* Bot = B.Get();
		if (!IsValid(Bot) || !Bot->IsActivePlayer()) { continue; }
		const FVector Spot = TeamStartLocationAt(Bot->GetTeam(), Bot->RestartWallY);
		if (FVector::Dist2D(Bot->GetActorLocation(), Spot) > Radius) { ResetBotToOwnWall(Bot); }
	}
	if (ASnorkelerCharacter* Human = GetHumanPawn())
	{
		if (Human->IsActivePlayer() && FVector::Dist2D(Human->GetActorLocation(), GetTeamStartLocation(PlayerTeam)) > Radius)
		{
			ResetPlayerToOwnWall();
			// Still nobody's to control until the buzzer.
			FVector Spot = GetTeamStartLocation(PlayerTeam);
			Spot.Z = GetSurfaceCapsuleZ(Human);
			Human->SetAutoPilot(true, Spot);
		}
	}
	PruneReferees();
	for (int32 Index = 0; Index < Referees.Num(); ++Index)
	{
		ASnorkelerCharacter* Ref = Referees[Index].Get();
		const ASnorkelerRefereeController* Brain = RefereeBrainOf(Ref);
		if (Brain && !Brain->IsAtSpot()) { ResetRefereeToSpot(Ref, Index); }
	}
}

void ASnorkelerGameMode::HoldHumanForKickoff()
{
	// The kickoff Ready phase: the human sits on its spot (it was just put there) and gets the
	// controls back on the buzzer, so nobody moves before it - the same rule as after a goal.
	ASnorkelerCharacter* const Human = GetHumanPawn();
	if (Human && Human->IsActivePlayer())
	{
		FVector Spot = GetTeamStartLocation(PlayerTeam);
		Spot.Z = GetSurfaceCapsuleZ(Human);
		Human->SetAutoPilot(true, Spot);
	}
}

ASnorkelerCharacter* ASnorkelerGameMode::GetHumanPawn() const
{
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }
	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC) { return nullptr; }
	ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
	if (!IsValid(Human) || Human->bSpectator) { return nullptr; }
	return Human;
}

void ASnorkelerGameMode::ResetPuckToCentre()
{
	UWorld* World = GetWorld();
	if (!World) { return; }

	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		APuckActor* Puck = *It;
		if (!Puck) { continue; }
		// All three components double: FVector's (FArg, FArg, FArg) ctor needs one arithmetic type.
		Puck->ResetTo(FVector(PuckResetXY.X, PuckResetXY.Y, static_cast<double>(Puck->GetRestZ())));
	}
}

void ASnorkelerGameMode::ResetPlayerToOwnWall()
{
	UWorld* World = GetWorld();
	if (!World) { return; }

	APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	if (!PC) { return; }

	ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(PC->GetPawn());
	if (!Swimmer) { return; }
	// A spectator human is parked outside the arena by the sim harness and is not in the match:
	// a restart must not drag it back onto the White wall in the middle of a bot-vs-bot run.
	if (Swimmer->bSpectator) { return; }

	FVector Loc = GetTeamStartLocation(PlayerTeam);
	Loc.Z = GetSurfaceCapsuleZ(Swimmer);
	const FRotator Facing(0.f, GetTeamStartYaw(PlayerTeam), 0.f);
	// The camera looks slightly down: a surface swimmer floats SurfaceFloatDepth (55 cm) under the
	// water plane, so with control pitch 0 the boom sits above them and clips them off the bottom
	// of the frame. -20 deg frames the swimmer and the water ahead of them.
	const FRotator CameraFacing(-20.f, GetTeamStartYaw(PlayerTeam), 0.f);

	// Drop anything being carried before the teleport, so the puck is not dragged along.
	if (APuckActor* Held = Swimmer->CarriedPuck.Get())
	{
		Held->ClearCarrier();
	}
	Swimmer->CarriedPuck = nullptr;
	// A teleport ends any swim-back in progress; the caller re-engages the auto-pilot if the
	// controls are still to stay off (a kickoff hold).
	Swimmer->SetAutoPilot(false);

	Swimmer->SetActorRotation(Facing);
	if (USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement())
	{
		MC->ResetToSurfaceAt(Loc);
	}
	else
	{
		Swimmer->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
	}
	PC->SetControlRotation(CameraFacing);

	UE_LOG(LogSnorkeler, Log, TEXT("Restart: %s at %s facing yaw %.0f"),
		UwhTeamName(PlayerTeam), *Loc.ToCompactString(), Facing.Yaw);
}

void ASnorkelerGameMode::ResetOpponentToOwnWall()
{
	PruneBots();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& B : Bots)
	{
		ResetBotToOwnWall(B.Get());
	}

	// An Opponent that was never spawned through SpawnBot (a pawn dropped into the level by hand,
	// say) is not in `Bots` and would otherwise be left where it was.
	if (ASnorkelerCharacter* Ai = Opponent.Get())
	{
		const bool bInBots = Bots.ContainsByPredicate(
			[Ai](const TWeakObjectPtr<ASnorkelerCharacter>& B) { return B.Get() == Ai; });
		if (!bInBots) { ResetBotToOwnWall(Ai); }
	}
}

void ASnorkelerGameMode::ResetBotToOwnWall(ASnorkelerCharacter* Bot)
{
	if (!IsValid(Bot)) { return; }
	// A substitute's restart spot is its bench slot.
	if (!Bot->IsActivePlayer())
	{
		ResetBotToBench(Bot);
		return;
	}

	// Its OWN wall spot: bots spread along the wall at spawn keep the Y they were given, so a
	// restart puts the line-up back the way it started instead of stacking everyone on 1375.
	const EUwhTeam BotTeam = Bot->GetTeam();
	FVector Loc = TeamStartLocationAt(BotTeam, Bot->RestartWallY);
	Loc.Z = GetSurfaceCapsuleZ(Bot);
	const FRotator Facing(0.f, GetTeamStartYaw(BotTeam), 0.f);

	// Drop anything on the stick before the teleport, exactly as the player's reset does.
	if (APuckActor* Held = Bot->CarriedPuck.Get())
	{
		Held->ClearCarrier();
	}
	Bot->CarriedPuck = nullptr;

	Bot->SetActorRotation(Facing);
	if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
	{
		// ResetToSurfaceAt also clears the held descend / ascend and the sprint.
		MC->ResetToSurfaceAt(Loc);
	}
	else
	{
		Bot->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
	}

	if (ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Bot->GetController()))
	{
		Brain->SetControlRotation(Facing);
		Brain->ResetAiState();
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Restart: %s (%s, AI) at %s facing yaw %.0f"),
		*Bot->GetSkills().Name, UwhTeamName(BotTeam), *Loc.ToCompactString(), Facing.Yaw);
}

// ---------------------------------------------------------------------------
// Substitutions (docs/substitutions.md)
// ---------------------------------------------------------------------------
bool ASnorkelerGameMode::HasSubstitutes() const
{
	return SubstitutesPerTeam > 0 && !bAwaitingSetup && !IsFreeSwim();
}

FBox ASnorkelerGameMode::GetSubBox(EUwhTeam Team) const
{
	// CMAS Volume 1 (Playing Area Requirements): each team's substitution area runs along the sideline in
	// the 5 m between 5 m and 10 m from the end line of the goal that team defends; both teams' areas are on
	// the same side, preferably opposite the officials' table, and immediately adjacent to the playing area.
	// This is the in-water layout (Figure 1D): the box reaches SubBoxDepth out from the kerb into the pool.
	const FBox Arena = GetArena();
	const double GoalX = static_cast<double>(GetGoalX(Team));
	const double Toward = (static_cast<double>(PuckResetXY.X) >= GoalX) ? 1.0 : -1.0;
	const double XA = GoalX + Toward * static_cast<double>(FMath::Max(0.f, SubBoxStartFromGoalLine));
	const double XB = XA + Toward * static_cast<double>(FMath::Max(50.f, SubBoxLength));
	const double Depth = static_cast<double>(FMath::Max(80.f, SubBoxDepth));
	const double Gap = static_cast<double>(FMath::Max(0.f, SubBoxSidelineGap));

	double YA = bSubBoxesOnNorthSide ? (Arena.Max.Y + Gap) : (Arena.Min.Y - Gap);
	double YB = bSubBoxesOnNorthSide ? (YA + Depth) : (YA - Depth);
	// Never through a pool side wall (no arena, or a court too close to the wall): slide it inward.
	const double PoolMinY = CourtGeom.pool.min.y + 20.0;
	const double PoolMaxY = CourtGeom.pool.max.y - 20.0;
	if (bSubBoxesOnNorthSide && YB > PoolMaxY)  { YB = PoolMaxY; YA = FMath::Min(YA, YB - Depth); }
	if (!bSubBoxesOnNorthSide && YB < PoolMinY) { YB = PoolMinY; YA = FMath::Max(YA, YB + Depth); }

	return FBox(FVector(FMath::Min(XA, XB), FMath::Min(YA, YB), Arena.Min.Z),
	            FVector(FMath::Max(XA, XB), FMath::Max(YA, YB), Arena.Max.Z));
}

FVector ASnorkelerGameMode::BenchSpotForSlot(EUwhTeam Team, int32 Slot) const
{
	// Evenly along the back of the box (the side away from the court), so the swimmer coming in from the
	// court has open water and the benched bots are not in the way.
	const FBox Box = GetSubBox(Team);
	const int32 Count = FMath::Max3(SubstitutesPerTeam, Slot + 1, 1);
	const double T = (static_cast<double>(Slot) + 1.0) / (static_cast<double>(Count) + 1.0);
	const double Back = FMath::Min(80.0, (Box.Max.Y - Box.Min.Y) * 0.5);
	const double Y = bSubBoxesOnNorthSide ? (Box.Max.Y - Back) : (Box.Min.Y + Back);
	return FVector(FMath::Lerp(Box.Min.X, Box.Max.X, T), Y, static_cast<double>(FallbackSurfaceZ));
}

FVector ASnorkelerGameMode::GetBenchSpot(const ASnorkelerCharacter* Who) const
{
	const EUwhTeam Team = Who ? Who->GetTeam() : PlayerTeam;
	if (Who)
	{
		const TArray<TWeakObjectPtr<ASnorkelerCharacter>>& Slots = BenchSlotsFor(Team);
		for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
		{
			if (Slots[Slot].Get() == Who) { return BenchSpotForSlot(Team, Slot); }
		}
	}
	// No slot (should not happen): the middle of the box.
	FVector Centre = GetSubBox(Team).GetCenter();
	Centre.Z = static_cast<double>(FallbackSurfaceZ);
	return Centre;
}

int32 ASnorkelerGameMode::AssignBenchSlot(ASnorkelerCharacter* Bot)
{
	if (!IsValid(Bot)) { return INDEX_NONE; }
	TArray<TWeakObjectPtr<ASnorkelerCharacter>>& Slots = BenchSlotsFor(Bot->GetTeam());
	int32 Free = INDEX_NONE;
	for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
	{
		if (Slots[Slot].Get() == Bot) { return Slot; }
		if (Free == INDEX_NONE && !Slots[Slot].IsValid()) { Free = Slot; }
	}
	if (Free == INDEX_NONE) { Free = Slots.AddDefaulted(); }
	Slots[Free] = Bot;
	return Free;
}

void ASnorkelerGameMode::ReleaseBenchSlot(const ASnorkelerCharacter* Bot)
{
	if (!Bot) { return; }
	for (TArray<TWeakObjectPtr<ASnorkelerCharacter>>* Slots : { &WhiteBenchSlots, &BlackBenchSlots })
	{
		for (TWeakObjectPtr<ASnorkelerCharacter>& Entry : *Slots)
		{
			if (Entry.Get() == Bot) { Entry.Reset(); }
		}
	}
}

void ASnorkelerGameMode::ResetBotToBench(ASnorkelerCharacter* Bot)
{
	if (!IsValid(Bot)) { return; }
	AssignBenchSlot(Bot);
	FVector Loc = GetBenchSpot(Bot);
	Loc.Z = GetSurfaceCapsuleZ(Bot);

	const FBox Arena = GetArena();
	FVector ToPitch = FVector((Arena.Min.X + Arena.Max.X) * 0.5, (Arena.Min.Y + Arena.Max.Y) * 0.5, Loc.Z) - Loc;
	ToPitch.Z = 0.0;
	const FRotator Facing(0.f, ToPitch.IsNearlyZero() ? 0.f : static_cast<float>(ToPitch.Rotation().Yaw), 0.f);

	if (APuckActor* Held = Bot->CarriedPuck.Get()) { Held->ClearCarrier(); }
	Bot->CarriedPuck = nullptr;

	Bot->SetActorRotation(Facing);
	if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
	{
		MC->ResetToSurfaceAt(Loc);
	}
	else
	{
		Bot->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
	}
	if (AController* Brain = Bot->GetController())
	{
		Brain->SetControlRotation(Facing);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("Restart: %s (%s, bench) at %s"),
		*Bot->GetSkills().Name, UwhTeamName(Bot->GetTeam()), *Loc.ToCompactString());
}

void ASnorkelerGameMode::SpawnSubBoxMarkers()
{
	UWorld* const World = GetWorld();
	if (!World || SubBoxMarkers.Num() > 0) { return; }
	for (const EUwhTeam Team : { EUwhTeam::White, EUwhTeam::Black })
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ASnorkelerSubBox* const Marker = World->SpawnActor<ASnorkelerSubBox>(ASnorkelerSubBox::StaticClass(), FTransform::Identity, Params);
		if (!Marker) { continue; }
		Marker->Configure(Team, GetSubBox(Team), /*bCourtTowardMinY=*/bSubBoxesOnNorthSide);
		Marker->SetShown(false);
		SubBoxMarkers.Add(Marker);
	}
	bSubBoxMarkersShown = false;
}

void ASnorkelerGameMode::RefreshSubBoxMarkers(bool bShow)
{
	if (bShow == bSubBoxMarkersShown) { return; }
	bSubBoxMarkersShown = bShow;
	for (const TObjectPtr<AActor>& Marker : SubBoxMarkers)
	{
		if (ASnorkelerSubBox* const Box = Cast<ASnorkelerSubBox>(Marker.Get())) { Box->SetShown(bShow); }
	}
}

EUwhBenchState ASnorkelerGameMode::GetHumanBenchState() const
{
	const ASnorkelerCharacter* const Human = GetHumanPawn();
	if (!Human || Human->IsActivePlayer()) { return EUwhBenchState::None; }
	if (!bHumanSubLocked) { return EUwhBenchState::FreeToRejoin; }
	const ASnorkelerCharacter* const StandIn = HumanStandIn.Get();
	return (StandIn && StandIn->GetSubStatus() == EUwhSubStatus::ToBench) ? EUwhBenchState::SubCalled : EUwhBenchState::SubbedOff;
}

void ASnorkelerGameMode::UpdateSubstitutions()
{
	if (bReplayPlayback) { return; }
	const bool bSubs = HasSubstitutes();
	RefreshSubBoxMarkers(bSubs);

	ASnorkelerCharacter* const Human = GetHumanPawn();
	if (!Human) { return; }
	if (!bSubs)
	{
		// No benches in this game: nobody may be left held in a box.
		if (!Human->IsActivePlayer() || bHumanSubLocked) { ResetSubstitutions(); }
		return;
	}

	const FBox Box = GetSubBox(PlayerTeam);
	const FVector Loc = Human->GetActorLocation();

	// 1. In the game: reaching the box AT THE SURFACE is the substitution (never on the dead-ball auto-pilot).
	if (Human->IsActivePlayer())
	{
		if (!Human->IsAutoPilot() && Human->GetSwimState() == ESwimState::Surface && Box.IsInsideXY(Loc))
		{
			SubOffHuman(Human);
		}
		return;
	}

	// 2. Off: resting in the box fills the sub boost (the breath component only fills it at the surface).
	if (UBreathComponent* const HumanBreath = Human->GetBreath())
	{
		HumanBreath->SetSubBoostCharging(true);
	}

	// 3. Held until the stand-in, called off with CALL SUB, reaches the box.
	if (bHumanSubLocked)
	{
		ASnorkelerCharacter* const StandIn = HumanStandIn.Get();
		if (!IsValid(StandIn) || StandIn->GetSubStatus() == EUwhSubStatus::Bench)
		{
			UnlockHuman(Human);
		}
		else if (StandIn->GetSubStatus() == EUwhSubStatus::ToBench && Box.IsInsideXY(StandIn->GetActorLocation()))
		{
			StandIn->SubStatus = EUwhSubStatus::Bench;
			UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s reached the %s box"), *StandIn->GetSkills().Name, UwhTeamName(PlayerTeam));
			UnlockHuman(Human);
		}
		return;
	}

	// 4. Free: swimming out of the box is rejoining.
	const double Margin = static_cast<double>(FMath::Max(0.f, SubRejoinMargin));
	if (!Box.ExpandBy(FVector(Margin, Margin, 0.0)).IsInsideXY(Loc))
	{
		RejoinHuman(Human);
	}
}

void ASnorkelerGameMode::SubOffHuman(ASnorkelerCharacter* Human)
{
	if (!IsValid(Human)) { return; }

	// The bench bot nearest the human comes on. An empty bench means no substitution.
	const FVector Loc = Human->GetActorLocation();
	ASnorkelerCharacter* Incoming = nullptr;
	double BestD2 = TNumericLimits<double>::Max();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& Entry : BenchSlotsFor(PlayerTeam))
	{
		ASnorkelerCharacter* const Bot = Entry.Get();
		if (!IsValid(Bot) || Bot->GetSubStatus() != EUwhSubStatus::Bench) { continue; }
		const double D2 = FVector::DistSquared2D(Bot->GetActorLocation(), Loc);
		if (D2 < BestD2) { BestD2 = D2; Incoming = Bot; }
	}
	if (!Incoming) { return; }

	// Off: an empty stick, held in the box until the sub is called back, the sub boost filling.
	if (APuckActor* const Held = Human->CarriedPuck.Get()) { Held->ClearCarrier(); }
	Human->CarriedPuck = nullptr;
	Human->SubStatus = EUwhSubStatus::Bench;
	bHumanSubLocked = true;
	const FBox Box = GetSubBox(PlayerTeam);
	if (USnorkelerMovementComponent* const MC = Human->GetSnorkelerMovement())
	{
		MC->SetConfineXY(true, FBox2D(FVector2D(Box.Min.X, Box.Min.Y), FVector2D(Box.Max.X, Box.Max.Y)));
	}
	if (UBreathComponent* const HumanBreath = Human->GetBreath())
	{
		HumanBreath->SetSubBoostCharging(true);
	}

	// On: the sub plays the human's position (the AI deals it the human's roster slot) from their wall spot.
	ReleaseBenchSlot(Incoming);
	Incoming->SubStatus = EUwhSubStatus::Active;
	Incoming->SubStandInFor = Human;
	Incoming->RestartWallY = DefaultWallY();
	HumanStandIn = Incoming;
	if (ASnorkelerAIController* const Brain = Cast<ASnorkelerAIController>(Incoming->GetController()))
	{
		Brain->ResetAiState();
	}
	RedealPositions();

	UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s subbed off in the %s box; %s comes on in their position"),
		*Human->GetName(), UwhTeamName(PlayerTeam), *Incoming->GetSkills().Name);
}

bool ASnorkelerGameMode::RequestSubReturn(ASnorkelerCharacter* Human)
{
	if (!IsValid(Human) || Human != GetHumanPawn() || Human->IsActivePlayer() || !bHumanSubLocked) { return false; }
	ASnorkelerCharacter* const StandIn = HumanStandIn.Get();
	if (!IsValid(StandIn) || StandIn->GetSubStatus() != EUwhSubStatus::Active) { return false; }

	// The stand-in leaves the game at once (dropping the puck if it has it) and swims to its bench slot;
	// UpdateSubstitutions frees the human when it reaches the box.
	if (APuckActor* const Held = StandIn->CarriedPuck.Get()) { Held->ClearCarrier(); }
	StandIn->CarriedPuck = nullptr;
	StandIn->SubStatus = EUwhSubStatus::ToBench;
	StandIn->SubStandInFor = nullptr;
	AssignBenchSlot(StandIn);
	RedealPositions();

	UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s calls for their sub: %s leaves the game for the box"),
		*Human->GetName(), *StandIn->GetSkills().Name);
	return true;
}

void ASnorkelerGameMode::UnlockHuman(ASnorkelerCharacter* Human)
{
	bHumanSubLocked = false;
	if (IsValid(Human))
	{
		if (USnorkelerMovementComponent* const MC = Human->GetSnorkelerMovement()) { MC->SetConfineXY(false); }
		UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s may swim back in"), *Human->GetName());
	}
}

void ASnorkelerGameMode::RejoinHuman(ASnorkelerCharacter* Human)
{
	if (!IsValid(Human)) { return; }
	Human->SubStatus = EUwhSubStatus::Active;
	bHumanSubLocked = false;
	HumanStandIn = nullptr;
	if (USnorkelerMovementComponent* const MC = Human->GetSnorkelerMovement()) { MC->SetConfineXY(false); }
	float Boost = 0.f;
	if (UBreathComponent* const HumanBreath = Human->GetBreath())
	{
		HumanBreath->SetSubBoostCharging(false);
		Boost = HumanBreath->GetSubBoostFraction();
	}
	RedealPositions();

	// Back in during a dead ball: straight to the wall like everybody else.
	if (!IsPlayLive())
	{
		FVector Spot = GetTeamStartLocation(PlayerTeam);
		Spot.Z = GetSurfaceCapsuleZ(Human);
		Human->SetAutoPilot(true, Spot);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s rejoins the game with %.0f%% sub boost"), *Human->GetName(), Boost * 100.f);
}

void ASnorkelerGameMode::ResetSubstitutions()
{
	if (ASnorkelerCharacter* const Human = GetHumanPawn())
	{
		Human->SubStatus = EUwhSubStatus::Active;
		if (USnorkelerMovementComponent* const MC = Human->GetSnorkelerMovement()) { MC->SetConfineXY(false); }
		if (UBreathComponent* const HumanBreath = Human->GetBreath()) { HumanBreath->ClearSubBoost(); }
	}
	bHumanSubLocked = false;
	HumanStandIn = nullptr;

	PruneBots();
	for (const TWeakObjectPtr<ASnorkelerCharacter>& Entry : Bots)
	{
		ASnorkelerCharacter* const Bot = Entry.Get();
		if (!IsValid(Bot)) { continue; }
		if (Bot->SubStandInFor.IsValid() || Bot->GetSubStatus() == EUwhSubStatus::ToBench)
		{
			Bot->SubStandInFor = nullptr;
			Bot->SubStatus = EUwhSubStatus::Bench;
			AssignBenchSlot(Bot);
		}
	}
}

// ---------------------------------------------------------------------------
// Court size switching (UwhCourtGeometry.h; standard 25x15 m / club 21x12 m)
// ---------------------------------------------------------------------------
EUwhCourtSize ASnorkelerGameMode::LoadSavedCourtSize()
{
	FString Saved;
	EUwhCourtSize Parsed = EUwhCourtSize::Standard;
	if (GConfig && GConfig->GetString(SnorkelerCourtConfigSection, SnorkelerCourtConfigKey, Saved, GGameUserSettingsIni)
		&& UwhCourtSizeFromString(Saved, Parsed))
	{
		return Parsed;
	}
	return EUwhCourtSize::Standard;
}

void ASnorkelerGameMode::SaveCourtSizeChoice(EUwhCourtSize Size)
{
	if (!GConfig) { return; }
	GConfig->SetString(SnorkelerCourtConfigSection, SnorkelerCourtConfigKey, UwhCourtSizeToken(Size), GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

FBox ASnorkelerGameMode::GetPoolBounds() const
{
	return Box3ToFBox(CourtGeom.pool);
}

FBox ASnorkelerGameMode::GetCourtBox() const
{
	return Box3ToFBox(CourtGeom.court);
}

FVector ASnorkelerGameMode::GetPenaltySpot(EUwhTeam DefendingTeam) const
{
	const UwhCourt::Vec3& S = (DefendingTeam == EUwhTeam::Black) ? CourtGeom.east_penalty_spot : CourtGeom.west_penalty_spot;
	return FVector(S.x, S.y, S.z);
}

EUwhPoolSize ASnorkelerGameMode::LoadSavedPoolSize()
{
	FString Saved;
	EUwhPoolSize Parsed = EUwhPoolSize::Pool50m;
	if (GConfig && GConfig->GetString(SnorkelerCourtConfigSection, SnorkelerPoolConfigKey, Saved, GGameUserSettingsIni)
		&& UwhPoolSizeFromString(Saved, Parsed))
	{
		return Parsed;
	}
	return EUwhPoolSize::Pool50m;
}

void ASnorkelerGameMode::SavePoolSizeChoice(EUwhPoolSize Size)
{
	if (!GConfig) { return; }
	GConfig->SetString(SnorkelerCourtConfigSection, SnorkelerPoolConfigKey, UwhPoolSizeToken(Size), GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

bool ASnorkelerGameMode::SetCourtSize(EUwhCourtSize NewSize, bool bSaveChoice, bool bForceImmediate)
{
	if (NewSize >= EUwhCourtSize::Count) { NewSize = EUwhCourtSize::Standard; }
	const EUwhPoolSize TargetPool = bForceImmediate ? ActivePoolSize : PendingPoolSize;
	if (TargetPool == EUwhPoolSize::Pool25m && NewSize == EUwhCourtSize::Standard)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Court] standard court (25x15 m) does not fit in the 25 m pool; keeping club (saved court preference unchanged)."));
		return false;
	}
	NewSize = UwhEffectiveCourtSize(TargetPool, NewSize);

	const bool bMatchRunning = bSetupChosen && !bAwaitingSetup;
	if (!bForceImmediate && bMatchRunning)
	{
		PendingCourtSize = NewSize;
		if (bSaveChoice) { SaveCourtSizeChoice(NewSize); }
		UE_LOG(LogSnorkeler, Log, TEXT("[Court] %s queued for next game (active court remains %s)"),
			UwhCourtSizeToken(NewSize), UwhCourtSizeToken(ActiveCourtSize));
		return false;
	}

	ApplyPoolAndCourtSize(ActivePoolSize, NewSize);
	const bool bHonoured = (ActiveCourtSize == NewSize);
	if (bSaveChoice) { SaveCourtSizeChoice(ActiveCourtSize); }
	return bHonoured;
}

bool ASnorkelerGameMode::SetPoolSize(EUwhPoolSize NewSize, bool bSaveChoice, bool bForceImmediate)
{
	if (NewSize >= EUwhPoolSize::Count) { NewSize = EUwhPoolSize::Pool50m; }
	const EUwhCourtSize DesiredCourt = (NewSize == EUwhPoolSize::Pool50m && (PendingPoolSize == EUwhPoolSize::Pool25m || ActivePoolSize == EUwhPoolSize::Pool25m))
		? LoadSavedCourtSize()
		: PendingCourtSize;
	const EUwhCourtSize EffectiveCourt = UwhEffectiveCourtSize(NewSize, DesiredCourt);

	const bool bMatchRunning = bSetupChosen && !bAwaitingSetup;
	if (!bForceImmediate && bMatchRunning)
	{
		PendingPoolSize = NewSize;
		PendingCourtSize = EffectiveCourt;
		if (bSaveChoice) { SavePoolSizeChoice(NewSize); }
		UE_LOG(LogSnorkeler, Log, TEXT("[Pool] %s queued for next game (active pool remains %s)"),
			UwhPoolSizeToken(NewSize), UwhPoolSizeToken(ActivePoolSize));
		return false;
	}

	ApplyPoolAndCourtSize(NewSize, EffectiveCourt);
	const bool bHonoured = (ActivePoolSize == NewSize);
	if (bSaveChoice) { SavePoolSizeChoice(ActivePoolSize); }
	return bHonoured;
}

void ASnorkelerGameMode::Pool(const FString& SizeName)
{
	EUwhPoolSize Parsed = EUwhPoolSize::Pool50m;
	if (!UwhPoolSizeFromString(SizeName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Pool: unknown size '%s' (use '50m' or '25m')"), *SizeName);
		return;
	}
	const bool bAppliedNow = SetPoolSize(Parsed, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
	UE_LOG(LogSnorkeler, Log, TEXT("Pool set to %s (%s)."),
		UwhPoolSizeToken(Parsed), bAppliedNow ? TEXT("applied now") : TEXT("takes effect next game"));
}

void ASnorkelerGameMode::ApplyPendingCourtSizeIfNeeded()
{
	if (PendingPoolSize != ActivePoolSize || PendingCourtSize != ActiveCourtSize)
	{
		ApplyPoolAndCourtSize(PendingPoolSize, PendingCourtSize);
	}
}

void ASnorkelerGameMode::Court(const FString& SizeName)
{
	EUwhCourtSize Parsed = EUwhCourtSize::Standard;
	if (!UwhCourtSizeFromString(SizeName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Court: unknown size '%s' (use 'standard' or 'club')"), *SizeName);
		return;
	}
	if (PendingPoolSize == EUwhPoolSize::Pool25m && Parsed == EUwhCourtSize::Standard)
	{
		SetCourtSize(Parsed, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
		return;
	}
	const bool bAppliedNow = SetCourtSize(Parsed, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
	UE_LOG(LogSnorkeler, Log, TEXT("Court set to %s (%s)."),
		UwhCourtSizeToken(Parsed), bAppliedNow ? TEXT("applied now") : TEXT("takes effect next game"));
}

static TAutoConsoleVariable<int32> CVarCourtIgnoreActorNames(
	TEXT("snorkeler.CourtIgnoreActorNames"),
	0,
	TEXT("1 = ignore UWH_* actor names/labels when discovering shipped court actors (forces the packaged-build material+box fallback)."),
	ECVF_Default);

int32 ASnorkelerGameMode::CollectShippedCourtActors(bool bUseNameLabels, TArray<AActor*>& OutActors) const
{
	OutActors.Reset();
	UWorld* const World = GetWorld();
	if (!World) { return 0; }

	auto MatchesCourtMaterial = [](const UMaterialInterface* Mat) -> bool
	{
		if (!Mat) { return false; }
		auto NameMatches = [](const FString& Name) -> bool
		{
			return Name.Contains(TEXT("M_CourtLine"))
				|| Name.Contains(TEXT("M_Kerb"))
				|| Name.Contains(TEXT("M_Goal"));
		};
		if (NameMatches(Mat->GetName())) { return true; }
		if (const UMaterial* Base = Mat->GetMaterial())
		{
			if (NameMatches(Base->GetName())) { return true; }
		}
		return false;
	};

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* const Actor = *It;
		if (!IsValid(Actor) || Actor->Tags.Contains(FName(TEXT("RuntimeClubCourt")))) { continue; }

		bool bIsShippedCourt = false;
		if (Actor->IsA<AUwhGoalActor>())
		{
			bIsShippedCourt = true;
		}
		else if (const AStaticMeshActor* const MeshActor = Cast<AStaticMeshActor>(Actor))
		{
			if (bUseNameLabels)
			{
				if (Actor->GetName().StartsWith(TEXT("UWH_")))
				{
					bIsShippedCourt = true;
				}
#if WITH_EDITOR
				if (!bIsShippedCourt && Actor->GetActorLabel().StartsWith(TEXT("UWH_")))
				{
					bIsShippedCourt = true;
				}
#endif
			}
			else
			{
				// Packaged-build fallback (actor labels are stripped outside the editor): identify
				// court lines, kerbs (including bolted-section M_Kerb), and goal troughs (including
				// satin-steel M_Goal) by their court materials/base materials inside the floor band.
				const FVector Loc = Actor->GetActorLocation();
				if (Loc.Z >= -310.0 && Loc.Z <= -240.0
					&& Loc.X >= 1150.0 && Loc.X <= 3850.0
					&& Loc.Y >= 450.0 && Loc.Y <= 2050.0)
				{
					if (const UStaticMeshComponent* const SMC = MeshActor->GetStaticMeshComponent())
					{
						if (MatchesCourtMaterial(SMC->GetMaterial(0)))
						{
							bIsShippedCourt = true;
						}
					}
				}
			}
		}

		if (bIsShippedCourt)
		{
			OutActors.Add(Actor);
		}
	}
	return OutActors.Num();
}

bool ASnorkelerGameMode::VerifyPackagedCourtFallback(int32& OutByNameCount, int32& OutByFallbackCount, int32& OutDiffCount) const
{
	TArray<AActor*> ByName;
	TArray<AActor*> ByFallback;
	OutByNameCount = CollectShippedCourtActors(/*bUseNameLabels=*/true, ByName);
	OutByFallbackCount = CollectShippedCourtActors(/*bUseNameLabels=*/false, ByFallback);

	TSet<AActor*> NameSet(ByName);
	TSet<AActor*> FallbackSet(ByFallback);
	OutDiffCount = 0;
	for (AActor* A : NameSet)
	{
		if (!FallbackSet.Contains(A))
		{
			++OutDiffCount;
			UE_LOG(LogSnorkeler, Warning, TEXT("[Court] fallback missed shipped actor: %s"), *A->GetName());
		}
	}
	for (AActor* A : FallbackSet)
	{
		if (!NameSet.Contains(A))
		{
			++OutDiffCount;
			UE_LOG(LogSnorkeler, Warning, TEXT("[Court] fallback picked extra actor: %s"), *A->GetName());
		}
	}
	return OutByNameCount > 0 && OutByNameCount == OutByFallbackCount && OutDiffCount == 0;
}

void ASnorkelerGameMode::CaptureShippedCourtActors()
{
	if (bShippedCourtCaptured) { return; }
	UWorld* const World = GetWorld();
	if (!World) { return; }
	bShippedCourtCaptured = true;
	ShippedCourtActors.Reset();
	ShippedCourtActorCollides.Reset();

	const bool bIgnoreNames = (CVarCourtIgnoreActorNames.GetValueOnGameThread() != 0);
	TArray<AActor*> Found;
	if (!bIgnoreNames)
	{
		CollectShippedCourtActors(/*bUseNameLabels=*/true, Found);
	}
	// In packaged builds (no editor labels, or when forced by snorkeler.CourtIgnoreActorNames=1),
	// fall back to material + floor-band discovery.
	if (bIgnoreNames || Found.Num() <= 2)
	{
		CollectShippedCourtActors(/*bUseNameLabels=*/false, Found);
	}

	for (AActor* const Actor : Found)
	{
		ShippedCourtActors.Add(Actor);
		bool bCollides = Actor->GetActorEnableCollision();
		if (const AStaticMeshActor* const MeshActor = Cast<AStaticMeshActor>(Actor))
		{
			if (const UStaticMeshComponent* const SMC = MeshActor->GetStaticMeshComponent())
			{
				bCollides = bCollides && (SMC->GetCollisionEnabled() != ECollisionEnabled::NoCollision);
			}
		}
		ShippedCourtActorCollides.Add(bCollides);
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[Court] captured %d shipped standard-court actors (mode=%s)"),
		ShippedCourtActors.Num(), bIgnoreNames ? TEXT("packaged-fallback") : TEXT("labels"));
}

void ASnorkelerGameMode::EnsureClubCourtBuilt()
{
	if (RuntimeClubCourtActors.Num() > 0) { return; }
	UWorld* const World = GetWorld();
	if (!World) { return; }

	const UwhCourt::CourtGeometry Club = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Club);
	const double X0 = Club.court.min.x;
	const double X1 = Club.court.max.x;
	const double Y0 = Club.court.min.y;
	const double Y1 = Club.court.max.y;
	const double CX = Club.centre_spot.x;
	const double CY = Club.centre_spot.y;
	const double CourtL = Club.CourtLength();
	const double CourtW = Club.CourtWidth();
	const double FloorZ = Club.FloorZ();

	UStaticMesh* const CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMesh* const CylMesh  = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UMaterialInterface* const LineMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_CourtLine.M_CourtLine"));
	UMaterialInterface* const GoalMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Goal.M_Goal"));
	UMaterialInterface* const KerbMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Kerb.M_Kerb"));

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;

	// 1. Visual floor markings (lines, 3 m solid goal arcs, 6 m dashed penalty arcs, 1 m corner
	//    arcs, centre + penalty spots): instanced into one actor (2 draw calls total).
	if (FApp::CanEverRender() && CubeMesh)
	{
		AActor* const LinesActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		if (LinesActor)
		{
			LinesActor->Tags.Add(FName(TEXT("RuntimeClubCourt")));
			USceneComponent* const Root = NewObject<USceneComponent>(LinesActor, TEXT("ClubLinesRoot"));
			LinesActor->SetRootComponent(Root);
			Root->RegisterComponent();

			UInstancedStaticMeshComponent* const LineISM = NewObject<UInstancedStaticMeshComponent>(LinesActor, TEXT("ClubLineInstances"));
			LineISM->SetStaticMesh(CubeMesh);
			if (LineMat) { LineISM->SetMaterial(0, LineMat); }
			LineISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			LineISM->SetCastShadow(false);
			LineISM->SetupAttachment(Root);
			LineISM->RegisterComponent();

			UInstancedStaticMeshComponent* const SpotISM = NewObject<UInstancedStaticMeshComponent>(LinesActor, TEXT("ClubSpotInstances"));
			SpotISM->SetStaticMesh(CylMesh ? CylMesh : CubeMesh);
			if (LineMat) { SpotISM->SetMaterial(0, LineMat); }
			SpotISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SpotISM->SetCastShadow(false);
			SpotISM->SetupAttachment(Root);
			SpotISM->RegisterComponent();

			constexpr double LineW = 5.0;
			constexpr double LineT = 1.0;
			const double LineZ = FloorZ + 0.5;
			constexpr double SpotD = 30.0;

			auto AddLine = [&](double LX, double LY, double Len, double YawDeg)
			{
				const FTransform TM(FRotator(0.0, YawDeg, 0.0), FVector(LX, LY, LineZ),
					FVector(Len / 100.0, LineW / 100.0, LineT / 100.0));
				LineISM->AddInstance(TM, true);
			};
			auto AddSpot = [&](double SX, double SY)
			{
				const FTransform TM(FRotator::ZeroRotator, FVector(SX, SY, LineZ),
					FVector(SpotD / 100.0, SpotD / 100.0, LineT / 100.0));
				SpotISM->AddInstance(TM, true);
			};
			auto AddArc = [&](double AX, double AY, double R, double A0Deg, double A1Deg, int32 Segs, bool bDashed)
			{
				const double Step = (A1Deg - A0Deg) / static_cast<double>(Segs);
				const double Chord = 2.0 * R * FMath::Sin(FMath::DegreesToRadians(FMath::Abs(Step)) * 0.5) + LineW;
				for (int32 i = 0; i < Segs; ++i)
				{
					if (bDashed && (i % 2)) { continue; }
					const double ThDeg = A0Deg + Step * (static_cast<double>(i) + 0.5);
					const double ThRad = FMath::DegreesToRadians(ThDeg);
					AddLine(AX + R * FMath::Cos(ThRad), AY + R * FMath::Sin(ThRad), Chord, ThDeg + 90.0);
				}
			};

			// Boundary, centre line, centre spot
			AddLine(CX, Y0, CourtL, 0.0);
			AddLine(CX, Y1, CourtL, 0.0);
			AddLine(X0, CY, CourtW, 90.0);
			AddLine(X1, CY, CourtW, 90.0);
			AddLine(CX, CY, CourtW, 90.0);
			AddSpot(CX, CY);

			// CMAS Rule 1.1.7-1.1.8: fixed 3 m solid goal arc, 6 m dashed penalty arc, 3 m penalty spot
			AddArc(X0, CY, Club.goal_arc_radius, -90.0, 90.0, 12, false);
			AddArc(X0, CY, Club.penalty_arc_radius, -90.0, 90.0, 18, true);
			AddSpot(Club.west_penalty_spot.x, Club.west_penalty_spot.y);

			AddArc(X1, CY, Club.goal_arc_radius, 90.0, 270.0, 12, false);
			AddArc(X1, CY, Club.penalty_arc_radius, 90.0, 270.0, 18, true);
			AddSpot(Club.east_penalty_spot.x, Club.east_penalty_spot.y);

			// CMAS Rule 1.1.10: fixed 1 m corner arcs
			AddArc(X0, Y0, Club.corner_arc_radius, 0.0, 90.0, 4, false);
			AddArc(X0, Y1, Club.corner_arc_radius, -90.0, 0.0, 4, false);
			AddArc(X1, Y0, Club.corner_arc_radius, 90.0, 180.0, 4, false);
			AddArc(X1, Y1, Club.corner_arc_radius, 180.0, 270.0, 4, false);

			RuntimeClubCourtActors.Add(LinesActor);
			RuntimeClubCourtActorCollides.Add(false);
		}
	}

	// Helper for colliding instanced box pieces (goals & kerbs — built even under -nullrhi,
	// batched into one UInstancedStaticMeshComponent per material so draw calls stay <= Standard).
	auto MakeCollidingISM = [&](const TCHAR* Name, UMaterialInterface* Mat) -> UInstancedStaticMeshComponent*
	{
		if (!CubeMesh) { return nullptr; }
		AActor* const Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		if (!Holder) { return nullptr; }
		Holder->Tags.Add(FName(TEXT("RuntimeClubCourt")));
		USceneComponent* const Root = NewObject<USceneComponent>(Holder, FName(*(FString(Name) + TEXT("Root"))));
		Holder->SetRootComponent(Root);
		Root->RegisterComponent();

		UInstancedStaticMeshComponent* const ISM = NewObject<UInstancedStaticMeshComponent>(Holder, FName(Name));
		ISM->SetupAttachment(Root);
		ISM->SetMobility(EComponentMobility::Movable);
		ISM->SetStaticMesh(CubeMesh);
		if (Mat) { ISM->SetMaterial(0, Mat); }
		ISM->SetCollisionProfileName(TEXT("BlockAll"));
		ISM->RegisterComponent();
		RuntimeClubCourtActors.Add(Holder);
		RuntimeClubCourtActorCollides.Add(true);
		return ISM;
	};
	UInstancedStaticMeshComponent* const GoalISM = MakeCollidingISM(TEXT("ClubGoalInstances"), GoalMat);
	UMaterialInterface* const UsedKerbMat = KerbMat ? KerbMat : GoalMat;
	UInstancedStaticMeshComponent* const KerbISM = MakeCollidingISM(TEXT("ClubKerbInstances"), UsedKerbMat);

	auto AddBoxInstance = [](UInstancedStaticMeshComponent* ISM, const FVector& Loc, const FRotator& Rot, const FVector& SizeCm)
	{
		if (!ISM) { return; }
		ISM->AddInstance(FTransform(Rot, Loc, SizeCm / 100.0), /*bWorldSpace=*/true);
	};

	// 2. Two 3 m goals (CMAS Rule 2.3 — fixed dimensions, identical to Scripts/build_level.py).
	constexpr double GoalLen = 300.0;
	constexpr double GoalH = 6.0;
	constexpr double TroughD = 12.0;
	constexpr double RampRun = 18.0;
	constexpr double PlateT = 2.0;
	const double RampAng = FMath::RadiansToDegrees(FMath::Atan2(GoalH, RampRun));
	const double RampLen = FMath::Sqrt(GoalH * GoalH + RampRun * RampRun);
	const double RampRad = FMath::DegreesToRadians(RampAng);

	const struct { double GX; double S; } Ends[2] = { { X0, -1.0 }, { X1, 1.0 } };
	for (const auto& E : Ends)
	{
		const double Yaw = (E.S > 0.0) ? 0.0 : 180.0;
		const double NX = -E.S * FMath::Sin(RampRad);
		const double NZ = FMath::Cos(RampRad);
		AddBoxInstance(GoalISM,
			FVector(E.GX + E.S * RampRun * 0.5 - NX * PlateT * 0.5, CY, FloorZ + GoalH * 0.5 - NZ * PlateT * 0.5),
			FRotator(RampAng, Yaw, 0.0), FVector(RampLen, GoalLen, PlateT));
		AddBoxInstance(GoalISM,
			FVector(E.GX + E.S * (RampRun + PlateT * 0.5), CY, FloorZ + GoalH * 0.5),
			FRotator::ZeroRotator, FVector(PlateT, GoalLen, GoalH));
		AddBoxInstance(GoalISM,
			FVector(E.GX + E.S * (RampRun + PlateT + TroughD * 0.5), CY, FloorZ + PlateT * 0.5),
			FRotator::ZeroRotator, FVector(TroughD, GoalLen, PlateT));
		AddBoxInstance(GoalISM,
			FVector(E.GX + E.S * (RampRun + PlateT + TroughD + PlateT * 0.5), CY, FloorZ + GoalH * 0.5),
			FRotator::ZeroRotator, FVector(PlateT, GoalLen, GoalH));
		for (const double SY : { -1.0, 1.0 })
		{
			AddBoxInstance(GoalISM,
				FVector(E.GX + E.S * (RampRun + PlateT + TroughD * 0.5), CY + SY * (GoalLen + PlateT) * 0.5, FloorZ + GoalH * 0.5),
				FRotator::ZeroRotator, FVector(TroughD + PlateT * 2.0, PlateT, GoalH));
		}
	}

	// 3. 40 cm kerb barrier round the club arena (inner faces X 1414..3586, Y 650..1850).
	constexpr double KerbH = 40.0;
	constexpr double KerbT = 8.0;
	const double KX0 = Club.arena.min.x;
	const double KX1 = Club.arena.max.x;
	AddBoxInstance(KerbISM, FVector(0.5 * (KX0 + KX1), Y0 - KerbT * 0.5, FloorZ + KerbH * 0.5),
		FRotator::ZeroRotator, FVector((KX1 - KX0) + KerbT * 2.0, KerbT, KerbH));
	AddBoxInstance(KerbISM, FVector(0.5 * (KX0 + KX1), Y1 + KerbT * 0.5, FloorZ + KerbH * 0.5),
		FRotator::ZeroRotator, FVector((KX1 - KX0) + KerbT * 2.0, KerbT, KerbH));
	AddBoxInstance(KerbISM, FVector(KX0 - KerbT * 0.5, CY, FloorZ + KerbH * 0.5),
		FRotator::ZeroRotator, FVector(KerbT, Y1 - Y0, KerbH));
	AddBoxInstance(KerbISM, FVector(KX1 + KerbT * 0.5, CY, FloorZ + KerbH * 0.5),
		FRotator::ZeroRotator, FVector(KerbT, Y1 - Y0, KerbH));

	// 4. Club goal triggers (AUwhGoalActor) inside the club troughs.
	const struct { double GX; double S; EUwhTeam Team; } TrigEnds[2] = {
		{ X0, -1.0, EUwhTeam::White },
		{ X1,  1.0, EUwhTeam::Black }
	};
	for (const auto& TE : TrigEnds)
	{
		const FVector TrigLoc(TE.GX + TE.S * Club.goal_trigger_inset, CY, FloorZ + Club.goal_trigger_extent.z);
		const FTransform TrigTM(FRotator::ZeroRotator, TrigLoc);
		AUwhGoalActor* const Goal = World->SpawnActorDeferred<AUwhGoalActor>(
			AUwhGoalActor::StaticClass(), TrigTM, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (Goal)
		{
			Goal->SetFlags(RF_Transient);
			Goal->Tags.Add(FName(TEXT("RuntimeClubCourt")));
			Goal->DefendingTeam = TE.Team;
			Goal->TriggerExtent = FVector(Club.goal_trigger_extent.x, Club.goal_trigger_extent.y, Club.goal_trigger_extent.z);
			Goal->FinishSpawning(TrigTM);
			RuntimeClubCourtActors.Add(Goal);
			RuntimeClubCourtActorCollides.Add(true);
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[Court] built runtime club court (21x12 m): %d actors"), RuntimeClubCourtActors.Num());
}

void ASnorkelerGameMode::SetCourtActorSetActive(bool bUseClub)
{
	auto ApplyActorActive = [](AActor* Actor, bool bActive, bool bShouldCollide)
	{
		if (!IsValid(Actor)) { return; }
		Actor->SetActorHiddenInGame(!bActive);
		if (AUwhGoalActor* const Goal = Cast<AUwhGoalActor>(Actor))
		{
			Goal->SetActorTickEnabled(bActive);
			Goal->SetActorEnableCollision(bActive);
			if (Goal->Trigger)
			{
				Goal->Trigger->SetCollisionEnabled(bActive ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
			}
		}
		else
		{
			Actor->SetActorEnableCollision(bActive && bShouldCollide);
		}
	};

	if (bUseClub)
	{
		CaptureShippedCourtActors();
		for (int32 i = 0; i < ShippedCourtActors.Num(); ++i)
		{
			ApplyActorActive(ShippedCourtActors[i].Get(), false, ShippedCourtActorCollides[i]);
		}
		EnsureClubCourtBuilt();
		for (int32 i = 0; i < RuntimeClubCourtActors.Num(); ++i)
		{
			ApplyActorActive(RuntimeClubCourtActors[i].Get(), true, RuntimeClubCourtActorCollides[i]);
		}
	}
	else
	{
		for (int32 i = 0; i < RuntimeClubCourtActors.Num(); ++i)
		{
			ApplyActorActive(RuntimeClubCourtActors[i].Get(), false, RuntimeClubCourtActorCollides[i]);
		}
		if (bShippedCourtCaptured)
		{
			for (int32 i = 0; i < ShippedCourtActors.Num(); ++i)
			{
				ApplyActorActive(ShippedCourtActors[i].Get(), true, ShippedCourtActorCollides[i]);
			}
		}
	}
}

void ASnorkelerGameMode::RefreshSubBoxMarkerGeometry()
{
	if (SubBoxMarkers.Num() < 2) { return; }
	const EUwhTeam Teams[2] = { EUwhTeam::White, EUwhTeam::Black };
	for (int32 i = 0; i < 2; ++i)
	{
		if (ASnorkelerSubBox* const Box = Cast<ASnorkelerSubBox>(SubBoxMarkers[i].Get()))
		{
			Box->Configure(Teams[i], GetSubBox(Teams[i]), /*bCourtTowardMinY=*/bSubBoxesOnNorthSide);
		}
	}
}

void ASnorkelerGameMode::ApplyCourtSize(EUwhCourtSize Size)
{
	ApplyPoolAndCourtSize(ActivePoolSize, Size);
}

void ASnorkelerGameMode::ApplyPoolWorldVisualsAndBounds()
{
	UWorld* const World = GetWorld();
	if (!World) { return; }

	const FBox PoolBox = GetPoolBounds();
	const FVector2D OuterMin(static_cast<float>(CourtGeom.deck_outer.min.x), static_cast<float>(CourtGeom.deck_outer.min.y));
	const FVector2D OuterMax(static_cast<float>(CourtGeom.deck_outer.max.x), static_cast<float>(CourtGeom.deck_outer.max.y));

	for (TActorIterator<AOlympicPoolActor> It(World); It; ++It)
	{
		It->ApplyPoolLayout(PoolBox, CourtGeom.lane_count, static_cast<float>(CourtGeom.lane_side_margin),
			OuterMin, OuterMax, ActivePoolSize == EUwhPoolSize::Pool25m);
	}

	if (FApp::CanEverRender())
	{
		for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
		{
			UStaticMeshComponent* const SMC = It->GetStaticMeshComponent();
			const UMaterialInterface* const Mat = SMC ? SMC->GetMaterial(0) : nullptr;
			const UMaterial* const BaseMat = Mat ? Mat->GetMaterial() : nullptr;
			if (BaseMat && BaseMat->GetName().Contains(TEXT("M_Water")))
			{
				if (SMC->Mobility != EComponentMobility::Movable) { SMC->SetMobility(EComponentMobility::Movable); }
				It->SetActorLocation(FVector(0.5 * (PoolBox.Min.X + PoolBox.Max.X), 0.5 * (PoolBox.Min.Y + PoolBox.Max.Y), PoolBox.Max.Z));
				It->SetActorScale3D(FVector((CourtGeom.PoolLength() - 4.0) / 100.0, (CourtGeom.PoolWidth() - 4.0) / 100.0, 1.0));
				break;
			}
		}
		PushPoolBoundsMpc(World, CourtGeom);
		for (TActorIterator<ASnorkelerVenue> It(World); It; ++It) { It->RebuildDeckForPool(PoolBox); }
		for (TActorIterator<ASnorkelerRefTable> It(World); It; ++It)
		{
			It->RepositionForPool(FVector(CourtGeom.ref_table_spot.x, CourtGeom.ref_table_spot.y, 0.0));
		}
		if (AUwhDeckRefereeStation* const Station = SignalStation.Get())
		{
			Station->SetActorLocation(FVector(SignalStationX, CourtGeom.signal_station_spot.y, 0.0));
		}
		for (TActorIterator<ASnorkelerWaterVfx> It(World); It; ++It) { It->SetWaterBounds(PoolBox); }
	}

	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		if (USnorkelerMovementComponent* const MC = It->GetSnorkelerMovement()) { MC->SetWaterBounds(PoolBox); }
	}
	for (TActorIterator<APuckActor> It(World); It; ++It) { It->RefreshWaterBounds(); }
	if (ASnorkelerCameraRigPawn* const Rig = CameraRig.Get()) { Rig->SyncPoolAndCourtFromGameMode(); }
}

void ASnorkelerGameMode::ApplyPoolAndCourtSize(EUwhPoolSize PoolSize, EUwhCourtSize Size)
{
	if (PoolSize >= EUwhPoolSize::Count) { PoolSize = EUwhPoolSize::Pool50m; }
	if (Size >= EUwhCourtSize::Count) { Size = EUwhCourtSize::Standard; }
	Size = UwhEffectiveCourtSize(PoolSize, Size);

	// Safety guard: never switch to club unless the shipped standard-court actors (2 goal triggers
	// plus court meshes) were actually discovered and can be hidden cleanly, so two courts can never
	// render or collide on top of each other.
	if (Size == EUwhCourtSize::Club)
	{
		CaptureShippedCourtActors();
		int32 ShippedGoals = 0;
		int32 ShippedMeshes = 0;
		for (const TWeakObjectPtr<AActor>& WeakA : ShippedCourtActors)
		{
			if (const AActor* A = WeakA.Get())
			{
				if (A->IsA<AUwhGoalActor>()) { ++ShippedGoals; }
				else if (A->IsA<AStaticMeshActor>()) { ++ShippedMeshes; }
			}
		}
		if (ShippedGoals != 2 || ShippedMeshes < 16)
		{
			UE_LOG(LogSnorkeler, Error,
				TEXT("[Court] refusing switch to club: captured %d shipped actors (%d goals, %d meshes; need 2 goals and >=16 court meshes); staying on standard to avoid overlapping courts."),
				ShippedCourtActors.Num(), ShippedGoals, ShippedMeshes);
			Size = EUwhCourtSize::Standard;
			PoolSize = EUwhPoolSize::Pool50m;
		}
#if WITH_EDITOR
		else if (CVarCourtIgnoreActorNames.GetValueOnGameThread() == 0)
		{
			int32 ByName = 0, ByFallback = 0, Diffs = 0;
			if (!VerifyPackagedCourtFallback(ByName, ByFallback, Diffs))
			{
				UE_LOG(LogSnorkeler, Error,
					TEXT("[Court] refusing switch to club: packaged fallback mismatch (by_name=%d by_fallback=%d diffs=%d); staying on standard."),
					ByName, ByFallback, Diffs);
				Size = EUwhCourtSize::Standard;
				PoolSize = EUwhPoolSize::Pool50m;
			}
		}
#endif
	}

	ActivePoolSize = PoolSize;
	PendingPoolSize = PoolSize;
	ActiveCourtSize = Size;
	PendingCourtSize = Size;
	CourtGeom = UwhCourt::MakeCourtGeometry(ToEngineFreeCourt(Size), ToEngineFreePool(PoolSize));

	PoolLengthX = static_cast<float>(CourtGeom.PoolLength());
	PoolWidthY = static_cast<float>(CourtGeom.PoolWidth());
	ArenaBounds = Box3ToFBox(CourtGeom.arena);
	WestGoalX = static_cast<float>(CourtGeom.west_goal_x);
	EastGoalX = static_cast<float>(CourtGeom.east_goal_x);
	PuckResetXY = FVector2D(CourtGeom.centre_spot.x, CourtGeom.centre_spot.y);

	ApplyPoolWorldVisualsAndBounds();
	SetCourtActorSetActive(Size == EUwhCourtSize::Club);
	RefreshSubBoxMarkerGeometry();

	// If sitting behind the setup menu, re-spot the human to the active court's end wall.
	if (bAwaitingSetup)
	{
		ResetPlayerToOwnWall();
		HoldHumanForKickoff();
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[Court] active=%s court=(%.0f..%.0f, %.0f..%.0f) arena=(%.0f..%.0f, %.0f..%.0f)"),
		UwhCourtSizeToken(ActiveCourtSize),
		CourtGeom.court.min.x, CourtGeom.court.max.x, CourtGeom.court.min.y, CourtGeom.court.max.y,
		CourtGeom.arena.min.x, CourtGeom.arena.max.x, CourtGeom.arena.min.y, CourtGeom.arena.max.y);
}
