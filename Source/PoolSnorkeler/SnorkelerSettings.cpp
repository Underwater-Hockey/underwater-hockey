#include "SnorkelerSettings.h"
#include "PoolSnorkeler.h"
#include "SnorkelerLocalization.h"

#include "Misc/ConfigCacheIni.h"

namespace
{
	// Distinctive names: UBT unity-builds the module into one translation unit (see the note in
	// SnorkelerHUD.cpp).
	const TCHAR* const SnorkelerSignalConfigSection = TEXT("/Script/PoolSnorkeler.SnorkelerSettings");
	const TCHAR* const SnorkelerSignalConfigKey = TEXT("SignalMode");

	/** Cached so the ini is read once, not on every signal. */
	EUwhSignalMode GSnorkelerSignalMode = EUwhSignalMode::Buzzer;
	bool GSnorkelerSignalModeLoaded = false;

	void SnorkelerSignalLoadOnce()
	{
		if (GSnorkelerSignalModeLoaded) { return; }
		GSnorkelerSignalModeLoaded = true;

		FString Saved;
		if (GConfig && GConfig->GetString(SnorkelerSignalConfigSection, SnorkelerSignalConfigKey, Saved, GGameUserSettingsIni))
		{
			EUwhSignalMode Parsed = EUwhSignalMode::Buzzer;
			if (UwhSignalModeFromString(Saved, Parsed))
			{
				GSnorkelerSignalMode = Parsed;
				return;
			}
		}
		// Nothing saved (or something unreadable): the electronic buzzer, which is what most pools use.
		GSnorkelerSignalMode = EUwhSignalMode::Buzzer;
	}
}

EUwhSignalMode USnorkelerSettings::GetSignalMode()
{
	SnorkelerSignalLoadOnce();
	return GSnorkelerSignalMode;
}

void USnorkelerSettings::SetSignalMode(EUwhSignalMode NewMode, bool bSaveChoice)
{
	SnorkelerSignalLoadOnce();
	if (GSnorkelerSignalMode != NewMode)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Settings] underwater signal: %s -> %s"),
			UwhSignalModeName(GSnorkelerSignalMode), UwhSignalModeName(NewMode));
	}
	GSnorkelerSignalMode = NewMode;

	if (bSaveChoice && GConfig)
	{
		GConfig->SetString(SnorkelerSignalConfigSection, SnorkelerSignalConfigKey, GetSignalModeToken(NewMode), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

const TCHAR* USnorkelerSettings::GetSignalModeLabel(EUwhSignalMode ForMode)
{
	return SnkText((ForMode == EUwhSignalMode::Pipe) ? ESnorkelerText::SignalPipe : ESnorkelerText::SignalBuzzer);
}

const TCHAR* USnorkelerSettings::GetSignalModeDetail(EUwhSignalMode ForMode)
{
	return SnkText((ForMode == EUwhSignalMode::Pipe) ? ESnorkelerText::SignalPipeDetail : ESnorkelerText::SignalBuzzerDetail);
}

const TCHAR* USnorkelerSettings::GetSignalModeToken(EUwhSignalMode ForMode)
{
	return (ForMode == EUwhSignalMode::Pipe) ? TEXT("Pipe") : TEXT("Buzzer");
}
