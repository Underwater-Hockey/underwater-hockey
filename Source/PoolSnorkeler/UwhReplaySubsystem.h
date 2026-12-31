// Underwater Hockey - match and simulation replay recorder & playback subsystem.
//
// Owns both halves of Issue #18 (Part 1, docs/replays.md):
//   - Recording: read-only 10 Hz sampling of live matches, bot / camera-rig matches and coach runs
//     into a fixed-size ring buffer, flushed atomically to Saved/Replays/uwh_replay_*.json with
//     platform-bounded retention (10 on PC, 5 on phones). Never mutates gameplay or RNG.
//   - Playback: loads any v1 replay or legacy docs/sim_harness.md run file through the engine-free
//     UwhReplay parser, disables AI / physics / referees / scoring / stats, spawns passive visual
//     swimmers driven by the interpolated state (full body, stick, puck and referee signal animation),
//     and exposes the same play / pause / step / speed / seek / jump-to-event controls that the
//     coach camera and HUD already use.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UwhReplay.h"
#include "UwhTypes.h"
#include "SnorkelerVenue.h"
#include "UwhReplaySubsystem.generated.h"

class ASnorkelerCharacter;
class APuckActor;

/** One saved replay file in Saved/Replays/, for the REPLAYS menu list. */
struct FUwhReplayListEntry
{
	FString Filename;
	FString Name;
	FString Date;
	FString Mode;
	FString Setup;
	FString Venue;
	int32 ScoreWhite = 0;
	int32 ScoreBlack = 0;
	double Duration = 0.0;
	int32 FormatVersion = 0;
	int64 MTimeEpoch = 0;
	bool bOwned = false;
	bool bValid = false;
	bool bTruncated = false;
	int32 DroppedRows = 0;
	FString Error;
};

/** Last recorded match summary, used for the post-match WATCH REPLAY choice on the home menu. */
struct FUwhLastMatchReplay
{
	bool bValid = false;
	FString Filename;
	FString Setup;
	int32 ScoreWhite = 0;
	int32 ScoreBlack = 0;
	double Duration = 0.0;
};

/** Recording performance & memory telemetry. */
struct FUwhReplayRecordStats
{
	int32 SamplesRecorded = 0;
	double TotalSampleUs = 0.0;
	double MaxSampleUs = 0.0;
	size_t EstimatedMemoryBytes = 0;
};

UCLASS()
class POOLSNORKELER_API UUwhReplaySubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override;
	virtual bool IsTickableWhenPaused() const override { return bPlaybackActive; }

	static UUwhReplaySubsystem* Get(const UWorld* World);
	static FString GetReplaysDirectory();
	static bool IsMobileLimits();
	static size_t GetMaxRecordedRows();
	static size_t GetMaxSavedReplays();

	// ---- Recording ------------------------------------------------------------------------------
	void SetRecordingEnabled(bool bEnabled);
	bool IsRecordingEnabled() const { return bRecordingEnabled; }
	bool IsRecording() const { return bRecordingActive; }

	/** Begin a fresh recording buffer for the current match. No-op during playback or if disabled. */
	void StartRecording(const FString& ModeName, const FString& SetupName);
	/** Flush the current recording buffer to Saved/Replays/ on a background task (or synchronously
	    if bSynchronous is true) and apply retention pruning. */
	bool StopAndSaveRecording(FString* OutSavedFilename = nullptr, const FString& ExcludeFromPrune = FString(), bool bSynchronous = false);
	/** Wait for all in-flight background replay saves to finish (called automatically on quit / level change). */
	static void FlushPendingSaves();
	/** Wait only if Filename is currently being written on a background thread. */
	static void WaitForPendingSave(const FString& Filename);
	/** Stop recording without writing to disk. */
	void DiscardRecording();

	const FUwhReplayRecordStats& GetRecordingStats() const { return RecordStats; }
	double GetLastSaveGameThreadMs() const { return LastSaveGameThreadMs; }
	double GetRecordingElapsedTime() const { return (GetWorld() && bRecordingActive) ? FMath::Max(0.0, GetWorld()->GetTimeSeconds() - RecordStartWorldT) : 0.0; }
	const FUwhLastMatchReplay& GetLastMatchReplay() const { return LastMatchReplay; }
	void ClearLastMatchReplay() { LastMatchReplay = FUwhLastMatchReplay{}; }

	/** Look up a spawned replay actor by roster name (used by scripted appearance & fidelity tests). */
	ASnorkelerCharacter* FindReplayActor(const FString& Name) const;
#if !UE_BUILD_SHIPPING
	void AppendTestSamples(UWorld* World, int32 Count, double StepSeconds = 0.1);
#endif

	// ---- Disk listing & deletion (safe, strictly inside Saved/Replays/) -------------------------
	static TArray<FUwhReplayListEntry> ListSavedReplays();
	static bool DeleteSavedReplay(const FString& Filename, FString& OutError);
	static void PruneOwnedReplays(const FString& ExcludeFilename = FString());

	// ---- Playback -------------------------------------------------------------------------------
	/** Load and start playing a saved replay by bare filename (inside Saved/Replays/) or absolute
	    path (console/test use). Fails cleanly with OutError without tearing down the current match. */
	bool StartReplayFromFile(const FString& FilenameOrPath, bool bAllowAbsolutePath, FString& OutError);
	/** Stop playback, destroy replay actors, restore venue and re-enable normal match mode. */
	void StopReplay();

	bool IsPlaybackActive() const { return bPlaybackActive; }
	bool IsPlaybackPaused() const { return bPlaybackPaused; }
	bool IsPlaybackAtEnd() const;
	void SetPlaybackPaused(bool bPaused);
	void TogglePlaybackPause();
	void StepPlaybackFrame(int32 Direction = 1);
	void SeekPlayback(double TimeSec);
	void RestartPlayback();
	void SetPlaybackSpeed(float NewSpeed);
	void CyclePlaybackSpeed();
	float GetPlaybackSpeed() const { return PlaybackSpeed; }
	/** Jump to the next (Direction >= 0) or previous (Direction < 0) goal or foul event. */
	bool JumpToEvent(int32 Direction = 1, FString* OutEventLabel = nullptr);

	double GetPlaybackTime() const { return PlaybackTime; }
	double GetPlaybackStartTime() const;
	double GetPlaybackEndTime() const;
	double GetPlaybackDuration() const;
	double GetLastSeekMs() const { return LastSeekMs; }
	const FString& GetActiveReplayFilename() const { return ActiveReplayFilename; }
	const FString& GetLegacyNotice() const { return LegacyNotice; }
	const UwhReplay::ReplayData& GetReplayData() const { return PlaybackData; }
	const UwhReplay::SampledFrame& GetCurrentFrame() const { return CurrentFrame; }

	/** Look up the position tag for a spawned replay swimmer (used by the coach HUD overlay). */
	FString GetReplayActorPositionTag(const ASnorkelerCharacter* Swimmer) const;

	/** Measure the largest position (cm) and yaw (deg) discrepancy between live replay actors and
	    the sampled frame right now (for scripted verification). */
	void MeasurePlaybackError(double& OutMaxPosErrCm, double& OutMaxYawErrDeg, double& OutPuckPosErrCm) const;

private:
	/** Compact fixed-size in-memory pawn sample (~32 B) so a full 30-45 min 6v6 match fits in ~9-14 MB RAM. */
	struct FCompactPawnSample
	{
		float X = 0.f, Y = 0.f, Z = 0.f;
		uint16 RosterIdx = 0;
		int16 YawD10 = 0;
		int16 TiltD10 = 0;
		uint16 SpeedInt = 0;
		uint16 KickPhaseDeg = 0;
		int8 BodyRollDeg = 0;
		uint8 Swim = 1;
		uint8 BreathPct = 100;
		uint8 ReachPct = 0;
		uint8 Signal = 0;
		uint8 Carry = 0;
		uint8 DiveFlags = 0;
		uint8 AnimFlags = 0;
	};

	struct FCompactRecordRow
	{
		double T = 0.0;
		float Clock = 0.f;
		float PuckX = 0.f, PuckY = 0.f, PuckZ = 0.f;
		float PuckPitch = 0.f, PuckYaw = 0.f, PuckRoll = 0.f;
		int16 CarrierIdx = -1;
		uint8 Motion = 0;
		uint8 PhaseCode = 0;
		uint8 Discontinuity = 0;
		int16 ScoreWhite = 0;
		int16 ScoreBlack = 0;
		std::vector<FCompactPawnSample> Pawns;
		std::vector<UwhReplay::PuckSubSample> PuckSub;
	};

	void RecordSample(UWorld* World, double ElapsedT);
	void RecordPuckSubSample(UWorld* World, double ElapsedT);
	void CaptureRoster(UWorld* World);
	int32 FindOrCaptureRosterIndex(const ASnorkelerCharacter* Pawn);
	void ApplySampledFrame(UWorld* World, const UwhReplay::SampledFrame& Frame, float VisualDeltaSeconds,
		bool bUploadMesh = true, bool bForceSkin = false);
	void SettlePlaybackAt(UWorld* World, double TargetTime);
	ASnorkelerCharacter* SpawnReplaySwimmer(UWorld* World, const UwhReplay::SampledPawn& Pawn, const UwhReplay::RosterEntry* Roster);
	void DestroyReplayActors();

	// ---- Recording state ------------------------------------------------------------------------
	bool bRecordingEnabled = true;
	bool bRecordingActive = false;
	double RecordStartWorldT = 0.0;
	double NextRecordSampleT = 0.0;
	double NextPuckSubSampleT = 0.0;
	double SampleHz = UwhReplay::kDefaultSampleHz;
	UwhReplay::ReplayHeader RecordHeader;
	std::vector<UwhReplay::RosterEntry> RecordRoster;
	TMap<FString, int32> RecordRosterIndex;
	std::vector<FCompactRecordRow> RecordRing;
	size_t RecordRingHead = 0;
	size_t RecordRingCount = 0;
	size_t RecordDroppedRows = 0;
	size_t LastWrittenRingIdx = 0;
	bool bHasWrittenRingRow = false;
	FString LastRecordedPhase;
	FVector LastRecordedPuckLoc = FVector::ZeroVector;
	FVector LastSubPuckLoc = FVector::ZeroVector;
	bool bHasLastRecordedPuck = false;
	FUwhReplayRecordStats RecordStats;
	double LastSaveGameThreadMs = 0.0;
	FUwhLastMatchReplay LastMatchReplay;

	// ---- Playback state -------------------------------------------------------------------------
	bool bPlaybackActive = false;
	bool bPlaybackPaused = false;
	double PlaybackTime = 0.0;
	double LastSeekMs = 0.0;
	int64 LastSettledSnapRow = -1;
	float PlaybackSpeed = 1.0f;
	FString ActiveReplayFilename;
	FString LegacyNotice;
	UwhReplay::ReplayData PlaybackData;
	UwhReplay::SampledFrame CurrentFrame;

	bool bSavedVenueForRestore = false;
	EUwhVenue VenueBeforeReplay = EUwhVenue::Outdoor;
	bool bSavedCourtForRestore = false;
	EUwhCourtSize CourtBeforeReplay = EUwhCourtSize::Standard;
	EUwhCourtSize PendingCourtBeforeReplay = EUwhCourtSize::Standard;
	EUwhPoolSize PoolBeforeReplay = EUwhPoolSize::Pool50m;
	EUwhPoolSize PendingPoolBeforeReplay = EUwhPoolSize::Pool50m;

	TMap<FString, TWeakObjectPtr<ASnorkelerCharacter>> ReplayActors;
	TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString> ReplayPositionTags;
	TMap<FString, const UwhReplay::RosterEntry*> RosterLookup;
};
