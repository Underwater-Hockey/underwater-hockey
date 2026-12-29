// Underwater Hockey - the chief (deck) referee's station and the two underwater signals.
// Design contract: docs/signals.md.
//
// A referees' table on the south deck at the middle of the pitch, a folding chair beside it, and a
// seated deck referee built from engine primitives (same idiom as the swimmers: no .uassets). The
// station sounds the start / stop signal in whichever mode USnorkelerSettings says:
//   - Buzzer: an underwater speaker hung off the wall, cabled to a yellow control box on the table;
//     the referee presses its red button with the left hand for every blast.
//   - Pipe:   a 5 ft (152.4 cm) steel pipe clamped to the coping, standing half in the water; the
//     referee strikes it with a 12 in (30.5 cm) pipe held in the right hand, once to start play and
//     a rapid series to stop it.
// Both sounds are synthesised at runtime (UwhSignalSynth) and heard the way a swimmer would hear
// them: full and non-directional with the camera under water, and above it the buzzer muffled and
// faint while the pipe rings out in the air from where it stands.
//
// Presentation only: nothing in the match rules waits on the station, the game mode just asks it to
// sound (ASnorkelerGameMode::EnterReady / OnBuzzer / ScoreGoal). It is not spawned under -nullrhi,
// so the headless sim batches are untouched.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "UwhTypes.h"
#include "UwhDeckRefereeStation.generated.h"

class UAudioComponent;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS()
class POOLSNORKELER_API AUwhDeckRefereeStation : public AActor
{
	GENERATED_BODY()

public:
	AUwhDeckRefereeStation();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	// ---- api ------------------------------------------------------------------
	/** Sound InKind in the current settings mode, DelaySeconds of game time from now (the station's
	    clock stops while the game is paused). A request for the same kind that lands within
	    DedupeWindow of one already pending, or while that one is still sounding, is ignored - so
	    EnterReady can schedule the start for the buzzer moment and OnBuzzer can ask again without a
	    double signal. Anything else replaces the pending / playing signal. bInPreview (the settings
	    menu's test rows, the TestSignal console command) also plays while the game is paused. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Signal")
	void RequestSignal(EUwhSignalKind InKind, float DelaySeconds = 0.f, bool bInPreview = false);

	/** A signal is scheduled or sounding. */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") bool IsSignalPending() const { return bHasSignal; }
	/** The mode the station is dressed for right now (the settings value, applied every tick). */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") EUwhSignalMode GetShownMode() const { return ShownMode; }

	/** Caption for the HUD while a signal is sounding ("UNDERWATER BUZZER  -  STOP PLAY"), plus a 0..1
	    pulse that peaks on every blast / strike. False when nothing is sounding. */
	bool GetCaption(FString& OutText, float& OutPulse) const;

	/** Water surface height in the station's own space (deck top is Z 0). Moves the pipe, clamp and
	    speaker; the game mode sets it off the pool actor before FinishSpawning. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Signal") void SetWaterSurfaceZ(float LocalZ);

	/** Re-render the four cached signal sounds after editing the timing tunables in PIE. */
	UFUNCTION(CallInEditor, Category = "UWH|Signal") void RebuildSignalSounds();

	// ---- timing (seconds) --------------------------------------------------------
	/** Buzzer: one long blast starts play. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Buzzer") float BuzzerStartBlastSeconds = 1.0f;
	/** Buzzer: a series of short blasts stops play. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Buzzer") int32 BuzzerStopBlasts = 3;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Buzzer") float BuzzerStopBlastSeconds = 0.30f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Buzzer") float BuzzerStopGapSeconds = 0.18f;
	/** Pipe: strikes that start play (one clean hit). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Pipe") int32 PipeStartStrikes = 1;
	/** Pipe: strikes that stop play (hammered quickly). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Pipe") int32 PipeStopStrikes = 6;
	/** Seconds between strikes in a series. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Pipe") float PipeStrikeInterval = 0.20f;
	/** The referee lifts the striker (or brings a hand over the button) this long before the first hit. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") float RaiseLeadSeconds = 0.8f;
	/** See RequestSignal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") float DedupeWindow = 0.3f;

	// ---- mix ------------------------------------------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Mix") float BuzzerVolume = 0.9f;
	/** How much of the buzzer reaches a listener whose camera is above the water (it is a speaker in
	    the water - from the deck you barely hear it). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Mix") float BuzzerAirFraction = 0.18f;
	/** Low-pass on the buzzer heard from above the water, Hz. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Mix") float BuzzerAirLowPassHz = 900.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Mix") float PipeVolume = 1.0f;
	/** Above the water the pipe is heard spatialised from the pipe; it fades to zero over this, cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal|Mix") float PipeAirFalloff = 6000.f;

protected:
	// ---- geometry -----------------------------------------------------------------
	/** Material slot of a part, resolved to a dynamic instance at BeginPlay. */
	enum class EPartColor : uint8 { Skin, Shirt, Shorts, Shoe, Cap, Dark, ChairSeat, ChairFrame, TableTop,
		PipeSteel, StrikerSteel, BuzzerBox, Button, Cable, Speaker, Grille, Count };

	UStaticMeshComponent* MakePart(const TCHAR* Name, UStaticMesh* Mesh, EPartColor Color, USceneComponent* Parent,
		const FVector& Loc, const FRotator& Rot, const FVector& Size);
	/** A cylinder (or a box, for bBox) stretched between two points, in the parent's space. */
	static void PlaceSegment(UStaticMeshComponent* Part, const FVector& A, const FVector& B, float Width, float Depth, bool bBox);
	void ApplyMaterials();
	void ApplyModeVisibility(EUwhSignalMode InMode);
	void LayoutWaterParts();

	/** Two-bone arm from Shoulder toward Wrist; the elbow bends toward Pole, the hand box points along
	    HandDir. Returns the wrist actually reached (short of Wrist when it is out of reach). */
	FVector PoseArm(const FVector& Shoulder, const FVector& Wrist, const FVector& Pole,
		UStaticMeshComponent* Upper, UStaticMeshComponent* Fore, UStaticMeshComponent* Hand, const FVector& HandDir);
	void BuildGeneratedReferee();
	void SkinSeatedReferee(const FVector& RightElbow, const FVector& RightWrist, const FVector& LeftElbow, const FVector& LeftWrist);
	void UpdateReferee(float DeltaSeconds);
	void UpdateMix(float DeltaSeconds);

	UPROPERTY(VisibleAnywhere, Category = "UWH|Signal") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Signal") TObjectPtr<USceneComponent> HeadPivot;
	/** Under-water mix: non-directional, full strength with the camera below the surface. */
	UPROPERTY(VisibleAnywhere, Category = "UWH|Signal") TObjectPtr<UAudioComponent> WaterAudio;
	/** Above-water mix: spatialised at the pipe top (pipe mode only). */
	UPROPERTY(VisibleAnywhere, Category = "UWH|Signal") TObjectPtr<UAudioComponent> AirAudio;

	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	/** Parallel to Parts; filled by the constructor on every instance, so it needs no reflection. */
	TArray<EPartColor> PartColors;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> PipeParts;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> BuzzerParts;

	UPROPERTY() TObjectPtr<UStaticMeshComponent> PipeTube;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Striker;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> SpeakerBody;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> SpeakerGrille;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> CableCoping;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> CableDrop;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> RightUpper;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> RightFore;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> RightHand;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> LeftUpper;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> LeftFore;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> LeftHand;
	UPROPERTY() TObjectPtr<USceneComponent> RefBodyRoot;
	UPROPERTY() TObjectPtr<class UProceduralMeshComponent> RefBodyMesh;
	UPROPERTY() TObjectPtr<class UProceduralMeshComponent> RefHeadMesh;
	TSharedPtr<const struct FSnkBodyMesh> RefBodyData;
	bool bRefSkinInitialized = false;
	FVector LastSkinRightElbow = FVector::ZeroVector;
	FVector LastSkinRightWrist = FVector::ZeroVector;
	FVector LastSkinLeftElbow = FVector::ZeroVector;
	FVector LastSkinLeftWrist = FVector::ZeroVector;
	float LastSkinHeadYaw = 0.f;

	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> ColorMaterials;

	/** The puck the referee's head follows. */
	TWeakObjectPtr<AActor> WatchedPuck;

	float WaterSurfaceLocalZ = -10.f;
	EUwhSignalMode ShownMode = EUwhSignalMode::Buzzer;
	bool bModeApplied = false;

	// ---- the signal in progress -----------------------------------------------------
	/** Game-time clock of the station (advances only while unpaused, or while a preview plays). */
	double StationClock = 0.0;
	bool bHasSignal = false;
	bool bStarted = false;
	bool bPreview = false;
	EUwhSignalKind ActiveKind = EUwhSignalKind::Start;
	EUwhSignalMode ActiveMode = EUwhSignalMode::Buzzer;
	double ActiveStartTime = 0.0;
	/** Offsets from ActiveStartTime of every blast / strike, and each blast's length (0 for a strike). */
	TArray<float> HitOffsets;
	TArray<float> HitLengths;
	/** Until the sound has finished (a pipe keeps ringing after the last strike). */
	float ActiveDuration = 0.f;

	/** The blast / strike schedule for InKind in InMode. */
	void BuildPlan(EUwhSignalKind InKind, EUwhSignalMode InMode, TArray<float>& OutOffsets, TArray<float>& OutLengths, float& OutDuration) const;
	void StartPlayback();
	void StopPlayback();
	/** Rendered 16-bit PCM per mode x kind (index Mode * 2 + Kind); empty when the process cannot play audio. */
	TArray<uint8> PcmCache[4];
	float PcmSeconds[4] = { 0.f, 0.f, 0.f, 0.f };

	// ---- animation state ------------------------------------------------------------------
	float Readiness = 0.f;
	float UnderwaterMix = 0.f;
	float HeadYaw = 0.f;
};
