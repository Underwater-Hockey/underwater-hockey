// Underwater Hockey - procedural water sounds for a swimmer (surfacing, diving, swimming underwater).
//
// USnorkelerWaterAudioComponent is a USynthComponent: the sound is synthesised on the audio render
// thread by FSnorkelerWaterDsp (SnorkelerWaterDsp.h), so there are no sound .uassets at all. The
// component itself only POLLS the owning ASnorkelerCharacter on the game thread (swim state, speed,
// kick phase, breath, the camera's underwater blend) and writes a handful of atomics - it never
// changes movement, breath or animation. Two flavours:
//   - local  (the listening player's own pawn): one non-spatialised stereo voice, always running,
//            carrying the surface / underwater beds, kicks, bubbles, splashes and snorkel breathing,
//            plus, under water, the fin strokes and bubbles of the nearest few other swimmers.
//   - remote (bots, referees): a spatialised mono voice that is started only for a dive / surface
//            splash within RemoteMaxDistance of the listener, capped at RemoteMaxVoices world-wide,
//            and stopped again RemoteTailSeconds after its last event.
// Nothing is created under -nullrhi / -nosound (see CanPlayWaterAudio). Design notes: docs/audio.md.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerWaterDsp.h"
#include "SnorkelerWaterAudio.generated.h"

class ASnorkelerCharacter;

UCLASS(ClassGroup = (Snorkeler))
class POOLSNORKELER_API USnorkelerWaterAudioComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	USnorkelerWaterAudioComponent(const FObjectInitializer& ObjectInitializer);

	/** False in headless sims (-nullrhi, -nosound), on a dedicated server, with no audio device, or
	    with `snorkeler.WaterAudio 0` at spawn time. Nothing is created then. */
	static bool CanPlayWaterAudio(const UWorld* InWorld);

	/** Creates, attaches and registers the component on Swimmer (and starts the local voice). Returns
	    null - and creates nothing - when CanPlayWaterAudio says no. */
	static USnorkelerWaterAudioComponent* CreateFor(ASnorkelerCharacter* Swimmer, bool bInLocalSwimmer);

	bool IsLocalSwimmer() const { return bLocalSwimmer; }
	/** True while the synth voice is live (local: from CreateFor on; remote: during a splash). */
	bool IsVoiceRunning() const { return IsActive(); }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	// ---- mix (local) ------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float MasterVolume = 0.9f;
	/** Underwater pressure rumble / flow noise and the surface lapping. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float BedVolume = 1.f;
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float KickVolume = 1.f;
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float BubbleVolume = 1.f;
	/** Dive / surface splashes and the snorkel-clearing blast. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float SplashVolume = 1.f;
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float BreathingVolume = 1.f;
	/** The swimmer's own snorkel breathing is quieter heard from the third-person boom than in the mask. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water") float ThirdPersonBreathingScale = 0.6f;

	// ---- triggers (local) -------------------------------------------------------------------
	/** Kick whooshes need at least this much KickWeight (0..1; the animation's speed ramp). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Triggers") float KickMinWeight = 0.12f;
	/** A surfacing only blasts the snorkel clear after at least this long under (s); a quick bob does not flood it. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Triggers") float SnorkelClearMinSubmerged = 1.0f;
	/** One exhale bubble column per dive once the breath fraction falls below this. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Triggers") float ExhaleBreathFraction = 0.3f;
	/** A move longer than this in one tick is a teleport (goal reset, kickoff): no splash for it (cm). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Triggers") float TeleportDistance = 250.f;

	// ---- remote swimmers --------------------------------------------------------------------
	/** Listener farther than this hears nothing (cm) - and no voice is started. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Remote") float RemoteMaxDistance = 2500.f;
	/** Full volume inside this radius (cm). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Remote") float RemoteInnerRadius = 250.f;
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Remote") float RemoteVolume = 0.8f;
	/** Most remote splash voices playing at once, across every swimmer. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Remote") int32 RemoteMaxVoices = 3;
	/** A remote voice stops this long after its last event (s); covers the longest splash tail. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Remote") float RemoteTailSeconds = 2.0f;

	// ---- other swimmers heard by the player under water ----------------------------------------
	/** Level of other swimmers' fin strokes and bubbles in the player's own voice; 0 turns them off. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") float NearbyVolume = 1.0f;
	/** Full level inside this distance from the player's view point (cm). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") float NearbyRefDistance = 150.f;
	/** Nothing is heard from farther than this (cm). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") float NearbyMaxDistance = 800.f;
	/** Only this many of the nearest swimmers are heard at once. */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") int32 NearbyMaxSwimmers = 3;
	/** Each heard swimmer lets out a few bubbles this often (s, random between the two). */
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") float NearbyBubbleIntervalMin = 2.0f;
	UPROPERTY(EditAnywhere, Category = "Audio|Water|Nearby") float NearbyBubbleIntervalMax = 4.5f;

protected:
	virtual bool Init(int32& InOutSampleRate) override;
	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;

private:
	void UpdateLocal(ASnorkelerCharacter* Swimmer, const USnorkelerMovementComponent* Move, ESwimState State, float DeltaTime);
	/** Local: fin strokes and bubbles of the nearest other swimmers under water. */
	void UpdateNearbySwimmers(const ASnorkelerCharacter* Self, float DeltaTime);
	void PostNearbyEvent(uint32 Kind, float Level, float Pan, float Far);
	/** Remote: the listener gate (distance, voice cap), and starting the voice for the event. */
	bool BeginRemoteEvent();
	void ReleaseRemoteVoice();
	void FireDive(float Strength, bool bEntry);
	void FireSurface(float Strength, float Clear);

	/** Shared with the generator on the audio thread; outlives either side. */
	TSharedPtr<FSnorkelerWaterParams, ESPMode::ThreadSafe> Params;

	bool bLocalSwimmer = true;
	bool bHasPrevState = false;
	bool bHoldsRemoteVoice = false;
	bool bExhaledThisDive = false;
	ESwimState PrevState = ESwimState::None;
	FVector PrevLocation = FVector::ZeroVector;
	float SubmergedTime = 0.f;
	float PrevKickPhase = 0.f;
	float StaleKickPhaseTime = 0.f;
	float OwnKickPhase = 0.f;
	/** The phase the down-stroke detector compared against last tick (animation or fallback). */
	float PrevKickPhaseForBeats = 0.f;
	float BottomStillSmoothed = 0.f;
	double LastRemoteEventTime = 0.0;

	struct FNearbySwimmer
	{
		TWeakObjectPtr<ASnorkelerCharacter> Swimmer;
		float PrevKickPhase = 0.f;
		float BubbleTimer = 0.f;
		bool bHasPhase = false;
	};
	TArray<FNearbySwimmer> NearbySwimmers;
	float NearbyRefreshTimer = 0.f;
};
