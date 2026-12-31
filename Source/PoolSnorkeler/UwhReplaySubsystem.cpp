// Underwater Hockey - match and simulation replay recorder & playback subsystem.
// See UwhReplaySubsystem.h and docs/replays.md.
#include "UwhReplaySubsystem.h"

#include "BreathComponent.h"
#include "CoachCameraPawn.h"
#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerAIController.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "SnorkelerRefereeController.h"
#include "SnorkelerVenue.h"
#include "UwhPlaybookSubsystem.h"

#include "Async/Async.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "EngineUtils.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

namespace
{
	std::string ReplayToUtf8(const FString& Str)
	{
		FTCHARToUTF8 Conv(*Str);
		return std::string(Conv.Get(), static_cast<size_t>(Conv.Length()));
	}

	FString ReplayFromUtf8(const std::string& Str)
	{
		return FString(UTF8_TO_TCHAR(Str.c_str()));
	}

	FString ReplayPawnName(const ASnorkelerCharacter* Pawn)
	{
		if (!Pawn) { return FString(); }
		return Pawn->Skills.Name.IsEmpty() ? Pawn->GetName() : Pawn->Skills.Name;
	}

	APuckActor* ReplayFindPuck(UWorld* World)
	{
		if (!World) { return nullptr; }
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		return nullptr;
	}

	ASnorkelerVenue* ReplayFindVenue(UWorld* World)
	{
		if (!World) { return nullptr; }
		for (TActorIterator<ASnorkelerVenue> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		return nullptr;
	}

	EUwhTeam ReplayParseTeam(const std::string& Team)
	{
		if (Team == "BLACK" || Team == "Black" || Team == "black") { return EUwhTeam::Black; }
		return EUwhTeam::White;
	}

	uint8 ReplayPhaseToCode(const FString& PhaseStr)
	{
		if (PhaseStr == TEXT("GoalSignal")) { return 1; }
		if (PhaseStr == TEXT("PuckReturn")) { return 2; }
		if (PhaseStr == TEXT("Ready")) { return 3; }
		return 0;
	}

	std::string ReplayCodeToPhase(uint8 Code)
	{
		switch (Code)
		{
		case 1: return "GoalSignal";
		case 2: return "PuckReturn";
		case 3: return "Ready";
		default: return "Playing";
		}
	}

	struct FInFlightReplaySave
	{
		FString Filename;
		FUwhReplayListEntry PendingEntry;
		TFuture<void> Future;
	};

	FCriticalSection GReplaySaveMutex;
	TArray<FInFlightReplaySave> GInFlightReplaySaves;

	void ReapFinishedSavesLocked()
	{
		for (int32 i = GInFlightReplaySaves.Num() - 1; i >= 0; --i)
		{
			if (GInFlightReplaySaves[i].Future.IsReady())
			{
				GInFlightReplaySaves.RemoveAt(i);
			}
		}
	}

	FString ReplaySetupToken(EUwhGameSetup Setup)
	{
		switch (Setup)
		{
		case EUwhGameSetup::FreeSwim:    return TEXT("free");
		case EUwhGameSetup::OneVOne:     return TEXT("1v1");
		case EUwhGameSetup::ThreeVThree: return TEXT("3v3");
		case EUwhGameSetup::SixVSix:     return TEXT("6v6");
		case EUwhGameSetup::CameraRig:   return TEXT("camera");
		case EUwhGameSetup::Coach:       return TEXT("coach");
		default:                         return TEXT("match");
		}
	}

	// ---- Console commands -----------------------------------------------------------------------
	FAutoConsoleCommandWithWorldAndArgs GCmdReplayRecord(
		TEXT("Replay.Record"),
		TEXT("Enable or disable automatic match replay recording: Replay.Record 0|1"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				const bool bOn = (Args.Num() == 0) ? !Sub->IsRecordingEnabled() : (FCString::Atoi(*Args[0]) != 0);
				Sub->SetRecordingEnabled(bOn);
				UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Recording %s"), bOn ? TEXT("ENABLED") : TEXT("DISABLED"));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplaySave(
		TEXT("Replay.Save"),
		TEXT("Flush the current replay recording to Saved/Replays/."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>&, UWorld* World)
		{
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				FString Saved;
				const bool bOk = Sub->StopAndSaveRecording(&Saved);
				UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Save: %s (%s)"), bOk ? TEXT("OK") : TEXT("SKIPPED"), *Saved);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplayLoad(
		TEXT("Replay.Load"),
		TEXT("Load and play a replay file: Replay.Load <filename or path>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1) { return; }
			if (ASnorkelerPlayerController* PC = World ? Cast<ASnorkelerPlayerController>(World->GetFirstPlayerController()) : nullptr)
			{
				FString Err;
				if (!PC->StartReplayPlayback(Args[0], true, Err))
				{
					UE_LOG(LogSnorkeler, Warning, TEXT("[Replay] Load failed: %s"), *Err);
				}
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplayStop(
		TEXT("Replay.Stop"),
		TEXT("Stop active replay playback and return to the menu."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>&, UWorld* World)
		{
			if (ASnorkelerPlayerController* PC = World ? Cast<ASnorkelerPlayerController>(World->GetFirstPlayerController()) : nullptr)
			{
				PC->LeaveCoachMode();
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplaySeek(
		TEXT("Replay.Seek"),
		TEXT("Jump replay playback to time in seconds: Replay.Seek <seconds>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1) { return; }
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				Sub->SeekPlayback(FCString::Atod(*Args[0]));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplayNextEvent(
		TEXT("Replay.NextEvent"),
		TEXT("Jump replay playback to the next goal or foul."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>&, UWorld* World)
		{
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				FString Label;
				Sub->JumpToEvent(+1, &Label);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplayPrevEvent(
		TEXT("Replay.PrevEvent"),
		TEXT("Jump replay playback to the previous goal or foul."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>&, UWorld* World)
		{
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				FString Label;
				Sub->JumpToEvent(-1, &Label);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplaySpeed(
		TEXT("Replay.Speed"),
		TEXT("Set replay playback speed (0.25 .. 2.0): Replay.Speed <multiplier>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1) { return; }
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				Sub->SetPlaybackSpeed(FCString::Atof(*Args[0]));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GCmdReplayStats(
		TEXT("Replay.Stats"),
		TEXT("Log recording timing and memory statistics."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>&, UWorld* World)
		{
			if (UUwhReplaySubsystem* Sub = UUwhReplaySubsystem::Get(World))
			{
				const FUwhReplayRecordStats& S = Sub->GetRecordingStats();
				const double AvgUs = (S.SamplesRecorded > 0) ? (S.TotalSampleUs / S.SamplesRecorded) : 0.0;
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayStats] samples=%d avg_us=%.1f max_us=%.1f mem_kb=%.1f"),
					S.SamplesRecorded, AvgUs, S.MaxSampleUs, static_cast<double>(S.EstimatedMemoryBytes) / 1024.0);
			}
		}));
} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
bool UUwhReplaySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld();
}

void UUwhReplaySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	// Headless sim-harness runs write their own run files directly; disable live recorder there
	// unless explicitly toggled on for testing.
	FString SimSpec;
	if (FParse::Value(FCommandLine::Get(), TEXT("-SimSpec="), SimSpec) && !SimSpec.IsEmpty())
	{
		bRecordingEnabled = false;
	}
	int32 RecordArg = -1;
	if (FParse::Value(FCommandLine::Get(), TEXT("-ReplayRecord="), RecordArg))
	{
		bRecordingEnabled = (RecordArg != 0);
	}
}

void UUwhReplaySubsystem::Deinitialize()
{
	if (bPlaybackActive)
	{
		StopReplay();
	}
	DiscardRecording();
	FlushPendingSaves();
	Super::Deinitialize();
}

TStatId UUwhReplaySubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UUwhReplaySubsystem, STATGROUP_Tickables);
}

bool UUwhReplaySubsystem::IsTickable() const
{
	const UWorld* World = GetWorld();
	return World && World->IsGameWorld() && (bRecordingActive || bPlaybackActive);
}

UUwhReplaySubsystem* UUwhReplaySubsystem::Get(const UWorld* World)
{
	return (World && World->IsGameWorld()) ? World->GetSubsystem<UUwhReplaySubsystem>() : nullptr;
}

FString UUwhReplaySubsystem::GetReplaysDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Replays"));
}

bool UUwhReplaySubsystem::IsMobileLimits()
{
#if PLATFORM_IOS || PLATFORM_ANDROID
	return true;
#else
	return false;
#endif
}

size_t UUwhReplaySubsystem::GetMaxRecordedRows()
{
	return IsMobileLimits() ? UwhReplay::kMaxRecordedRowsMobile : UwhReplay::kMaxRecordedRowsPc;
}

size_t UUwhReplaySubsystem::GetMaxSavedReplays()
{
	return IsMobileLimits() ? UwhReplay::kMaxSavedReplaysMobile : UwhReplay::kMaxSavedReplaysPc;
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
void UUwhReplaySubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!World) { return; }

	if (bPlaybackActive)
	{
		const double StartT = GetPlaybackStartTime();
		const double EndT = GetPlaybackEndTime();
		if (bPlaybackPaused || DeltaTime <= 0.f)
		{
			// Paused: pose is already at PlaybackTime (refreshed on Seek/Step/Restart); do not advance animation.
			return;
		}

		// Undo global GAME SPEED time dilation so replay speed (0.25x..2x) runs at true wall-clock rate.
		const AWorldSettings* WS = World->GetWorldSettings();
		const float Dilation = WS ? FMath::Max(WS->GetEffectiveTimeDilation(), KINDA_SMALL_NUMBER) : 1.f;
		const double Step = (static_cast<double>(DeltaTime) / static_cast<double>(Dilation)) * static_cast<double>(PlaybackSpeed);
		PlaybackTime += Step;
		if (PlaybackTime >= EndT)
		{
			PlaybackTime = EndT;
			bPlaybackPaused = true;
		}
		else if (PlaybackTime < StartT)
		{
			PlaybackTime = StartT;
		}

		UwhReplay::SampledFrame Frame;
		if (UwhReplay::SampleReplayAt(PlaybackData, PlaybackTime, Frame))
		{
			const int64 RowIdx = static_cast<int64>(Frame.row_index);
			if (Frame.snapped && RowIdx != LastSettledSnapRow)
			{
				LastSettledSnapRow = RowIdx;
				SettlePlaybackAt(World, PlaybackTime);
			}
			else
			{
				if (!Frame.snapped) { LastSettledSnapRow = -1; }
				ApplySampledFrame(World, Frame, static_cast<float>(Step), true, false);
			}
		}
		return;
	}

	if (bRecordingActive && bRecordingEnabled)
	{
		const double Now = World->GetTimeSeconds();
		const double Elapsed = FMath::Max(0.0, Now - RecordStartWorldT);
		if (Now >= NextRecordSampleT - 1e-4)
		{
			RecordSample(World, Elapsed);
			const double Period = 1.0 / FMath::Max(1.0, SampleHz);
			NextRecordSampleT = Now + Period;
			NextPuckSubSampleT = Now + (1.0 / UwhReplay::kPuckSubSampleHz);
		}
		else if (bHasWrittenRingRow && Now >= NextPuckSubSampleT - 1e-4)
		{
			RecordPuckSubSample(World, Elapsed);
			NextPuckSubSampleT = Now + (1.0 / UwhReplay::kPuckSubSampleHz);
		}
	}
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------
void UUwhReplaySubsystem::SetRecordingEnabled(bool bEnabled)
{
	bRecordingEnabled = bEnabled;
	if (!bEnabled && bRecordingActive)
	{
		DiscardRecording();
	}
}

void UUwhReplaySubsystem::StartRecording(const FString& ModeName, const FString& SetupName)
{
	if (bPlaybackActive || !bRecordingEnabled) { return; }
	UWorld* World = GetWorld();
	if (!World) { return; }

	// Preserve any in-progress match recording with at least two samples before starting a new one.
	if (bRecordingActive && RecordRingCount >= 2)
	{
		StopAndSaveRecording();
	}

	const size_t Cap = GetMaxRecordedRows();
	RecordRing.clear();
	RecordRing.resize(Cap);
	RecordRingHead = 0;
	RecordRingCount = 0;
	RecordDroppedRows = 0;
	LastWrittenRingIdx = 0;
	bHasWrittenRingRow = false;
	RecordRoster.clear();
	RecordRosterIndex.Reset();
	RecordStats = FUwhReplayRecordStats{};
	LastRecordedPhase.Reset();
	bHasLastRecordedPuck = false;

	RecordHeader = UwhReplay::ReplayHeader{};
	RecordHeader.format_version = UwhReplay::kFormatVersion;
	RecordHeader.mode = ReplayToUtf8(ModeName);
	RecordHeader.setup = ReplayToUtf8(SetupName);
	RecordHeader.sample_hz = SampleHz;

	const FDateTime Utc = FDateTime::UtcNow();
	RecordHeader.date = ReplayToUtf8(FString::Printf(TEXT("%04d-%02d-%02dT%02d:%02d:%02dZ"),
		Utc.GetYear(), Utc.GetMonth(), Utc.GetDay(),
		Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond()));
	RecordHeader.name = ReplayToUtf8(FString::Printf(TEXT("%s_%04d%02d%02d_%02d%02d%02d"),
		*SetupName, Utc.GetYear(), Utc.GetMonth(), Utc.GetDay(),
		Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond()));

	if (ASnorkelerVenue* Venue = ReplayFindVenue(World))
	{
		RecordHeader.venue = ReplayToUtf8(FString(ASnorkelerVenue::GetVenueToken(Venue->GetVenue())));
	}
	else
	{
		RecordHeader.venue = "outdoor";
	}
	if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
	{
		RecordHeader.court = ReplayToUtf8(FString(UwhCourtSizeToken(GM->GetCourtSize())));
		RecordHeader.pool = ReplayToUtf8(FString(UwhPoolSizeToken(GM->GetPoolSize())));
	}
	else
	{
		RecordHeader.court = "standard";
		RecordHeader.pool = "50m";
	}

	CaptureRoster(World);

	RecordStartWorldT = World->GetTimeSeconds();
	RecordSample(World, 0.0);
	NextRecordSampleT = RecordStartWorldT + (1.0 / FMath::Max(1.0, SampleHz));
	NextPuckSubSampleT = RecordStartWorldT + (1.0 / UwhReplay::kPuckSubSampleHz);
	bRecordingActive = true;
}

int32 UUwhReplaySubsystem::FindOrCaptureRosterIndex(const ASnorkelerCharacter* Pawn)
{
	if (!IsValid(Pawn)) { return -1; }
	const FString PawnNameStr = ReplayPawnName(Pawn);
	if (const int32* Found = RecordRosterIndex.Find(PawnNameStr))
	{
		return *Found;
	}

	UwhReplay::RosterEntry Entry;
	Entry.name = ReplayToUtf8(PawnNameStr);
	Entry.team = Pawn->bReferee ? "REF" : ReplayToUtf8(FString(UwhTeamName(Pawn->GetTeam())));
	Entry.ai = Pawn->bAiPawn || Pawn->bReferee;
	Entry.body = (Pawn->GetBodyType() == ESnorkelerBodyType::Female) ? "female" : "male";
	Entry.hand = (Pawn->GetHandedness() == ESnorkelerHandedness::Left) ? "left" : "right";
	Entry.has_suit_covers_torso = true;
	Entry.suit_covers_torso = Pawn->GetSuitCoversTorso();
	Entry.has_build = true;
	Entry.build = static_cast<int32_t>(Pawn->GetResolvedBuild());
	Entry.has_face = true;
	Entry.face = Pawn->GetResolvedFace();
	Entry.has_stubble = true;
	Entry.stubble = static_cast<double>(Pawn->GetResolvedStubble());
	const FVector Scale3D = Pawn->GetActorScale3D();
	Entry.scale = static_cast<double>((Scale3D.X + Scale3D.Y + Scale3D.Z) / 3.0);

	if (Pawn->bReferee)
	{
		if (const ASnorkelerRefereeController* RefBrain = Cast<ASnorkelerRefereeController>(Pawn->GetController()))
		{
			Entry.pos = ReplayToUtf8(RefBrain->GetRoleName());
		}
	}
	else if (const ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Pawn->GetController()))
	{
		Entry.pos = ReplayToUtf8(Brain->GetPositionName());
	}

	const FLinearColor Cap = Pawn->CapTint;
	Entry.has_cap = true;
	Entry.cap_r = static_cast<double>(Cap.R);
	Entry.cap_g = static_cast<double>(Cap.G);
	Entry.cap_b = static_cast<double>(Cap.B);

	const FLinearColor Skin = Pawn->GetResolvedSkinColor();
	Entry.has_skin = true;
	Entry.skin = {static_cast<double>(Skin.R), static_cast<double>(Skin.G), static_cast<double>(Skin.B)};

	FLinearColor Hair, Eyes;
	Pawn->GetResolvedFaceColors(Hair, Eyes);
	Entry.has_hair = true;
	Entry.hair = {static_cast<double>(Hair.R), static_cast<double>(Hair.G), static_cast<double>(Hair.B)};
	Entry.has_eye = true;
	Entry.eye = {static_cast<double>(Eyes.R), static_cast<double>(Eyes.G), static_cast<double>(Eyes.B)};

	const FLinearColor Suit = Pawn->GetResolvedSuitColor();
	Entry.has_suit = true;
	Entry.suit = {static_cast<double>(Suit.R), static_cast<double>(Suit.G), static_cast<double>(Suit.B)};

	const FLinearColor Glove = Pawn->GetResolvedGloveColor();
	Entry.has_glove = true;
	Entry.glove = {static_cast<double>(Glove.R), static_cast<double>(Glove.G), static_cast<double>(Glove.B)};

	const FLinearColor Fin = Pawn->GetResolvedFinColor();
	Entry.has_fin = true;
	Entry.fin = {static_cast<double>(Fin.R), static_cast<double>(Fin.G), static_cast<double>(Fin.B)};

	const int32 NewIdx = static_cast<int32>(RecordRoster.size());
	RecordRoster.push_back(std::move(Entry));
	RecordRosterIndex.Add(PawnNameStr, NewIdx);
	return NewIdx;
}

void UUwhReplaySubsystem::CaptureRoster(UWorld* World)
{
	if (!World) { return; }
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Pawn = *It;
		if (!IsValid(Pawn) || Pawn->bSpectator || !Pawn->GetBreath()) { continue; }
		FindOrCaptureRosterIndex(Pawn);
	}
}

void UUwhReplaySubsystem::RecordPuckSubSample(UWorld* World, double ElapsedT)
{
	if (!bHasWrittenRingRow || RecordRing.empty()) { return; }
	const APuckActor* Puck = ReplayFindPuck(World);
	if (!Puck) { return; }

	const EPuckMotion Motion = Puck->GetMotionState();
	const FVector PuckLoc = Puck->GetActorLocation();
	const bool bFastMotion = (Motion == EPuckMotion::Sliding || Motion == EPuckMotion::Flying);
	if (!bFastMotion && FVector::DistSquared(LastSubPuckLoc, PuckLoc) < 9.0)
	{
		return;
	}
	LastSubPuckLoc = PuckLoc;

	FCompactRecordRow& LastRow = RecordRing[LastWrittenRingIdx];
	if (LastRow.PuckSub.size() >= 4 || ElapsedT <= LastRow.T + 1e-4) { return; }

	const FRotator PuckRot = Puck->GetActorRotation();
	UwhReplay::PuckSubSample SS;
	SS.t = ElapsedT;
	SS.loc = {PuckLoc.X, PuckLoc.Y, PuckLoc.Z};
	SS.has_rot = true;
	SS.rot = {static_cast<double>(PuckRot.Pitch), static_cast<double>(PuckRot.Yaw), static_cast<double>(PuckRot.Roll)};
	SS.motion = static_cast<int32_t>(Motion);
	LastRow.PuckSub.push_back(SS);
}

void UUwhReplaySubsystem::RecordSample(UWorld* World, double ElapsedT)
{
	const double TStart = FPlatformTime::Seconds();

	const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	const APuckActor* Puck = ReplayFindPuck(World);
	const FVector PuckLoc = Puck ? Puck->GetActorLocation() : FVector::ZeroVector;
	const FRotator PuckRot = Puck ? Puck->GetActorRotation() : FRotator::ZeroRotator;
	const ASnorkelerCharacter* Carrier = Puck ? Puck->GetCarrier() : nullptr;

	FCompactRecordRow Row;
	Row.T = ElapsedT;
	Row.Clock = static_cast<float>(ElapsedT);
	Row.PuckX = static_cast<float>(PuckLoc.X);
	Row.PuckY = static_cast<float>(PuckLoc.Y);
	Row.PuckZ = static_cast<float>(PuckLoc.Z);
	Row.PuckPitch = PuckRot.Pitch;
	Row.PuckYaw = PuckRot.Yaw;
	Row.PuckRoll = PuckRot.Roll;
	Row.CarrierIdx = Carrier ? static_cast<int16>(FindOrCaptureRosterIndex(Carrier)) : -1;
	Row.Motion = Puck ? static_cast<uint8>(Puck->GetMotionState()) : 0;
	Row.ScoreWhite = GM ? static_cast<int16>(GM->ScoreWhite) : 0;
	Row.ScoreBlack = GM ? static_cast<int16>(GM->ScoreBlack) : 0;

	const FString PhaseStr = GM ? FString(UwhMatchPhaseName(GM->GetMatchPhase())) : FString(TEXT("Playing"));
	Row.PhaseCode = ReplayPhaseToCode(PhaseStr);

	if (bHasLastRecordedPuck)
	{
		const double PuckDistSq = FVector::DistSquared(LastRecordedPuckLoc, PuckLoc);
		if (PuckDistSq > UwhReplay::kTeleportThresholdCm * UwhReplay::kTeleportThresholdCm
			|| (PhaseStr == TEXT("Ready") && !LastRecordedPhase.IsEmpty() && LastRecordedPhase != TEXT("Ready")))
		{
			Row.Discontinuity = 1;
		}
	}
	LastRecordedPhase = PhaseStr;
	LastRecordedPuckLoc = PuckLoc;
	LastSubPuckLoc = PuckLoc;
	bHasLastRecordedPuck = true;

	Row.Pawns.reserve(16);
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Pawn = *It;
		if (!IsValid(Pawn) || Pawn->bSpectator) { continue; }
		const UBreathComponent* Breath = Pawn->GetBreath();
		if (!Breath) { continue; }

		const int32 RosterIdx = FindOrCaptureRosterIndex(Pawn);
		if (RosterIdx < 0) { continue; }

		const FVector Loc = Pawn->GetActorLocation();
		const FRotator Rot = Pawn->GetActorRotation();
		FCompactPawnSample P;
		P.RosterIdx = static_cast<uint16>(RosterIdx);
		P.X = static_cast<float>(Loc.X);
		P.Y = static_cast<float>(Loc.Y);
		P.Z = static_cast<float>(Loc.Z);
		P.YawD10 = static_cast<int16>(FMath::RoundToInt(FRotator::NormalizeAxis(Rot.Yaw) * 10.f));
		P.TiltD10 = static_cast<int16>(FMath::RoundToInt(Pawn->GetCurrentTilt() * 10.f));
		P.Swim = static_cast<uint8>(Pawn->GetSwimState());
		P.BreathPct = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Breath->GetBreathFraction() * 100.f), 0, 100));
		P.SpeedInt = static_cast<uint16>(FMath::Clamp(FMath::RoundToInt(Pawn->GetVelocity().Size()), 0, 65535));
		P.Carry = Pawn->CarriedPuck.IsValid() ? 1 : 0;
		P.DiveFlags = static_cast<uint8>(Pawn->GetReplayDiveFlags() & 0xFFu);
		P.AnimFlags = static_cast<uint8>(Pawn->GetReplayAnimFlags() & 0xFFu);
		P.ReachPct = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Pawn->GetReplayStickReachWeight() * 100.f), 0, 100));
		P.Signal = static_cast<uint8>(Pawn->GetSignal());
		const int32 KpDeg = ((FMath::RoundToInt(FMath::RadiansToDegrees(Pawn->GetReplayPhaseRad())) % 360) + 360) % 360;
		P.KickPhaseDeg = static_cast<uint16>(KpDeg);
		P.BodyRollDeg = static_cast<int8>(FMath::Clamp(FMath::RoundToInt(Pawn->GetCurrentBodyRoll()), -90, 90));
		Row.Pawns.push_back(P);
	}

	if (!RecordRing.empty())
	{
		const size_t Cap = RecordRing.size();
		const size_t WriteIdx = (RecordRingHead + RecordRingCount) % Cap;
		if (RecordRingCount == Cap)
		{
			RecordRingHead = (RecordRingHead + 1) % Cap;
			++RecordDroppedRows;
		}
		else
		{
			++RecordRingCount;
		}
		RecordRing[WriteIdx] = std::move(Row);
		LastWrittenRingIdx = WriteIdx;
		bHasWrittenRingRow = true;
	}

	const double SampleUs = (FPlatformTime::Seconds() - TStart) * 1e6;
	++RecordStats.SamplesRecorded;
	RecordStats.TotalSampleUs += SampleUs;
	if (SampleUs > RecordStats.MaxSampleUs) { RecordStats.MaxSampleUs = SampleUs; }
	RecordStats.EstimatedMemoryBytes = RecordRingCount * (sizeof(FCompactRecordRow) + 15 * sizeof(FCompactPawnSample));
}

void UUwhReplaySubsystem::FlushPendingSaves()
{
	TArray<TFuture<void>> ToWait;
	{
		FScopeLock Lock(&GReplaySaveMutex);
		for (FInFlightReplaySave& Item : GInFlightReplaySaves)
		{
			ToWait.Add(MoveTemp(Item.Future));
		}
		GInFlightReplaySaves.Reset();
	}
	for (TFuture<void>& F : ToWait)
	{
		if (F.IsValid()) { F.Wait(); }
	}
}

void UUwhReplaySubsystem::WaitForPendingSave(const FString& Filename)
{
	if (Filename.IsEmpty()) { return; }
	TFuture<void> ToWait;
	{
		FScopeLock Lock(&GReplaySaveMutex);
		ReapFinishedSavesLocked();
		for (int32 i = GInFlightReplaySaves.Num() - 1; i >= 0; --i)
		{
			if (GInFlightReplaySaves[i].Filename.Equals(Filename, ESearchCase::IgnoreCase))
			{
				ToWait = MoveTemp(GInFlightReplaySaves[i].Future);
				GInFlightReplaySaves.RemoveAt(i);
				break;
			}
		}
	}
	if (ToWait.IsValid()) { ToWait.Wait(); }
}

bool UUwhReplaySubsystem::StopAndSaveRecording(FString* OutSavedFilename, const FString& ExcludeFromPrune, bool bSynchronous)
{
	const double TStart = FPlatformTime::Seconds();
	if (!bRecordingActive) { return false; }
	bRecordingActive = false;

	if (RecordRingCount < 2)
	{
		RecordRing.clear();
		RecordRingCount = 0;
		RecordRingHead = 0;
		RecordDroppedRows = 0;
		bHasWrittenRingRow = false;
		return false;
	}

	const size_t Cap = RecordRing.size();
	const size_t Count = RecordRingCount;
	const size_t Head = RecordRingHead;
	const size_t Dropped = RecordDroppedRows;

	// Compute summary header fields on the game thread in O(1) so LastMatchReplay and in-flight
	// list entries are immediately accurate without blocking on serialization or disk I/O.
	const FCompactRecordRow& FirstRow = RecordRing[Head % Cap];
	const FCompactRecordRow& LastRow = RecordRing[(Head + Count - 1) % Cap];
	const double Duration = FMath::Max(0.0, LastRow.T - FirstRow.T);
	const int32 FinalScoreW = static_cast<int32>(LastRow.ScoreWhite);
	const int32 FinalScoreB = static_cast<int32>(LastRow.ScoreBlack);

	const FString Dir = GetReplaysDirectory();
	const FDateTime Utc = FDateTime::UtcNow();
	const FString SafeSetup = FPaths::MakeValidFileName(ReplayFromUtf8(RecordHeader.setup), TEXT('_'));
	const FString BaseName = FString::Printf(TEXT("%s%04d%02d%02d_%02d%02d%02d_%s.json"),
		ANSI_TO_TCHAR(UwhReplay::kOwnedFilePrefix),
		Utc.GetYear(), Utc.GetMonth(), Utc.GetDay(),
		Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond(),
		SafeSetup.IsEmpty() ? TEXT("match") : *SafeSetup);

	const std::string BaseUtf8 = ReplayToUtf8(BaseName);
	if (!UwhReplay::IsOwnedReplayFilename(BaseUtf8))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Replay] Generated filename failed safety check: %s"), *BaseName);
		DiscardRecording();
		return false;
	}

	// Move the compact ring & roster out in O(1) pointer swap so the game thread never stalls.
	struct FSavePayload
	{
		UwhReplay::ReplayHeader Header;
		std::vector<UwhReplay::RosterEntry> Roster;
		std::vector<FCompactRecordRow> Ring;
		size_t Head = 0;
		size_t Count = 0;
		size_t Dropped = 0;
		FString Dir;
		FString BaseName;
		FString Exclude;
		FUwhReplayRecordStats Stats;
	};
	TSharedRef<FSavePayload, ESPMode::ThreadSafe> Job = MakeShared<FSavePayload, ESPMode::ThreadSafe>();
	Job->Header = RecordHeader;
	Job->Header.duration = Duration;
	Job->Header.score_white = FinalScoreW;
	Job->Header.score_black = FinalScoreB;
	Job->Header.truncated = (Dropped > 0);
	Job->Header.dropped_rows = static_cast<int32_t>(Dropped);
	Job->Roster = std::move(RecordRoster);
	Job->Ring = std::move(RecordRing);
	Job->Head = Head;
	Job->Count = Count;
	Job->Dropped = Dropped;
	Job->Dir = Dir;
	Job->BaseName = BaseName;
	Job->Exclude = ExcludeFromPrune;
	Job->Stats = RecordStats;

	RecordRing.clear();
	RecordRoster.clear();
	RecordRosterIndex.Reset();
	RecordRingCount = 0;
	RecordRingHead = 0;
	RecordDroppedRows = 0;
	bHasWrittenRingRow = false;

	LastMatchReplay.bValid = true;
	LastMatchReplay.Filename = BaseName;
	LastMatchReplay.Setup = ReplayFromUtf8(Job->Header.setup);
	LastMatchReplay.ScoreWhite = FinalScoreW;
	LastMatchReplay.ScoreBlack = FinalScoreB;
	LastMatchReplay.Duration = Duration;

	if (OutSavedFilename) { *OutSavedFilename = BaseName; }

	TWeakObjectPtr<UUwhReplaySubsystem> WeakSelf(this);
	auto ClearFailedLastMatch = [WeakSelf, FailedName = BaseName]()
	{
		AsyncTask(ENamedThreads::GameThread, [WeakSelf, FailedName]()
		{
			if (UUwhReplaySubsystem* Self = WeakSelf.Get())
			{
				if (Self->LastMatchReplay.Filename.Equals(FailedName, ESearchCase::IgnoreCase))
				{
					Self->LastMatchReplay = FUwhLastMatchReplay{};
				}
			}
		});
	};

	auto RunSave = [Job, ClearFailedLastMatch]()
	{
		const double BgStart = FPlatformTime::Seconds();
		UwhReplay::ReplayData Data;
		Data.header = Job->Header;
		Data.roster = Job->Roster;
		Data.rows.reserve(Job->Count);

		const size_t RingCap = Job->Ring.size();
		const double T0 = (Job->Dropped > 0 && Job->Count > 0 && RingCap > 0) ? Job->Ring[Job->Head % RingCap].T : 0.0;

		for (size_t i = 0; i < Job->Count; ++i)
		{
			const FCompactRecordRow& CR = Job->Ring[(Job->Head + i) % RingCap];
			UwhReplay::ReplayRow R;
			R.t = FMath::Max(0.0, CR.T - T0);
			R.has_clock = true;
			R.clock = FMath::Max(0.0, static_cast<double>(CR.Clock) - T0);
			R.puck = {static_cast<double>(CR.PuckX), static_cast<double>(CR.PuckY), static_cast<double>(CR.PuckZ)};
			R.has_puck_rot = true;
			R.puck_rot = {static_cast<double>(CR.PuckPitch), static_cast<double>(CR.PuckYaw), static_cast<double>(CR.PuckRoll)};
			if (CR.CarrierIdx >= 0 && static_cast<size_t>(CR.CarrierIdx) < Data.roster.size())
			{
				R.carrier = Data.roster[static_cast<size_t>(CR.CarrierIdx)].name;
			}
			R.motion = static_cast<int32_t>(CR.Motion);
			R.score_white = static_cast<int32_t>(CR.ScoreWhite);
			R.score_black = static_cast<int32_t>(CR.ScoreBlack);
			R.phase = ReplayCodeToPhase(CR.PhaseCode);
			R.discontinuity = (CR.Discontinuity != 0);

			R.pawns.reserve(CR.Pawns.size());
			for (const FCompactPawnSample& CP : CR.Pawns)
			{
				if (static_cast<size_t>(CP.RosterIdx) >= Data.roster.size()) { continue; }
				const UwhReplay::RosterEntry& RE = Data.roster[static_cast<size_t>(CP.RosterIdx)];
				UwhReplay::PawnSample P;
				P.name = RE.name;
				P.team = RE.team;
				P.pos = RE.pos;
				P.ai = RE.ai;
				P.loc = {static_cast<double>(CP.X), static_cast<double>(CP.Y), static_cast<double>(CP.Z)};
				P.has_yaw = true;
				P.yaw = static_cast<double>(CP.YawD10) * 0.1;
				P.has_tilt = true;
				P.tilt = static_cast<double>(CP.TiltD10) * 0.1;
				P.swim = static_cast<int32_t>(CP.Swim);
				P.breath = static_cast<double>(CP.BreathPct) * 0.01;
				P.speed = static_cast<double>(CP.SpeedInt);
				P.carry = (CP.Carry != 0);
				P.dive_flags = static_cast<uint32_t>(CP.DiveFlags);
				P.anim_flags = static_cast<uint32_t>(CP.AnimFlags);
				P.reach = static_cast<double>(CP.ReachPct) * 0.01;
				P.has_signal = true;
				P.signal = static_cast<int32_t>(CP.Signal);
				P.has_kick_phase = true;
				P.kick_phase = static_cast<double>(CP.KickPhaseDeg % 360u) * (3.14159265358979323846 / 180.0);
				P.has_body_roll = true;
				P.body_roll = static_cast<double>(CP.BodyRollDeg);
				R.pawns.push_back(std::move(P));
			}

			if (!CR.PuckSub.empty())
			{
				R.puck_sub.reserve(CR.PuckSub.size());
				for (const UwhReplay::PuckSubSample& SS : CR.PuckSub)
				{
					UwhReplay::PuckSubSample Adj = SS;
					Adj.t = FMath::Max(0.0, SS.t - T0);
					R.puck_sub.push_back(Adj);
				}
			}

			Data.rows.push_back(std::move(R));
		}

		UwhReplay::DeriveEventsFromRows(Data.rows, Data.events);

		IFileManager::Get().MakeDirectory(*Job->Dir, true);
		const FString FinalPath = FPaths::Combine(Job->Dir, Job->BaseName);
		const FString TmpPath = FinalPath + TEXT(".tmp");
		const std::string JsonUtf8 = UwhReplay::SerializeReplayJson(Data);

		const bool bWrote = FFileHelper::SaveArrayToFile(
			TArrayView<const uint8>(reinterpret_cast<const uint8*>(JsonUtf8.data()), static_cast<int32>(JsonUtf8.size())),
			*TmpPath);
		if (!bWrote || !IFileManager::Get().Move(*FinalPath, *TmpPath, true, true))
		{
			IFileManager::Get().Delete(*TmpPath, false, true, true);
			UE_LOG(LogSnorkeler, Warning, TEXT("[Replay] Failed to save replay file %s"), *Job->BaseName);
			ClearFailedLastMatch();
			return;
		}

		PruneOwnedReplays(Job->Exclude);

		const double BgMs = (FPlatformTime::Seconds() - BgStart) * 1000.0;
		const double AvgUs = (Job->Stats.SamplesRecorded > 0) ? (Job->Stats.TotalSampleUs / Job->Stats.SamplesRecorded) : 0.0;
		UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Saved %s (%d rows, %.1f s, %d bytes, truncated=%d, bg_ms=%.2f, avg_sample=%.1f us, max=%.1f us)"),
			*Job->BaseName, static_cast<int32>(Data.rows.size()), Data.header.duration,
			static_cast<int32>(JsonUtf8.size()), Data.header.truncated ? 1 : 0, BgMs, AvgUs, Job->Stats.MaxSampleUs);
	};

	if (bSynchronous)
	{
		RunSave();
	}
	else
	{
		FUwhReplayListEntry Pending;
		Pending.Filename = BaseName;
		Pending.Name = ReplayFromUtf8(Job->Header.name);
		Pending.Date = ReplayFromUtf8(Job->Header.date);
		Pending.Mode = ReplayFromUtf8(Job->Header.mode);
		Pending.Setup = ReplayFromUtf8(Job->Header.setup);
		Pending.Venue = ReplayFromUtf8(Job->Header.venue);
		Pending.ScoreWhite = FinalScoreW;
		Pending.ScoreBlack = FinalScoreB;
		Pending.Duration = Duration;
		Pending.FormatVersion = UwhReplay::kFormatVersion;
		Pending.MTimeEpoch = Utc.ToUnixTimestamp();
		Pending.bOwned = true;
		Pending.bValid = true;
		Pending.bTruncated = (Dropped > 0);
		Pending.DroppedRows = static_cast<int32>(Dropped);

		FScopeLock Lock(&GReplaySaveMutex);
		ReapFinishedSavesLocked();
		FInFlightReplaySave Slot;
		Slot.Filename = BaseName;
		Slot.PendingEntry = MoveTemp(Pending);
		Slot.Future = Async(EAsyncExecution::ThreadPool, MoveTemp(RunSave));
		GInFlightReplaySaves.Add(MoveTemp(Slot));
	}

	LastSaveGameThreadMs = (FPlatformTime::Seconds() - TStart) * 1000.0;
	return true;
}

void UUwhReplaySubsystem::DiscardRecording()
{
	bRecordingActive = false;
	RecordRing.clear();
	RecordRoster.clear();
	RecordRosterIndex.Reset();
	RecordRingCount = 0;
	RecordRingHead = 0;
	RecordDroppedRows = 0;
	bHasWrittenRingRow = false;
}

// ---------------------------------------------------------------------------
// Disk listing, pruning & safe deletion
// ---------------------------------------------------------------------------
void UUwhReplaySubsystem::PruneOwnedReplays(const FString& ExcludeFilename)
{
	TSet<FString> Protected;
	if (!ExcludeFilename.IsEmpty()) { Protected.Add(ExcludeFilename.ToLower()); }
	{
		FScopeLock Lock(&GReplaySaveMutex);
		for (const FInFlightReplaySave& Item : GInFlightReplaySaves)
		{
			Protected.Add(Item.Filename.ToLower());
		}
	}

	const FString Dir = GetReplaysDirectory();
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(Dir, TEXT("*.json")), true, false);

	std::vector<UwhReplay::ReplayFileEntry> Entries;
	Entries.reserve(Found.Num());
	for (const FString& Name : Found)
	{
		if (Protected.Contains(Name.ToLower())) { continue; }
		const std::string Utf8 = ReplayToUtf8(Name);
		if (!UwhReplay::IsOwnedReplayFilename(Utf8)) { continue; }
		const FDateTime Mod = IFileManager::Get().GetTimeStamp(*FPaths::Combine(Dir, Name));
		UwhReplay::ReplayFileEntry E;
		E.filename = Utf8;
		E.mtime_epoch = Mod.ToUnixTimestamp();
		Entries.push_back(std::move(E));
	}

	const std::vector<std::string> ToDelete = UwhReplay::PlanRetentionPrune(Entries, GetMaxSavedReplays());
	for (const std::string& Del : ToDelete)
	{
		if (!UwhReplay::IsOwnedReplayFilename(Del)) { continue; }
		const FString Full = FPaths::Combine(Dir, ReplayFromUtf8(Del));
		IFileManager::Get().Delete(*Full, false, true, true);
		UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Pruned old replay %s"), *ReplayFromUtf8(Del));
	}
}

TArray<FUwhReplayListEntry> UUwhReplaySubsystem::ListSavedReplays()
{
	TArray<FUwhReplayListEntry> Out;
	TSet<FString> SeenFiles;
	const FString Dir = GetReplaysDirectory();
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(Dir, TEXT("*.json")), true, false);

	for (const FString& Name : Found)
	{
		const std::string NameUtf8 = ReplayToUtf8(Name);
		if (!UwhReplay::IsSafeReplayFilename(NameUtf8)) { continue; }

		const FString FullPath = FPaths::Combine(Dir, Name);
		FUwhReplayListEntry Entry;
		Entry.Filename = Name;
		Entry.bOwned = UwhReplay::IsOwnedReplayFilename(NameUtf8);
		Entry.MTimeEpoch = IFileManager::Get().GetTimeStamp(*FullPath).ToUnixTimestamp();

		// Fast path: read only the first 4 KB header prefix (no full-file read or row parsing).
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*FullPath));
		if (Reader)
		{
			const int64 TotalSize = Reader->TotalSize();
			if (TotalSize > 0)
			{
				const int64 PrefixLen = FMath::Min<int64>(TotalSize, static_cast<int64>(UwhReplay::kHeaderPrefixBytes));
				std::string Prefix(static_cast<size_t>(PrefixLen), '\0');
				Reader->Serialize(&Prefix[0], PrefixLen);
				Reader->Close();

				UwhReplay::ReplayHeader Hdr;
				std::string Err;
				if (UwhReplay::ParseReplayHeaderPrefix(Prefix, Hdr, Err))
				{
					Entry.bValid = true;
					Entry.Name = ReplayFromUtf8(Hdr.name);
					Entry.Date = ReplayFromUtf8(Hdr.date);
					Entry.Mode = ReplayFromUtf8(Hdr.mode);
					Entry.Setup = ReplayFromUtf8(Hdr.setup);
					Entry.Venue = ReplayFromUtf8(Hdr.venue);
					Entry.ScoreWhite = Hdr.score_white;
					Entry.ScoreBlack = Hdr.score_black;
					Entry.Duration = Hdr.duration;
					Entry.FormatVersion = Hdr.format_version;
					Entry.bTruncated = Hdr.truncated || (Hdr.dropped_rows > 0);
					Entry.DroppedRows = Hdr.dropped_rows;
				}
				else if (Prefix.find("\"format_version\"") == std::string::npos && TotalSize <= 4 * 1024 * 1024)
				{
					// Legacy v0 sim-harness file without a leading header: fall back to full parse.
					TArray<uint8> Bytes;
					if (FFileHelper::LoadFileToArray(Bytes, *FullPath) && Bytes.Num() > 0)
					{
						std::string Text(reinterpret_cast<const char*>(Bytes.GetData()), static_cast<size_t>(Bytes.Num()));
						UwhReplay::ReplayData Parsed;
						if (UwhReplay::ParseReplayJson(Text, Parsed, Err))
						{
							Entry.bValid = true;
							Entry.Name = ReplayFromUtf8(Parsed.header.name);
							Entry.Date = ReplayFromUtf8(Parsed.header.date);
							Entry.Mode = ReplayFromUtf8(Parsed.header.mode);
							Entry.Setup = ReplayFromUtf8(Parsed.header.setup);
							Entry.Venue = ReplayFromUtf8(Parsed.header.venue);
							Entry.ScoreWhite = Parsed.header.score_white;
							Entry.ScoreBlack = Parsed.header.score_black;
							Entry.Duration = Parsed.header.duration;
							Entry.FormatVersion = Parsed.header.format_version;
							Entry.bTruncated = Parsed.header.truncated || (Parsed.header.dropped_rows > 0);
							Entry.DroppedRows = Parsed.header.dropped_rows;
						}
						else
						{
							Entry.bValid = false;
							Entry.Error = ReplayFromUtf8(Err);
						}
					}
					else
					{
						Entry.bValid = false;
						Entry.Error = TEXT("unreadable file");
					}
				}
				else
				{
					Entry.bValid = false;
					Entry.Error = ReplayFromUtf8(Err);
				}
			}
			else
			{
				Entry.bValid = false;
				Entry.Error = TEXT("empty file");
			}
		}
		else
		{
			Entry.bValid = false;
			Entry.Error = TEXT("unreadable file");
		}
		SeenFiles.Add(Name.ToLower());
		Out.Add(MoveTemp(Entry));
	}

	// Surface any background save still being written so the list shows the just-finished match
	// immediately without blocking the game thread.
	{
		FScopeLock Lock(&GReplaySaveMutex);
		ReapFinishedSavesLocked();
		for (const FInFlightReplaySave& Item : GInFlightReplaySaves)
		{
			if (!SeenFiles.Contains(Item.Filename.ToLower()))
			{
				Out.Add(Item.PendingEntry);
			}
		}
	}

	Out.Sort([](const FUwhReplayListEntry& A, const FUwhReplayListEntry& B)
	{
		if (A.MTimeEpoch != B.MTimeEpoch) { return A.MTimeEpoch > B.MTimeEpoch; }
		return A.Filename > B.Filename;
	});
	return Out;
}

bool UUwhReplaySubsystem::DeleteSavedReplay(const FString& Filename, FString& OutError)
{
	OutError.Reset();
	const std::string Utf8 = ReplayToUtf8(Filename);
	if (!UwhReplay::IsSafeReplayFilename(Utf8))
	{
		OutError = TEXT("invalid replay filename");
		return false;
	}
	const FString FullPath = FPaths::Combine(GetReplaysDirectory(), Filename);
	if (!IFileManager::Get().FileExists(*FullPath))
	{
		OutError = TEXT("replay file not found");
		return false;
	}
	if (!IFileManager::Get().Delete(*FullPath, false, true, true))
	{
		OutError = TEXT("could not delete replay file");
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Playback
// ---------------------------------------------------------------------------
bool UUwhReplaySubsystem::StartReplayFromFile(const FString& FilenameOrPath, bool bAllowAbsolutePath, FString& OutError)
{
	OutError.Reset();
	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	if (!World || !GM)
	{
		OutError = TEXT("no game world");
		return false;
	}

	// Resolve path strictly inside Saved/Replays/ unless caller explicitly allowed an absolute path
	// (dev console / automated test).
	FString FullPath;
	const std::string InputUtf8 = ReplayToUtf8(FilenameOrPath);
	if (UwhReplay::IsSafeReplayFilename(InputUtf8))
	{
		FullPath = FPaths::Combine(GetReplaysDirectory(), FilenameOrPath);
	}
	else if (bAllowAbsolutePath && !FilenameOrPath.IsEmpty() && FPaths::FileExists(FilenameOrPath))
	{
		FullPath = FilenameOrPath;
	}
	else
	{
		OutError = TEXT("invalid replay filename");
		return false;
	}

	// Wait if the requested file is currently being written on a background thread.
	WaitForPendingSave(FPaths::GetCleanFilename(FullPath));

	// Load and validate BEFORE tearing down the active match so broken/cut/foreign files never
	// disturb the player's current game.
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *FullPath) || Bytes.Num() == 0)
	{
		OutError = TEXT("could not read replay file");
		return false;
	}

	UwhReplay::ReplayData Parsed;
	std::string ParseErr;
	const std::string JsonText(reinterpret_cast<const char*>(Bytes.GetData()), static_cast<size_t>(Bytes.Num()));
	if (!UwhReplay::ParseReplayJson(JsonText, Parsed, ParseErr))
	{
		OutError = ReplayFromUtf8(ParseErr);
		return false;
	}

	// Clean up any previous playback; save any in-progress match recording before opening a replay.
	if (bPlaybackActive)
	{
		StopReplay();
	}
	if (bRecordingActive && RecordRingCount >= 2)
	{
		StopAndSaveRecording(nullptr, FPaths::GetCleanFilename(FilenameOrPath));
	}
	else
	{
		DiscardRecording();
	}

	// Unload any playbook so coach mode overlays don't mix live play state with replay state.
	if (UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World))
	{
		Book->UnloadAll();
	}

	// Switch GameMode into an empty pool and lock out AI / physics / referees / scoring / stats.
	GM->StartSetup(EUwhGameSetup::Coach);
	GM->SetReplayPlayback(true);

	if (APuckActor* Puck = ReplayFindPuck(World))
	{
		Puck->SetReplayPlayback(true);
	}

	// Apply the replay's venue without modifying the player's saved venue preference.
	if (ASnorkelerVenue* Venue = ReplayFindVenue(World))
	{
		EUwhVenue TargetVenue = EUwhVenue::Outdoor;
		if (ASnorkelerVenue::ParseVenueName(ReplayFromUtf8(Parsed.header.venue), TargetVenue))
		{
			VenueBeforeReplay = Venue->GetVenue();
			bSavedVenueForRestore = (VenueBeforeReplay != TargetVenue);
			if (bSavedVenueForRestore)
			{
				Venue->SetVenue(TargetVenue, false);
			}
		}
	}

	if (GM)
	{
		EUwhPoolSize TargetPool = EUwhPoolSize::Pool50m;
		UwhPoolSizeFromString(ReplayFromUtf8(Parsed.header.pool), TargetPool);
		EUwhCourtSize TargetCourt = EUwhCourtSize::Standard;
		UwhCourtSizeFromString(ReplayFromUtf8(Parsed.header.court), TargetCourt);
		TargetCourt = UwhEffectiveCourtSize(TargetPool, TargetCourt);
		PoolBeforeReplay = GM->GetPoolSize();
		PendingPoolBeforeReplay = GM->GetPendingPoolSize();
		CourtBeforeReplay = GM->GetCourtSize();
		PendingCourtBeforeReplay = GM->GetPendingCourtSize();
		bSavedCourtForRestore = (PoolBeforeReplay != TargetPool || CourtBeforeReplay != TargetCourt);
		if (bSavedCourtForRestore)
		{
			GM->ApplyPoolAndCourtSize(TargetPool, TargetCourt);
		}
	}

	PlaybackData = MoveTemp(Parsed);
	ActiveReplayFilename = FPaths::GetCleanFilename(FullPath);
	LegacyNotice = ReplayFromUtf8(UwhReplay::DescribeMissingFields(PlaybackData.missing_fields));
	if (!LegacyNotice.IsEmpty())
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Replay] %s: %s"), *ActiveReplayFilename, *LegacyNotice);
	}

	RosterLookup.Reset();
	for (const UwhReplay::RosterEntry& RE : PlaybackData.roster)
	{
		RosterLookup.Add(ReplayFromUtf8(RE.name), &RE);
	}

	PlaybackTime = GetPlaybackStartTime();
	PlaybackSpeed = 1.0f;
	bPlaybackPaused = false;
	bPlaybackActive = true;

	SettlePlaybackAt(World, PlaybackTime);

	UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Playing %s (%d rows, %.1f s, %d events)"),
		*ActiveReplayFilename, static_cast<int32>(PlaybackData.rows.size()),
		GetPlaybackDuration(), static_cast<int32>(PlaybackData.events.size()));
	return true;
}

void UUwhReplaySubsystem::StopReplay()
{
	if (!bPlaybackActive) { return; }
	bPlaybackActive = false;
	bPlaybackPaused = false;
	PlaybackTime = 0.0;
	PlaybackSpeed = 1.0f;
	ActiveReplayFilename.Reset();
	LegacyNotice.Reset();
	RosterLookup.Reset();

	DestroyReplayActors();

	if (UWorld* World = GetWorld())
	{
		if (APuckActor* Puck = ReplayFindPuck(World))
		{
			Puck->SetReplayPlayback(false);
		}
		if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			GM->SetReplayPlayback(false);
			if (bSavedCourtForRestore)
			{
				GM->ApplyPoolAndCourtSize(PoolBeforeReplay, CourtBeforeReplay);
				if (PendingPoolBeforeReplay != PoolBeforeReplay)
				{
					GM->SetPoolSize(PendingPoolBeforeReplay, /*bSaveChoice=*/false, /*bForceImmediate=*/false);
				}
				if (PendingCourtBeforeReplay != CourtBeforeReplay)
				{
					GM->SetCourtSize(PendingCourtBeforeReplay, /*bSaveChoice=*/false, /*bForceImmediate=*/false);
				}
			}
		}
		if (bSavedVenueForRestore)
		{
			if (ASnorkelerVenue* Venue = ReplayFindVenue(World))
			{
				Venue->SetVenue(VenueBeforeReplay, false);
			}
		}
	}
	bSavedVenueForRestore = false;
	bSavedCourtForRestore = false;
	PlaybackData = UwhReplay::ReplayData{};
	CurrentFrame = UwhReplay::SampledFrame{};
	UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Playback stopped."));
}

void UUwhReplaySubsystem::DestroyReplayActors()
{
	for (auto& Pair : ReplayActors)
	{
		if (ASnorkelerCharacter* Char = Pair.Value.Get())
		{
			Char->Destroy();
		}
	}
	ReplayActors.Reset();
	ReplayPositionTags.Reset();
}

ASnorkelerCharacter* UUwhReplaySubsystem::SpawnReplaySwimmer(
	UWorld* World,
	const UwhReplay::SampledPawn& Pawn,
	const UwhReplay::RosterEntry* Roster)
{
	if (!World) { return nullptr; }

	const FTransform SpawnTM(
		FRotator(0.f, static_cast<float>(Pawn.yaw), 0.f),
		FVector(Pawn.loc.x, Pawn.loc.y, Pawn.loc.z));

	ASnorkelerCharacter* Swimmer = World->SpawnActorDeferred<ASnorkelerCharacter>(
		ASnorkelerCharacter::StaticClass(), SpawnTM, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Swimmer) { return nullptr; }

	const FString PawnName = ReplayFromUtf8(Pawn.name);
	Swimmer->bAiPawn = true; // skips human camera/ambience
	Swimmer->bReferee = (Pawn.team == "REF");
	Swimmer->bReplayPlayback = true;
	Swimmer->AutoPossessAI = EAutoPossessAI::Disabled;
	Swimmer->AIControllerClass = nullptr;
	Swimmer->Skills.Name = PawnName;
	Swimmer->Team = ReplayParseTeam(Pawn.team);

	if (Roster)
	{
		if (Roster->body == "female")
		{
			Swimmer->BodyType = ESnorkelerBodyType::Female;
			Swimmer->bPickBodyTypeByName = false;
		}
		else if (Roster->body == "male")
		{
			Swimmer->BodyType = ESnorkelerBodyType::Male;
			Swimmer->bPickBodyTypeByName = false;
		}
		if (Roster->hand == "left")
		{
			Swimmer->Handedness = ESnorkelerHandedness::Left;
		}
		else if (Roster->hand == "right")
		{
			Swimmer->Handedness = ESnorkelerHandedness::Right;
		}
		if (Roster->has_suit_covers_torso)
		{
			Swimmer->SetSuitCoversTorso(Roster->suit_covers_torso);
		}
		if (Roster->has_build)
		{
			Swimmer->bHasReplayBuild = true;
			Swimmer->ReplayBuild = static_cast<ESnkBuild>(FMath::Clamp(Roster->build, 0, 2));
		}
		if (Roster->has_face)
		{
			Swimmer->bHasReplayFace = true;
			Swimmer->ReplayFace = Roster->face;
		}
		if (Roster->has_stubble)
		{
			Swimmer->bHasReplayStubble = true;
			Swimmer->ReplayStubble = static_cast<float>(Roster->stubble);
		}
		if (Roster->has_cap && !Swimmer->bReferee)
		{
			Swimmer->CapTint = FLinearColor(
				static_cast<float>(Roster->cap_r),
				static_cast<float>(Roster->cap_g),
				static_cast<float>(Roster->cap_b), 1.f);
		}
		if (Roster->has_skin)
		{
			Swimmer->bHasReplaySkin = true;
			Swimmer->ReplaySkinColor = FLinearColor(
				static_cast<float>(Roster->skin.r),
				static_cast<float>(Roster->skin.g),
				static_cast<float>(Roster->skin.b), 1.f);
		}
		if (Roster->has_hair)
		{
			Swimmer->bHasReplayHair = true;
			Swimmer->ReplayHairColor = FLinearColor(
				static_cast<float>(Roster->hair.r),
				static_cast<float>(Roster->hair.g),
				static_cast<float>(Roster->hair.b), 1.f);
		}
		if (Roster->has_eye)
		{
			Swimmer->bHasReplayEye = true;
			Swimmer->ReplayEyeColor = FLinearColor(
				static_cast<float>(Roster->eye.r),
				static_cast<float>(Roster->eye.g),
				static_cast<float>(Roster->eye.b), 1.f);
		}
		if (Roster->has_suit)
		{
			Swimmer->bHasReplaySuit = true;
			Swimmer->ReplaySuitColor = FLinearColor(
				static_cast<float>(Roster->suit.r),
				static_cast<float>(Roster->suit.g),
				static_cast<float>(Roster->suit.b), 1.f);
		}
		if (Roster->has_glove)
		{
			Swimmer->bHasReplayGlove = true;
			Swimmer->ReplayGloveColor = FLinearColor(
				static_cast<float>(Roster->glove.r),
				static_cast<float>(Roster->glove.g),
				static_cast<float>(Roster->glove.b), 1.f);
		}
		if (Roster->has_fin)
		{
			Swimmer->bHasReplayFin = true;
			Swimmer->ReplayFinColor = FLinearColor(
				static_cast<float>(Roster->fin.r),
				static_cast<float>(Roster->fin.g),
				static_cast<float>(Roster->fin.b), 1.f);
		}
		if (FMath::Abs(Roster->scale - 1.0) > 0.001)
		{
			Swimmer->SetActorScale3D(FVector(static_cast<float>(Roster->scale)));
		}
	}

	Swimmer->FinishSpawning(SpawnTM);

	// Strictly passive visual actor: no physics/movement simulation, no collision, no AI.
	if (USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement())
	{
		MC->SetComponentTickEnabled(false);
		MC->SetMovementMode(MOVE_None);
	}
	if (UCapsuleComponent* Cap = Swimmer->GetCapsuleComponent())
	{
		Cap->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	if (Swimmer->bReferee)
	{
		Swimmer->ApplyRefereeKit();
	}
	else
	{
		Swimmer->SetTeam(Swimmer->Team);
	}
	Swimmer->SetTickableWhenPaused(true);

	ReplayActors.Add(PawnName, Swimmer);
	if (!Pawn.pos.empty())
	{
		ReplayPositionTags.Add(Swimmer, ReplayFromUtf8(Pawn.pos));
	}
	return Swimmer;
}

void UUwhReplaySubsystem::ApplySampledFrame(UWorld* World, const UwhReplay::SampledFrame& Frame, float VisualDeltaSeconds,
	bool bUploadMesh, bool bForceSkin)
{
	CurrentFrame = Frame;

	APuckActor* Puck = ReplayFindPuck(World);
	ASnorkelerCharacter* CarrierActor = nullptr;

	// Track which replay actors are present in this frame.
	TSet<FString> PresentNames;
	PresentNames.Reserve(static_cast<int32>(Frame.pawns.size()));
	TArray<ASnorkelerCharacter*> PresentActors;
	PresentActors.Reserve(static_cast<int32>(Frame.pawns.size()));

	for (const UwhReplay::SampledPawn& P : Frame.pawns)
	{
		const FString Name = ReplayFromUtf8(P.name);
		PresentNames.Add(Name);

		ASnorkelerCharacter* Actor = nullptr;
		if (TWeakObjectPtr<ASnorkelerCharacter>* Found = ReplayActors.Find(Name))
		{
			Actor = Found->Get();
		}
		if (!IsValid(Actor))
		{
			const UwhReplay::RosterEntry* const* RosterPtr = RosterLookup.Find(Name);
			Actor = SpawnReplaySwimmer(World, P, RosterPtr ? *RosterPtr : nullptr);
		}
		if (!IsValid(Actor)) { continue; }
		PresentActors.Add(Actor);

		if (!P.pos.empty())
		{
			ReplayPositionTags.Add(Actor, ReplayFromUtf8(P.pos));
		}

		if (P.carry || (!Frame.carrier.empty() && Frame.carrier == P.name))
		{
			CarrierActor = Actor;
		}

		const ESwimState Swim = (P.swim == 2) ? ESwimState::Underwater
			: ((P.swim == 1) ? ESwimState::Surface : ESwimState::None);
		const ESnorkelerSignal Sig = static_cast<ESnorkelerSignal>(FMath::Clamp(P.signal, 0, 3));

		Actor->ApplyReplayPose(
			FVector(P.loc.x, P.loc.y, P.loc.z),
			static_cast<float>(P.yaw),
			FVector(P.velocity.x, P.velocity.y, P.velocity.z),
			Swim,
			P.has_tilt,
			static_cast<float>(P.tilt),
			P.dive_flags,
			P.anim_flags,
			static_cast<float>(P.reach),
			P.has_kick_phase,
			static_cast<float>(P.kick_phase),
			P.has_body_roll,
			static_cast<float>(P.body_roll),
			Sig,
			P.carry ? Puck : nullptr);

		if (UBreathComponent* Breath = Actor->GetBreath())
		{
			Breath->SetBreathFraction(static_cast<float>(FMath::Clamp(P.breath, 0.0, 1.0)));
		}
	}

	// Hide any actor not present in this row (e.g. subbed out / spawned later).
	for (auto& Pair : ReplayActors)
	{
		if (ASnorkelerCharacter* Actor = Pair.Value.Get())
		{
			const bool bShow = PresentNames.Contains(Pair.Key);
			Actor->SetActorHiddenInGame(!bShow);
		}
	}

	if (Puck)
	{
		const EPuckMotion Motion = static_cast<EPuckMotion>(FMath::Clamp(Frame.motion, 0, 3));
		FRotator Rot = FRotator::ZeroRotator;
		if (Frame.has_puck_rot)
		{
			Rot = FRotator(
				static_cast<float>(Frame.puck_rot.pitch),
				static_cast<float>(Frame.puck_rot.yaw),
				static_cast<float>(Frame.puck_rot.roll));
		}
		else if (Motion == EPuckMotion::Flying)
		{
			const FVector V(Frame.puck_velocity.x, Frame.puck_velocity.y, 0.0);
			const float Yaw = V.SizeSquared() > 1.0 ? static_cast<float>(V.Rotation().Yaw) : 0.f;
			Rot = FRotator(90.f, Yaw, 0.f);
		}
		Puck->ApplyReplayState(
			FVector(Frame.puck.x, Frame.puck.y, Frame.puck.z),
			true, Rot, Motion, CarrierActor);
	}

	// Two-pass lockstep animation: kinematics for all actors first, then skinning so PackContact
	// sees every neighbour's current-frame pose.
	if (VisualDeltaSeconds > 0.f)
	{
		for (ASnorkelerCharacter* Actor : PresentActors)
		{
			Actor->StepReplayKinematics(VisualDeltaSeconds);
		}
		if (bUploadMesh || bForceSkin)
		{
			for (ASnorkelerCharacter* Actor : PresentActors)
			{
				Actor->StepReplaySkin(VisualDeltaSeconds, bUploadMesh, bForceSkin);
			}
		}
	}
}

void UUwhReplaySubsystem::SettlePlaybackAt(UWorld* World, double TargetTime)
{
	if (!World || PlaybackData.rows.empty()) { return; }
	const double T0 = FPlatformTime::Seconds();

	const double StartT = GetPlaybackStartTime();
	const double EndT = GetPlaybackEndTime();
	TargetTime = FMath::Clamp(TargetTime, StartT, EndT);

	constexpr double SettleLookback = 1.2;
	constexpr double StepDt = 1.0 / 15.0;
	double WindowStart = FMath::Max(StartT, TargetTime - SettleLookback);

	// Do not blend across any discontinuity (goal reset / teleport) inside the settling window.
	for (const UwhReplay::ReplayRow& Row : PlaybackData.rows)
	{
		if (Row.t > WindowStart && Row.t <= TargetTime && Row.discontinuity)
		{
			WindowStart = Row.t;
		}
	}

	UwhReplay::SampledFrame StartFrame;
	if (!UwhReplay::SampleReplayAt(PlaybackData, WindowStart, StartFrame))
	{
		return;
	}

	// Spawn/place actors at WindowStart and reset time-driven filters cleanly.
	ApplySampledFrame(World, StartFrame, 0.f, false, false);
	for (const UwhReplay::SampledPawn& P : StartFrame.pawns)
	{
		if (ASnorkelerCharacter* Actor = FindReplayActor(ReplayFromUtf8(P.name)))
		{
			const ESwimState Swim = (P.swim == 2) ? ESwimState::Underwater
				: ((P.swim == 1) ? ESwimState::Surface : ESwimState::None);
			Actor->ResetReplayAnimationState(Swim, static_cast<float>(P.yaw), FVector(P.loc.x, P.loc.y, P.loc.z));
		}
	}

	// If the target is near the start of the replay or right after a discontinuity, pre-seed the
	// steady-state swim/arm/fin/bottom/pack pose at WindowStart so frame 0 never shows a rest pose.
	const double Span = TargetTime - WindowStart;
	if (Span < 0.8)
	{
		constexpr int32 PreSeedSteps = 6; // 0.4 s at 15 Hz
		for (int32 i = 0; i < PreSeedSteps; ++i)
		{
			const bool bRunSkin = (i >= PreSeedSteps - 3);
			ApplySampledFrame(World, StartFrame, static_cast<float>(StepDt), false, bRunSkin);
		}
	}

	// Advance silently from WindowStart to TargetTime without GPU mesh uploads.
	// Run skin-layer filters (bottom posture, dive/surfacing, pack contact) over the final 0.5 s.
	double T = WindowStart + StepDt;
	while (T < TargetTime - 1e-4)
	{
		UwhReplay::SampledFrame StepFrame;
		if (UwhReplay::SampleReplayAt(PlaybackData, T, StepFrame))
		{
			const bool bRunSkin = (TargetTime - T) <= 0.40;
			ApplySampledFrame(World, StepFrame, static_cast<float>(StepDt), false, bRunSkin);
		}
		T += StepDt;
	}

	// Final frame at TargetTime: upload settled skinned meshes for every visible actor.
	UwhReplay::SampledFrame FinalFrame;
	if (UwhReplay::SampleReplayAt(PlaybackData, TargetTime, FinalFrame))
	{
		const float FinalDt = static_cast<float>(FMath::Clamp(TargetTime - (T - StepDt), 1.0 / 60.0, StepDt));
		ApplySampledFrame(World, FinalFrame, FinalDt, true, true);
		LastSettledSnapRow = FinalFrame.snapped ? static_cast<int64>(FinalFrame.row_index) : -1;
	}

	LastSeekMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

// ---------------------------------------------------------------------------
// Playback controls
// ---------------------------------------------------------------------------
bool UUwhReplaySubsystem::IsPlaybackAtEnd() const
{
	return bPlaybackActive && (PlaybackTime >= GetPlaybackEndTime() - 1e-3);
}

void UUwhReplaySubsystem::SetPlaybackPaused(bool bPaused)
{
	if (!bPlaybackActive) { return; }
	bPlaybackPaused = bPaused;
}

void UUwhReplaySubsystem::TogglePlaybackPause()
{
	if (!bPlaybackActive) { return; }
	if (IsPlaybackAtEnd())
	{
		RestartPlayback();
		return;
	}
	bPlaybackPaused = !bPlaybackPaused;
}

void UUwhReplaySubsystem::StepPlaybackFrame(int32 Direction)
{
	if (!bPlaybackActive) { return; }
	bPlaybackPaused = true;
	const double Step = 1.0 / FMath::Max(1.0, PlaybackData.header.sample_hz);
	SeekPlayback(PlaybackTime + Step * (Direction >= 0 ? 1.0 : -1.0));
}

void UUwhReplaySubsystem::SeekPlayback(double TimeSec)
{
	if (!bPlaybackActive) { return; }
	const double PrevTime = PlaybackTime;
	PlaybackTime = FMath::Clamp(TimeSec, GetPlaybackStartTime(), GetPlaybackEndTime());
	if (UWorld* World = GetWorld())
	{
		// Small forward step without discontinuity: advance smoothly in small sub-steps.
		const double Delta = PlaybackTime - PrevTime;
		bool bHasDisc = false;
		if (Delta > 0.0 && Delta <= 0.25)
		{
			for (const UwhReplay::ReplayRow& Row : PlaybackData.rows)
			{
				if (Row.t > PrevTime && Row.t <= PlaybackTime && Row.discontinuity)
				{
					bHasDisc = true;
					break;
				}
			}
		}
		if (Delta > 0.0 && Delta <= 0.25 && !bHasDisc && ReplayActors.Num() > 0)
		{
			const double T0 = FPlatformTime::Seconds();
			constexpr double StepDt = 1.0 / 30.0;
			double T = PrevTime + StepDt;
			while (T < PlaybackTime - 1e-4)
			{
				UwhReplay::SampledFrame F;
				if (UwhReplay::SampleReplayAt(PlaybackData, T, F))
				{
					ApplySampledFrame(World, F, static_cast<float>(StepDt), false, true);
				}
				T += StepDt;
			}
			UwhReplay::SampledFrame FinalF;
			if (UwhReplay::SampleReplayAt(PlaybackData, PlaybackTime, FinalF))
			{
				const float FinalDt = static_cast<float>(FMath::Clamp(PlaybackTime - (T - StepDt), 1.0 / 60.0, StepDt));
				ApplySampledFrame(World, FinalF, FinalDt, true, true);
			}
			LastSeekMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		}
		else
		{
			SettlePlaybackAt(World, PlaybackTime);
		}
	}
}

void UUwhReplaySubsystem::RestartPlayback()
{
	if (!bPlaybackActive) { return; }
	bPlaybackPaused = false;
	SeekPlayback(GetPlaybackStartTime());
}

void UUwhReplaySubsystem::SetPlaybackSpeed(float NewSpeed)
{
	PlaybackSpeed = FMath::Clamp(NewSpeed, 0.1f, 4.0f);
}

void UUwhReplaySubsystem::CyclePlaybackSpeed()
{
	// x1 -> x0.5 -> x0.25 -> x2 -> x1
	if (PlaybackSpeed > 1.5f)        { PlaybackSpeed = 1.0f; }
	else if (PlaybackSpeed > 0.75f)  { PlaybackSpeed = 0.5f; }
	else if (PlaybackSpeed > 0.375f) { PlaybackSpeed = 0.25f; }
	else                             { PlaybackSpeed = 2.0f; }
}

bool UUwhReplaySubsystem::JumpToEvent(int32 Direction, FString* OutEventLabel)
{
	if (!bPlaybackActive) { return false; }
	UwhReplay::ReplayEvent Ev;
	if (!UwhReplay::FindNextEvent(PlaybackData, PlaybackTime, Direction, Ev))
	{
		return false;
	}
	SeekPlayback(Ev.t);
	if (OutEventLabel)
	{
		*OutEventLabel = FString::Printf(TEXT("%s @ %.1fs"), *ReplayFromUtf8(Ev.kind), Ev.t);
	}
	return true;
}

double UUwhReplaySubsystem::GetPlaybackStartTime() const
{
	return PlaybackData.rows.empty() ? 0.0 : PlaybackData.rows.front().t;
}

double UUwhReplaySubsystem::GetPlaybackEndTime() const
{
	return PlaybackData.rows.empty() ? 0.0 : PlaybackData.rows.back().t;
}

double UUwhReplaySubsystem::GetPlaybackDuration() const
{
	return FMath::Max(0.0, GetPlaybackEndTime() - GetPlaybackStartTime());
}

ASnorkelerCharacter* UUwhReplaySubsystem::FindReplayActor(const FString& Name) const
{
	if (const TWeakObjectPtr<ASnorkelerCharacter>* Found = ReplayActors.Find(Name))
	{
		return Found->Get();
	}
	return nullptr;
}

#if !UE_BUILD_SHIPPING
void UUwhReplaySubsystem::AppendTestSamples(UWorld* World, int32 Count, double StepSeconds)
{
	if (!bRecordingActive || !World || Count <= 0) { return; }
	const double BaseT = GetRecordingElapsedTime();
	for (int32 i = 1; i <= Count; ++i)
	{
		RecordSample(World, BaseT + i * StepSeconds);
	}
}
#endif

FString UUwhReplaySubsystem::GetReplayActorPositionTag(const ASnorkelerCharacter* Swimmer) const
{
	if (!Swimmer) { return FString(); }
	if (const FString* Tag = ReplayPositionTags.Find(Swimmer))
	{
		return *Tag;
	}
	return FString();
}

void UUwhReplaySubsystem::MeasurePlaybackError(double& OutMaxPosErrCm, double& OutMaxYawErrDeg, double& OutPuckPosErrCm) const
{
	OutMaxPosErrCm = 0.0;
	OutMaxYawErrDeg = 0.0;
	OutPuckPosErrCm = 0.0;
	if (!bPlaybackActive) { return; }

	for (const UwhReplay::SampledPawn& P : CurrentFrame.pawns)
	{
		const FString Name = ReplayFromUtf8(P.name);
		if (const TWeakObjectPtr<ASnorkelerCharacter>* Found = ReplayActors.Find(Name))
		{
			if (const ASnorkelerCharacter* Actor = Found->Get())
			{
				const FVector ActualLoc = Actor->GetActorLocation();
				const double Dist = FVector::Dist(ActualLoc, FVector(P.loc.x, P.loc.y, P.loc.z));
				if (Dist > OutMaxPosErrCm) { OutMaxPosErrCm = Dist; }

				const double YawErr = FMath::Abs(UwhReplay::ShortestAngleDeltaDeg(
					static_cast<double>(Actor->GetActorRotation().Yaw), P.yaw));
				if (YawErr > OutMaxYawErrDeg) { OutMaxYawErrDeg = YawErr; }
			}
		}
	}

	if (const APuckActor* Puck = ReplayFindPuck(GetWorld()))
	{
		OutPuckPosErrCm = FVector::Dist(Puck->GetActorLocation(),
			FVector(CurrentFrame.puck.x, CurrentFrame.puck.y, CurrentFrame.puck.z));
	}
}
