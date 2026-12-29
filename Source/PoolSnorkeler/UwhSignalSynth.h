// Underwater Hockey - procedural synthesis of the two underwater signals (docs/signals.md).
//
// No sound assets: the electronic buzzer and the pipe strikes are rendered straight to 16-bit PCM
// here and played through a USoundWaveProcedural, the same "diffable and reproducible from source"
// rule the rest of the project follows. Plain C++ (no reflection).
#pragma once

#include "CoreMinimal.h"

namespace UwhSignalSynth
{
	/** Sample rate every buffer is rendered at. */
	constexpr int32 SampleRate = 48000;

	/**
	 * One electronic-buzzer blast of Seconds, added at StartSeconds: a band-limited square wave with
	 * a second oscillator a fifth up and a 55 Hz amplitude buzz, soft-clipped, 8 ms attack / 30 ms
	 * release. Out is grown as needed; the samples are in -1..1 and are mixed in, not overwritten.
	 */
	void AddBuzzerBlast(TArray<float>& Out, float StartSeconds, float Seconds);

	/**
	 * One strike of the 12 in striker on the 5 ft pipe, added at StartSeconds with loudness Velocity
	 * (0..1): the inharmonic free-free bending modes of a ~152 cm steel tube (84 Hz x 1, 2.756, 5.404,
	 * 8.933, 13.34, 18.64, each with a slightly detuned twin for the beating a real pipe has), damped
	 * hard because half of it is in the water, plus the 30 cm striker's own ~2.1 kHz ring and a 2.5 ms
	 * contact click.
	 */
	void AddPipeStrike(TArray<float>& Out, float StartSeconds, float Velocity, int32 NoiseSeed);

	/** Underwater-muffled pusher stick hitting the PVC-coated lead puck. */
	void AddPuckStickHit(TArray<float>& Out, float Velocity, int32 NoiseSeed);

	/** Underwater-muffled seamless loop of the puck sliding across ceramic pool tiles. */
	void RenderPuckTileSlideLoop(TArray<float>& Out, float DurationSeconds, int32 NoiseSeed);

	/** Underwater-muffled hollow stainless-steel goal trough clunk when the puck lands in the goal. */
	void AddPuckGoalLanding(TArray<float>& Out, int32 NoiseSeed);

	/** Peak-normalise to TargetPeak and convert to little-endian 16-bit mono PCM. */
	void ToPcm16(const TArray<float>& In, float TargetPeak, TArray<uint8>& OutBytes);
}
