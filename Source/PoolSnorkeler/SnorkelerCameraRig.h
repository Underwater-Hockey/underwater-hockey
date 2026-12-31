// Underwater Hockey - the belt-driven broadcast camera rig the player operates in the CAMERA RIG game
// setup (docs/camera_rig.md).
//
// The real thing: a camera sealed in a plexiglass sphere, hung from one strand of a belt loop that runs
// the length of the pool along the officials' (south) side wall, tethered to both end walls, at about
// half the pool's depth. A motor drives the belt so the camera travels along the field of play; the
// camera itself pans, tilts and zooms. The player is that operator: the left control drives the belt
// (a 2 s ramp to 1 m/s), the right control pans and tilts, a vertical slider zooms up to 3x, and AUTO
// hands the whole rig to a tracker that keeps the puck centred in frame.
//
// The pawn is possessed by ASnorkelerPlayerController while the setup runs; the human's swimmer is
// parked as a hidden spectator meanwhile (ASnorkelerGameMode::EnterCameraRig / LeaveCameraRig). Every
// number here is in cm / degrees / seconds like the rest of the project; the operator-facing readouts
// (metres) are the HUD's business.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "InputActionValue.h"
#include "SnorkelerCameraRig.generated.h"

class UCameraComponent;
class UStaticMeshComponent;
class USceneComponent;
class UAudioComponent;
class UInputAction;
class UInputMappingContext;
class UMaterialInterface;
class USoundBase;
class APuckActor;

/** Everything the HUD draws about the rig, read once per frame through GetStatus(). */
USTRUCT(BlueprintType)
struct FSnorkelerRigStatus
{
	GENERATED_BODY()

	/** Carriage position along the belt (world X, cm) and the travel it is clamped to. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float BeltX = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float BeltMinX = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float BeltMaxX = 0.f;
	/** Signed belt speed (cm/s, +X positive) and the motor's top speed. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float BeltVelocity = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float BeltMaxSpeed = 100.f;
	/** Pan in degrees from straight across the pool (+Y, north): positive = right in the picture, which
	    is toward -X (west) for a camera on the south wall. Tilt: positive = up. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float PanDegrees = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float TiltDegrees = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float PanLimitDegrees = 120.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float TiltMinDegrees = -60.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float TiltMaxDegrees = 30.f;
	/** Optical zoom 1..MaxZoom and the horizontal field of view it produces (degrees). */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float Zoom = 1.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float MaxZoom = 3.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float FieldOfView = 70.f;
	/** AUTO is on: the tracker drives belt, pan, tilt and zoom. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") bool bAutoTracking = false;
	/** AUTO has a puck to follow (false = no puck found; the rig holds still). */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") bool bPuckTracked = false;
	/** World location of the lens and the unit direction it looks along. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") FVector Location = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") FVector AimDirection = FVector(0.0, 1.0, 0.0);
	/** Pool interior length (X 0..PoolLengthX) and the court's goal-line X values, for the position strip. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float PoolMinX = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float PoolLengthX = 5000.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float CourtMinX = 1250.f;
	UPROPERTY(BlueprintReadOnly, Category = "Rig") float CourtMaxX = 3750.f;
	/** Where the puck is (world), valid only when bPuckTracked. */
	UPROPERTY(BlueprintReadOnly, Category = "Rig") FVector PuckLocation = FVector::ZeroVector;
};

/**
 * The belt camera rig pawn. Built entirely in C++ from engine primitives (no .uassets): the belt
 * strands and end pulleys along the south wall, the carriage on the far strand, the plexiglass sphere
 * and the pan/tilt head inside it with UCameraComponent RigCamera at the front of the lens.
 *
 * Input: like ASnorkelerCharacter, the Enhanced Input actions and mapping context are created at
 * runtime in BuildInputAssets() and bound in SetupPlayerInputComponent(). The controller's touch
 * scheme injects into the same actions through the Get*Action() getters (belt + pan/tilt), and calls
 * SetZoom / SetAutoTracking directly for the slider and the AUTO button.
 *   - RigMoveAction  Axis2D: A / D, Gamepad_Left2D (X drives the belt; Y is ignored). Stick RIGHT
 *                    moves the rig to the right of the picture when it looks straight across the pool
 *                    (i.e. toward -X, west), like a jog control with a fixed sense.
 *   - RigLookAction  Axis2D: Mouse2D, Gamepad_Right2D - a pan/tilt DELTA per frame with exactly the
 *                    swimmer's look sign conventions (read ASnorkelerCharacter::Input_Look and
 *                    BuildInputAssets), scaled by 1 / Zoom so a zoomed picture moves at the same
 *                    apparent rate.
 *   - RigZoomAction  Axis1D: E (+1) / Q (-1), Gamepad_RightTrigger (+) /
 *                    Gamepad_LeftTrigger (-): a zoom RATE of ZoomPerSecond at full deflection.
 *   - RigAutoAction  Boolean (Started only): SpaceBar, Gamepad_FaceButton_Bottom - toggles AUTO.
 * Any belt, pan/tilt or zoom input past a small threshold switches AUTO off (cruise-control style).
 *
 * Belt motor: velocity ramps toward Axis * BeltMaxSpeed at BeltMaxSpeed / BeltAccelSeconds per second
 * (the same ramp down), and the carriage is clamped to [BeltMinX, BeltMaxX] with the velocity zeroed
 * at a stop. Zoom: FOV = 2 * atan(tan(BaseFov / 2) / Zoom). AUTO: the target is the puck led by
 * AutoLeadSeconds of its velocity; the belt is driven to put the carriage level with it (a proportional
 * axis over AutoBeltSlowdownDistance with an AutoBeltDeadBand), pan and tilt slew toward the solved
 * aim at AutoSlewDegreesPerSecond (smoothed), and the zoom follows clamp(distance / AutoZoomDistance,
 * 1, MaxZoom). The maths lives in the static Step* / Solve* functions so tests can pin it down.
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerCameraRigPawn : public APawn
{
	GENERATED_BODY()
public:
	ASnorkelerCameraRigPawn();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	/** Updates the court X bounds for the belt strip when the active court size changes. */
	void SetCourtXBounds(float InMinX, float InMaxX) { CourtMinX = InMinX; CourtMaxX = InMaxX; }
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
	virtual void PossessedBy(AController* NewController) override;
	/** Drops the rig's mapping context off the local player, so its keys stop shadowing the swimmer's. */
	virtual void UnPossessed() override;

	// ---- rig geometry (cm) -----------------------------------------------------------------------
	/** Distance of the sphere centre from the south wall (Y = 0 is the wall's inner face). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float RigY = 90.f;
	/** Sphere-centre depth, world Z. Half the pool depth: the surface is at -10 and the floor at -300. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float RigZ = -155.f;
	/** Carriage travel along the belt (world X). The belt itself runs BeltEndMargin further to the pulleys. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float BeltMinX = 150.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float BeltMaxX = 4850.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float BeltEndMargin = 100.f;
	/** Plexiglass sphere diameter and the belt strand spacing (the two strands of the loop). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float SphereDiameter = 32.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Geometry") float BeltStrandSpacing = 12.f;

	// ---- belt motor ------------------------------------------------------------------------------
	/** Top belt speed (cm/s): 1 m/s. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Belt") float BeltMaxSpeed = 100.f;
	/** Seconds from rest to BeltMaxSpeed (and back). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Belt") float BeltAccelSeconds = 2.f;

	// ---- pan / tilt / zoom -----------------------------------------------------------------------
	/** Pan limit either side of straight across (degrees), so the camera never looks into its own wall. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float PanLimitDegrees = 120.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float TiltMinDegrees = -60.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float TiltMaxDegrees = 30.f;
	/** Degrees of pan / tilt per look unit at 1x zoom (a mouse count, a touch drag's reference pixel). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float LookDegreesPerUnit = 1.f;
	/** Horizontal FOV at 1x. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float BaseFieldOfView = 70.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float MaxZoom = 3.f;
	/** Zoom change per second at full RigZoomAction deflection (in x, so 1 = 1x -> 2x in a second). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float ZoomPerSecond = 1.f;
	/** The lens motor: the displayed zoom eases toward the commanded zoom at this rate (1/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float ZoomInterpSpeed = 6.f;
	/** Commanded zoom change per mouse-wheel notch (in x). The wheel has its own action because a notch
	    is one frame of input: fed into the RigZoomAction RATE it zoomed by ZoomPerSecond * one frame,
	    so a notch went half as far at 120 Hz as at 60 Hz. 0.25 is what a notch gave at 60 Hz before. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Head") float WheelZoomPerNotch = 0.25f;

	// ---- AUTO tracking ---------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoLeadSeconds = 0.3f;
	/** The belt slows over this distance from the puck's X and holds inside the dead band. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoBeltSlowdownDistance = 250.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoBeltDeadBand = 30.f;
	/** Pan / tilt slew limit while tracking, and the smoothing on top of it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoSlewDegreesPerSecond = 90.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoAimInterpSpeed = 4.f;
	/** Zoom = clamp(distance to the puck / this, 1, MaxZoom). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoZoomDistance = 600.f;
	/** Manual input past these thresholds cancels AUTO: belt axis, look units per frame, zoom axis. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoCancelMoveAxis = 0.25f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoCancelLookUnits = 2.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rig|Auto") float AutoCancelZoomAxis = 0.25f;

	// ---- assets (soft paths, graceful fallbacks) --------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Rig|Assets") TSoftObjectPtr<UMaterialInterface> UnderwaterPostProcessMaterial;
	UPROPERTY(EditAnywhere, Category = "Rig|Assets") TSoftObjectPtr<USoundBase> UnderwaterAmbienceSound;
	UPROPERTY(EditAnywhere, Category = "Rig|Assets") float UnderwaterAmbienceVolume = 0.9f;

	// ---- api for the controller / HUD ------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Rig") FSnorkelerRigStatus GetStatus() const;
	UFUNCTION(BlueprintPure, Category = "Rig") bool IsAutoTracking() const { return bAutoTracking; }
	UFUNCTION(BlueprintCallable, Category = "Rig") void SetAutoTracking(bool bOn);
	UFUNCTION(BlueprintCallable, Category = "Rig") void ToggleAutoTracking() { SetAutoTracking(!bAutoTracking); }
	/** Absolute zoom (the touch slider): clamped to 1..MaxZoom; cancels AUTO. */
	UFUNCTION(BlueprintCallable, Category = "Rig") void SetZoom(float NewZoom);
	UFUNCTION(BlueprintPure, Category = "Rig") float GetZoom() const { return ZoomTarget; }
	/** Put the carriage somewhere along the belt at once (match start), aim straight across, zoom 1x. */
	UFUNCTION(BlueprintCallable, Category = "Rig") void ResetRig(float StartX);
	/** Re-sync belt travel bounds, Y wall offset and court markers from the active GameMode geometry. */
	void SyncPoolAndCourtFromGameMode();

	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetMoveAction() const { return RigMoveAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetLookAction() const { return RigLookAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetZoomAction() const { return RigZoomAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetAutoAction() const { return RigAutoAction; }

	// ---- the maths, pure and static so tests can pin it down (SnorkelerCameraRigTests.cpp) --------
	/** One motor step: Velocity ramps toward Axis * MaxSpeed by at most MaxSpeed / AccelSeconds * Dt. */
	static float StepBeltVelocity(float Velocity, float Axis, float MaxSpeed, float AccelSeconds, float Dt);
	/** One carriage step: X += Velocity * Dt, clamped to [MinX, MaxX]; at a stop Velocity is zeroed. */
	static float StepBeltPosition(float X, float& Velocity, float MinX, float MaxX, float Dt);
	/** FOV (degrees) for a zoom factor over BaseFov. */
	static float ZoomToFieldOfView(float Zoom, float BaseFov);
	/** Pan (degrees, + = right in the picture = toward -X) and tilt (+ = up) that point a lens at
	    RigLocation toward Target. Pan 0 is +Y. */
	static void SolveAim(const FVector& RigLocation, const FVector& Target, float& OutPanDegrees, float& OutTiltDegrees);
	/** World unit direction for a pan / tilt pair (the inverse of SolveAim). */
	static FVector AimDirectionFor(float PanDegrees, float TiltDegrees);
	/** Belt axis (-1..1, in RigMoveAction's sense: + = toward -X) that drives the carriage at X level
	    with TargetX: proportional over SlowdownDistance, zero inside DeadBand. */
	static float AutoBeltAxis(float X, float TargetX, float SlowdownDistance, float DeadBand);
	/** The point AUTO frames: the puck led by LeadSeconds of its velocity. */
	static FVector AutoTargetPoint(const FVector& PuckLocation, const FVector& PuckVelocity, float LeadSeconds);
	/** Zoom AUTO asks for at a given lens-to-puck distance. */
	static float AutoZoomFor(float Distance, float ZoomDistance, float MaxZoom);

protected:
	// ---- components ------------------------------------------------------------------------------
	/** Root, world-positioned every tick at (BeltX, RigY, RigZ). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Rig") TObjectPtr<USceneComponent> Carriage;
	/** World-static parent of the belt strands, pulleys and wall brackets: absolute transform, kept at
	    the world origin by ApplyTransforms so only the carriage and what hangs from it travel. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Rig") TObjectPtr<USceneComponent> BeltRoot;
	/** The pan/tilt head inside the sphere; RigCamera hangs off it. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Rig") TObjectPtr<USceneComponent> PanTiltHead;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Rig") TObjectPtr<UCameraComponent> RigCamera;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Audio") TObjectPtr<UAudioComponent> Ambience;
	/** Presentation only (built in BeginPlay when FApp::CanEverRender()): belt strands, pulleys, wall
	    brackets, the carriage block and hanger, the sphere, the camera body and lens. */
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> DressingParts;

	// ---- input -----------------------------------------------------------------------------------
	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> RigMappingContext;
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigMoveAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigLookAction;
	/** Gamepad_Right2D only: a deflection (a rate), so the AUTO takeover test reads the stick itself and
	    only the pan / tilt is scaled by the frame time (see Input_StickLook). */
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigStickLookAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigZoomAction;
	/** MouseWheelAxis only: a per-notch step, not a rate (see WheelZoomPerNotch). */
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigWheelZoomAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> RigAutoAction;
	void BuildInputAssets();
	void Input_Move(const FInputActionValue& Value);
	void Input_Look(const FInputActionValue& Value);
	void Input_StickLook(const FInputActionValue& Value);
	/** Pan / tilt by look units (mouse counts, or stick deflection x 60 x frame time), divided by the zoom. */
	void ApplyLook(const FVector2D& Units);
	void Input_Zoom(const FInputActionValue& Value);
	void Input_WheelZoom(const FInputActionValue& Value);
	void Input_AutoStarted(const FInputActionValue& Value);

	// ---- state -----------------------------------------------------------------------------------
	float BeltX = 2500.f;
	float BeltVelocity = 0.f;
	/** Belt axis commanded this frame (input or AUTO); consumed by Tick. */
	float PendingBeltAxis = 0.f;
	float PanDegrees = 0.f;
	float TiltDegrees = 0.f;
	/** Commanded and displayed zoom (the lens motor eases Zoom toward ZoomTarget). */
	float ZoomTarget = 1.f;
	float Zoom = 1.f;
	float PendingZoomAxis = 0.f;
	bool bAutoTracking = false;
	bool bPuckTracked = false;
	TWeakObjectPtr<APuckActor> TrackedPuck;
	/** Last frame's puck location (velocity estimate) and whether it is valid yet. */
	FVector LastPuckLocation = FVector::ZeroVector;
	FVector PuckVelocity = FVector::ZeroVector;
	bool bHavePuckHistory = false;
	/** Pool / court numbers read off the game mode at BeginPlay (defaults match the shipped level). */
	float PoolMinX = 0.f;
	float PoolMinY = 0.f;
	float PoolLengthX = 5000.f;
	float CourtMinX = 1250.f;
	float CourtMaxX = 3750.f;

	void BuildDressing();
	void ConfigureCameraPostProcess();
	void UpdateAutoTracking(float DeltaSeconds);
	void ApplyTransforms();
	APuckActor* FindPuck();
	/** Refresh the cached puck, its location and velocity estimate for this frame (AUTO and the HUD dot). */
	void UpdatePuckTracking(float DeltaSeconds);
	/** Sphere centre in world space: the point the head pivots about and SolveAim's RigLocation. */
	FVector GetPivotLocation() const;
};
