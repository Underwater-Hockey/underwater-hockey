// Underwater Hockey - the coach-mode demonstration camera (docs/coach_mode.md "Part 2 of the runtime:
// showing it to a group", milestone M2).
//
// Why a pawn and not a camera actor: the coach has to DRIVE it (pan, zoom, orbit, switch modes)
// and the project already routes every control - keyboard, gamepad and touch - through Enhanced
// Input on the possessed pawn. Making the camera a pawn means ASnorkelerPlayerController can park
// the human as a spectator (exactly as the headless harness does) and possess this instead, and
// the touch controller can feed the same injected-input path it already uses for the swimmer.
//
// It owns no mesh and no collision: a bare USceneComponent root with a UCameraComponent on it.
// APawn::CalcCamera finds that component (bFindCameraComponentWhenViewTarget), so the view is
// whatever Tick() put the component at - there is no spring arm and no control-rotation coupling.
//
// The four live modes are Overhead (the whiteboard view: straight down with the water plane
// hidden), Follow (a chase view on the puck / carrier), Eye (look through a named position's own
// swimmer, i.e. its existing third-person or mask camera) and Free (a fly camera). Off parks the
// pawn; ASnorkelerPlayerController::SetCoachCamera is what actually hands control back.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "UwhTypes.h"
#include "CoachCameraPawn.generated.h"

class APuckActor;
class ASnorkelerCharacter;
class UCameraComponent;
class UInputAction;
class UInputMappingContext;
class UMaterialInterface;

/** Coach camera modes. Off = parked (the player controller re-possesses the human). */
UENUM(BlueprintType)
enum class ECoachCameraMode : uint8
{
	/** Straight down over the puck (or a pannable point), water plane hidden - the wiki diagram. */
	Overhead,
	/** Chase view behind the carrier (or the puck), looking at the puck. */
	Follow,
	/** Through a chosen position's own swimmer (its existing cameras do the rest). */
	Eye,
	/** Fly camera: WASD in the camera plane, Q/E up and down, right-drag to orbit. */
	Free,
	/** Not in use. */
	Off
};

/**
 * The demo camera. Spawned once, lazily, by ASnorkelerPlayerController::SetCoachCamera.
 *
 * Everything it needs from the world it looks up itself (the puck, the game mode, the swimmers), so
 * it can be spawned at any time and survives a scenario re-stage that respawns every bot.
 */
UCLASS()
class POOLSNORKELER_API ACoachCameraPawn : public APawn
{
	GENERATED_BODY()

public:
	ACoachCameraPawn();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
	/** Takes the coach mapping context back off the local player: it lives on the player subsystem,
	    not on this pawn, and left registered at priority 1 it kept WASD / Tab / the wheel away from
	    the swimmer after Coach.Cam off. */
	virtual void UnPossessed() override;

	// ---- modes --------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetMode(ECoachCameraMode NewMode);
	void SetFreePose(const FVector& Loc, const FRotator& Rot) { FreeRotation = Rot; SetActorLocationAndRotation(Loc, Rot); }
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") ECoachCameraMode GetMode() const { return Mode; }
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") FString GetModeName() const;
	/** "overhead" / "follow" / "eye" / "free" / "off", case-insensitive. False when unrecognised. */
	static bool ModeFromString(const FString& Text, ECoachCameraMode& OutMode);
	static const TCHAR* ModeName(ECoachCameraMode InMode);

	// ---- what the console, the touch controls and the HUD drive -------------
	/** Relative zoom: overhead height, follow distance or a forward nudge in Free, by mode. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void Zoom(float DeltaCm);
	/** Absolute overhead height in cm above the water plane (Coach.Zoom). Clamped. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetOverheadHeight(float Height);
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") float GetOverheadHeight() const { return OverheadHeight; }
	/** Screen-relative pan, in "screen centimetres" (X right, Y up the screen). Turns follow-puck
	    off: a pinned camera has nothing to pan. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void Pan(FVector2D Delta);
	/** A look drag. Overhead drags the picture (so it pans the other way), Follow swings the chase
	    angle round the puck, Free rotates the camera. Ignored in Eye. Units are degrees-ish. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void Orbit(FVector2D Delta);
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetFollowPuck(bool bOn);
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") bool IsFollowPuck() const { return bFollowPuck; }
	/** The focus point Overhead uses when follow-puck is off (world, on the floor plane). */
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") FVector GetFocusPoint() const { return FocusPoint; }
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetFocusPoint(FVector World);
	/** Override overhead yaw (used by the scenario editor to lay the 25 m court horizontally on wide screens). */
	void SetOverheadYawOverride(bool bEnable, float YawDeg = 0.f);
	/** Snap overhead camera immediately to FocusPoint / OverheadHeight without smoothing lag. */
	void SnapOverheadPose();
	/** Block all camera Enhanced Input (used while the scenario editor owns input). */
	void SetInputBlocked(bool bBlocked);

	// ---- eye mode ------------------------------------------------------------
	/** Which POSITION to look through. Stored as a position, not a pawn, so a re-staged scenario
	    (which respawns every bot) re-resolves to whoever plays it now. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetEyePosition(EUwhPosition Position);
	/** "RW", "cb", ... False (and unchanged) when the name is not a position. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") bool SetEyePositionByName(const FString& Name);
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") EUwhPosition GetEyePosition() const { return EyePosition; }
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") FString GetEyePositionName() const;
	/** Step the eye target through the coach team's filled positions (Tab; Step -1 goes back). */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void CycleEyePosition(int32 Step);
	/** The swimmer the eye mode is looking through right now, or null. */
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") ASnorkelerCharacter* GetEyePawn() const;

	// ---- the coach's side ----------------------------------------------------
	/** Whose play is being shown. Overhead points this team's attack direction UP the screen, and
	    Eye / Tab walk this team's roster. Defaults to the game mode's PlayerTeam. */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetCoachTeam(EUwhTeam Team);
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") EUwhTeam GetCoachTeam() const { return CoachTeam; }

	UFUNCTION(BlueprintPure, Category = "Coach|Camera") UCameraComponent* GetCameraComponent() const { return Camera; }

	// ---- tunables ------------------------------------------------------------
	/** Overhead height above the water plane (cm). The Python coach-cam recipe used 900. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OverheadHeight = 900.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OverheadMinHeight = 300.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OverheadMaxHeight = 3500.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OverheadFOV = 95.f;
	/** How fast the overhead focus chases the puck (1/s). High enough to keep up, low enough that a
	    bumped puck does not jolt the whole picture. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OverheadInterpSpeed = 6.f;
	/** Follow-puck true pins the overhead focus to the puck; false uses FocusPoint. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") bool bFollowPuck = true;

	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowDistance = 350.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowHeight = 180.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowMinDistance = 120.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowMaxDistance = 1200.f;
	/** VInterpTo speed for the chase view (1/s). */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowInterpSpeed = 4.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FollowFOV = 90.f;

	/** Free-fly speed (cm/s) and the multiplier while Shift is held. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FreeSpeed = 700.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FreeFastMultiplier = 3.f;
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float FreeFOV = 90.f;
	/** Degrees of rotation per unit of look input (the mouse delta arrives pre-scaled by the engine). */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float OrbitSensitivity = 2.f;
	/** Centimetres of pan per unit of look input, Overhead. Scaled by the height, so a drag moves
	    the same fraction of the screen whatever the zoom. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float PanSensitivity = 1.2f;
	/** Centimetres of height per notch of the mouse wheel. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float ZoomStepCm = 120.f;
	/** Centimetres per second of pan while a movement key is held (Overhead), at the default height. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float PanKeySpeed = 900.f;
	/** Centimetres per second of zoom while Q / E is held outside Free. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float ZoomKeySpeed = 600.f;

	/** The water plane's Z (CLAUDE.md "Conventions": deck 0, surface -10, floor -300). Used as the
	    height datum Overhead measures from and as the underwater test for the post-process. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") float WaterSurfaceZ = -10.f;
	/** Hide the water plane while Overhead is live, so the floor markings and the puck read (the
	    Python recipe in claude_sim._overhead_setup did this by actor label). */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") bool bHideWaterInOverhead = true;
	/** Label / name fragment of the water plane actor(s) to hide. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") FString WaterActorLabel = TEXT("PoolWater");

	/** Same underwater post-process the swimmer's cameras use, so a Follow shot that dips below the
	    surface is tinted. Soft, with a graceful fallback: a missing asset simply means no tint. */
	UPROPERTY(EditAnywhere, Category = "Coach|Camera") TSoftObjectPtr<UMaterialInterface> UnderwaterPostProcessMaterial;

protected:
	// ---- components ----------------------------------------------------------
	UPROPERTY(VisibleAnywhere, Category = "Coach|Camera") TObjectPtr<USceneComponent> SceneRoot;
	UPROPERTY(VisibleAnywhere, Category = "Coach|Camera") TObjectPtr<UCameraComponent> Camera;

	// ---- input (built at runtime, exactly as ASnorkelerCharacter::BuildInputAssets does) -------
	void BuildInputAssets();
	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> MappingContext;
	/** RemoveMappingContext on FromController's local player, if it is a player controller. */
	void RemoveCoachMappingContext(AController* FromController);
	UPROPERTY(Transient) TObjectPtr<UInputAction> MoveAction;      // Axis2D: WASD / arrows
	UPROPERTY(Transient) TObjectPtr<UInputAction> UpDownAction;    // Axis1D: Q / E
	UPROPERTY(Transient) TObjectPtr<UInputAction> LookAction;      // Axis2D: mouse
	UPROPERTY(Transient) TObjectPtr<UInputAction> DragAction;      // Boolean: right mouse held
	UPROPERTY(Transient) TObjectPtr<UInputAction> ZoomAction;      // Axis1D: wheel
	UPROPERTY(Transient) TObjectPtr<UInputAction> FastAction;      // Boolean: shift
	UPROPERTY(Transient) TObjectPtr<UInputAction> FollowAction;    // Boolean: F
	UPROPERTY(Transient) TObjectPtr<UInputAction> CycleAction;     // Boolean: Tab
	UPROPERTY(Transient) TObjectPtr<UInputAction> Mode1Action;     // Boolean: 1 .. 4
	UPROPERTY(Transient) TObjectPtr<UInputAction> Mode2Action;
	UPROPERTY(Transient) TObjectPtr<UInputAction> Mode3Action;
	UPROPERTY(Transient) TObjectPtr<UInputAction> Mode4Action;

	void Input_Move(const struct FInputActionValue& Value);
	void Input_UpDown(const struct FInputActionValue& Value);
	void Input_Look(const struct FInputActionValue& Value);
	void Input_Zoom(const struct FInputActionValue& Value);
	void Input_DragStart();
	void Input_DragEnd();
	void Input_FastStart();
	void Input_FastEnd();
	void Input_ToggleFollow();
	void Input_Cycle();
	void Input_Mode1();
	void Input_Mode2();
	void Input_Mode3();
	void Input_Mode4();

	// ---- per-mode update -----------------------------------------------------
	void TickOverhead(float DeltaSeconds);
	void TickFollow(float DeltaSeconds);
	void TickEye(float DeltaSeconds);
	void TickFree(float DeltaSeconds);
	void UpdateUnderwaterPostProcess();

	/** The puck, cached (it is never destroyed during a session, but a level reload replaces it). */
	APuckActor* FindPuck() const;
	/** The pawn Follow trails: the carrier when there is one, else null (the puck is the fallback). */
	ASnorkelerCharacter* FindFollowSubject() const;
	/** Position -> swimmer for the coach's team, in formation order. Includes the human, which holds
	    the formation's first position (ASnorkelerAIController deals positions by roster index). */
	void GatherCoachTeam(TArray<EUwhPosition>& OutPositions, TArray<ASnorkelerCharacter*>& OutPawns) const;
	/** Keep a focus point inside the court so a pan cannot lose the pitch off screen. */
	FVector ClampToCourt(const FVector& World) const;
	/** Yaw that puts the coach team's attack direction UP the screen (see the derivation in the .cpp). */
	float OverheadYaw() const;

	/** Hide / restore the water plane. Remembers what it changed, so a plane that was already hidden
	    stays hidden when the coach camera leaves Overhead. */
	void ApplyWaterHidden(bool bHide);

	ECoachCameraMode Mode = ECoachCameraMode::Off;
	EUwhTeam CoachTeam = EUwhTeam::White;
	EUwhPosition EyePosition = EUwhPosition::C;
	FVector FocusPoint = FVector(2500.0, 1250.0, -300.0);
	/** Overhead's smoothed focus, so the picture does not jolt when the puck is bumped. */
	FVector SmoothFocus = FVector(2500.0, 1250.0, -300.0);
	bool bHasSmoothFocus = false;
	/** Free mode's own rotation, and the chase yaw Follow orbits by. */
	FRotator FreeRotation = FRotator(-20.f, 0.f, 0.f);
	float FollowYawOffset = 0.f;

	/** This frame's input, consumed by Tick. */
	FVector2D MoveInput = FVector2D::ZeroVector;
	float UpDownInput = 0.f;
	bool bDragHeld = false;
	bool bFastHeld = false;

	/** Mutable so the const lookups (FindPuck, called from Pan and the const helpers) can fill it. */
	mutable TWeakObjectPtr<APuckActor> CachedPuck;
	TWeakObjectPtr<ASnorkelerCharacter> EyePawn;
	/** Water actors this pawn hid, so EndPlay / leaving Overhead can put them back. */
	TArray<TWeakObjectPtr<AActor>> HiddenWaterActors;
	bool bWaterHidden = false;
	/** Set once the post-process blendable has been added (or found missing). */
	bool bPostProcessConfigured = false;
	bool bOverheadYawOverride = false;
	float OverheadYawOverrideDeg = 0.f;
	bool bInputBlocked = false;
};
