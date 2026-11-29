#pragma once
#include "cApplication.hh"

namespace sensact::apps
{
	class cSound : public cApplication
	{
	private:

		uint16_t currentVolume{0};
		size_t sound{0};
		uint16_t defaultSignalOnToggle{0};
		bool muted{false};

		// Tag/Nacht-Lautstaerke fuer automatisch (nicht manuell per Slider/Testknopf) ausgeloeste
		// Wiedergabe, z.B. per Klingeltaster (s. OnTOGGLECommand). Persistiert per
		// iSensactContext::SavePersistedParams/LoadPersistedParams (SET_PARAM/SAVE_PARAM-Commands,
		// s. Web-UI). highVolumeStartQuarterHour/-EndQuarterHour: 0..95, je 15-Minuten-Schritt
		// eines Tages (0=00:00, 95=23:45). Ab Werk: laut von 07:00 (28) bis 22:00 (88).
		uint16_t highVolume{65535};
		uint16_t lowVolume{52992}; // >> 8 = 207: -12 dB (Codec-Skala: 0,25 dB je Schritt, 255 = 0 dB)
		uint16_t highVolumeStartQuarterHour{28};
		uint16_t highVolumeEndQuarterHour{88};

		uint8_t ComputeAutomaticVolume(iSensactContext *ctx) const;
		void Play(iSensactContext *ctx, uint8_t volume);
	public:
		// true, wenn quarterHour (0..95) im "lauten" Zeitfenster [start, end) liegt. Oeffentlich und
		// statisch, damit die Fensterlogik ohne echte Uhrzeit testbar ist.
		static bool IsHighVolumePeriod(uint16_t quarterHour, uint16_t start, uint16_t end);
		eAppType GetAppType() override;
		eAppCallResult Setup(iSensactContext *ctx) override;
		eAppCallResult Loop(iSensactContext *ctx) override;
		eFillStatusResult FillStatus(iSensactContext &ctx, std::array<uint16_t, 4>& buf) override;

		cSound(eApplicationID id, uint16_t initialVolume, uint16_t defaultSignalOnToggle);
		void OnTOGGLECommand(iSensactContext *ctx) override;
		void OnSET_SIGNALCommand(uint16_t signal, iSensactContext *ctx) override;
		void OnOFFCommand(uint32_t autoReturnToOnMsecs, iSensactContext *ctx) override;
		void OnONCommand(uint32_t autoReturnToOffMsecs, iSensactContext *ctx)override;
		void OnSET_VERTICAL_TARGETCommand(uint16_t target, iSensactContext *ctx) override;
		void OnSTOPCommand(iSensactContext *ctx) override;
		void OnSET_PARAMCommand(uint16_t paramIndex, int32_t value, iSensactContext *ctx) override;
		void OnSAVE_PARAMCommand(iSensactContext *ctx) override;
	};
}