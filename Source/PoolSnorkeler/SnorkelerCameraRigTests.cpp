// Underwater Hockey - automation tests for the belt camera rig's pure maths (SnorkelerCameraRig.h: the
// static Step* / Solve* / Auto* functions). No world, no pawn: run headless with
//   UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests PoolSnorkeler.CameraRig; Quit" -nullrhi
#include "Misc/AutomationTest.h"
#include "SnorkelerCameraRig.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	// Distinctively named: the module is unity-built (see SnorkelerHUD.cpp).
	constexpr float SnorkelerCameraRigTestDt = 1.f / 60.f;
	constexpr float SnorkelerCameraRigTestTol = 1e-3f;
}

// ---- belt motor ----------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSnorkelerCameraRigBeltTest, "PoolSnorkeler.CameraRig.Belt",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FSnorkelerCameraRigBeltTest::RunTest(const FString& /*Parameters*/)
{
	using Rig = ASnorkelerCameraRigPawn;
	const float MaxSpeed = 100.f;
	const float Accel = 2.f;

	// 0 -> 100 cm/s in exactly 2.0 s of 60 Hz steps: 119 steps short of it, 120 steps there.
	float V = 0.f;
	for (int32 Step = 0; Step < 119; ++Step)
	{
		V = Rig::StepBeltVelocity(V, 1.f, MaxSpeed, Accel, SnorkelerCameraRigTestDt);
	}
	TestTrue(TEXT("belt still ramping after 119 steps"), V < MaxSpeed - 0.5f);
	V = Rig::StepBeltVelocity(V, 1.f, MaxSpeed, Accel, SnorkelerCameraRigTestDt);
	TestEqual(TEXT("belt at top speed after 2.0 s"), V, MaxSpeed, SnorkelerCameraRigTestTol);
	// Holding the axis past that never overshoots.
	V = Rig::StepBeltVelocity(V, 1.f, MaxSpeed, Accel, SnorkelerCameraRigTestDt);
	TestEqual(TEXT("belt holds top speed"), V, MaxSpeed, SnorkelerCameraRigTestTol);

	// ...and back to rest in another 2.0 s with the axis released.
	for (int32 Step = 0; Step < 119; ++Step)
	{
		V = Rig::StepBeltVelocity(V, 0.f, MaxSpeed, Accel, SnorkelerCameraRigTestDt);
	}
	TestTrue(TEXT("belt still slowing after 119 steps"), V > 0.5f);
	V = Rig::StepBeltVelocity(V, 0.f, MaxSpeed, Accel, SnorkelerCameraRigTestDt);
	TestEqual(TEXT("belt at rest after 2.0 s"), V, 0.f, SnorkelerCameraRigTestTol);

	// The ramp is symmetric and a half deflection targets half speed.
	V = Rig::StepBeltVelocity(0.f, -0.5f, MaxSpeed, Accel, 10.f);
	TestEqual(TEXT("half deflection reverse"), V, -50.f, SnorkelerCameraRigTestTol);
	// AccelSeconds <= 0 is an instant motor.
	TestEqual(TEXT("instant motor"), Rig::StepBeltVelocity(0.f, 1.f, MaxSpeed, 0.f, SnorkelerCameraRigTestDt), MaxSpeed, SnorkelerCameraRigTestTol);

	// Position clamps at the end of the travel and zeroes the velocity when it does.
	float Vel = 100.f;
	float X = Rig::StepBeltPosition(4840.f, Vel, 150.f, 4850.f, 0.5f);
	TestEqual(TEXT("clamped at BeltMaxX"), X, 4850.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("velocity zeroed at BeltMaxX"), Vel, 0.f, SnorkelerCameraRigTestTol);
	Vel = -100.f;
	X = Rig::StepBeltPosition(160.f, Vel, 150.f, 4850.f, 0.5f);
	TestEqual(TEXT("clamped at BeltMinX"), X, 150.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("velocity zeroed at BeltMinX"), Vel, 0.f, SnorkelerCameraRigTestTol);
	// Inside the travel the velocity is untouched.
	Vel = 100.f;
	X = Rig::StepBeltPosition(2500.f, Vel, 150.f, 4850.f, 0.5f);
	TestEqual(TEXT("free travel"), X, 2550.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("velocity kept in free travel"), Vel, 100.f, SnorkelerCameraRigTestTol);
	return true;
}

// ---- zoom ----------------------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSnorkelerCameraRigZoomTest, "PoolSnorkeler.CameraRig.Zoom",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FSnorkelerCameraRigZoomTest::RunTest(const FString& /*Parameters*/)
{
	using Rig = ASnorkelerCameraRigPawn;
	const float BaseFov = 70.f;
	TestEqual(TEXT("1x is the base FOV"), Rig::ZoomToFieldOfView(1.f, BaseFov), BaseFov, SnorkelerCameraRigTestTol);
	// 3x: 2 * atan(tan(35 deg) / 3) in degrees.
	const float Expected3x = 2.f * FMath::RadiansToDegrees(FMath::Atan(FMath::Tan(FMath::DegreesToRadians(35.f)) / 3.f));
	TestEqual(TEXT("3x FOV"), Rig::ZoomToFieldOfView(3.f, BaseFov), Expected3x, SnorkelerCameraRigTestTol);
	TestTrue(TEXT("3x FOV is roughly 26 deg"), Expected3x > 25.f && Expected3x < 27.5f);
	// Narrower with zoom, monotonically.
	TestTrue(TEXT("2x is narrower than 1x"), Rig::ZoomToFieldOfView(2.f, BaseFov) < BaseFov);
	TestTrue(TEXT("3x is narrower than 2x"), Rig::ZoomToFieldOfView(3.f, BaseFov) < Rig::ZoomToFieldOfView(2.f, BaseFov));

	// AUTO's zoom clamps at 1x and MaxZoom.
	TestEqual(TEXT("auto zoom floor"), Rig::AutoZoomFor(300.f, 600.f, 3.f), 1.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("auto zoom proportional"), Rig::AutoZoomFor(1200.f, 600.f, 3.f), 2.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("auto zoom ceiling"), Rig::AutoZoomFor(3000.f, 600.f, 3.f), 3.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("auto zoom with no distance scale"), Rig::AutoZoomFor(3000.f, 0.f, 3.f), 1.f, SnorkelerCameraRigTestTol);
	return true;
}

// ---- pan / tilt solve and its inverse --------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSnorkelerCameraRigAimTest, "PoolSnorkeler.CameraRig.Aim",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FSnorkelerCameraRigAimTest::RunTest(const FString& /*Parameters*/)
{
	using Rig = ASnorkelerCameraRigPawn;
	const FVector RigLoc(2500.0, 90.0, -155.0);
	float Pan = 0.f;
	float Tilt = 0.f;

	// Straight across the pool (+Y) is pan 0, tilt 0.
	Rig::SolveAim(RigLoc, FVector(2500.0, 1250.0, -155.0), Pan, Tilt);
	TestEqual(TEXT("straight across: pan 0"), Pan, 0.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("straight across: tilt 0"), Tilt, 0.f, SnorkelerCameraRigTestTol);

	// A target toward -X (west) is pan +90: right in the picture for a camera on the south wall.
	Rig::SolveAim(RigLoc, FVector(1500.0, 90.0, -155.0), Pan, Tilt);
	TestEqual(TEXT("west: pan +90"), Pan, 90.f, SnorkelerCameraRigTestTol);
	// ...and +X (east) is pan -90.
	Rig::SolveAim(RigLoc, FVector(3500.0, 90.0, -155.0), Pan, Tilt);
	TestEqual(TEXT("east: pan -90"), Pan, -90.f, SnorkelerCameraRigTestTol);

	// A target on the floor is a negative tilt; one above the rig positive.
	Rig::SolveAim(RigLoc, FVector(2500.0, 1250.0, -298.5), Pan, Tilt);
	TestTrue(TEXT("floor target tilts down"), Tilt < 0.f);
	TestEqual(TEXT("floor target pan 0"), Pan, 0.f, SnorkelerCameraRigTestTol);
	Rig::SolveAim(RigLoc, FVector(2500.0, 1250.0, -10.0), Pan, Tilt);
	TestTrue(TEXT("surface target tilts up"), Tilt > 0.f);

	// 45 deg cases pin the scale.
	Rig::SolveAim(RigLoc, RigLoc + FVector(-100.0, 100.0, 0.0), Pan, Tilt);
	TestEqual(TEXT("45 deg right"), Pan, 45.f, SnorkelerCameraRigTestTol);
	Rig::SolveAim(RigLoc, RigLoc + FVector(0.0, 100.0, -100.0), Pan, Tilt);
	TestEqual(TEXT("45 deg down"), Tilt, -45.f, SnorkelerCameraRigTestTol);

	// AimDirectionFor is SolveAim's exact inverse over a spread of targets.
	const FVector Targets[] = {
		FVector(2500.0, 1250.0, -155.0), FVector(1250.0, 1250.0, -298.5), FVector(3750.0, 500.0, -298.5),
		FVector(200.0, 2000.0, -10.0), FVector(4800.0, 700.0, -250.0), FVector(2500.0, 100.0, -300.0)
	};
	for (const FVector& T : Targets)
	{
		Rig::SolveAim(RigLoc, T, Pan, Tilt);
		const FVector Dir = Rig::AimDirectionFor(Pan, Tilt);
		const FVector Want = (T - RigLoc).GetSafeNormal();
		TestTrue(*FString::Printf(TEXT("aim round-trip to %s (pan %.2f tilt %.2f)"), *T.ToCompactString(), Pan, Tilt),
			Dir.Equals(Want, 1e-3));
		TestTrue(*FString::Printf(TEXT("aim direction is unit for %s"), *T.ToCompactString()),
			FMath::IsNearlyEqual(static_cast<float>(Dir.Size()), 1.f, SnorkelerCameraRigTestTol));
	}
	// The named directions.
	TestTrue(TEXT("pan 0 tilt 0 looks +Y"), Rig::AimDirectionFor(0.f, 0.f).Equals(FVector(0.0, 1.0, 0.0), 1e-4));
	TestTrue(TEXT("pan +90 looks -X"), Rig::AimDirectionFor(90.f, 0.f).Equals(FVector(-1.0, 0.0, 0.0), 1e-4));
	TestTrue(TEXT("tilt +90 looks up"), Rig::AimDirectionFor(0.f, 90.f).Equals(FVector(0.0, 0.0, 1.0), 1e-4));
	return true;
}

// ---- AUTO: belt axis, lead point ---------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSnorkelerCameraRigAutoTest, "PoolSnorkeler.CameraRig.Auto",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FSnorkelerCameraRigAutoTest::RunTest(const FString& /*Parameters*/)
{
	using Rig = ASnorkelerCameraRigPawn;
	const float Slowdown = 250.f;
	const float DeadBand = 30.f;

	// The axis' + is toward -X, so a target at +X of the carriage wants a NEGATIVE axis.
	TestEqual(TEXT("target east: negative axis"), Rig::AutoBeltAxis(2500.f, 2600.f, Slowdown, DeadBand), -0.4f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("target west: positive axis"), Rig::AutoBeltAxis(2500.f, 2400.f, Slowdown, DeadBand), 0.4f, SnorkelerCameraRigTestTol);
	// Proportional, saturating at full deflection.
	TestEqual(TEXT("far east: full axis"), Rig::AutoBeltAxis(2500.f, 3500.f, Slowdown, DeadBand), -1.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("far west: full axis"), Rig::AutoBeltAxis(2500.f, 500.f, Slowdown, DeadBand), 1.f, SnorkelerCameraRigTestTol);
	// Dead band: level with the target (within 30 cm) means no drive at all.
	TestEqual(TEXT("inside dead band +"), Rig::AutoBeltAxis(2500.f, 2520.f, Slowdown, DeadBand), 0.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("inside dead band -"), Rig::AutoBeltAxis(2500.f, 2480.f, Slowdown, DeadBand), 0.f, SnorkelerCameraRigTestTol);
	TestEqual(TEXT("on the dead band edge"), Rig::AutoBeltAxis(2500.f, 2530.f, Slowdown, DeadBand), 0.f, SnorkelerCameraRigTestTol);
	TestTrue(TEXT("just outside the dead band drives"), Rig::AutoBeltAxis(2500.f, 2531.f, Slowdown, DeadBand) < 0.f);

	// The lead point is the puck plus LeadSeconds of its velocity; a still puck is framed where it is.
	const FVector Lead = Rig::AutoTargetPoint(FVector(2000.0, 1250.0, -298.5), FVector(100.0, -50.0, 0.0), 0.3f);
	TestTrue(TEXT("lead point"), Lead.Equals(FVector(2030.0, 1235.0, -298.5), 1e-3));
	const FVector Still = Rig::AutoTargetPoint(FVector(2000.0, 1250.0, -298.5), FVector::ZeroVector, 0.3f);
	TestTrue(TEXT("still puck"), Still.Equals(FVector(2000.0, 1250.0, -298.5), 1e-6));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
