#include "SnorkelerSettings.h"
#include "PoolSnorkeler.h"

EUwhSignalMode USnorkelerSettings::GetSignalMode()
{
	const USnorkelerSettings* Settings = GetDefault<USnorkelerSettings>();
	return Settings ? Settings->SignalMode : EUwhSignalMode::Buzzer;
}

void USnorkelerSettings::SetSignalMode(EUwhSignalMode NewMode)
{
	USnorkelerSettings* Settings = Get();
	if (!Settings) { return; }
	if (Settings->SignalMode != NewMode)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Settings] underwater signal: %s -> %s"),
			UwhSignalModeName(Settings->SignalMode), UwhSignalModeName(NewMode));
	}
	Settings->SignalMode = NewMode;
	// Config = GameUserSettings, so this lands in Saved/Config/<Platform>/GameUserSettings.ini.
	Settings->SaveConfig();
}
