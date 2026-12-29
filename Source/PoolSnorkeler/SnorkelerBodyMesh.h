// Underwater Hockey - generated skin-and-suit body mesh for ASnorkelerCharacter.
//
// The swimmer's body surface (torso, neck, arms, hands, legs and feet) is built from overlapping
// lofted cross-sections in code, plus a separate head. Nothing here is a UObject: the builder
// produces plain arrays in the rig's BIND pose, and ASnorkelerCharacter uploads them into a
// UProceduralMeshComponent and skins them on the CPU every tick off the existing joint components
// (docs/ios_rendering.md "Skinned body").
//
// Body space is the rig's (BuildBody): +X forward, +Y right, +Z up, origin at the soles, every joint
// at identity rotation in the bind pose and every limb hanging along -Z.
#pragma once

#include "CoreMinimal.h"

/** The joints the body mesh is skinned to, in BuildBody's tree order (a parent always precedes its
    children). Root is BodyRoot, which the skinned component is attached to, so it never moves in
    body space. Head is the HeadGear joint, AnkleL/R are FootGearL/R. */
enum class ESnkBodyBone : uint8
{
	Root, Pelvis, Spine, Chest, Neck, Head,
	HipL, KneeL, AnkleL,
	HipR, KneeR, AnkleR,
	ShoulderL, ElbowL, HandL,
	ShoulderR, ElbowR, HandR,
	Count
};

/** Mesh sections, i.e. material slots and draw calls. Top is only non-empty on a referee (the orange
    shirt), so a player pawn draws three. */
enum class ESnkBodySection : uint8
{
	Skin,    // exposed skin: arms, legs, neck, bare torso, the bare left hand
	Suit,    // jammers (waist to mid-thigh), or a full top with bSuitCoversTorso; the female one-piece
	Glove,   // the stick-hand glove, right or left (both hands on a referee)
	Top,     // referee shirt
	Count
};

/** One palette entry: the vertex follows Bone rotated Blend of the way from its parent's frame
    (1 = rigidly with the bone, 0.5 = half the joint's rotation about the joint centre). Blending the
    rotation rather than the two skinning matrices keeps a bent knee or a twisted wrist round instead
    of pinching it (a linear blend of two matrices shrinks a ring to 71% at 90 degrees). */
struct FSnkSkinKey
{
	uint8 Bone = 0;
	float Blend = 1.f;
};

struct FSnkShoulderSkin
{
	int32 Vertex;
	float Weight;
	float PaletteWeight;
	float AcrossSlope;
	float UpSlope;
	bool bLeft;
};

struct FSnkShoulderSkinPose
{
	FVector Shift;
	FVector Support;
	FVector Outward;
	FVector Up;
	FVector Seat;
};

struct FSnkShoulderCapSkin
{
	int32 Vertex;
	float Weight;
	float UpSlope;
	bool bLeft;
};

/** One section of generated geometry, bind pose. KeyIndex indexes FSnkBodyMesh::Keys per vertex. */
struct FSnkMeshSection
{
	TArray<FVector3f> Positions;
	TArray<FVector3f> Normals;
	TArray<uint16> KeyIndex;
	/** What M_Skin reads per vertex (docs/ios_rendering.md 0.6). R: flush, blood near the surface (lips,
	    knuckles, elbows, knees). G: openness, 255 on open skin and darker in a crease. B: where stubble
	    grows. A: shine, 128 = the material's own roughness, higher = wetter. */
	TArray<FColor> Colors;
	/** Head only (empty on the body, which M_Skin reads as zeros). X: hair, 0 skin to 1 brow or scalp hair.
	    Y: 0 on skin; on an eyeball 1 + the angle off the gaze axis over 90 degrees, from which M_Skin
	    draws pupil, iris and white per pixel. */
	TArray<FVector2D> Paint;
	TArray<int32> Indices;
	TArray<FSnkShoulderSkin> ShoulderSkin;
	TArray<FSnkShoulderCapSkin> ShoulderCapSkin;
	TArray<int32> ShoulderRootVertices;
	int32 TorsoIndexCount = 0;
};

struct FSnkBodyMesh
{
	TArray<FSnkSkinKey> Keys;
	/** Indexed by ESnkBodySection. The head mesh only fills Skin. */
	TArray<FSnkMeshSection> Sections;

	int32 NumTriangles() const;
	int32 NumVertices() const;
	/** Sections with at least one triangle - the draw calls this mesh costs. */
	int32 NumDrawnSections() const;
};

struct FSnkBodyBuildOptions
{
	/** 0 = full (fingers, sculpted muscles), 1 = mitten hands and coarser rings, 2 = coarsest. */
	int32 Tier = 0;
	/** Referee kit: open right hand, gloved left hand, a shirt on the torso. */
	bool bReferee = false;
	/** Players: a sleeveless suit top over the chest instead of a bare torso. On the female body the
	    torso is always covered (a one-piece); this also gives her suit legs down to mid-thigh. */
	bool bSuitCoversTorso = false;
	/** Female proportions and shape (narrower shoulders, wider hips, waist and bust, smaller hands,
	    softer and smaller head) and a competition one-piece. Every joint stays where it is. */
	bool bFemale = false;
	/** The stick hand (fist, glove, padding) on the left instead of the right. On a referee: the
	    open signalling hand. */
	bool bLeftHanded = false;
	/** Tier 0 only: the close-up mesh, with rings every ~1.5 cm so muscles, tendons and the face are
	    modelled rather than hinted at. The shape is the same surface, only sampled more densely. */
	bool bFine = false;
	/** Physique (ESnkBuild): how much muscle and how much padding goes over the same joints. */
	int32 Build = 0;
	/** Deck referee: close the right hand into a bare-skin fist around the pipe striker. */
	bool bCloseRightHand = false;
	/** Deck referee: bare hands with no glove cuff or padding in either signal mode. */
	bool bBareHands = false;
};

/** Physiques. All three share the joint tree and leave the hands, feet and skull alone, so the glove,
    fins, mask and cap fit every one and they all play identically. */
enum class ESnkBuild : uint8
{
	Athletic,
	Lean,
	Stocky,
	Count
};

/** Which head to build. Every head fits the same cap, mask and snorkel. */
struct FSnkHeadOptions
{
	/** 0 = the whole face, 1 and 2 = coarse heads with the same proportions and painted features. */
	int32 Tier = 0;
	/** Tier 0 only: the close-up head, sampled every ~2 mm round the eyes, nose and mouth. */
	bool bFine = false;
	bool bFemale = false;
	/** No cap on this one (the officials at the referees' table): adds ears and a head of hair. */
	bool bBare = false;
	/** One of NumFaces sets of proportions: nose, jaw, lips, brow and eyes. */
	int32 Face = 0;

	static constexpr int32 NumFaces = 4;
};

struct FSnorkelerBodyMeshBuilder
{
	/** Parent bone index, -1 for Root. */
	static int32 GetParent(int32 Bone);
	/** Bind offset from the parent joint - exactly BuildBody's MakeJoint offsets. */
	static FVector3f GetBindOffset(int32 Bone);
	/** Bind position in body space. */
	static FVector3f GetBindPosition(int32 Bone);
	static constexpr int32 FreeHandFloorBoundCount = 3;
	static void GetFreeHandFloorBound(int32 Index, bool bLeftHand, FVector& Center, double& Radius);

	/** The body mesh for these options, generated once per option set and shared by every pawn. */
	static TSharedPtr<const FSnkBodyMesh> GetBody(const FSnkBodyBuildOptions& Options);
	/** The head in HeadGear space (never skinned: it rides the skull joint), generated once per option
	    set and shared. Defined in SnorkelerHeadMesh.cpp. */
	static TSharedPtr<const FSnkBodyMesh> GetHead(const FSnkHeadOptions& Options);

	/** Blend of the way into Bone's local Rotation, for a palette entry (FSnkSkinKey). The shoulders take
	    the forward way round past 120 degrees: the skin round them follows part of the arm's swing, and an
	    arm reaching past straight overhead must not flip that part to the backward side. */
	static FQuat PartialRotation(int32 Bone, const FQuat& Rotation, float Blend);
	static FSnkShoulderSkinPose MakeShoulderSkinPose(const FVector& Shift, const FVector& Outward, const FVector& Up, int32 Tier);
	static void ApplyShoulderSkin(const FSnkShoulderSkin& Skin, const FSnkShoulderSkinPose& Pose, FVector& Position, FVector& Normal);
	static void ApplyShoulderCapSkin(const FSnkShoulderCapSkin& Skin, const FSnkShoulderSkinPose& Pose, const FVector& ArmUp,
		FVector& Position, FVector& Normal);
};
