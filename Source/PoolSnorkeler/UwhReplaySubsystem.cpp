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

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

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
			ApplySampledFrame(World, Frame, static_cast<float>(Step));
		}
		return;
	}

	if (bRecordingActive && bRecordingEnabled)
	{
		const double Now = World->GetTimeSeconds();
		if (Now >= NextRecordSampleT - 1e-4)
		{
			const double Elapsed = FMath::Max(0.0, Now - RecordStartWorldT);
			RecordSample(World, Elapsed);
			const double Period = 1.0 / FMath::Max(1.0, SampleHz);
			NextRecordSampleT = Now + Period;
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
	RecordRoster.clear();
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

	CaptureRoster(World);

	RecordStartWorldT = World->GetTimeSeconds();
	NextRecordSampleT = RecordStartWorldT;
	bRecordingActive = true;
}

void UUwhReplaySubsystem::CaptureRoster(UWorld* World)
{
	if (!World) { return; }
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Pawn = *It;
		if (!IsValid(Pawn) || Pawn->bSpectator || !Pawn->GetBreath()) { continue; }

		const std::string Name = ReplayToUtf8(ReplayPawnName(Pawn));
		bool bExists = false;
		for (const auto& Existing : RecordRoster)
		{
			if (Existing.name == Name) { bExists = true; break; }
		}
		if (bExists) { continue; }

		UwhReplay::RosterEntry Entry;
		Entry.name = Name;
		Entry.team = Pawn->bReferee ? "REF" : ReplayToUtf8(FString(UwhTeamName(Pawn->GetTeam())));
		Entry.ai = Pawn->bAiPawn || Pawn->bReferee;
		Entry.body = (Pawn->GetBodyType() == ESnorkelerBodyType::Female) ? "female" : "male";
		Entry.hand = (Pawn->GetHandedness() == ESnorkelerHandedness::Left) ? "left" : "right";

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

		RecordRoster.push_back(std::move(Entry));
	}
}

void UUwhReplaySubsystem::RecordSample(UWorld* World, double ElapsedT)
{
	const double TStart = FPlatformTime::Seconds();

	const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	const APuckActor* Puck = ReplayFindPuck(World);
	const FVector PuckLoc = Puck ? Puck->GetActorLocation() : FVector::ZeroVector;
	const FRotator PuckRot = Puck ? Puck->GetActorRotation() : FRotator::ZeroRotator;
	const ASnorkelerCharacter* Carrier = Puck ? Puck->GetCarrier() : nullptr;

	UwhReplay::ReplayRow Row;
	Row.t = ElapsedT;
	Row.has_clock = true;
	Row.clock = ElapsedT;
	Row.puck = {PuckLoc.X, PuckLoc.Y, PuckLoc.Z};
	Row.has_puck_rot = (Puck != nullptr);
	Row.puck_rot = {static_cast<double>(PuckRot.Pitch), static_cast<double>(PuckRot.Yaw), static_cast<double>(PuckRot.Roll)};
	Row.carrier = ReplayToUtf8(ReplayPawnName(Carrier));
	Row.motion = Puck ? static_cast<int32_t>(Puck->GetMotionState()) : 0;
	Row.score_white = GM ? GM->ScoreWhite : 0;
	Row.score_black = GM ? GM->ScoreBlack : 0;

	const FString PhaseStr = GM ? FString(UwhMatchPhaseName(GM->GetMatchPhase())) : FString(TEXT("Playing"));
	Row.phase = ReplayToUtf8(PhaseStr);

	// Detect teleports / match restarts so playback snaps without smearing.
	if (bHasLastRecordedPuck)
	{
		const double PuckDistSq = FVector::DistSquared(LastRecordedPuckLoc, PuckLoc);
		if (PuckDistSq > UwhReplay::kTeleportThresholdCm * UwhReplay::kTeleportThresholdCm
			|| (PhaseStr == TEXT("Ready") && !LastRecordedPhase.IsEmpty() && LastRecordedPhase != TEXT("Ready")))
		{
			Row.discontinuity = true;
		}
	}
	LastRecordedPhase = PhaseStr;
	LastRecordedPuckLoc = PuckLoc;
	bHasLastRecordedPuck = true;

	const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World);
	const bool bHasPlay = Playbook && (Playbook->HasPlay(EUwhTeam::White) || Playbook->HasPlay(EUwhTeam::Black));
	if (bHasPlay)
	{
		Row.play_phase_white = Playbook->HasPlay(EUwhTeam::White) ? ReplayToUtf8(Playbook->GetPhaseId(EUwhTeam::White)) : "";
		Row.play_phase_black = Playbook->HasPlay(EUwhTeam::Black) ? ReplayToUtf8(Playbook->GetPhaseId(EUwhTeam::Black)) : "";
	}

	Row.pawns.reserve(16);
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Pawn = *It;
		if (!IsValid(Pawn) || Pawn->bSpectator) { continue; }
		const UBreathComponent* Breath = Pawn->GetBreath();
		if (!Breath) { continue; }

		const FVector Loc = Pawn->GetActorLocation();
		const FRotator Rot = Pawn->GetActorRotation();
		UwhReplay::PawnSample P;
		P.name = ReplayToUtf8(ReplayPawnName(Pawn));
		P.team = Pawn->bReferee ? "REF" : ReplayToUtf8(FString(UwhTeamName(Pawn->GetTeam())));
		P.ai = Pawn->bAiPawn || Pawn->bReferee;
		P.loc = {Loc.X, Loc.Y, Loc.Z};
		P.swim = static_cast<int32_t>(Pawn->GetSwimState());
		P.breath = static_cast<double>(Breath->GetBreathFraction());
		P.speed = static_cast<double>(Pawn->GetVelocity().Size());
		P.carry = Pawn->CarriedPuck.IsValid();
		P.blade = static_cast<double>(FVector::Dist(Pawn->GetStickPoint(), PuckLoc));

		P.has_yaw = true;
		P.yaw = static_cast<double>(FRotator::NormalizeAxis(Rot.Yaw));
		P.has_tilt = true;
		P.tilt = static_cast<double>(Pawn->GetCurrentTilt());
		P.dive_flags = Pawn->GetReplayDiveFlags();
		P.anim_flags = Pawn->GetReplayAnimFlags();
		P.reach = static_cast<double>(Pawn->GetReplayStickReachWeight());
		P.has_signal = true;
		P.signal = static_cast<int32_t>(Pawn->GetSignal());

		if (Pawn->bReferee)
		{
			if (const ASnorkelerRefereeController* RefBrain = Cast<ASnorkelerRefereeController>(Pawn->GetController()))
			{
				P.state = ReplayToUtf8(RefBrain->GetRefStateName());
				P.detail = ReplayToUtf8(RefBrain->GetRefDetail());
				P.pos = ReplayToUtf8(RefBrain->GetRoleName());
			}
		}
		else if (const ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Pawn->GetController()))
		{
			P.state = ReplayToUtf8(Brain->GetAiStateName());
			P.detail = ReplayToUtf8(Brain->GetAiDetail());
			P.pos = ReplayToUtf8(Brain->GetPositionName());
		}

		Row.pawns.push_back(std::move(P));
	}

	// Ensure any late-spawned swimmers appear in the roster.
	if (Row.pawns.size() > RecordRoster.size())
	{
		CaptureRoster(World);
	}

	if (!RecordRing.empty())
	{
		const size_t Cap = RecordRing.size();
		const size_t WriteIdx = (RecordRingHead + RecordRingCount) % Cap;
		if (RecordRingCount == Cap)
		{
			RecordRingHead = (RecordRingHead + 1) % Cap;
		}
		else
		{
			++RecordRingCount;
		}
		RecordRing[WriteIdx] = std::move(Row);
	}

	const double SampleUs = (FPlatformTime::Seconds() - TStart) * 1e6;
	++RecordStats.SamplesRecorded;
	RecordStats.TotalSampleUs += SampleUs;
	if (SampleUs > RecordStats.MaxSampleUs) { RecordStats.MaxSampleUs = SampleUs; }
	RecordStats.EstimatedMemoryBytes = RecordRingCount * (sizeof(UwhReplay::ReplayRow) + 15 * sizeof(UwhReplay::PawnSample));
}

bool UUwhReplaySubsystem::StopAndSaveRecording(FString* OutSavedFilename, const FString& ExcludeFromPrune)
{
	if (!bRecordingActive) { return false; }
	bRecordingActive = false;

	if (RecordRingCount < 2)
	{
		RecordRing.clear();
		RecordRingCount = 0;
		RecordRingHead = 0;
		return false;
	}

	UwhReplay::ReplayData Data;
	Data.header = RecordHeader;
	Data.roster = RecordRoster;
	Data.rows.reserve(RecordRingCount);
	const size_t Cap = RecordRing.size();
	for (size_t i = 0; i < RecordRingCount; ++i)
	{
		Data.rows.push_back(std::move(RecordRing[(RecordRingHead + i) % Cap]));
	}
	RecordRing.clear();
	RecordRingCount = 0;
	RecordRingHead = 0;

	// Normalize t to start at 0 if the ring buffer wrapped.
	const double T0 = Data.rows.front().t;
	if (T0 > 0.0)
	{
		for (auto& R : Data.rows) { R.t = FMath::Max(0.0, R.t - T0); }
	}
	Data.header.duration = FMath::Max(0.0, Data.rows.back().t - Data.rows.front().t);
	Data.header.score_white = Data.rows.back().score_white;
	Data.header.score_black = Data.rows.back().score_black;
	UwhReplay::DeriveEventsFromRows(Data.rows, Data.events);

	const FString Dir = GetReplaysDirectory();
	IFileManager::Get().MakeDirectory(*Dir, true);

	const FDateTime Utc = FDateTime::UtcNow();
	const FString SafeSetup = FPaths::MakeValidFileName(ReplayFromUtf8(Data.header.setup), TEXT('_'));
	const FString BaseName = FString::Printf(TEXT("%s%04d%02d%02d_%02d%02d%02d_%s.json"),
		ANSI_TO_TCHAR(UwhReplay::kOwnedFilePrefix),
		Utc.GetYear(), Utc.GetMonth(), Utc.GetDay(),
		Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond(),
		SafeSetup.IsEmpty() ? TEXT("match") : *SafeSetup);

	const std::string BaseUtf8 = ReplayToUtf8(BaseName);
	if (!UwhReplay::IsOwnedReplayFilename(BaseUtf8))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Replay] Generated filename failed safety check: %s"), *BaseName);
		return false;
	}

	const FString FinalPath = FPaths::Combine(Dir, BaseName);
	const FString TmpPath = FinalPath + TEXT(".tmp");
	const std::string JsonUtf8 = UwhReplay::SerializeReplayJson(Data);

	const bool bWrote = FFileHelper::SaveArrayToFile(
		TArrayView<const uint8>(reinterpret_cast<const uint8*>(JsonUtf8.data()), static_cast<int32>(JsonUtf8.size())),
		*TmpPath);
	if (!bWrote || !IFileManager::Get().Move(*FinalPath, *TmpPath, true, true))
	{
		IFileManager::Get().Delete(*TmpPath, false, true, true);
		UE_LOG(LogSnorkeler, Warning, TEXT("[Replay] Failed to save replay file %s"), *BaseName);
		return false;
	}

	PruneOwnedReplays(ExcludeFromPrune);

	LastMatchReplay.bValid = true;
	LastMatchReplay.Filename = BaseName;
	LastMatchReplay.Setup = ReplayFromUtf8(Data.header.setup);
	LastMatchReplay.ScoreWhite = Data.header.score_white;
	LastMatchReplay.ScoreBlack = Data.header.score_black;
	LastMatchReplay.Duration = Data.header.duration;

	if (OutSavedFilename) { *OutSavedFilename = BaseName; }

	const double AvgUs = (RecordStats.SamplesRecorded > 0) ? (RecordStats.TotalSampleUs / RecordStats.SamplesRecorded) : 0.0;
	UE_LOG(LogSnorkeler, Log, TEXT("[Replay] Saved %s (%d rows, %.1f s, %d bytes, avg_sample=%.1f us, max=%.1f us)"),
		*BaseName, static_cast<int32>(Data.rows.size()), Data.header.duration,
		static_cast<int32>(JsonUtf8.size()), AvgUs, RecordStats.MaxSampleUs);
	return true;
}

void UUwhReplaySubsystem::DiscardRecording()
{
	bRecordingActive = false;
	RecordRing.clear();
	RecordRingCount = 0;
	RecordRingHead = 0;
}

// ---------------------------------------------------------------------------
// Disk listing, pruning & safe deletion
// ---------------------------------------------------------------------------
void UUwhReplaySubsystem::PruneOwnedReplays(const FString& ExcludeFilename)
{
	const FString Dir = GetReplaysDirectory();
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(Dir, TEXT("*.json")), true, false);

	std::vector<UwhReplay::ReplayFileEntry> Entries;
	Entries.reserve(Found.Num());
	for (const FString& Name : Found)
	{
		if (!ExcludeFilename.IsEmpty() && Name.Equals(ExcludeFilename, ESearchCase::IgnoreCase)) { continue; }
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

		TArray<uint8> Bytes;
		if (FFileHelper::LoadFileToArray(Bytes, *FullPath) && Bytes.Num() > 0)
		{
			std::string Text(reinterpret_cast<const char*>(Bytes.GetData()), static_cast<size_t>(Bytes.Num()));
			UwhReplay::ReplayData Parsed;
			std::string Err;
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
		Out.Add(MoveTemp(Entry));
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

	UwhReplay::SampledFrame First;
	if (UwhReplay::SampleReplayAt(PlaybackData, PlaybackTime, First))
	{
		ApplySampledFrame(World, First, 0.f);
	}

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
		if (Roster->has_cap && !Swimmer->bReferee)
		{
			Swimmer->CapTint = FLinearColor(
				static_cast<float>(Roster->cap_r),
				static_cast<float>(Roster->cap_g),
				static_cast<float>(Roster->cap_b), 1.f);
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

void UUwhReplaySubsystem::ApplySampledFrame(UWorld* World, const UwhReplay::SampledFrame& Frame, float VisualDeltaSeconds)
{
	CurrentFrame = Frame;

	APuckActor* Puck = ReplayFindPuck(World);
	ASnorkelerCharacter* CarrierActor = nullptr;

	// Track which replay actors are present in this frame.
	TSet<FString> PresentNames;
	PresentNames.Reserve(static_cast<int32>(Frame.pawns.size()));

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
			Sig,
			P.carry ? Puck : nullptr,
			P.snapped || Frame.snapped,
			VisualDeltaSeconds);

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
	PlaybackTime = FMath::Clamp(TimeSec, GetPlaybackStartTime(), GetPlaybackEndTime());
	if (UWorld* World = GetWorld())
	{
		UwhReplay::SampledFrame Frame;
		if (UwhReplay::SampleReplayAt(PlaybackData, PlaybackTime, Frame))
		{
			ApplySampledFrame(World, Frame, 0.f);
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
