#include "SnorkelerVenueAmbience.h"
#include "SnorkelerVenueAmbienceDsp.h"
#include "PoolSnorkeler.h"

#include "Engine/Engine.h"
#include "Misc/App.h"
#include "Sound/SoundWaveProcedural.h"

#include <vector>

namespace
{
	/** The rendered loop and the read position in it. Shared with the sound's underflow delegate, which
	    is the only reader of Cursor and runs wherever the audio mixer generates this source. */
	struct FVenueBedLoop
	{
		std::vector<std::int16_t> Pcm;   // interleaved stereo
		int32 Cursor = 0;                // in samples (not frames), always even
	};
}

USoundBase* SnorkelerVenueAmbience::CreateBed(UObject* Outer, EBed Bed, float Volume)
{
	if (!Outer || !FApp::CanEverRender() || !GEngine || !GEngine->UseSound()) { return nullptr; }

	const double StartSeconds = FPlatformTime::Seconds();
	TSharedRef<FVenueBedLoop, ESPMode::ThreadSafe> Loop = MakeShared<FVenueBedLoop, ESPMode::ThreadSafe>();
	SnorkelerVenueDsp::RenderBed(Bed == EBed::Hall ? SnorkelerVenueDsp::EBed::Hall : SnorkelerVenueDsp::EBed::Shore, Loop->Pcm);
	if (Loop->Pcm.size() < 2) { return nullptr; }

	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(Outer);
	Wave->SetSampleRate(SnorkelerVenueDsp::SampleRate);
	Wave->NumChannels = 2;
	Wave->Duration = INDEFINITELY_LOOPING_DURATION;
	Wave->bLooping = false;
	Wave->Volume = FMath::Max(Volume, 0.f);

	// The mixer asks whenever it runs short; hand it the next half second of the loop, wrapping at the
	// end. Feeding it in pieces keeps one copy of the loop in memory instead of three.
	Wave->OnSoundWaveProceduralUnderflow.BindLambda([Loop](USoundWaveProcedural* Sound, int32 SamplesNeeded)
	{
		const int32 Total = static_cast<int32>(Loop->Pcm.size());
		int32 Remaining = FMath::Max(SamplesNeeded + (SamplesNeeded & 1), SnorkelerVenueDsp::SampleRate);   // 0.5 s of stereo
		while (Remaining > 0 && Total > 0)
		{
			const int32 Take = FMath::Min(Remaining, Total - Loop->Cursor);
			Sound->QueueAudio(reinterpret_cast<const uint8*>(Loop->Pcm.data() + Loop->Cursor), Take * static_cast<int32>(sizeof(std::int16_t)));
			Loop->Cursor = (Loop->Cursor + Take) % Total;
			Remaining -= Take;
		}
	});

	UE_LOG(LogSnorkeler, Log, TEXT("[Venue] %s ambience rendered: %.1f s loop at %d Hz in %.0f ms"),
		Bed == EBed::Hall ? TEXT("indoor") : TEXT("beach"),
		static_cast<double>(Loop->Pcm.size() / 2) / SnorkelerVenueDsp::SampleRate, SnorkelerVenueDsp::SampleRate,
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0);
	return Wave;
}
