#include "SnorkelerVenueAmbience.h"
#include "SnorkelerVenueAmbienceDsp.h"
#include "PoolSnorkeler.h"

#include "Async/Async.h"
#include "Engine/Engine.h"
#include "Misc/App.h"
#include "Sound/SoundWaveProcedural.h"

#include <atomic>
#include <vector>

namespace SnorkelerVenueAmbience
{
	/** The rendered loop and the read position in it. Written by the render task until bReady is set,
	    then read-only apart from Cursor, whose only user is the sound's underflow delegate (it runs
	    wherever the audio mixer generates that source). */
	struct FBedRender
	{
		EBed Bed = EBed::Hall;
		std::vector<std::int16_t> Pcm;   // interleaved stereo
		int32 Cursor = 0;                // in samples (not frames), always even
		double RenderMs = 0.0;
		std::atomic<bool> bReady{ false };
	};
}

SnorkelerVenueAmbience::FBedRenderPtr SnorkelerVenueAmbience::BeginRender(EBed Bed)
{
	if (!FApp::CanEverRender() || !GEngine || !GEngine->UseSound()) { return nullptr; }

	FBedRenderPtr Render = MakeShared<FBedRender, ESPMode::ThreadSafe>();
	Render->Bed = Bed;
	// The task keeps the render alive by itself and touches nothing else, so it does not matter what
	// happens to the venue actor, the world or the chosen venue while it runs.
	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Render]()
	{
		const double StartSeconds = FPlatformTime::Seconds();
		SnorkelerVenueDsp::RenderBed(Render->Bed == EBed::Hall ? SnorkelerVenueDsp::EBed::Hall : SnorkelerVenueDsp::EBed::Shore, Render->Pcm);
		Render->RenderMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
		Render->bReady.store(true, std::memory_order_release);
	});
	return Render;
}

bool SnorkelerVenueAmbience::IsReady(const FBedRenderPtr& Render)
{
	return Render.IsValid() && Render->bReady.load(std::memory_order_acquire);
}

USoundBase* SnorkelerVenueAmbience::CreateSound(UObject* Outer, const FBedRenderPtr& Render, float Volume)
{
	if (!Outer || !IsReady(Render) || Render->Pcm.size() < 2) { return nullptr; }

	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(Outer);
	Wave->SetSampleRate(SnorkelerVenueDsp::SampleRate);
	Wave->NumChannels = 2;
	Wave->Duration = INDEFINITELY_LOOPING_DURATION;
	Wave->bLooping = false;
	Wave->Volume = FMath::Max(Volume, 0.f);

	// The mixer asks whenever it runs short; hand it the next half second of the loop, wrapping at the
	// end. Feeding it in pieces keeps one copy of the loop in memory instead of three.
	const TSharedRef<FBedRender, ESPMode::ThreadSafe> Loop = Render.ToSharedRef();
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

	UE_LOG(LogSnorkeler, Log, TEXT("[Venue] %s ambience rendered off the game thread: %.1f s loop at %d Hz in %.0f ms"),
		Render->Bed == EBed::Hall ? TEXT("indoor") : TEXT("beach"),
		static_cast<double>(Render->Pcm.size() / 2) / SnorkelerVenueDsp::SampleRate, SnorkelerVenueDsp::SampleRate, Render->RenderMs);
	return Wave;
}
