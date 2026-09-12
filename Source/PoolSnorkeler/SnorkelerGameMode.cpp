#include "SnorkelerGameMode.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerAIController.h"
#include "SnorkelerHUD.h"
#include "SnorkelerMovementComponent.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Math/RandomStream.h"
#include "Misc/DateTime.h"
#include "TimerManager.h"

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
	OpponentClass = ASnorkelerCharacter::StaticClass();
}

void ASnorkelerGameMode::BeginPlay()
{
	Super::BeginPlay();

	// The human's own profile does not depend on there being any bots, so it is dealt here rather
	// than inside the line-up spawn. ApplyHumanSkills resolves the match seed if nothing has yet.
	if (bRandomizeSkills && !ApplyHumanSkills())
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimerForNextTick(this, &ASnorkelerGameMode::ApplyHumanSkillsDeferred);
		}
	}

	if (!bSpawnOpponent) { return; }
	if (!SpawnOpponent())
	{
		// The pool (and with it the water bounds the swimmer registers) may not be in the world yet
		// on the very first frame; try once more on the next tick.
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimerForNextTick(this, &ASnorkelerGameMode::SpawnOpponentDeferred);
		}
	}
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
	bool bHasPool = false;
	for (TActorIterator<AOlympicPoolActor> It(World); It; ++It)
	{
		bHasPool = true;
		break;
	}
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

	// The human is dealt a profile too - otherwise they would be the only swimmer left on the
	// shipped numbers. Normally BeginPlay has already done it; this catches the case where their
	// pawn did not exist then (it is a no-op once bHumanSkillsApplied is set).
	if (bRandomizeSkills) { ApplyHumanSkills(); }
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

	float MinY = 0.f;
	float MaxY = PoolWidthY;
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
	Bot->AIControllerClass = ASnorkelerAIController::StaticClass();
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

	// Start it floating at the wall exactly as the post-goal restart does.
	Loc.Z = GetSurfaceCapsuleZ(Bot);
	if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
	{
		MC->ResetToSurfaceAt(Loc);
	}

	Bots.Add(Bot);
	// `Opponent` keeps meaning "the first bot on the side the human is playing against", for
	// GetOpponent() and everything already written against it.
	if (Team == UwhOtherTeam(PlayerTeam) && !Opponent.IsValid())
	{
		Opponent = Bot;
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Bot %s (%s, #%d on the side) spawned at %s facing yaw %.0f"),
		*BotSkills.Name, UwhTeamName(Team), IndexOnTeam + 1, *Loc.ToCompactString(), Facing.Yaw);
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
	// roster, formation and threat scan built from this.
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* Swimmer = *It;
		if (!IsValid(Swimmer)) { continue; }
		if (Swimmer->bSpectator) { continue; }
		if (Swimmer->GetTeam() == Team) { Players.Add(Swimmer); }
	}
	return Players;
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

// ---------------------------------------------------------------------------
// Restart geometry
// ---------------------------------------------------------------------------
FBox ASnorkelerGameMode::GetArena() const
{
	if (bUseArena && ArenaBounds.IsValid)
	{
		return ArenaBounds;
	}
	return FBox(FVector(0.f, 0.f, -300.f), FVector(PoolLengthX, PoolWidthY, -10.f));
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
	const float X = (Team == EUwhTeam::White) ? WallInset : (PoolLengthX - WallInset);
	// The same inset keeps a bot off the side walls. FMath::Max guards a pathological PoolWidthY
	// smaller than two insets, where Clamp would be handed Min > Max.
	const float Y = FMath::Clamp(WallY, WallInset, FMath::Max(WallInset, PoolWidthY - WallInset));
	// All three components are floats: FVector's (FArg, FArg, FArg) constructor takes one
	// arithmetic type, so they must not be mixed.
	return FVector(X, Y, FallbackSurfaceZ);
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
	UWorld* World = GetWorld();

	// Dead ball: between a goal and the restart nothing else can score. Without this a carrier
	// bumping the puck along the trough, or a defender dragging it back through the trigger,
	// scored again every ReArmSeconds - and every extra goal re-armed the reset timer, so a
	// 1.5 s restart could stretch to 5 s of 0-1 -> 0-4 (seen in the headless 'game to 5' runs).
	if (World && World->GetTimerManager().IsTimerActive(GoalResetTimer))
	{
		UE_LOG(LogSnorkeler, Verbose, TEXT("Goal for %s ignored: restart pending."), UwhTeamName(ScoringTeam));
		return;
	}

	if (ScoringTeam == EUwhTeam::White) { ++ScoreWhite; }
	else                                { ++ScoreBlack; }

	LastGoalText = UwhTeamName(ScoringTeam);

	LastGoalTime = World ? World->GetTimeSeconds() : 0.f;

	UE_LOG(LogSnorkeler, Log, TEXT("GOAL for %s (%d-%d)"), *LastGoalText, ScoreWhite, ScoreBlack);

	if (World)
	{
		World->GetTimerManager().SetTimer(GoalResetTimer, this, &ASnorkelerGameMode::ResetAfterGoal,
			FMath::Max(0.05f, GoalResetDelay), false);
	}
	else
	{
		ResetAfterGoal();
	}
}

void ASnorkelerGameMode::ResetAfterGoal()
{
	// The puck first: ResetTo drops both sides of whatever carry it was in, so neither swimmer is
	// dragging it when they are teleported back to their wall.
	ResetPuckToCentre();
	ResetPlayerToOwnWall();
	ResetOpponentToOwnWall();
}

void ASnorkelerGameMode::ResetMatch()
{
	ScoreWhite = 0;
	ScoreBlack = 0;
	LastGoalText.Reset();
	LastGoalTime = -1000.f;

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(GoalResetTimer);
	}
	// A console reset is also the second chance for a line-up that never got spawned (no pool in the
	// level when BeginPlay ran, say). SpawnOpponent() no-ops as soon as any bot is alive, so this is
	// safe to call unconditionally.
	if (bSpawnOpponent)
	{
		SpawnOpponent();
	}
	ResetAfterGoal();
	UE_LOG(LogSnorkeler, Log, TEXT("Match reset (0-0)."));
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
