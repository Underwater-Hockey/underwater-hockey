// PoolSnorkeler - third-person snorkeler pawn (underwater-hockey player).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "SnorkelerMovementComponent.h"
#include "UwhTypes.h"
#include "BreathComponent.h"
#include "SnorkelerCharacter.generated.h"

class USpringArmComponent;
class UCameraComponent;
class UAudioComponent;
class UInputMappingContext;
class UInputAction;
class USoundBase;
class UMaterialInterface;
class USkeletalMesh;
class UStaticMesh;
class UAnimInstance;
class APuckActor;
struct FInputActionValue;

/** Referee hand signals (CMAS rules 13.1.1 READY, 13.1.2 STOP, 13.1.8 GOAL); see docs/referees.md. */
UENUM(BlueprintType)
enum class ESnorkelerSignal : uint8
{
	None,
	Ready   UMETA(DisplayName = "Ready (one arm up)"),
	Stop    UMETA(DisplayName = "Stop (one arm up, waving)"),
	Goal    UMETA(DisplayName = "Goal (both arms up)"),
};

UCLASS()
class POOLSNORKELER_API ASnorkelerCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ASnorkelerCharacter(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	UFUNCTION(BlueprintPure, Category = "Snorkeler") USnorkelerMovementComponent* GetSnorkelerMovement() const { return SnorkelerMovement; }
	UFUNCTION(BlueprintPure, Category = "Snorkeler") bool IsCameraUnderwater() const { return bCameraUnderwater; }
	UFUNCTION(BlueprintPure, Category = "Snorkeler") ESwimState GetSwimState() const;

	// ---- team --------------------------------------------------------------
	/** Which side this swimmer plays for. The human is White (defends the WEST goal); the AI
	    opponent is Black. Drives the cap / suit / glove colours via ApplyGearMaterials(). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "UWH") EUwhTeam Team = EUwhTeam::White;
	UFUNCTION(BlueprintPure, Category = "UWH") EUwhTeam GetTeam() const { return Team; }
	/** Set the team and re-tint the kit. Safe before or after BeginPlay. */
	UFUNCTION(BlueprintCallable, Category = "UWH") void SetTeam(EUwhTeam NewTeam);

	/** Per-swimmer multiplier on the team cap colour, so several bots in the same kit are tellable
	    apart on the bottom. White (1,1,1) leaves the plain team colour alone; the game mode steps
	    later bots on a side toward grey - Black caps multiply UP from 0.03, White caps DOWN from
	    0.88 (see ASnorkelerGameMode::BotCapTint). Read by ApplyGearMaterials, so set it before
	    SetTeam() or call SetTeam() again afterwards. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Gear|Team") FLinearColor CapTint = FLinearColor::White;

	/** True for the pawn spawned for the AI opponent. Set by ASnorkelerGameMode *before*
	    FinishSpawning, so BeginPlay and Tick can skip everything that only makes sense for the
	    human: the ambience beds, the camera post-process, the boom and the mask view. It is a flag
	    rather than an IsPlayerControlled() test because the human's pawn is not guaranteed to be
	    possessed yet when its BeginPlay runs. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "UWH") bool bAiPawn = false;

	/** True for a pawn that is in the world but NOT in the match: the headless simulation harness
	    (SimHarness.*) parks the human pawn that `-game` always spawns outside the arena with this
	    set, hidden, so bot-vs-bot scenarios have no seventh player. ASnorkelerGameMode::GetTeamPlayers
	    skips spectators (so the AI's rosters, formations and threat scans never see them),
	    ResetPlayerToOwnWall leaves a spectator human where it is, and the sampler does not list
	    them. Default false: nothing changes for a normal match. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") bool bSpectator = false;

	// ---- water referee -------------------------------------------------------
	/** True for the three water referees (docs/referees.md). Set by ASnorkelerGameMode::SpawnReferee
	    before FinishSpawning. A referee is never on a roster (GetTeamPlayers skips it), never steals,
	    only touches the puck while the match phase is PuckReturn, carries it in the hand (see
	    GetStickPoint), wears the referee kit (ApplyRefereeKit) and can hold the hand signals. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "UWH|Referee") bool bReferee = false;
	/** Hold a hand signal for Seconds (None clears it). Drives UpdateSignalPose. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void SetSignal(ESnorkelerSignal Signal, float Seconds);
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") ESnorkelerSignal GetSignal() const { return CurrentSignal; }
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") bool IsSignalling() const { return CurrentSignal != ESnorkelerSignal::None; }
	/** Referee kit colours (CMAS 12.5.2: red cap, bright orange gloves; the vest is our "distinguishable shirt"). */
	UPROPERTY(EditAnywhere, Category = "UWH|Referee") FLinearColor RefereeCapColor = FLinearColor(0.85f, 0.05f, 0.05f);
	UPROPERTY(EditAnywhere, Category = "UWH|Referee") FLinearColor RefereeGloveColor = FLinearColor(1.0f, 0.45f, 0.0f);
	UPROPERTY(EditAnywhere, Category = "UWH|Referee") FLinearColor RefereeVestColor = FLinearColor(1.0f, 0.42f, 0.0f);
	/** How far ahead of the capsule a referee's hand-carried puck rides (cm). */
	UPROPERTY(EditAnywhere, Category = "UWH|Referee") float RefereeCarryOffset = 55.f;

	// ---- auto-pilot (dead-ball restarts) -------------------------------------
	/** While on, the pawn ignores the player's move / stick / dive input and swims itself to Target
	    at the surface (the human "returns to the wall" like the bots after a goal). Look input stays live. */
	UFUNCTION(BlueprintCallable, Category = "UWH") void SetAutoPilot(bool bOn, FVector Target = FVector::ZeroVector);
	UFUNCTION(BlueprintPure, Category = "UWH") bool IsAutoPilot() const { return bAutoPilot; }

	// ---- skills --------------------------------------------------------------
	/** This swimmer's ability profile. ApplySkills() pushes it into the movement / breath components and
	    the puck distances; SetSkills() does both. Bots get theirs from the game mode at spawn. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Skills") FSnorkelerSkills Skills;
	UFUNCTION(BlueprintPure, Category = "UWH|Skills") FSnorkelerSkills GetSkills() const { return Skills; }
	UFUNCTION(BlueprintCallable, Category = "UWH|Skills") void SetSkills(const FSnorkelerSkills& NewSkills);
	/** Re-apply Skills to the components (movement speeds, breath, reach, bump / flick distances). */
	UFUNCTION(BlueprintCallable, Category = "UWH|Skills") void ApplySkills();
	/** The wall Y this swimmer restarts at after a goal (bots spawned along the wall keep their spot). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") float RestartWallY = 1375.f;

	// ---- breath -------------------------------------------------------------
	/** Breath-hold model (drain while the snorkel is under, recovery at the surface). Ticks itself;
	    the pawn never has to drive it, so AI-controlled snorkelers get it for free. */
	UPROPERTY(VisibleAnywhere, Category = "Breath") TObjectPtr<class UBreathComponent> Breath;
	UFUNCTION(BlueprintPure, Category = "Breath") UBreathComponent* GetBreath() const { return Breath; }

	// ---- view mode ----------------------------------------------------------
	/** Tab (or a right-thumbstick press): swap between the third-person boom and the mask FPV.
	    Also an Exec, so it can be driven from the console during validation. */
	UFUNCTION(Exec, BlueprintCallable, Category = "Camera") void ToggleCameraView();
	UFUNCTION(BlueprintCallable, Category = "Camera") void SetFirstPerson(bool bEnable);
	UFUNCTION(BlueprintPure, Category = "Camera") bool IsFirstPerson() const { return bFirstPerson; }

	// ---- puck ---------------------------------------------------------------
	/** Reach from the capsule centre within which a resting puck can be picked up (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck") float ArmReach = 150.f;
	/** How far ahead of the capsule centre the stick holds the puck (cm). Matched to where the
	    procedural stick blade ends up with the arm extended (see SwimStickArmPitch). */
	UPROPERTY(EditAnywhere, Category = "Puck") float StickOffset = 125.f;
	/** Max height of the capsule centre above the floor still counted as "at the bottom" (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck") float BottomBand = 130.f;
	/** Reach measured from the stick blade tip instead of the capsule centre (cm). A puck can be
		picked up if it is within ArmReach of the body OR within BladeReach of the blade. */
	UPROPERTY(EditAnywhere, Category = "Puck") float BladeReach = 45.f;
	/** Safety clamp on how far from the capsule centre GetStickPoint() may ever report (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck") float StickPointMaxRadius = 200.f;
	/** The puck currently being pushed, if any. */
	UPROPERTY(BlueprintReadOnly, Category = "Puck") TWeakObjectPtr<APuckActor> CarriedPuck;

	// ---- bump / flick -------------------------------------------------------
	/** Hold the stick button (LMB / right trigger) at least this long for a flick; a shorter
	    click is a bump. Seconds. */
	UPROPERTY(EditAnywhere, Category = "Puck") float FlickHoldTime = 0.5f;
	/** Extra pitch put on the pusher while a flick is primed, as a wind-up (deg). */
	UPROPERTY(EditAnywhere, Category = "Puck") float FlickWindupPitch = -14.f;
	/** How fast that wind-up blends in and out (1/s). */
	UPROPERTY(EditAnywhere, Category = "Puck") float FlickWindupSpeed = 8.f;

	/** World point in front of the swimmer where the stick meets the floor. */
	UFUNCTION(BlueprintPure, Category = "Puck") FVector GetStickPoint() const;
	UFUNCTION(BlueprintPure, Category = "Puck") bool IsAtPoolBottom() const;
	/** Horizontal push direction of the stick: capsule centre -> blade tip, falling back to the
	    travel direction and then to the actor's forward vector. Always unit length. */
	UFUNCTION(BlueprintPure, Category = "Puck") FVector GetStickPushDirection() const;
	/** True once the stick button has been held past FlickHoldTime with a puck on the stick.
	    Read by ASnorkelerHUD to draw the FLICK marker. */
	UFUNCTION(BlueprintPure, Category = "Puck") bool IsFlickPrimed() const { return bFlickPrimed; }

	// ---- input actions (read by the touch controls) --------------------------
	// The seven Enhanced Input actions are built at runtime by BuildInputAssets() and owned by this
	// pawn (there are no input .uassets). ASnorkelerPlayerController's on-screen touch controls
	// inject into these very objects with InjectInputVectorForAction, so a thumb on the glass goes
	// down exactly the same Input_* handlers as WASD and the gamepad - including the stick button's
	// Started / Triggered / Completed chain, which is what the 0.5 s flick hold is measured from.
	// Null until SetupPlayerInputComponent has run; every caller must cope with that.
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetMoveAction() const { return MoveAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetLookAction() const { return LookAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetDescendAction() const { return DescendAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetAscendAction() const { return AscendAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetSprintAction() const { return SprintAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetToggleViewAction() const { return ToggleViewAction; }
	UFUNCTION(BlueprintPure, Category = "Input") UInputAction* GetStickAction() const { return StickAction; }

	// ---- steal --------------------------------------------------------------
	/** How close the blade tip has to be to a puck carried by somebody ELSE to take it off them.
	    30.48 cm = 12 in. */
	UPROPERTY(EditAnywhere, Category = "Puck") float StealRadius = 30.48f;
	/** Take a puck off another swimmer if one is carrying it within StealRadius of my blade tip.
	    Possession transfers immediately (see APuckActor::TransferTo). Returns true if it worked. */
	UFUNCTION(BlueprintCallable, Category = "Puck") bool TryStealPuck();
	/** True when an opponent is carrying a puck inside StealRadius right now - the HUD prompt. */
	UFUNCTION(BlueprintPure, Category = "Puck") bool CanStealNow() const;
	/** Release the carried puck with a bump (false) or a flick (true) along the stick's push
	    direction. This is exactly what the stick button does on release; the AI calls it too. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void ReleasePuckWithStick(bool bFlickIt);
	/** The same release, but the puck travels `Range` cm (clamped to 30 cm .. the skill's distance
	    for that kind) instead of the skill's full distance: an aimed pass stops AT the receiver
	    rather than three metres past them. Used by ASnorkelerAIController::PassToReceiver. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void ReleasePuckWithStickRange(bool bFlickIt, float Range);

protected:
	// ---- components ---------------------------------------------------------
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera") TObjectPtr<USpringArmComponent> CameraBoom;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera") TObjectPtr<UCameraComponent> FollowCamera;
	/** Mask camera: parented to HeadGear (the skull joint) so it rides the animated head, but its
	    rotation is driven straight from the control rotation each tick - the head-look code clamps
	    the joint to +/-70 / +/-45 and the player must be able to look further than that. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera") TObjectPtr<UCameraComponent> FirstPersonCamera;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Audio")  TObjectPtr<UAudioComponent> SurfaceAmbience;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Audio")  TObjectPtr<UAudioComponent> UnderwaterAmbience;
	UPROPERTY() TObjectPtr<USnorkelerMovementComponent> SnorkelerMovement;

	// ---- procedural body ----------------------------------------------------
	// The whole figure hangs off BodyRoot, which is attached to GetMesh() and yawed +90 so that
	// "body space" is the familiar +X forward / +Y right / +Z up, with the origin at the feet.
	// GetMesh() itself carries the prone tilt (see UpdateMeshPose), so tilting the mesh tilts the
	// whole articulated figure and the head keeps leading along the travel direction.
	// Every joint's rest rotation is identity and every limb hangs along its parent's -Z, so a
	// positive pitch on a joint swings that limb forward (toward body +X).
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> BodyRoot;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointPelvis;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointSpine;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointChest;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointNeck;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointHipL;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointHipR;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointKneeL;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointKneeR;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointShoulderL;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointShoulderR;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointElbowL;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointElbowR;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointHandL;
	UPROPERTY(VisibleAnywhere, Category = "Body") TObjectPtr<USceneComponent> JointHandR;

	// ---- gear roots (these ARE joints of the body: head and the two ankles) --
	/** Head joint, at the centre of the skull. Mask, snorkel and cap are its children. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TObjectPtr<USceneComponent> HeadGear;
	/** Left ankle joint. Foot, fin pocket and fin blade are its children. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TObjectPtr<USceneComponent> FootGearL;
	/** Right ankle joint. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TObjectPtr<USceneComponent> FootGearR;
	/** Mask / snorkel / cap: worn kit, always visible. The glove lives in HandMeshes. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> GearMeshes;
	/** Fin pockets + blades; hidden whenever the swimmer is out of the water. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> FinMeshes;
	/** Flesh-and-suit segments of the procedural body; hidden if a skeletal mannequin is found. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> PrimitiveBody;
	/** Palm / finger / thumb segments of both hands. Right-hand parts are named "GloveR_*" and take
		the contrasting glove colour; left-hand parts are named "HandL_*" and take skin. Hidden when
		a skeletal mannequin is driving the body. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> HandMeshes;
	/** Grip frame of the pusher, parented to JointHandR (or to GetMesh() with a mannequin).
		+X runs butt -> blade tip, +Y is the side the hook curves toward, +Z is the blade height. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TObjectPtr<USceneComponent> StickRoot;
	/** Puck anchor: the middle of the blade's inner (concave) pushing face, pushed 5 cm out in front
		of it (puck radius 4 cm + 1 cm gap). GetStickPoint() returns this, Z-snapped to the floor. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TObjectPtr<USceneComponent> StickBladeTip;
	/** Handle / knuckle guard / blade segments of the pusher; shown whenever the swimmer is in the water. */
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> StickMeshes;

	// ---- stick + glove tuning (live-editable: applied every tick by UpdateGear) ---
	/** CMAS: the pusher is uniformly black or white per team. */
	UPROPERTY(EditAnywhere, Category = "Gear|Stick") FLinearColor StickColor = FLinearColor(0.02f, 0.02f, 0.025f);
	/** CMAS: the glove must contrast with the wearer's stick and must not be orange. */
	UPROPERTY(EditAnywhere, Category = "Gear|Stick") FLinearColor GloveColor = FLinearColor(0.05f, 0.50f, 0.95f);
	/** Where the handle centre sits in the right hand (hand space, the point the curled fingers close on). */
	UPROPERTY(EditAnywhere, Category = "Gear|Stick") FVector StickGripOffset = FVector(0.4f, -3.2f, -11.3f);
	/** Orientation of the stick frame in the hand. Roll 90 stands the blade up (blade height along
		body -X, i.e. straight up off the tile when prone); pitch -36 cants the handle off the
		across-the-palm axis so the stick lies at ~43 deg to the body axis, tip forward-and-inward
		across the midline, with the hook curling back toward the swimmer's chest. */
	UPROPERTY(EditAnywhere, Category = "Gear|Stick") FRotator StickGripRotation = FRotator(-36.f, 0.f, 90.f);
	/** Puck anchor in stick space: 5 cm off the middle of the hook's concave (-Y) face, i.e. in
		the crook of the hook, on the player's side of the blade. */
	UPROPERTY(EditAnywhere, Category = "Gear|Stick") FVector StickAnchorOffset = FVector(15.5f, -7.5f, 0.f);

	// ---- team kit colours (picked by Team in ApplyGearMaterials) ------------
	UPROPERTY(EditAnywhere, Category = "Gear|Team") FLinearColor WhiteTeamCapColor = FLinearColor(0.88f, 0.88f, 0.90f);
	UPROPERTY(EditAnywhere, Category = "Gear|Team") FLinearColor WhiteTeamSuitColor = FLinearColor(0.04f, 0.07f, 0.16f);
	UPROPERTY(EditAnywhere, Category = "Gear|Team") FLinearColor BlackTeamCapColor = FLinearColor(0.03f, 0.03f, 0.04f);
	UPROPERTY(EditAnywhere, Category = "Gear|Team") FLinearColor BlackTeamSuitColor = FLinearColor(0.02f, 0.02f, 0.03f);
	/** CMAS: the glove contrasts with the wearer's stick and is never orange. Red for Black so the
	    two swimmers read apart at a glance underwater; White keeps GloveColor (blue). */
	UPROPERTY(EditAnywhere, Category = "Gear|Team") FLinearColor BlackTeamGloveColor = FLinearColor(0.85f, 0.06f, 0.06f);
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftObjectPtr<UMaterialInterface> GearMaterial;
	bool bHasSkeletalBody = false;
	void BuildBody();
	void ApplyGearMaterials();
	void AttachGearToSkeleton();
	void UpdateGear();
	void UpdateBodyAnimation(float DeltaSeconds);
	// ---- referee-only code, in SnorkelerCharacterReferee.cpp ------------------
	/** Vest, red cap, orange gloves, pusher hidden. Called from BeginPlay when bReferee. */
	void ApplyRefereeKit();
	/** Overrides the arm targets while a signal is held; runs right after UpdateBodyAnimation. */
	void UpdateSignalPose(float DeltaSeconds);
	/** Steers the pawn toward AutoPilotTarget while bAutoPilot (called from Tick before movement). */
	void UpdateAutoPilot(float DeltaSeconds);
	UPROPERTY(VisibleAnywhere, Category = "Gear") TArray<TObjectPtr<class UStaticMeshComponent>> VestMeshes;
	ESnorkelerSignal CurrentSignal = ESnorkelerSignal::None;
	float SignalSecondsLeft = 0.f;
	/** 0..1 blend of the signal pose, so arms swing up and back over ~0.25 s. */
	float SignalBlend = 0.f;
	bool bAutoPilot = false;
	FVector AutoPilotTarget = FVector::ZeroVector;

	// ---- assets (all optional; sensible lookups happen at BeginPlay) --------
	/** Overrides the automatic search for the template mannequin (SKM_Manny). */
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftObjectPtr<USkeletalMesh> BodyMesh;
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftClassPtr<UAnimInstance> BodyAnimClass;
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftObjectPtr<USoundBase> SurfaceAmbienceSound;
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftObjectPtr<USoundBase> UnderwaterAmbienceSound;
	UPROPERTY(EditAnywhere, Category = "Assets") TSoftObjectPtr<UMaterialInterface> UnderwaterPostProcessMaterial;

	// ---- camera tuning ------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Camera") float WalkArmLength = 420.f;
	UPROPERTY(EditAnywhere, Category = "Camera") float SurfaceArmLength = 380.f;
	UPROPERTY(EditAnywhere, Category = "Camera") float UnderwaterArmLength = 330.f;
	UPROPERTY(EditAnywhere, Category = "Camera") FVector WalkCameraOffset = FVector(0.f, 0.f, 70.f);
	UPROPERTY(EditAnywhere, Category = "Camera") FVector SurfaceCameraOffset = FVector(0.f, 0.f, 130.f);   // keeps the camera ~75 cm above the waterline instead of skimming it
	UPROPERTY(EditAnywhere, Category = "Camera") FVector UnderwaterCameraOffset = FVector(0.f, 0.f, 20.f);
	UPROPERTY(EditAnywhere, Category = "Camera") float CameraBlendSpeed = 3.f;
	UPROPERTY(EditAnywhere, Category = "Camera") float UnderwaterFOV = 80.f;
	UPROPERTY(EditAnywhere, Category = "Camera") float SurfaceFOV = 90.f;
	/** Persisted view choice: false = third-person boom (default), true = first-person mask camera. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Camera") bool bFirstPerson = false;

	// ---- first-person (mask) camera -----------------------------------------
	// Defaults are the recommended values from docs/fpv/fpv_reference.md section 2.1 (the
	// underwater-hockey head-cam study's FPV spec table).
	/** Eye point in HeadGear's own frame (gear space: +X forward, +Y right, +Z up, origin at the
	    skull centre, body Z 168). 9 cm forward + 2 cm up sits just behind the mask lens. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") FVector FpvEyeOffset = FVector(9.f, 0.f, 2.f);
	/** Horizontal FOV in the mask view. The reference action cam is ~120 (fisheye); 95 keeps its
	    framing without stretching the periphery. Doc suggests shipping an 85-105 slider. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvFOV = 95.f;
	/** Bottom-play pitch adopted on entering FPV in the water, if the look is near level. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvDefaultPitch = -18.f;
	/** How near level "near level" has to be for that snap to apply (deg). */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvDefaultPitchWindow = 8.f;
	/** Fraction of the body's bank the view takes on (doc: 0.8 x body roll). */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvRollCoupling = 0.8f;
	/** Hard clamp on the coupled roll (deg). */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvRollLimit = 35.f;
	/** 1/s. 6 gives the doc's ~0.4 s return to level. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvRollInterpSpeed = 6.f;
	/** Bank read off the turn itself: degrees at 90 deg/s of yaw, scaled by kick intensity. The
	    procedural rig has no bank of its own yet (the prone tilt is a pure pitch), so this is what
	    actually tilts the horizon when the swimmer turns; set it to 0 for pure body-roll coupling. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvTurnBank = 14.f;
	/** Head bob: cm of rise/fall at 2x the kick frequency, scaled by kick intensity, 0 when not swimming. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvBobAmplitude = 2.5f;
	/** Pitch oscillation riding with the bob (deg). */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvBobPitch = 1.5f;
	/** Soft mask vignette, FPV only (doc 6.6: a real mask occludes the outer 8-12% of vision).
	    Kept soft on purpose - a hard black porthole reads as cheap and kills the FOV. */
	UPROPERTY(EditAnywhere, Category = "Camera|FPV") float FpvVignette = 0.6f;

	// ---- audio tuning -------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Audio") float AmbienceFadeSpeed = 4.f;
	UPROPERTY(EditAnywhere, Category = "Audio") float SurfaceAmbienceVolume = 0.8f;
	UPROPERTY(EditAnywhere, Category = "Audio") float UnderwaterAmbienceVolume = 0.9f;

	// ---- mesh pose tuning ---------------------------------------------------
	/** Body tilt (deg, positive = head leads / face down; +90 is fully prone) while swimming forward at the surface. */
	UPROPERTY(EditAnywhere, Category = "Pose") float SurfaceSwimTilt = 78.f;
	UPROPERTY(EditAnywhere, Category = "Pose") float SurfaceIdleTilt = 22.f;
	UPROPERTY(EditAnywhere, Category = "Pose") float UnderwaterIdleTilt = 88.f;
	UPROPERTY(EditAnywhere, Category = "Pose") float TiltInterpSpeed = 2.5f;

	// ---- body animation tuning ---------------------------------------------
	/** Below this horizontal speed the legs fall back to the idle sway (cm/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickSpeedMin = 30.f;
	/** At this speed the flutter kick is at full amplitude and KickFrequencyMin (cm/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickSpeedFull = 100.f;
	/** Sprint speed; the kick reaches KickFrequencyMax here (cm/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickSpeedSprint = 260.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickFrequencyMin = 0.9f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickFrequencyMax = 1.6f;
	/** Hip swing either side of the body axis (deg). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickHipAmplitude = 20.f;
	/** Peak knee bend (deg). The knee only ever bends heel-toward-back. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickKneeAmplitude = 35.f;
	/** Ankle / fin flex either side of the shin (deg). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickAnkleAmplitude = 15.f;
	/** Phase lag of the knee behind the hip (radians). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickKneeLag = 0.9f;
	/** Phase lag of the ankle behind the hip (radians). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickAnkleLag = 1.7f;
	/** Lazy sway of the legs while floating still (deg / Hz). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float IdleSwayAmplitude = 4.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float IdleSwayFrequency = 0.4f;
	/** How fast the kick fades in and out (1/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float KickBlendSpeed = 3.f;
	/** How hard the toes are pointed while in the water (deg). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimPlantarflex = 62.f;
	/** Stick-arm shoulder pitch in the water; ~180 is straight along the body axis, less angles it floorwards. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimStickArmPitch = 145.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimStickArmRoll = -12.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimStickElbowBend = 10.f;
	/** Trailing (left) arm: hangs along the flank and sculls gently. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimTrailArmPitch = -8.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimTrailArmRoll = 14.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimTrailElbowBend = 12.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float SwimTrailArmScull = 8.f;
	/** Metres... centimetres of travel per full walk cycle. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float WalkStrideLength = 95.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float WalkHipAmplitude = 26.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float WalkKneeAmplitude = 34.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float WalkAnkleAmplitude = 10.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float WalkArmAmplitude = 22.f;
	/** Interp speed for the arm poses and for the walk/swim cross-fade (1/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float ArmInterpSpeed = 6.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float PoseBlendSpeed = 3.f;
	/** Head look-at limits relative to the body, in degrees. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float HeadYawLimit = 70.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float HeadPitchLimit = 45.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float HeadInterpSpeed = 10.f;
	/** Fraction of the head turn taken up by the neck rather than the skull (0..1). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float HeadNeckShare = 0.4f;
	/** How far the head lifts off the spine once fully prone (deg). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float HeadProneLift = 55.f;

	// ---- wrists -------------------------------------------------------------
	/** Pronation of the stick wrist while swimming (yaw about the forearm axis): turns the palm
		toward the floor so the blade stands up and reaches forward across the midline. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") FRotator SwimStickWristRotation = FRotator(0.f, -90.f, 0.f);
	/** Pronation of the free wrist while the glove is planted, so its palm meets the tile flat. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") FRotator GloveFloorWristRotation = FRotator(0.f, 90.f, 0.f);

	// ---- glove floor contact ------------------------------------------------
	// In this sport the glove is a load-bearing contact: players plant it on the tile to brake,
	// pivot and prop. Purely visual - it does not affect movement.
	/** Below this horizontal speed, and at the bottom, the free hand goes down onto the floor (cm/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorContactSpeed = 30.f;
	/** How fast the plant blends in and out (1/s). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorContactBlendSpeed = 4.f;
	/** How far the planted palm floats above the tile (cm). 6, not 2: with the swim capsule the
		servo now reaches the floor easily, and 2 drove the fingertips ~4 cm through the tile. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorClearance = 6.f;
	/** Distance from the wrist joint down to the palm centre, used to aim the servo (cm). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorPalmDrop = 6.f;
	/** Base plant pose for the free arm before the servo correction (deg). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorArmPitch = 34.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorArmRoll = 10.f;
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorElbowBend = 26.f;
	/** Servo gain that drives the planted palm onto the floor (deg per cm of error per second). */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorServoGain = 0.8f;
	/** Hard clamp on the servo's shoulder-pitch correction (deg), so it can never wind up. */
	UPROPERTY(EditAnywhere, Category = "Body|Animation") float GloveFloorPitchAdjMax = 45.f;

	// ---- input (built at runtime, no .uasset required) ---------------------
	UPROPERTY() TObjectPtr<UInputMappingContext> MappingContext;
	UPROPERTY() TObjectPtr<UInputAction> MoveAction;
	UPROPERTY() TObjectPtr<UInputAction> LookAction;
	/** Space: jump on the deck, hold to descend in the water. */
	UPROPERTY() TObjectPtr<UInputAction> DescendAction;
	/** Left Ctrl: hold to rise while in the water. */
	UPROPERTY() TObjectPtr<UInputAction> AscendAction;
	UPROPERTY() TObjectPtr<UInputAction> SprintAction;
	/** Tab / right-thumbstick press: toggle first vs third person. */
	UPROPERTY() TObjectPtr<UInputAction> ToggleViewAction;
	/** Left mouse button / right trigger: click = bump the puck, hold 0.5 s and release = flick. */
	UPROPERTY() TObjectPtr<UInputAction> StickAction;

	void BuildInputAssets();
	void Input_Move(const FInputActionValue& Value);
	void Input_Look(const FInputActionValue& Value);
	void Input_DescendStarted();
	void Input_DescendTriggered();
	void Input_DescendCompleted();
	void Input_AscendStarted();
	void Input_AscendTriggered();
	void Input_AscendCompleted();
	void Input_SprintStart();
	void Input_SprintEnd();
	void Input_StickStarted();
	void Input_StickTriggered();
	void Input_StickCompleted();
	/** Seconds the stick button has been down (0 if it is not down). */
	float StickHeldSeconds() const;
	/** Nearest puck carried by SOMEBODY ELSE whose distance from my blade tip is within
	    StealRadius, or null. OutDistance is that distance when one is found. */
	APuckActor* FindStealTarget(float& OutDistance) const;

	void ResolveBodyAssets();
	void FindPoolAndRegisterWater();
	void UpdateCamera(float DeltaSeconds);
	void UpdateFirstPersonCamera(float DeltaSeconds);
	/** Underwater post-process weight for whichever camera the player is looking through: the eye Z
	    against the water plane, so at the surface in FPV the tint breaks exactly at the waterline
	    instead of following the capsule (which floats SurfaceFloatDepth under it). */
	float UnderwaterBlendForCamera(const UCameraComponent* Cam) const;
	/** Puts the same underwater blendable + grade on both cameras; only the vignette differs. */
	void ConfigureCameraPostProcess(UCameraComponent* Cam, bool bFpv);
	/** Owner-only hiding of the skull-mounted kit while in FPV. */
	void ApplyFirstPersonVisibility();
	/** Bank of the body about its own forward axis (deg), already in camera-roll convention. */
	float BodyRollDegrees() const;
	void UpdateMeshPose(float DeltaSeconds);
	void UpdateAmbience(float DeltaSeconds);
	void UpdatePuckInteraction(float DeltaSeconds);

	bool bCameraUnderwater = false;
	float UnderwaterBlend = 0.f;
	float CurrentTilt = 0.f;
	float MeshHalfHeight = 90.f;

	// ---- first-person camera state ------------------------------------------
	float FpvRoll = 0.f;
	float FpvBobPhase = 0.f;      // only used when a skeletal mannequin owns the body (KickPhase is then dead)
	float FpvPrevYaw = 0.f;

	// ---- animation state (kept here rather than read back off the components:
	//      SetRelativeRotation round-trips through a quaternion, so pitches past
	//      90 deg come back re-expressed and would make an interp oscillate) ---
	float KickPhase = 0.f;
	float WalkPhase = 0.f;
	float KickWeight = 0.f;
	float WalkWeight = 0.f;
	float SwimBlend = 0.f;
	FRotator PoseShoulderL = FRotator::ZeroRotator;
	FRotator PoseShoulderR = FRotator::ZeroRotator;
	FRotator PoseElbowL = FRotator::ZeroRotator;
	FRotator PoseElbowR = FRotator::ZeroRotator;
	FQuat PoseHead = FQuat::Identity;
	FRotator PoseWristL = FRotator::ZeroRotator;
	FRotator PoseWristR = FRotator::ZeroRotator;
	float GlovePlantWeight = 0.f;
	float GlovePlantPitchAdj = 0.f;

	// ---- stick button (bump / flick) ----------------------------------------
	/** True between Started and Completed / Canceled on StickAction. */
	bool bStickHeld = false;
	/** World time of the press. GetTimeSeconds() is a double in 5.8, so keep the clock in doubles
	    and only narrow the difference. */
	double StickPressTime = 0.0;
	/** Set once the hold passes FlickHoldTime with a puck on the stick; cleared on release. */
	bool bFlickPrimed = false;
	/** True from a press that was spent on a steal until that press is released, so the release
	    cannot also bump the puck it just won. */
	bool bStickPressConsumed = false;
	/** 0..1 blend of the primed wind-up, applied to the pusher by UpdateGear. */
	float FlickWindupBlend = 0.f;

	// =========================================================================
	// ===== iOS / mobile render budget (branch ios-render) ====================
	// Everything in this block is PRESENTATION ONLY: no gameplay path reads it,
	// nothing here moves, detaches or destroys a component, and the whole block
	// is inert under -nullrhi (no viewer -> tier 0, i.e. exactly today's rig).
	// Design, measured counts and the verification recipe: docs/ios_rendering.md.
	// Kept as one contiguous block at the end of the class so that concurrent
	// edits to the public API above merge without conflicts.
	// =========================================================================

	// ---- shadows -------------------------------------------------------------
	/** Whether this pawn's procedural body / gear / pusher casts dynamic shadows. Every primitive is
	    its own draw in the shadow-depth pass, so 72 parts x 16 pawns is roughly half the mobile draw
	    budget spent on shadows nobody looks at. Defaults true - the human is the one swimmer whose
	    own shadow the player ever sees - and BeginPlay forces it false on bAiPawn / bReferee pawns.
	    The puck keeps its shadow either way (it is one tiny mesh and its shadow reads as contact). */
	UPROPERTY(EditAnywhere, Category = "Render|Mobile") bool bCastBodyShadows = true;

	// ---- low-poly primitives -------------------------------------------------
	/** Low-poly stand-in for /Engine/BasicShapes/Sphere (32x32, ~960 tris - 71% of a pawn's triangles
	    live in its 12 spheres). Scripts/build_level.py generates it at the SAME 100 cm diameter, so
	    every scale value in BuildBody still holds. Missing asset -> the engine sphere, unchanged. */
	UPROPERTY(EditAnywhere, Category = "Render|Mobile") TSoftObjectPtr<UStaticMesh> SphereMeshPath;
	/** Same idea for /Engine/BasicShapes/Cylinder (~190 tris) -> SM_CylinderLow, 16 radial segments,
	    100 cm tall and 100 cm across like the engine one. */
	UPROPERTY(EditAnywhere, Category = "Render|Mobile") TSoftObjectPtr<UStaticMesh> CylinderMeshPath;
	/** Swaps the engine sphere / cylinder on every built part for the low-poly versions above.
	    Runs at BeginPlay (not in the constructor: the assets are cooked project content that may not
	    exist yet when the CDO is built, and a failed load there is not recoverable). */
	void ResolveBodyShapes();

	// ---- distance detail tiers ------------------------------------------------
	/** Master switch for the distance LOD. Off = every pawn always draws all 72 parts. */
	UPROPERTY(EditAnywhere, Category = "Render|LOD") bool bDistanceDetailLod = true;
	/** Closer than this (cm, camera -> capsule) the pawn draws everything (tier 0). */
	UPROPERTY(EditAnywhere, Category = "Render|LOD") float DetailTier1Distance = 800.f;
	/** Past this the pawn also loses its hands (tier 2). */
	UPROPERTY(EditAnywhere, Category = "Render|LOD") float DetailTier2Distance = 2000.f;
	/** How often the distance is measured (s). Not every tick: a 0.25 s tier is imperceptible and
	    16 pawns x 1 distance is not worth a per-frame cost. */
	UPROPERTY(EditAnywhere, Category = "Render|LOD") float DetailLodInterval = 0.25f;
	/** Dead band (cm) a pawn must come back INSIDE before a tier is dropped again, so a swimmer
	    hovering on a threshold does not flicker parts in and out every quarter second. */
	UPROPERTY(EditAnywhere, Category = "Render|LOD") float DetailTierHysteresis = 120.f;
	/** Hidden from tier 1 up: both hands' finger and thumb segments, the glove pad and knuckle bar,
	    the stick's grooves / guard / blades 1-3, the mask lens and strap, all three snorkel pieces
	    and the two cap ear guards. 35 parts per player pawn. Filled in by BuildBody. */
	UPROPERTY(VisibleAnywhere, Category = "Render|LOD") TArray<TObjectPtr<class UStaticMeshComponent>> DetailTier1Parts;
	/** Hidden from tier 2 up, on top of tier 1: the palms and thenar pads, i.e. the hands go entirely.
	    4 parts per player pawn. */
	UPROPERTY(VisibleAnywhere, Category = "Render|LOD") TArray<TObjectPtr<class UStaticMeshComponent>> DetailTier2Parts;
	/** 0 = full, 1 = no small detail, 2 = also no hands. Only ever changed by SetDetailTier. */
	int32 CurrentDetailTier = 0;
	/** Counts down to the next distance measurement. */
	float DetailLodTimer = 0.f;
	/** Measures the distance to the local viewer every DetailLodInterval and picks a tier. Safe with
	    no viewport and no local player (headless sim): it falls back to tier 0 and changes nothing. */
	void UpdateDetailLod(float DeltaSeconds);
	/** The only writer of the tier arrays' visibility. Re-showing is conditional, because other rules
	    already hide some of these parts (the pusher is stowed on the deck, the hands go away behind a
	    real mannequin, a referee's fist and pusher are held down by bHiddenInGame). */
	void SetDetailTier(int32 NewTier);
	/** True while the current tier suppresses this part. UpdateGear / ApplyGearMaterials ask before
	    re-showing anything, so a per-tick visibility rewrite cannot undo the LOD. */
	bool IsHiddenByDetailTier(UStaticMeshComponent* Part) const;
	/** Pushes bCastBodyShadows onto every built primitive (body, hands, gear, fins, stick, vest). */
	void ApplyBodyShadowSettings();
};
