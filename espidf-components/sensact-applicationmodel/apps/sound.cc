#include <rtos/log/log.hpp>
#include "sound.hh"
#include "cApplications.hh"
#include <common-esp32.hh>
using namespace std;

FLASH_FILE(dingdong_mp3)
FLASH_FILE(siren_mp3)
FLASH_FILE(positive_mp3)
FLASH_FILE(negative_mp3)

// Reihenfolge ist Teil des Wire-Protokolls (OnSET_SIGNALCommand::signal ist der Index hier
// rein) -- die Web-UI (sensactapps_base.ts, SoundApplication) haelt dieselbe Reihenfolge in
// einer eigenen, parallelen Liste, da es dafuer keinen generierten Mapping-Mechanismus gibt.
const uint8_t *SOUNDS[] = {nullptr, dingdong_mp3_start, siren_mp3_start, positive_mp3_start, negative_mp3_start};
const size_t SONGS_LEN[] = {0, dingdong_mp3_size, siren_mp3_size, positive_mp3_size, negative_mp3_size};

namespace sensact::apps
{
	cSound::cSound(eApplicationID id, uint16_t initialVolume, uint16_t defaultSignalOnToggle) : 
		cApplication(id), 
		currentVolume(initialVolume), 
		defaultSignalOnToggle(defaultSignalOnToggle),
		muted(false)
	{
	}
	eAppType cSound::GetAppType()
	{
		return eAppType::SOUND;
	}
	eAppCallResult cSound::Setup(iSensactContext *ctx)
	{
		std::array<uint16_t, 4> params{highVolume, lowVolume, highVolumeStartQuarterHour, highVolumeEndQuarterHour};
		ctx->LoadPersistedParams(id, params);
		highVolume = params[0];
		lowVolume = params[1];
		highVolumeStartQuarterHour = params[2];
		highVolumeEndQuarterHour = params[3];
		return eAppCallResult::OK;
	}

	// Uhrzeit unbekannt (noch kein SNTP): laut -- eine Klingel, die man nicht hoert, ist schlimmer
	uint8_t cSound::ComputeAutomaticVolume(iSensactContext *ctx) const
	{
		struct tm localTime{};
		if (!ctx->GetLocalTime(localTime))
		{
			return (uint8_t)(highVolume >> 8);
		}
		uint16_t quarterHour = localTime.tm_hour * 4 + localTime.tm_min / 15;
		bool isHighVolumePeriod = IsHighVolumePeriod(quarterHour, highVolumeStartQuarterHour, highVolumeEndQuarterHour);
		return (uint8_t)((isHighVolumePeriod ? highVolume : lowVolume) >> 8);
	}

	// [start, end) in Viertelstunden; start > end = Fenster ueber Mitternacht; start == end = leer
	bool cSound::IsHighVolumePeriod(uint16_t quarterHour, uint16_t start, uint16_t end)
	{
		if (start <= end)
		{
			return quarterHour >= start && quarterHour < end;
		}
		// Fenster geht ueber Mitternacht (z.B. "hoch" von 22:00 bis 06:00)
		return quarterHour >= start || quarterHour < end;
	}

	// SOUNDS[0] ist "kein Sound" (nullptr) -- nie an die HAL durchreichen.
	// Stumm (OFF) oder Lautstaerke 0: gar nicht abspielen. PlayMP3 mit Lautstaerke 0 hiesse fuer den
	// AudioPlayer "Lautstaerke nicht aendern" -- es klang dann mit der zuletzt gesetzten.
	void cSound::Play(iSensactContext *ctx, uint8_t volume)
	{
		if (SOUNDS[sound] == nullptr || this->muted || volume == 0)
		{
			ctx->StopSound();
			return;
		}
		ctx->PlayMP3(volume, SOUNDS[sound], SONGS_LEN[sound]);
	}
	eAppCallResult cSound::Loop(iSensactContext *ctx)
	{
		return eAppCallResult::OK;
	}

	eFillStatusResult cSound::FillStatus(iSensactContext &ctx, std::array<uint16_t, 4>& buf){
		bool isPlayingMP3=false;
		ctx.IsPlayingMP3(isPlayingMP3);
		buf[0]=isPlayingMP3;
		buf[1]=this->sound;
		buf[2]=this->currentVolume;
		buf[3]=this->muted;
		return eFillStatusResult::OK;
	}

	void cSound::OnTOGGLECommand(iSensactContext *ctx)
	{
		// Automatisch ausgeloest (z.B. Klingeltaster) -- nutzt die Tag/Nacht-Lautstaerke statt der
		// manuellen currentVolume (die bleibt fuer OnSET_SIGNALCommand/den Test-Knopf in der Web-UI
		// reserviert, s. dort).
		uint16_t signal = this->defaultSignalOnToggle;
		if (signal >= sizeof(SOUNDS) / sizeof(uint8_t *))
			signal = 0;
		this->sound = signal;
		Play(ctx, ComputeAutomaticVolume(ctx));
		RTOS_LOG_INFO("OnTOGGLECommand plays sound %d at automatic (Tag/Nacht) volume", (int)sound);
	}
	void cSound::OnSET_SIGNALCommand(uint16_t signal, iSensactContext *ctx)
	{
		if (signal >= sizeof(SOUNDS) / sizeof(uint8_t *))
			signal = 0;
		this->sound = signal;
		Play(ctx, this->currentVolume >> 8);
		RTOS_LOG_INFO("Set Sound to %d", (int)sound);
	}

	void cSound::OnONCommand(uint32_t autoReturnToOffMsecs, iSensactContext *ctx){
		this->muted = false;
	}
	void cSound::OnOFFCommand(uint32_t autoReturnToOnMsecs, iSensactContext *ctx)
	{
		this->muted = true;
	}
	void cSound::OnSET_VERTICAL_TARGETCommand(uint16_t target, iSensactContext *ctx)
	{
		this->currentVolume = target;
	}
	void cSound::OnSTOPCommand(iSensactContext *ctx)
	{
		ctx->StopSound();
	}

	void cSound::OnSET_PARAMCommand(uint16_t paramIndex, int32_t value, iSensactContext *ctx)
	{
		switch (paramIndex)
		{
		case 1:
			highVolume = (uint16_t)value;
			break;
		case 2:
			lowVolume = (uint16_t)value;
			break;
		case 3:
			highVolumeStartQuarterHour = (uint16_t)value;
			break;
		case 4:
			highVolumeEndQuarterHour = (uint16_t)value;
			break;
		default:
			RTOS_LOG_WARN("%s: unknown paramIndex %u", N(), paramIndex);
			break;
		}
	}

	void cSound::OnSAVE_PARAMCommand(iSensactContext *ctx)
	{
		std::array<uint16_t, 4> params{highVolume, lowVolume, highVolumeStartQuarterHour, highVolumeEndQuarterHour};
		ctx->SavePersistedParams(id, params);
		RTOS_LOG_INFO("%s: saved highVolume=%u lowVolume=%u highVolumeStartQuarterHour=%u highVolumeEndQuarterHour=%u",
			N(), highVolume, lowVolume, highVolumeStartQuarterHour, highVolumeEndQuarterHour);
	}
}