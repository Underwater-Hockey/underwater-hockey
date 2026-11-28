// Underwater Hockey - a team's in-water substitution box marker. See docs/substitutions.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "UwhTypes.h"
#include "SnorkelerSubBox.generated.h"

class UInstancedStaticMeshComponent;
class UTextRenderComponent;
class UStaticMesh;

/**
 * What a swimmer sees of a substitution box: a floating rope in the team colour with court-line yellow
 * floats round the box at the water surface, the same outline on the floor for anyone looking down from
 * the bottom, and a "WHITE SUBS" / "BLACK SUBS" board on two posts at the back of the box, facing the
 * pitch. Presentation only: the box itself is ASnorkelerGameMode::GetSubBox, which the game mode tests
 * swimmers against; nothing here collides. Spawned by the game mode (render-capable processes only),
 * hidden while the match has no substitutes. Three draws: two instanced meshes and the text.
 */
UCLASS(NotPlaceable)
class POOLSNORKELER_API ASnorkelerSubBox : public AActor
{
	GENERATED_BODY()

public:
	ASnorkelerSubBox();

	/** Build the marker round Box (world space, floor to water surface) for Team. bCourtTowardMinY: the
	    pitch lies toward -Y of the box (a north-side box), so the sign faces -Y. */
	void Configure(EUwhTeam InTeam, const FBox& Box, bool bCourtTowardMinY);
	/** Show or hide the whole marker. */
	void SetShown(bool bShow);

	UPROPERTY(EditAnywhere, Category = "SubBox") FLinearColor WhiteTeamColor = FLinearColor(0.9f, 0.9f, 0.9f);
	UPROPERTY(EditAnywhere, Category = "SubBox") FLinearColor BlackTeamColor = FLinearColor(0.02f, 0.02f, 0.02f);
	/** The floats and corner buoys: court-line yellow, so the box reads against both team colours. */
	UPROPERTY(EditAnywhere, Category = "SubBox") FLinearColor FloatColor = FLinearColor(0.95f, 0.86f, 0.08f);
	/** Float spacing along the rope (cm). */
	UPROPERTY(EditAnywhere, Category = "SubBox") float FloatSpacing = 50.f;

protected:
	UPROPERTY(VisibleAnywhere, Category = "SubBox") TObjectPtr<USceneComponent> BoxRoot;
	/** Rope, floor outline, sign board and posts, in the team colour. */
	UPROPERTY(VisibleAnywhere, Category = "SubBox") TObjectPtr<UInstancedStaticMeshComponent> TeamParts;
	/** Floats and corner buoys. */
	UPROPERTY(VisibleAnywhere, Category = "SubBox") TObjectPtr<UInstancedStaticMeshComponent> FloatParts;
	UPROPERTY(VisibleAnywhere, Category = "SubBox") TObjectPtr<UTextRenderComponent> LabelText;
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> SphereMesh;
};
