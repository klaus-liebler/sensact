#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include "cApplication.hh"

namespace sensact::apps
{
	// Photovoltaik-Wechselrichter (Hoymiles HM-xxx, per nRF24 abgefragt wie OpenDTU). Die Funkabfrage
	// laeuft im Board-Code (ESP-IDF-Komponente hoymiles, eigener Task); der liefert jede Abfrage per
	// Update() hier ab. Die App macht daraus einen Status, der wie jeder andere ueber CAN und an die
	// Weboberflaeche geht (Grundlage fuer Victron/evcc/Hausautomatik).
	//
	// Update() kommt aus dem Funk-Task, Loop/FillStatus aus dem Nodemaster-Task: die Werte stehen in
	// atomaren Variablen, ein Zaehler sagt Loop(), dass es neue gibt.
	//
	// Status: [0] Bit 0 = erreichbar, Bit 1 = speist ein; [1] AC-Leistung in W; [2] Tagesertrag in Wh;
	// [3] Temperatur in 0,1 Grad C (int16).
	class cPvInverter : public cApplication
	{
	public:
		cPvInverter(eApplicationID id, uint64_t serial, uint32_t pollMs) : cApplication(id), serial(serial), pollMs(pollMs) {}

		eAppType GetAppType() override { return eAppType::PVINV; }
		eAppCallResult Setup(iSensactContext *ctx) override { return eAppCallResult::OK; }

		eAppCallResult Loop(iSensactContext *ctx) override
		{
			const uint32_t s = seq.load(std::memory_order_acquire);
			if (s == seenSeq)
				return eAppCallResult::OK;
			seenSeq = s;
			// nur echte Aenderungen sofort melden (Leistung um mindestens 5 W, Erreichbarkeit,
			// Einspeisen); der Rest kommt mit dem regulaeren Status
			const uint16_t flags = Flags();
			const uint16_t pac = PacW();
			const bool changed = flags != reportedFlags || (pac > reportedPac ? pac - reportedPac : reportedPac - pac) >= 5;
			if (!changed)
				return eAppCallResult::OK;
			reportedFlags = flags;
			reportedPac = pac;
			return eAppCallResult::OK_CHANGED;
		}

		eFillStatusResult FillStatus(iSensactContext &ctx, std::array<uint16_t, 4> &buf) override
		{
			buf[0] = Flags();
			buf[1] = PacW();
			buf[2] = Clamp16(yieldDayWh.load(std::memory_order_relaxed));
			buf[3] = (uint16_t)(int16_t)std::lround(std::fmax(-3276.0f, std::fmin(3276.0f, tempC.load(std::memory_order_relaxed))) * 10.0f);
			return eFillStatusResult::OK;
		}

		// aus dem Funk-Task, nach jeder Abfrage (auch erfolglosen: reachable = false, Werte = letzte gute)
		void Update(bool reachable, bool producing, float pacW, float yieldDayWh, float yieldTotalKwh, float tempC)
		{
			this->reachable.store(reachable, std::memory_order_relaxed);
			this->producing.store(producing, std::memory_order_relaxed);
			this->pacW.store(pacW, std::memory_order_relaxed);
			this->yieldDayWh.store(yieldDayWh, std::memory_order_relaxed);
			this->yieldTotalKwh.store(yieldTotalKwh, std::memory_order_relaxed);
			this->tempC.store(tempC, std::memory_order_relaxed);
			seq.fetch_add(1, std::memory_order_release);
		}

		const uint64_t serial;
		const uint32_t pollMs;

	private:
		static uint16_t Clamp16(float v) { return v <= 0 ? 0 : v >= 65535 ? 65535 : (uint16_t)std::lround(v); }
		uint16_t Flags() const { return (reachable.load(std::memory_order_relaxed) ? 1 : 0) | (producing.load(std::memory_order_relaxed) ? 2 : 0); }
		uint16_t PacW() const { return Clamp16(pacW.load(std::memory_order_relaxed)); }

		std::atomic<bool> reachable{false};
		std::atomic<bool> producing{false};
		std::atomic<float> pacW{0};
		std::atomic<float> yieldDayWh{0};
		std::atomic<float> yieldTotalKwh{0};
		std::atomic<float> tempC{0};
		std::atomic<uint32_t> seq{0};
		uint32_t seenSeq{0};
		uint16_t reportedFlags{0xFFFF};
		uint16_t reportedPac{0};
	};
}
